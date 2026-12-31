#!/usr/bin/env python3
"""Installs and updates the co-op mod for Alien: Isolation on Linux and Steam Deck, where the game runs through Proton.

Unzip the download anywhere, then in a terminal, in that folder:

    python3 coop/coop.py install

It copies the mod next to the game's AI.exe and prints one line for Steam: Alien: Isolation > Properties > General > Launch options.
From then on Steam starts the game in co-op, and each start first gets a newer build if there is one (coop_launch.sh, `play` below).

    python3 coop/coop.py update        a newer build, now
    python3 coop/coop.py remove        takes the mod out again; the game's own files were never changed
    options: --game "<the folder with AI.exe>"  --reports yes|no (the telemetry edition's question)

Python's own library is all it needs."""
import argparse, hashlib, http.client, json, os, re, shutil, subprocess, sys, time, urllib.error, urllib.request, zipfile

RELEASES = os.environ.get("COOP_RELEASES", "https://github.com/Lannom-Studios/alien-isolation-coop/releases")
HERE = os.path.dirname(os.path.abspath(__file__))
NOT_WHOLE = 3  # for coop_launch.sh: there is no whole build here, so no co-op


class Problem(Exception):
    """Something the player has to know; the text says it."""


# ---- the game --------------------------------------------------------------------------------------------------------


def steam_libraries():
    home = os.path.expanduser("~")
    for root in (".steam/steam", ".steam/root", ".local/share/Steam", ".var/app/com.valvesoftware.Steam/.local/share/Steam", "snap/steam/common/.local/share/Steam"):
        root = os.path.join(home, root)
        libraries = os.path.join(root, "steamapps", "libraryfolders.vdf")
        if not os.path.isfile(libraries):
            continue
        yield root
        with open(libraries, encoding="utf-8", errors="replace") as f:
            yield from re.findall(r'"path"\s+"([^"]+)"', f.read())


def find_game(asked):
    """The folder asked for; else the one this script is in, or one further up; else the one Steam starts; else in Steam's libraries."""
    above = os.path.dirname(HERE)
    places = [asked] if asked else [above, os.path.dirname(above), os.environ.get("STEAM_COMPAT_INSTALL_PATH")]
    if not asked:
        places += [os.path.join(library, "steamapps", "common", "Alien Isolation") for library in steam_libraries()]
    for place in filter(None, places):
        if os.path.isfile(os.path.join(place, "AI.exe")):
            return os.path.abspath(place)
    for place in filter(None, places):
        if os.path.isdir(place) and os.path.basename(os.path.normpath(place)) == "Alien Isolation":
            raise Problem(f"{place} has no AI.exe: Steam installed the Linux version of the game, and the mod is for the Windows version.\nSteam > Alien: Isolation > Properties > Compatibility: choose a Proton version, let Steam download it, then run this again.")
    raise Problem('Alien: Isolation was not found. Run this again with --game "<the folder with AI.exe>".')


# ---- a build ---------------------------------------------------------------------------------------------------------


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def read_build(folder):
    """A build's list of its own files, coop/build.json, or None. Only the mod's own files can be in it."""
    try:
        with open(os.path.join(folder, "coop", "build.json"), encoding="utf-8") as f:
            build = json.load(f)
    except (OSError, ValueError):
        return None
    for f in build["files"]:
        path = f["path"]
        if path != "dxgi.dll" and (not re.fullmatch(r"coop/[^:\\]+", path) or {".", ".."} & set(path.split("/"))):
            raise Problem(f"the build lists a file outside the mod: {path}")
    return build


def place(folder, f):
    return os.path.join(folder, *f["path"].split("/"))


def wrong(folder, build):
    """What isn't as the build's list has it, or None."""
    if not build:
        return "nothing is installed"
    for f in build["files"]:
        path = place(folder, f)
        if not os.path.isfile(path):
            return f"{f['path']} is missing"
        if os.path.getsize(path) != f["size"] or sha256(path) != f["sha256"]:
            return f"{f['path']} is damaged"
    return None


def copy_to_disk(source, path):
    """Copies a file and waits until it is on the disk: a power cut right after an update leaves no empty files."""
    shutil.copyfile(source, path)
    with open(path, "rb+") as f:
        os.fsync(f.fileno())


def copy_build(source, game):
    """Puts a build into the game: all of it, or nothing."""
    new, old = read_build(source), read_build(game)
    problem = wrong(source, new)
    if problem:
        raise Problem(f"the download is not whole ({problem}): get it again")
    if os.path.realpath(source) != os.path.realpath(game):
        todo = []
        for f in new["files"]:
            path = place(game, f)
            if os.path.isfile(path) and os.path.getsize(path) == f["size"] and sha256(path) == f["sha256"]:
                continue
            os.makedirs(os.path.dirname(path), exist_ok=True)
            copy_to_disk(place(source, f), path + ".new")
            if path.endswith(".sh"):
                os.chmod(path + ".new", 0o755)
            todo.append(path)
        listed = os.path.join(game, "coop", "build.json")
        if todo and os.path.exists(listed):
            os.remove(listed)  # until the new list is in place there is no whole build here
        for path in todo:
            os.replace(path + ".new", path)  # (a script that runs just now keeps its old copy)
        copy_to_disk(os.path.join(source, "coop", "build.json"), listed + ".new")
        os.replace(listed + ".new", listed)
    names = {f["path"] for f in new["files"]}
    for f in (old or {"files": []})["files"]:
        if f["path"] not in names and os.path.exists(place(game, f)):
            os.remove(place(game, f))
    return new


def other_mod(game):
    """dxgi.dll is there and isn't this mod's, but another one's (ReShade uses the same name)."""
    path = os.path.join(game, "dxgi.dll")
    if not os.path.isfile(path):
        return False
    with open(path, "rb") as f:
        data = f.read()
    return data[:2] == b"MZ" and b"A:I Co-op" not in data


# ---- newer builds, from the mod's releases on GitHub -----------------------------------------------------------------


class Stay(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, *a, **k):
        return None


def newest():
    """The number of the newest build: /latest leads on to .../tag/build-<n>."""
    request = urllib.request.Request(RELEASES + "/latest", method="HEAD", headers={"User-Agent": "alien-isolation-coop"})
    try:
        to = urllib.request.build_opener(Stay).open(request, timeout=10).geturl()
    except urllib.error.HTTPError as answer:
        to = answer.headers.get("Location") or ""
    m = re.search(r"/tag/build-(\d+)$", to)
    if not m:
        raise Problem("GitHub names no newest build")
    return int(m.group(1))


def update(game, newer=True):
    """Gets the newest build if it is newer than this one, or if this one isn't whole; without `newer`, this one again if it isn't whole.
    Says what it did, or None."""
    here = read_build(game)
    problem = wrong(game, here)
    if not newer and not problem:
        return None
    n = newest() if newer or not here else here["build"]
    if not problem and n <= here["build"]:
        return None
    edition = here["edition"] if here else "telemetry" if os.path.exists(os.path.join(game, "coop", "reports.txt")) else ""
    work = os.path.join(game, "coop", "update")
    shutil.rmtree(work, True)
    os.makedirs(work)
    try:
        name = f"alien-isolation-coop-{n}{'-' + edition if edition else ''}.zip"
        request = urllib.request.Request(f"{RELEASES}/download/build-{n}/{name}", headers={"User-Agent": "alien-isolation-coop"})
        with urllib.request.urlopen(request, timeout=60) as r, open(os.path.join(work, name), "wb") as f:
            shutil.copyfileobj(r, f)
        with zipfile.ZipFile(os.path.join(work, name)) as z:
            z.extractall(os.path.join(work, "build"))
        copy_build(os.path.join(work, "build"), game)
    finally:
        shutil.rmtree(work, True)
    return f"Build {n} is installed" + (f" (you had {here['build']})" if here else "")


# ---- what the player asked for ---------------------------------------------------------------------------------------


def add_settings(game):
    """The player's own settings, coop/coop.ini, which no update changes: a build has them under another name."""
    path = os.path.join(game, "coop", "coop.ini")
    if not os.path.exists(path) and not os.path.exists(os.path.join(game, "coop.ini")):
        shutil.copyfile(os.path.join(game, "coop", "coop.default.ini"), path)


def setting(game, name, default):
    try:
        with open(os.path.join(game, "coop", "coop.ini"), encoding="utf-8", errors="replace") as f:
            m = re.search(rf"^\s*{name}\s*=\s*(.*?)\s*$", f.read(), re.M)
            return m.group(1) if m else default
    except OSError:
        return default


def ask_reports(game, answer):
    path = os.path.join(game, "coop", "reports.txt")
    if not answer and os.path.exists(path):
        return
    if not answer:
        print("""
This is the edition with telemetry: it can send the mod's log to its developers, so that they can find out what went wrong.
The log says which level you play, what the players and the characters do, errors and crashes. It has no names, no accounts, no
lobby codes and no voice. You can read it in coop/logs. To change your answer later, write yes or no in coop/reports.txt: it counts
from the next start of the game.""")
        while answer not in ("y", "yes", "n", "no"):
            answer = input("Send it? (yes / no) ").strip().lower()
    with open(path, "w") as f:
        f.write("yes\n" if answer.startswith("y") else "no\n")


def install(game, reports):
    if other_mod(game):
        raise Problem(f"the dxgi.dll in {game} belongs to another mod (ReShade uses that name, for example), and this one needs the name: move that file somewhere else, then run this again")
    build = copy_build(os.path.dirname(HERE), game)
    add_settings(game)
    answer = os.path.join(game, "coop", "reports.txt")
    if build["edition"] == "telemetry":
        ask_reports(game, reports)
    elif os.path.exists(answer):
        os.remove(answer)
    if os.name != "nt":
        os.chmod(os.path.join(game, "coop", "coop_launch.sh"), 0o755)
    print(f"""
Build {build['build']} is installed. Now paste this line into Steam > Alien: Isolation > Properties > General > Launch options:

    "{os.path.join(game, 'coop', 'coop_launch.sh')}" %command%

Steam then starts the game in co-op. Clear the line to play without the mod.""")


def remove(game):
    if not other_mod(game) and os.path.exists(os.path.join(game, "dxgi.dll")):
        os.remove(os.path.join(game, "dxgi.dll"))
    shutil.rmtree(os.path.join(game, "coop"))
    print("The mod is out. The game's own files were never changed. Clear the launch options in Steam too.")


def notify(text):
    """Steam shows no terminal, so what the player should know goes to the desktop."""
    print(time.strftime("%Y-%m-%d %H:%M:%S ") + text, flush=True)
    if shutil.which("notify-send"):
        try:
            subprocess.run(["notify-send", "-a", "Alien: Isolation co-op", "Alien: Isolation co-op", text], timeout=3)
        except (OSError, subprocess.SubprocessError):
            pass


def play(game):
    """Before each start (coop_launch.sh). The exit code says whether co-op can start."""
    if other_mod(game):
        notify("No co-op: the dxgi.dll in the game's folder belongs to another mod (ReShade uses that name, for example)")
        return NOT_WHOLE
    try:
        done = update(game, newer=not re.match(r"0\b", setting(game, "auto_update", "1")))
        if done:
            notify(done)
    except (OSError, ValueError, http.client.HTTPException, Problem, zipfile.BadZipFile) as e:  # no internet, a download that broke off: the build that is here will do
        print(f"no update: {getattr(e, 'reason', e)}")
    problem = wrong(game, read_build(game))
    if problem:
        notify(f"No co-op: the mod is not whole here ({problem})")
        return NOT_WHOLE
    add_settings(game)
    return 0


def main():
    ap = argparse.ArgumentParser(description="The co-op mod for Alien: Isolation on Linux and Steam Deck")
    ap.add_argument("what", choices=("install", "update", "remove", "play"))
    ap.add_argument("--game")
    ap.add_argument("--reports", choices=("yes", "no"))
    a = ap.parse_args()
    game = find_game(a.game)
    if a.what == "install":
        install(game, a.reports)
    elif a.what == "update":
        print(update(game) or "This is the newest build.")
    elif a.what == "remove":
        remove(game)
    else:
        return play(game)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (Problem, OSError) as e:
        sys.exit(f"!! {e}")
