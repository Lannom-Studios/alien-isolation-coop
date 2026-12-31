#!/usr/bin/env python3
"""Makes a release's downloads, one for each edition of the mod:

    alien-isolation-coop-<build>.zip              from the branch "main"
    alien-isolation-coop-<build>-telemetry.zip    from the branch "telemetry"

    python package.py <build> <dxgi.dll> [--edition telemetry] [--out <folder>]

In a download: what goes next to the game's AI.exe (dxgi.dll and the folder coop\\, with a list of all of it in coop\\build.json, which
the installer and the updater go by), Install.cmd and README.txt."""

import argparse, hashlib, json, os, re, sys, zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
INSTALL = os.path.join(ROOT, "install")
RECIPES = os.path.join(ROOT, "recipes")
LIBRARIES = {
    "MinHook": "third_party/minhook/LICENSE.txt",
    "Monocypher": "third_party/monocypher/LICENCE.md",
    "Opus": "third_party/opus/opus-1.6.1/COPYING",
    "RNNoise": "third_party/rnnoise/rnnoise-0.1.1/COPYING",
    "stb_vorbis": "third_party/stb/LICENSE",
    "ww2ogg (its table of codebooks)": "third_party/ww2ogg/COPYING",
}
SCRIPTS = ("coop.default.ini", "coop.ps1", "coop_play.cmd", "Uninstall.cmd", "coop.py", "coop_launch.sh")


def text(path, **fields):
    """A text file as it goes into the download: Windows' line ends, except in the Linux scripts."""
    with open(path, encoding="utf-8-sig") as f:
        t = f.read()
    for name, value in fields.items():
        t = t.replace("{" + name + "}", str(value))
    return (t if path.endswith((".py", ".sh")) else t.replace("\n", "\r\n")).encode()


def licences():
    t = "The co-op mod is under the first of these licences. Its dxgi.dll contains the libraries named after it.\n"
    for name, path in {"Alien: Isolation Co-op": "LICENSE", **LIBRARIES}.items():
        with open(os.path.join(ROOT, *path.split("/")), encoding="utf-8-sig") as f:
            t += "\n%s\n%s\n%s\n\n%s\n" % ("=" * 78, name, "=" * 78, f.read().strip())
    return t.replace("\n", "\r\n").encode()


def installed(dll):
    """What goes into the game's folder: {path there: content}."""
    files = {"dxgi.dll": open(dll, "rb").read(), "coop/LICENSES.txt": licences()}
    for name in SCRIPTS:
        files["coop/" + name] = text(os.path.join(INSTALL, name))
    for folder, _, names in os.walk(RECIPES):
        for name in names:
            path = os.path.join(folder, name)
            files["coop/recipes/" + os.path.relpath(path, RECIPES).replace(os.sep, "/")] = open(path, "rb").read()
    return files


def write(path, build, edition, files, loose):
    """The download: `files` with their list, and `loose` ones beside them. The same content gives the same bytes."""
    listed = [{"path": p, "size": len(d), "sha256": hashlib.sha256(d).hexdigest()} for p, d in sorted(files.items())]
    build_json = json.dumps({"build": build, "edition": edition, "files": listed}, indent=1).encode()
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for name, data in sorted(
            {**files, **loose, "coop/build.json": build_json}.items(), key=lambda f: ("/" in f[0], f[0])
        ):
            entry = zipfile.ZipInfo(name, (2026, 1, 1, 0, 0, 0))
            entry.compress_type = zipfile.ZIP_DEFLATED
            entry.external_attr = (0o755 if name.endswith((".sh", ".py")) else 0o644) << 16
            z.writestr(entry, data)
    return path


def name_of(build, edition):
    return f"alien-isolation-coop-{build}{'-' + edition if edition else ''}.zip"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("build", type=int)
    ap.add_argument("dll")
    ap.add_argument("--edition", default="", choices=("", "telemetry"))
    ap.add_argument("--out", default=os.path.join(ROOT, "out"))
    a = ap.parse_args()
    files = installed(a.dll)
    said = re.search(rb"A:I Co-op build (\d+)([^\0\n]*)", files["dxgi.dll"])  # (WHICH_BUILD in src\coop.cpp)
    if not said:
        sys.exit(f"{a.dll} is not the mod")
    says, wanted = said.group(0).decode(), f"A:I Co-op build {a.build}{', telemetry edition' if a.edition else ''}"
    if says != wanted:
        sys.exit(f"{a.dll} is {says!r}, not {wanted!r}")
    os.makedirs(a.out, exist_ok=True)
    loose = {name: text(os.path.join(INSTALL, name), build=a.build) for name in ("Install.cmd", "README.txt")}
    path = write(os.path.join(a.out, name_of(a.build, a.edition)), a.build, a.edition, files, loose)
    print(f"{path}: {len(files)} files, {os.path.getsize(path) / 1e6:.1f} MB")


if __name__ == "__main__":
    main()
