#!/usr/bin/env python3
"""Tests the Linux installer (install/coop.py) and its launcher (coop_launch.sh) on a real Linux, without the game: what a
player does after the download, Steam's launch line with a pretend Proton, updates, broken downloads, no internet. From the
repository's folder on Windows (about 10 s):

    wsl python3 tests/link/linux.py

Its own small server stands in for GitHub. Everything it makes is in /tmp/coop_linux_test and goes at the end."""

import http.server, os, re, shutil, stat, subprocess, sys, threading, zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
import package

ROOT = "/tmp/coop_linux_test"
shutil.rmtree(ROOT, True)
os.makedirs(ROOT)
PORT = 15871
URL = f"http://127.0.0.1:{PORT}"
files, newest, trouble = {}, [0], [""]


class GitHub(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def lead_on(self, to):
        self.send_response(302)
        self.send_header("Location", to)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def do_HEAD(self):
        self.lead_on(f"{URL}/releases/tag/build-{newest[0]}")

    def do_GET(self):
        name = self.path.rsplit("/", 1)[1]
        b = files.get(name)
        if b is None:
            self.send_response(404)
            self.send_header("Content-Length", "0")
            return self.end_headers()
        if self.path.startswith("/releases/download/"):
            return self.lead_on(f"{URL}/files/{name}")
        self.send_response(200)
        self.send_header("Content-Length", str(len(b)))
        self.end_headers()
        self.wfile.write(b[: len(b) // 2] if trouble[0] == "cut" else b)
        self.close_connection = True


class Server(http.server.ThreadingHTTPServer):
    allow_reuse_address = True


def serve():
    s = Server(("127.0.0.1", PORT), GitHub)
    threading.Thread(target=s.serve_forever, daemon=True).start()
    return s


def put(p, b, x=False):
    os.makedirs(os.path.dirname(p), exist_ok=True)
    open(p, "wb").write(b)
    x and os.chmod(p, 0o755)
    return p


def get(p):
    return open(p, "rb").read() if os.path.exists(p) else None


def build(n, edition="", **more):
    own = {"coop/" + s: package.text(os.path.join(package.INSTALL, s)) for s in package.SCRIPTS}
    own["coop/coop_launch.sh"] += b"# build %d\n" % n
    path = package.write(
        f"{ROOT}/{package.name_of(n, edition)}",
        n,
        edition,
        {"dxgi.dll": b"dll A:I Co-op %d" % n, "coop/recipes/a.recipe": b"a %d" % n} | own | more,
        {"README.txt": b"read"},
    )
    files[os.path.basename(path)] = get(path)
    newest[0] = max(newest[0], n)
    return path


# Steam's folders: the game is in a second library, whose name isn't simple
home = ROOT + "/home"
lib = ROOT + "/Spiele é, Tom's (2)/SteamLibrary"
game = lib + "/steamapps/common/Alien Isolation"
coop = game + "/coop"
put(
    home + "/.steam/steam/steamapps/libraryfolders.vdf",
    (
        '"libraryfolders"\n{\n "0"\n {\n  "path"  "%s"\n }\n "1"\n {\n  "path"  "%s"\n }\n}\n'
        % (home + "/.steam/steam", lib)
    ).encode(),
)
put(game + "/AI.exe", b"exe")
put(game + "/steam_api.dll", b"steam")
bin_ = ROOT + "/bin"
put(bin_ + "/notify-send", b'#!/bin/bash\necho "${@: -1}" >> "%s/said"\n' % ROOT.encode(), True)
proton = put(
    ROOT + "/Proton 9/proton",
    b"""#!/bin/bash\nprintf '%s\\n' "$@" > "$OUT/args"; echo "$WINEDLLOVERRIDES|$LD_PRELOAD" > "$OUT/env"\nexit 5\n""",
    True,
)
libm = next(p for p in ("/lib/x86_64-linux-gnu/libm.so.6", "/usr/lib/libm.so.6") if os.path.exists(p))
env = {
    "HOME": home,
    "PATH": bin_ + ":/usr/bin:/bin",
    "LANG": "C.UTF-8",
    "OUT": ROOT,
    "COOP_RELEASES": URL + "/releases",
}
steam = dict(env, STEAM_COMPAT_INSTALL_PATH=game, LD_PRELOAD=libm)


def sh(cmd, e=env, cwd=ROOT, stdin=""):
    r = subprocess.run(["sh", "-c", cmd], capture_output=True, text=True, env=e, cwd=cwd, input=stdin, timeout=60)
    return r.returncode, r.stdout + r.stderr


def launch(overrides="", **more):
    """Steam's launch options, as it runs them: %command% is Proton's own line. Whether it was co-op, the DLL's build, what the player hears."""
    [os.remove(ROOT + "/" + n) for n in ("args", "env", "said") if os.path.exists(ROOT + "/" + n)]
    rc, out = sh(
        options.replace("%command%", f'"{proton}" waitforexitandrun "{game}/AI.exe"'), dict(steam, **more), cwd=game
    )
    args = open(ROOT + "/args").read().splitlines()
    assert (
        rc == 5
        and args[:2] == ["waitforexitandrun", game + "/AI.exe"]
        and open(ROOT + "/env").read().strip() == overrides + "dxgi=n,b|" + libm
    ), (rc, args, out)
    return (
        args[2:] == ["-coop"],
        (get(game + "/dxgi.dll") or b"none").decode().split()[-1],
        (get(ROOT + "/said") or b"").decode().strip(),
    )


def ok(what, got, want):
    print(f"{'ok  ' if got == want else 'FAIL'} {what}: {got}", flush=True)
    assert got == want, (got, want, get(coop + "/logs/update.log"))


server = serve()
work = ROOT + "/Downloads"
zipfile.ZipFile(build(1, "telemetry")).extractall(
    work
)  # (as a browser's download is unzipped: no file has the right to run)
# what the readme says, with the telemetry edition's question answered
rc, out = sh("python3 coop/coop.py install", cwd=work, stdin="what?\nno\n")
print(out)
options = re.search(r'^\s*(".*coop_launch\.sh" %command%)\s*$', out, re.M).group(1)
ok(
    "install: exit, launch options, the answer",
    (rc, options, get(coop + "/reports.txt")),
    (0, f'"{coop}/coop_launch.sh" %command%', b"no\n"),
)
ok(
    "installed",
    (get(game + "/dxgi.dll"), get(coop + "/recipes/a.recipe"), stat.S_IMODE(os.stat(coop + "/coop_launch.sh").st_mode)),
    (b"dll A:I Co-op 1", b"a 1", 0o755),
)
ok("first start: co-op", launch(), (True, "1", ""))
ok("the settings", get(coop + "/coop.ini") == get(coop + "/coop.default.ini") != None, True)
ok("with the player's own DLL overrides", launch("d3d9=n;", WINEDLLOVERRIDES="d3d9=n"), (True, "1", ""))
put(coop + "/coop.ini", b"player_name = Ann\n")
build(2, "telemetry")
ok("an update at the start (the launcher replaces itself)", launch(), (True, "2", "Build 2 is installed (you had 1)"))
ok(
    "its rights, the player's settings",
    (
        stat.S_IMODE(os.stat(coop + "/coop_launch.sh").st_mode),
        get(coop + "/coop.ini"),
        get(coop + "/coop_launch.sh").endswith(b"# build 2\n"),
    ),
    (0o755, b"player_name = Ann\n", True),
)
build(3, "telemetry")
trouble[0] = "cut"
ok("a download that ends halfway", launch(), (True, "2", ""))
trouble[0] = ""
ok("and then whole", launch()[:2], (True, "3"))
server.shutdown()
server.server_close()
ok("no internet", launch(), (True, "3", ""))
print("        its log:", get(coop + "/logs/update.log").decode().strip())
os.remove(game + "/dxgi.dll")
got = launch()
ok("half a mod, and no internet: without co-op", got[0], False)
print("        the player hears:", got[2])
server = serve()
ok("and with it: mended", launch()[:2], (True, "3"))
[os.chmod(p, 0o444) for p in (coop + "/recipes/a.recipe", game + "/dxgi.dll", coop + "/build.json")]
build(4, "telemetry")
ok("files without the right to write", launch()[:2], (True, "4"))
put(ROOT + "/keep", get(game + "/dxgi.dll"))
os.remove(game + "/dxgi.dll")
put(game + "/dxgi.dll", b"MZ another mod 0")
got = launch()
ok("another mod's dxgi.dll: without co-op, and it is left alone", got[:2], (False, "0"))
print("        the player hears:", got[2])
rc, out = sh("python3 coop/coop.py install", cwd=work)
ok(
    "nor does the installer replace it",
    (rc, "another mod" in out, get(game + "/dxgi.dll")),
    (1, True, b"MZ another mod 0"),
)
shutil.copyfile(ROOT + "/keep", game + "/dxgi.dll")
put(coop + "/coop.ini", b"auto_update = 0\n")
build(5, "telemetry")
ok("no updates wanted", launch(), (True, "4", ""))
put(game + "/dxgi.dll", bytes(15))
ok("nor when a power cut left zeros: the same build again", launch(), (True, "4", "Build 4 is installed (you had 4)"))
rc, out = sh("python3 coop/coop.py install", cwd=zipfile.ZipFile(build(6)).extractall(ROOT + "/main") or ROOT + "/main")
ok(
    "the other edition over it",
    (rc, get(coop + "/reports.txt"), get(game + "/dxgi.dll")),
    (0, None, b"dll A:I Co-op 6"),
)
rc, out = sh(f'python3 "{coop}/coop.py" remove')
ok("out again", (rc, sorted(os.listdir(game))), (0, ["AI.exe", "steam_api.dll"]))
native = ROOT + "/home/.steam/steam/steamapps/common/Alien Isolation"
put(native + "/AlienIsolation", b"elf")
shutil.move(game, ROOT + "/gone")
rc, out = sh("python3 coop/coop.py install", cwd=work)
ok("Steam installed the Linux version", (rc, "choose a Proton version" in out), (1, True))
server.shutdown()
shutil.rmtree(ROOT)
print("ALL OK")
