#!/usr/bin/env python3
"""Tests the co-op server and the link, all on this PC: the server itself (server/, under `wrangler dev`), a TURN relay
(turnserver.exe), a stand-in for Cloudflare's own services (credentials, usage), and pairs of linktest.exe that play with a
bad network in between. `installs` puts the mod into a pretend game folder and updates it from a stand-in for GitHub, and
`reports` is about the telemetry edition.

    python run.py [-v]            all the scenarios, in four parts at once, each with a server of its own; about a minute
    python run.py [-v] name ...   the named ones
    python run.py serve           only the server and its relay, until Ctrl+C: for two copies of the game on this PC

Build first: build.cmd here, and `npm ci` in server/."""

import atexit, datetime, glob, gzip, http.server, json, os, re, secrets, shutil, subprocess, sys, tempfile, threading, time, urllib.parse, urllib.request
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
SERVER_DIR = os.path.join(HERE, "..", "..", "server")
OUT = os.path.join(HERE, "..", "..", "build", "tests")
WRANGLER = os.path.join(SERVER_DIR, "node_modules", "wrangler", "bin", "wrangler.js")
WEB, FAKE, TURN, HUB, WAY = (
    p + int(os.environ.get("LINKTEST_PORTS", 0)) for p in (8788, 8789, 3479, 8790, 8791)
)  # (other ports, to run several at once)
URL, HUB_URL, WAY_URL = f"http://127.0.0.1:{WEB}", f"http://127.0.0.1:{HUB}/releases", f"http://127.0.0.1:{WAY}"
ADMIN_KEY = "test-admin-key-test-admin-key-test"
HOUR_ASKS, DAY_ASKS, SEATS, MAX_LIVE = 3000, 300, 61, 100  # (all the players here share one address)
MAX_REPORTS = 90
TOOLS = os.path.join(HERE, "..", "..", "tools")
VERBOSE = "-v" in sys.argv
http.server.HTTPServer.allow_reuse_address = (
    False  # (on Windows two programs could have one port otherwise: wrangler's debugger takes 9229)
)
TMP = os.environ.get("LINKTEST_TMP") or tempfile.mkdtemp(prefix="linktest_")
atexit.register(shutil.rmtree, TMP, True)


class Relay:
    """turnserver.exe; it learns each credential as the stand-in makes it, and all of them again after a restart."""

    def __init__(self):
        self.creds, self.lock, self.p = [], threading.Lock(), None
        self.start()

    def start(self):
        self.p = subprocess.Popen(
            [os.path.join(OUT, "turnserver.exe"), str(TURN)],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=None if VERBOSE else subprocess.DEVNULL,
            text=True,
        )
        assert self.p.stdout.readline().startswith("UP"), "the relay didn't start"
        for user, password in self.creds:
            self.tell(user, password)

    def tell(self, user, password):
        self.p.stdin.write(f"add {user} {password} 21600000\n")
        self.p.stdin.flush()
        got = self.p.stdout.readline().strip()
        assert got == "ADDED", f"the relay: {got!r}, exit code {self.p.poll()}"

    def add(self, user, password):
        with self.lock:
            self.creds.append((user, password))
            self.tell(user, password)

    def restart(self, down):
        with self.lock:
            self.p.kill()
            self.p.wait()
            time.sleep(down)
            self.start()


class Cloudflare(http.server.BaseHTTPRequestHandler):
    """What the server asks of Cloudflare: TURN credentials, taking them back, and the usage figures."""

    protocol_version = "HTTP/1.1"
    relay, used, lines, revoked, asked, told, days, failing, stuck = (
        None,
        0,
        {},
        [],
        [],
        {},
        lambda back: 0,
        [],
        False,
    )  # lines: what each internet line has used; failing: after how long the next requests for credentials fail; stuck: nothing can be taken back

    def log_message(self, *a):
        pass

    def handle(self):
        try:
            super().handle()
        except ConnectionError:  # (the server hung up when it was stopped)
            pass

    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0)).decode()
        me, path = Cloudflare, urllib.parse.unquote(self.path)
        if path == "/graphql":
            if self.headers["Authorization"] != "Bearer analytics":
                return self.say(403, {"data": None, "errors": [{"message": "not authorized for that account"}]})
            q = " ".join(json.loads(body)["query"].split())
            assert q.count("{") == q.count("}") and 'accountTag: "account"' in q, q
            me.asked.append(q)
            if q in me.told:  # (as the real one does: an old answer to an old question)
                return self.say(200, me.told[q])
            days = re.findall(
                r'd(\d+): callsTurnUsageAdaptiveGroups\( filter: \{date_geq: "([\d-]+)", date_leq: "([\d-]+)", datetime_leq: "[\dT:-]+Z"\}, limit: 1 \) \{ dimensions \{ date \}',
                q,
            )
            carried = {
                date: me.days(int(k)) for k, date, to in days if date == to
            }  # (a day's: a number, or why there is none)
            two = re.search(
                r'days: callsTurnUsageAdaptiveGroups\( filter: \{date_geq: "([\d-]+)", date_leq: "([\d-]+)", datetime_leq: "[\dT:-]+Z"\}, limit: 2 \) \{ dimensions \{ date \}',
                q,
            )
            assert bool(days) != bool(two) and len(carried) == len(days), q
            if two:
                carried = {two[1]: me.days(1), two[2]: me.used}
            why = next((n for n in carried.values() if isinstance(n, str)), None)
            if why:
                return self.say(503 if "later" in why else 400, {"data": None, "errors": [{"message": why}]})
            groups = [{"dimensions": {"date": day}, "sum": {"egressBytes": n}} for day, n in carried.items() if n]
            account = (
                {"days": groups}
                if two
                else {f"d{k}": [g for g in groups if g["dimensions"]["date"] == date] for k, date, _ in days}
            )
            if two:
                assert re.search(
                    r'lines: callsTurnUsageAdaptiveGroups\( filter: \{date_geq: "([\d-]+)", date_leq: "([\d-]+)", datetime_leq: "[\dT:-]+Z"\}, limit: 500, orderBy: \[sum_egressBytes_DESC\] \) \{ dimensions \{ customIdentifier \}',
                    q,
                ), q
                account["lines"] = [
                    {"dimensions": {"customIdentifier": who}, "sum": {"egressBytes": n}}
                    for who, n in sorted(me.lines.items(), key=lambda kv: -kv[1])[:500]
                ]
            me.told[q] = {"data": {"viewer": {"accounts": [account]}}, "errors": None}
            return self.say(200, me.told[q])
        if self.headers["Authorization"] != "Bearer relaytoken" or not path.startswith(
            "/v1/turn/keys/relaykey/credentials/"
        ):
            return self.say(401, {})
        if path.endswith("/revoke") and me.stuck:
            return self.say(500, {})
        if path.endswith("/revoke"):
            me.revoked.append(path.split("/")[-2])
            return self.say(204, None)
        if me.failing:
            time.sleep(me.failing.pop(0))
            return self.say(500, {})
        ask = json.loads(body)
        user, password = f"{int(time.time())}.{secrets.token_urlsafe(60)}", secrets.token_hex(32)
        assert ask["ttl"] == 600 and re.fullmatch(r"[0-9a-f]{16}", ask["customIdentifier"]), ask
        me.relay.add(user, password)
        me.lines.setdefault(ask["customIdentifier"], 0)
        self.say(
            201, {"iceServers": [{"urls": ["stun:x"]}, {"urls": ["turn:x"], "username": user, "credential": password}]}
        )

    def say(self, status, value):
        data = b"" if value is None else json.dumps(value).encode()
        self.send_response(status)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)


class Way(http.server.BaseHTTPRequestHandler):
    """The way from a game to the co-op server, for the players whose `url` is WAY_URL: `rules` says what goes wrong on it."""

    protocol_version = "HTTP/1.1"
    rules = []  # [what a request has to look like, what happens to it, how many times]

    def log_message(self, *a):
        pass

    def handle(self):
        try:
            super().handle()
        except ConnectionError:
            pass

    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        said = f"{self.path}?{body.decode()}"
        rule = next((r for r in Way.rules if r[2] > 0 and re.search(r[0], said)), None)
        what = rule[1] if rule else ""
        if rule:
            rule[2] -= 1
        if what == "lost" or what.isdigit():  # it never gets there; something else on the way may answer
            return self.say(int(what), b"<html>something else</html>") if what.isdigit() else self.hang_up()
        if what == "stuck":  # no answer for a while, then none at all; and in the end the request gets there
            time.sleep(1.5)
            threading.Timer(1, fetch, (self.path, body)).start()
            return self.hang_up()
        if what == "late":
            time.sleep(0.7)
        status, text = fetch(self.path, body)
        if what == "answer lost":
            return self.hang_up()
        self.say(status, b"" if what == "answer empty" else text, len(text) if what == "answer cut" else None)

    def hang_up(self):
        self.close_connection = True

    def say(self, status, data, cut=None):
        self.send_response(status)
        self.send_header("Content-Length", str(len(data) if cut is None else cut))
        self.end_headers()
        self.wfile.write(data if cut is None else data[: cut // 2])
        self.close_connection = cut is not None


class Program:
    """A test program that runs beside this one; its lines are kept as they come."""

    every = []

    def __init__(self, name, *args):
        self.name, self.lines, self.t0 = name, [], time.time()
        self.p = subprocess.Popen(
            args,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            encoding="utf-8",
            errors="replace",
        )
        Program.every.append(self)
        threading.Thread(target=self.read, daemon=True).start()

    def read(self):
        for line in self.p.stdout:
            self.lines.append(line.rstrip())
            if VERBOSE:
                print(f"    {time.time() - self.t0:5.1f} {self.name}: {line.rstrip()}", flush=True)

    def wait(self, pattern, seconds=40, at=0):
        end = time.time() + seconds
        while time.time() < end:
            while at < len(self.lines):
                m = re.search(pattern, self.lines[at])
                at += 1
                if m:
                    return m
            if self.p.poll() is not None and at >= len(self.lines):
                time.sleep(0.2)
                if at >= len(self.lines):
                    break
            time.sleep(0.02)
        raise AssertionError(f"{self.name}: never said {pattern!r}: {self.lines[-6:]}")

    def kill(self):
        self.p.kill()
        self.p.wait()


class Player(Program):
    """One linktest.exe."""

    def __init__(self, name, how, code="-", url=URL, **opts):
        super().__init__(
            name, os.path.join(OUT, "linktest.exe"), url, how, code, *[f"{k}={v}" for k, v in opts.items()]
        )

    def code(self):
        return self.wait(r"^CODE (\w{6})").group(1)

    def result(self, seconds=100):
        return self.wait(r"^RESULT (.*)", seconds).group(1)

    def stats(self):
        return next((l[6:] for l in self.lines if l.startswith("STATS")), "")


class Menu(Program):
    """One lobbytest.exe: the mod's lobby and menu pages. `do` gives a command; `shows` waits for the page that comes of it."""

    def __init__(self, name, *how, url=URL, folder=TMP):
        super().__init__(
            name,
            os.path.join(OUT, "lobbytest.exe"),
            url,
            name,
            os.path.join(folder, re.sub(r"\W", "", name) + ".txt"),
            *how,
        )
        self.seen = 0

    def do(self, command):
        self.seen = len(self.lines)
        self.p.stdin.write(command + "\n")
        self.p.stdin.flush()

    def shows(self, pattern, seconds=15):
        """The page now up, or one of the next."""
        end = time.time() + seconds
        while time.time() < end:
            now = next((l for l in reversed(self.lines) if l.startswith("PAGE " + pattern.split(" ")[0])), "")
            if re.search(pattern.split(" ", 1)[1], now):
                return now
            time.sleep(0.05)
        raise AssertionError(f"{self.name}: never showed {pattern!r}; now: {now}")

    def says(self, pattern, seconds=15):
        """A line since the last command."""
        return self.wait(pattern, seconds, self.seen)


def pair(name, **opts):
    a = Player(name + " host", "host", **opts)
    code = a.code()
    b = Player(name + " guest", "join", code, **opts)
    return a, b, code


def both(a, b, note=""):
    ra, rb = a.result(), b.result()
    assert ra == "ok" and rb == "ok", f"host {ra}, guest {rb} | {a.stats()} | {b.stats()}"
    return f"{note}\n      host:  {a.stats()}\n      guest: {b.stats()}"


def clean():
    a, b, _ = pair("clean", seconds=10)
    return both(a, b)


def rough():
    a, b, _ = pair("rough", seconds=15, loss=0.05, dup=0.02, delay=20, jitter=40)
    return both(a, b, "5% lost, 2% twice, 20-60 ms each way")


def awful():
    a, b, _ = pair("awful", seconds=15, loss=0.2, dup=0.05, delay=60, jitter=120)
    return both(a, b, "20% lost, 5% twice, 60-180 ms each way")


def guest_crash():
    f = os.path.join(TMP, "guest.txt")
    a = Player("crash host", "host", seconds=14)
    code = a.code()
    b = Player("crash guest", "join", code, seconds=14, file=f)
    b.wait("^LINKED")
    time.sleep(4)
    b.kill()
    t = time.time()
    b = Player("crash guest 2", "join", code, seconds=14, file=f)
    b.wait("^LINKED")
    back = time.time() - t
    a.wait("NEW SESSION")
    return both(a, b, f"back in {back:.1f} s")


def host_crash():
    f = os.path.join(TMP, "host.txt")
    a = Player("hostcrash host", "host", seconds=14, file=f)
    code = a.code()
    b = Player("hostcrash guest", "join", code, seconds=14)
    b.wait("^LINKED")
    time.sleep(4)
    a.kill()
    t = time.time()
    a = Player("hostcrash host 2", "join", code, seconds=14, file=f)
    assert a.wait(r"^CODE \w+ (\w+)").group(1) == "host", "not the host's seat"
    a.wait("^LINKED")
    back = time.time() - t
    b.wait("NEW SESSION")
    return both(a, b, f"back in {back:.1f} s, still the host")


def leave_and_next():
    a = Player("next host", "host", seconds=6, wait=60)
    code = a.code()
    b = Player("next guest", "join", code, seconds=600)
    b.wait("^LINKED")
    third = Player("next third", "join", code)
    full = third.result()
    assert "already has two players" in full, full
    b.kill()  # (gone without a word: the host frees the seat after ten silent seconds)
    a.wait("PARTNER lost", 30)
    t = time.time()
    while True:
        c = Player("next guest 2", "join", code, seconds=6)
        m = c.wait("^CODE|^RESULT failed").group(0)
        if m == "CODE":
            break
        assert time.time() - t < 25, "the seat never came free"
        time.sleep(1)
    return both(
        a, c, f"a third is refused; a new guest has the seat {time.time() - t:.1f} s after the old one went silent"
    )


def host_leaves():
    a = Player("leaves host", "host", seconds=3, leave=1)
    code = a.code()
    b = Player("leaves guest", "join", code, seconds=3)  # (the guest has said how it went by then)
    r = both(a, b)
    c = Player("leaves late", "join", code)
    late = c.result()
    assert "no lobby with that code" in late, late
    return r


def goodbye():
    a = Player("bye host", "host", seconds=600)
    b = Player("bye guest", "join", a.code(), seconds=600)
    a.wait("^LINKED")
    b.wait("^LINKED")
    room = a.code()
    text = "\n".join(a.lines)
    assert room in text
    a.kill()
    t = time.time()
    b.wait("PARTNER lost", 20)
    r = f"a host who vanishes is noticed in {time.time() - t:.1f} s"
    b.kill()
    return r


def empty_seat():
    """Both games end without a word; the host comes back, and the old guest never does: someone else can have the seat."""
    f = os.path.join(TMP, "empty.txt")
    a = Player("empty host", "host", seconds=600, file=f)
    code = a.code()
    b = Player("empty guest", "join", code, seconds=600)
    a.wait("^LINKED")
    b.wait("^LINKED")
    b.kill()
    a.kill()
    t = time.time()
    a = Player("empty host 2", "host", seconds=6, wait=90, file=f)
    assert a.code() == code, "a new lobby, with the old one still open"
    a.wait("PARTNER connecting")
    a.wait("PARTNER none", 45)
    while True:
        c = Player("empty guest 2", "join", code, seconds=6)
        m = c.wait("^CODE|^RESULT failed").group(0)
        if m == "CODE":
            break
        assert time.time() - t < 60, "the seat never came free"
        time.sleep(2)
    return both(a, c, f"the same lobby again, and the seat free after {time.time() - t:.0f} s")


def refusals():
    a = Player("refuse host", "host", seconds=5, wait=60)
    code = a.code()
    for args, want in (
        (dict(code="ZZZZZZ"), "no lobby with that code"),
        (dict(code=code, build="99"), "The host runs build test, you run 99"),
        (dict(code="HELLO"), "bad: not a code"),
    ):
        r = Player("refuse guest", "join", **args).result()
        assert want in r, r
    r = Player("refuse offline", "join", code, url="http://127.0.0.1:9").result()
    assert "Could not reach the co-op server" in r, r
    a.kill()
    return "a wrong code, another build, no code at all and no server each say so"


def lobby():
    """The menu's own way through: the host's code, typed and pasted on the Join page, the setup, both ready, a start; then a crash, and a goodbye."""
    a, b = Menu("Ann"), Menu("Bob<b>")
    pages = []
    blank = "> Enter the code  _ _ _ - _ _ _"
    a.do("clip nothing")
    b.do("open join")
    pages.append(
        b.shows(
            rf"join Join game \| {blank} \| > Paste code  Ctrl\+V \| > Join \| Type your friend's code, or paste it\.$"
        )
    )
    a.do("open host")
    pages.append(
        a.shows(
            r"host Host game \| > Lobby code  \w{3}-\w{3} \| Ann  \(you\)  Not ready \| Waiting for your friend\.\.\. \| Campaign < New game > \| Difficulty < Medium > \| Microphone < On > \| Ready < Off > \| > Leave lobby \| Your friend enters this code under Join game\.$"
        )
    )
    code = re.search(r"Lobby code  (\S+)", pages[-1]).group(1)
    a.do("ready 1")
    a.shows(r"host .*Ann  \(you\)  Ready .*Ready < On >.*Your friend enters this code")
    a.do("press Lobby code")
    a.shows(rf"host .*Lobby code  {code}  \(copied\)")
    # nothing is taken from the clipboard by itself; what isn't a code says so; a code can be typed, with its mistakes, or pasted
    time.sleep(2.5)
    assert blank in b.shows("join Join game"), b.lines[-3:]
    b.do("press Join")
    b.shows("join .*Type the code first, or paste it")
    b.do("type a0")
    b.shows(r"join .*> Enter the code  A _ _ - _ _ _.*Codes have no 0, 1, I, L or O")
    b.do("type <kmn")
    b.shows(r"join .*> Enter the code  K M N - _ _ _ \| > Paste code  Ctrl\+V \| > Join$")
    b.do("press Join")
    b.shows("join .*The code is not complete")
    b.do("type ~")
    b.shows("join .*" + blank)
    b.do("paste")
    spelled = " ".join(code).replace(" - ", " - ")
    pages.append(b.shows(rf"join .*> Enter the code  {spelled} .*Press Enter to join\.$"))
    b.do("type ~" + code.replace("-", "").lower())
    b.shows(rf"join .*{spelled} .*Press Enter to join")
    assert not [l for l in a.lines if l.startswith("START")], "started alone"
    b.do("press Join")
    a.do("mode cp:MSSV02|Mission 2")
    a.do("diff 2")
    pages.append(
        b.shows(
            rf"join Lobby {code} \| Ann  \(host\)  Ready \| Bob_b_  \(you\)  Not ready \| Campaign  Mission 2 \| Difficulty  As saved \| Microphone < On > \| Ready < Off > \| > Leave lobby \| Set Ready to On when you want to start\.$"
        )
    )
    pages.append(a.shows(r"host .*\| Bob_b_  Not ready \|.*Difficulty < Hard >.*\| Waiting for Bob_b_ to be ready\.$"))
    b.do("say hello")
    b.says("^SENT 1")
    a.wait("^HEARD hello")
    a.do("mode new")
    b.shows("join .*Campaign  New game \\| Difficulty  Hard")
    a.do("mode ms:5")
    b.shows("join .*Campaign  Mission 5 \\| Difficulty  Hard")
    b.do("hear 0")  # whether the enemies hear the voice chat is the host's choice
    a.do("hear 0")
    b.says("^HEAR 0")
    a.do("hear 1")
    b.says("^HEAR 1")
    a.do("mode cp:MSSV02|Mission 2")  # (ms: a mission from its start)
    for state, word in (("silent", "mic silent"), ("off", "muted"), ("none", "no mic")):
        b.do("mic " + state)
        a.shows(rf"host .*Bob_b_  \({word}\)  Not ready")
    b.do("mic ok")
    a.shows(r"host .*Bob_b_  Not ready")
    b.do("ready 1")
    assert b.says("^START (.*)").group(1) == a.wait("^START (.*)").group(1) == "cp:MSSV02|Mission 2 2", (
        a.lines[-3:],
        b.lines[-3:],
    )
    a.shows("host .*Ready < Off >.*Set Ready to On")
    b.shows("join .*Ready < Off >")
    # the guest's game crashes and comes back: the same seat, and the old start is not started again
    b.kill()
    pages.append(a.shows(r"host .*Bob_b_  Reconnecting\.\.\.", 20))
    b = Menu("Bob<b>")
    b.do("open join")
    pages.append(b.shows(rf"join .*> Join \| > Back to lobby {code} \|"))
    t = time.time()
    b.do("press Back to lobby " + code)
    b.shows(r"join .*Ann  \(host\).*Bob_b_  \(you\).*Mission 2")
    back = time.time() - t
    a.shows(r"host .*Bob_b_  Not ready")
    b.do("playing HAB_AIRPORT")
    pages.append(b.shows(r"join .*Ann is at the Spaceflight Terminal\. Join: Play Game, then Continue or Load Game\.$"))
    b.do("save 0")
    pages.append(b.shows(r"join .*Ann is at the Spaceflight Terminal\. You have no save: ask them to come back\.$"))
    b.do("playing BSP_TORRENS")
    b.shows(r"join .*Ann is on the Torrens\. To join: Play Game, then Start Game\.")
    b.do("playing SCI_HUB")
    b.shows("join .*Ann is in SciMed Tower. You have no save")
    b.do("save 1")
    b.shows(r"join .*Ann is in SciMed Tower\. Join: Play Game")
    b.do("playing")
    time.sleep(1)
    assert not [l for l in b.lines if l.startswith("START")], "started what was over"
    a.do("mode ms:12")
    b.shows("join .*Campaign  Mission 12 ")
    a.do("ready 1")
    b.do("ready 1")
    b.says("^START ms:12 2")
    a.says("^START ms:12 2")
    # "Continue" waits for everyone to have a saved game
    time.sleep(1)
    a.shows("host .*Ready < Off >")
    a.do("mode cont")
    b.do("save 0")
    a.do("ready 1")
    b.do("ready 1")
    pages.append(a.shows(r"host .*Bob_b_ has no saved game\. Choose New game or a mission\.$"))
    pages.append(
        b.shows(r"join .*You have no saved game to continue\. Your host should choose New game or a mission\.$")
    )
    assert not [m for m in (a, b) if [l for l in m.lines[m.seen :] if l.startswith("START")]], (
        "started without a saved game"
    )
    b.do("save 1")
    b.says("^START cont")
    a.says("^START cont")
    # they play for a while: from then on the lobby suggests to go on, until the host picks something
    a.do("mode ms:12")
    b.shows("join .*Campaign  Mission 12 ")
    a.do("save 1")
    a.do("together 1")
    b.do("together 1")
    b.shows("join .*Campaign  Continue ")
    a.do("together 0")
    b.do("together 0")
    a.do("mode new")
    b.shows("join .*Campaign  New game ")
    # the host's game crashes, and they open a lobby again: it is the same one, with the friend in it, and nothing starts by itself
    a.kill()
    b.seen = len(b.lines)
    b.shows(r"join .*Ann  \(host\)  Reconnecting", 20)
    a = Menu("Ann")
    a.do("open host")
    t = time.time()
    pages.append(a.shows(rf"host .*> Lobby code  {code} .*Ann  \(you\) .*Bob_b_  Not ready"))
    again = time.time() - t
    b.shows(r"join .*Ann  \(host\)  Not ready")
    a.shows("host .*Campaign < New game >")
    a.do("save 1")
    a.shows("host .*Campaign < Continue >")
    b.do("save 0")
    a.shows("host .*Campaign < New game >")
    b.do("save 1")
    b.shows("join .*Campaign  Continue ")
    time.sleep(1)
    assert not [m for m in (a, b) if [l for l in m.lines[m.seen :] if l.startswith("START")]], "started by itself"
    # the host closes it; then a code nobody has; then the guest opens one of their own, and looks at the Join page meanwhile
    a.do("press Leave lobby")
    a.shows(r"host Host game \| One moment")
    pages.append(b.shows(r"join Join game .*_ _ _ - _ _ _.*The host closed the lobby\.$"))
    b.shows(r"host Host game \| > Open a lobby \| The host closed the lobby\.")
    a.do("clip come to ZZZ-ZZZ!")
    time.sleep(0.5)
    b.do("paste")
    b.shows("join .*Z Z Z - Z Z Z .*Press Enter to join")
    b.do("press Join")
    pages.append(b.shows(r"join .*There is no lobby with that code\. Check it with your friend\.$"))
    b.do("open host")
    own = re.search(r"Lobby code  (\S+)", b.shows(r"host .*> Lobby code  \S+ .*Bob_b_  \(you\)")).group(1)
    b.do("open join")
    pages.append(b.shows(rf"join Join game .*Your own lobby {own} is open\. Joining another one closes it\.$"))
    b.do("type " + own.replace("-", ""))  # (the code before was tried: a new one begins)
    b.shows("join .*" + " ".join(own) + " .*Your own lobby")
    b.do("press Join")
    b.shows("join .*That is your own lobby's code: it is for your friend")
    b.do("open host")
    b.do("press Leave lobby")
    # somebody else, with a saved game of their own: that isn't the one to go on with
    a.do("open host")
    own = re.search(r"Lobby code  (\S+)", a.shows(r"host .*> Lobby code  \S+ .*Campaign < Continue >")).group(1)
    a.do("ready 1")  # (ready to go on, so not for the new game that it becomes)
    a.shows("host .*Ready < On >")
    c = Menu("Cyd")
    c.do("save 1")
    c.do("open join")
    c.do("type " + own.replace("-", ""))
    c.shows("join .*Press Enter to join")
    c.do("press Join")
    c.shows(r"join .*Ann  \(host\)  Not ready.*Cyd  \(you\).*Campaign  New game ")
    c.do("ready 1")
    a.shows(r"host .*Cyd  Ready .*Ready < Off >.*Set Ready to On")
    time.sleep(1)
    assert not [m for m in (a, c) if [l for l in m.lines[m.seen :] if l.startswith("START")]], "a new game by itself"
    a.do("ready 1")
    a.says("^START new")
    c.says("^START new")
    cut = [l for m in (a, b, c) for l in m.lines if "!!CUT" in l or "NO ROW" in l]
    assert not cut, cut
    for m in (a, b, c):
        m.kill()
    return f"two menus, a start on both, back in {back:.1f} s after a crash (the host in {again:.1f} s)" + (
        "".join("\n      " + p for p in pages) if VERBOSE else ""
    )


def bad_way():
    """What goes wrong between a game and the co-op server doesn't cost anyone their seat, or the two each other."""
    seat, free = bad_way_pages()
    bad_way_seat()
    # answers without a body, half of one, and refusals that aren't the co-op server's: asked again
    Way.rules[:] = [["/here", "answer empty", 1], ["/here", "404", 1]]
    host = Player("way host", "host", url=WAY_URL, seconds=20, wait=60)
    code = host.code()
    time.sleep(5)
    Way.rules[:] = [["/here", "answer cut", 1], ["/here", "403", 1]]
    guest = Player("way guest", "join", code, url=WAY_URL, seconds=20, wait=60, mute=13)
    host.wait("^LINKED", 60)
    guest.wait("^LINKED")
    # the partner is silent for 13 seconds, and just then the server's answers come without their bodies
    host.wait("PARTNER lost", 30)
    Way.rules[:] = [["/here", "answer empty", 2]]
    host.wait("PARTNER linked", 40, len(host.lines))
    r = both(host, guest)
    assert "sessions 1" in host.stats() and "sessions 1" in guest.stats(), r
    return f"the same seat again in {seat:.1f} s, someone else's after {free:.0f} s; an answer cut short or somebody else's is no answer{r}"


def bad_way_seat():
    # a new guest's request waits for the credential service, which fails in the end. The same one came once more meanwhile, sent twice by something on the way: that one has the seat
    form = dict(v=1, build="test", pub="cd" * 32)
    code = post("/v1/rooms", **form)[1]["code"]
    me = secrets.token_hex(16)
    Cloudflare.failing[:] = [1.5]
    with ThreadPoolExecutor(2) as pool:
        first = pool.submit(post, f"/v1/rooms/{code}/join", token=me, **form)
        time.sleep(0.7)
        second = pool.submit(post, f"/v1/rooms/{code}/join", token=me, **form)
        got = first.result(), second.result()
    st, here = post(f"/v1/rooms/{code}/here", v=1, token=me)
    assert [s for s, _ in got] == [503, 200] and st == 200 and here["peer"] == "joining", (got, st, here)


def bad_way_pages():
    letters = lambda code: code.replace("-", "")
    lobby_code = lambda m: re.search(r"Lobby code  (\w{3}-\w{3})", m.shows(r"host .*> Lobby code  \w{3}-\w{3}")).group(
        1
    )
    a = Menu("Una")
    a.do("open host")
    code = lobby_code(a)
    b = Menu("Vic", url=WAY_URL)
    b.do("open join")
    b.do("type " + letters(code))
    b.shows("join .*Press Enter to join")
    # the join's answer is lost, then the relay's credential service fails: asked again, it is the same seat, and the code still stands there
    Way.rules[:] = [["/join", "answer lost", 1]]
    b.do("press Join")
    b.shows(r"join .*Could not reach the co-op server")
    Cloudflare.failing[:] = [0]
    b.do("press Join")
    b.shows("join .*co-op server could not")
    t = time.time()
    b.do("press Join")
    b.shows(r"join .*Una  \(host\).*Vic  \(you\)")
    a.shows(r"host .*\| Vic  Not")
    seat = time.time() - t
    assert seat < 4, seat
    # the guest leaves and the server hears it late, or never: the host doesn't look for them, and somebody else can come
    since, free_seat = len(a.lines), r"host .*Waiting for your friend\.\.\..*Your friend enters this code"
    come_back = lambda: (b.shows("join Join game .*> Join "), b.do("type ~" + letters(code)), b.do("press Join"))
    Way.rules[:] = [["/leave", "late", 1]]
    b.do("press Leave lobby")
    a.shows(free_seat)
    time.sleep(3)
    a.shows(free_seat, 1)
    come_back()
    a.shows(r"host .*\| Vic  Not")
    # they leave, the server doesn't answer, and they come back meanwhile: what it hears late of the visit before doesn't end this one
    Way.rules[:] = [["/leave", "stuck", 1]]
    b.do("press Leave lobby")
    a.shows(free_seat)
    come_back()
    b.shows(r"join .*Una  \(host\).*Vic  \(you\)")
    a.shows(r"host .*\| Vic  Not")
    since = len(b.lines)
    time.sleep(3)
    assert "Vic  (you)" in b.shows("join .*Una") and not [l for l in b.lines[since:] if "closed the lobby" in l], (
        b.lines[since:]
    )
    since = len(a.lines)
    Way.rules[:] = [["/leave", "lost", 99]]
    b.do("press Leave lobby")
    t = time.time()
    a.shows(free_seat)
    c = Menu("Wes")
    c.do("open join")
    c.do("type " + letters(code))
    c.shows("join .*Press Enter to join")
    c.do("press Join")
    while not re.search(r"Wes  \(you\)", next((l for l in reversed(c.lines) if l.startswith("PAGE join")), "")):
        assert time.time() - t < 25, "the seat never came free"
        time.sleep(1)
        if "> Join |" in next((l for l in reversed(c.lines) if l.startswith("PAGE join")), ""):
            c.do("press Join")
    free = time.time() - t
    a.shows(r"host .*\| Wes  Not")
    again = [l for l in a.lines[since:] if "Vic" in l and "PAGE host" in l][1:]
    assert not again, again
    # a host comes back to their lobby, and the way there fails twice: no new one, which would leave their friend behind in the old
    d = Menu("Xen", url=WAY_URL)
    d.do("open host")
    code = lobby_code(d)
    d.kill()
    d = Menu("Xen", url=WAY_URL)
    Way.rules[:] = [["/join", "lost", 1]]
    d.do("open host")
    d.shows(r"host .*> Open a lobby \| Could not reach the co-op server")
    for answer, says in (
        ("500", "is having trouble"),
        ("429", "has too many visitors right now"),
        ("403", "gave no usable answer"),
    ):
        Way.rules[:] = [["/join", answer, 1]]
        d.do("press Open a lobby")
        d.shows("host .*The co-op server " + says)
    d.do("press Open a lobby")
    assert lobby_code(d) == code
    for m in (a, b, c, d):
        m.kill()
    return seat, free


def long_uptime():
    """The clocks of PCs that have been on for weeks: past half of their range, and starting over while they play."""
    a = Player("weeks host", "host", seconds=8, uptime=30)
    b = Player("weeks guest", "join", a.code(), seconds=8, uptime=2**32 / 86400000 - 7 / 86400)
    return both(a, b, "30 days, and past 49.7 days during it")


def first_reading():
    """Before anything else: the month so far has to be known before the first lobby opens."""
    pub = "ab" * 32
    new = lambda: post("/v1/rooms", v=1, build="test", pub=pub)
    state = lambda: fetch("/v1/status")[1].decode()
    assert "state=closed" in state() and "reason=stale" in state(), state()
    Cloudflare.days = lambda back: "unable to execute query, please try again later" if back > 13 else int(1e7)
    st, no = new()
    assert st == 503 and no["error"] == "stale" and "state=closed" in state(), (no, state())
    Cloudflare.days = lambda back: (
        "cannot request data older than 2592000s" if back > 30 else int(1e7)
    )  # (one day further than they go: the others count)
    st, room = new()
    assert st == 200, room
    s = state()
    assert "state=open" in s and "used_gb=0.30" in s and any("d31:" in q for q in Cloudflare.asked), s
    post(f"/v1/rooms/{room['code']}/leave", v=1, token=room["token"])
    return "no lobby until every day has been read, as far back as they go"


def renewals():
    """Newer credentials while they play, and a relay that won't take them for the address it gave before (Cloudflare's says it does): a new address then, in the same session."""
    a, b, _ = pair("renew", seconds=18, creds=9)
    r = both(a, b)
    text = "\n".join(a.lines + b.lines)
    news = text.count("(441)")
    assert news >= 4 and "sessions 1" in a.stats() and "sessions 1" in b.stats() and "PARTNER lost" not in text, (
        news,
        r,
    )
    return f"{news} times between them{r}"


def flood():
    """One internet line (an IPv6 one has a /48) asks without end: past its share, nothing more of it reaches the server's objects."""
    ask = lambda ip: fetch("/v1/status", CF_Connecting_IP=ip)
    one, two = "2001:db8:1:2::5", "2001:db8:1:ffff:ffff:0:0:9"
    with ThreadPoolExecutor(8) as pool:
        got = [st for st, _ in pool.map(ask, [one, two] * (HOUR_ASKS // 2 + 20))]
    st, text = ask(two)
    assert got.count(200) == HOUR_ASKS and got.count(429) == 40 and st == 429 and b"error=slow" in text, (
        got.count(200),
        got.count(429),
        st,
        text,
    )
    assert ask("2001:db8:2:2::5")[0] == 200 and fetch("/v1/status")[0] == 200
    return f"refused after {HOUR_ASKS} requests, and only that line"


def silent_relay():
    """The relay forgets an address for good, and says nothing about it: the other way takes over, and a new address is the next spare one. If both are gone, the partner has to hear of the new ones from the server."""
    old, weeks = dict(strict=1, age=1800), dict(strict=1, uptime=30)
    cases = [
        ("both ways of it", dict(cut="4,12"), dict(cut="8"), 900),
        ("what goes to it", dict(cutout="4"), dict(cutout="10"), 900),
        ("what comes from it", dict(cutin="4"), dict(cutin="10"), 900),
        ("both addresses at once", dict(cutall="4"), {}, 7000),
        ("both in a room half an hour old", dict(cutall="9", **old), old, 5500),
        ("both on PCs that have been on for 30 days", dict(cutall="9", **weeks), weeks, 5500),
    ]

    def one(case):
        name, host, guest, most = case
        opts = dict(seconds=17, delay=15, jitter=10)
        a = Player(name + " host", "host", **opts, **host)
        b = Player(name + " guest", "join", a.code(), **opts, **guest)
        r = both(a, b)
        gap = max(int(re.search(r"longest gap (\d+) ms", p.stats())[1]) for p in (a, b))
        text = "\n".join(a.lines + b.lines)
        assert gap < most and "sessions 1" in a.stats() and "sessions 1" in b.stats(), (name, gap, r)
        assert most > 1000 or "PARTNER lost" not in text, (name, text)
        assert text.count("a second way through the relay is ready") == 2, (name, text)
        return f"{name}: {gap} ms"

    with ThreadPoolExecutor(len(cases)) as pool:
        return "the longest silence when it forgets " + ", ".join(pool.map(one, cases))


def line_down():
    """A player's own line is down for a while: the relay has kept both addresses, so the second one is still there after that."""

    def one(secs):
        a = Player(f"down {secs} host", "host", seconds=20, down=secs)
        b = Player(f"down {secs} guest", "join", a.code(), seconds=20)
        both(a, b)
        gap = max(int(re.search(r"longest gap (\d+) ms", p.stats())[1]) for p in (a, b))
        text = "\n".join(a.lines)
        assert "sessions 1" in a.stats() and gap < secs * 1000 + 2500, (secs, gap, text)
        assert "(the second way)" not in text, (secs, text)
        return f"{secs} s: silent for {gap} ms"

    with ThreadPoolExecutor(3) as pool:
        return "down for " + ", ".join(pool.map(one, (5, 6.5, 8)))


def relay_restart():
    a, b, _ = pair("restart", seconds=16, delay=10)
    a.wait("^LINKED")
    b.wait("^LINKED")
    time.sleep(5)
    t = time.time()
    Cloudflare.relay.restart(1.0)
    a.wait("PARTNER lost|address on the relay|asking again", 30)
    r = both(a, b)
    return f"the relay restarted under them{r}"


def post(path, line=None, **form):
    q = urllib.request.Request(
        URL + path, urllib.parse.urlencode(form).encode(), {"CF-Connecting-IP": line} if line else {}, method="POST"
    )
    try:
        with urllib.request.urlopen(q, timeout=10) as r:
            status, text = r.status, r.read().decode()
    except urllib.error.HTTPError as e:
        status, text = e.code, e.read().decode()
    return status, dict(l.split("=", 1) for l in text.splitlines() if "=" in l)


def spending():
    """Alone, at the end: it closes the server."""
    pub = "ab" * 32
    new = lambda: post("/v1/rooms", v=1, build="test", pub=pub)
    st, room = new()
    assert st == 200 and room["seat"] == "host" and room["turn"] == f"127.0.0.1:{TURN}", room
    assert (
        post("/v1/rooms", v=0, build="test", pub=pub)[0] == 426
        and post("/v1/rooms", v=1, build="test", pub="x")[0] == 400
    )
    assert post(f"/v1/rooms/{room['code']}/here", v=1, token="0" * 32)[1]["error"] == "closed"
    renew = lambda r, **more: post(f"/v1/rooms/{r['code']}/here", v=1, token=r["token"], renew=1, **more)
    st, here = renew(room)
    assert st == 200 and "just given" in here["renew_error"] and "user" not in here, here
    time.sleep(1.1)
    st, here = renew(room, relay="1.2.3.4:5")
    assert st == 200 and here["peer"] == "none" and here["user"] != room["user"], here
    # one internet line uses far too much: its credentials end, and it is turned away. Nobody else is
    st, greedy = post("/v1/rooms", "203.0.113.77", v=1, build="test", pub=pub)
    assert st == 200, greedy
    Cloudflare.lines[list(Cloudflare.lines)[-1]] = 11e9
    before = len(Cloudflare.revoked)
    time.sleep(3.5)
    assert Cloudflare.revoked[before:] == [greedy["user"]], Cloudflare.revoked[before:]
    st, no = post("/v1/rooms", "203.0.113.77", v=1, build="test", pub=pub)
    now = datetime.datetime.now(datetime.timezone.utc)
    later = now + datetime.timedelta(2)
    assert st == 503 and no["error"] == "barred" and no["text"].endswith(f"blocked until {later:%B} {later.day}."), no
    st, no = post(f"/v1/rooms/{greedy['code']}/here", "203.0.113.77", v=1, token=greedy["token"], renew=1)
    assert st == 200 and "blocked until" in no["renew_error"], no
    time.sleep(1)
    st, here = renew(room)
    assert st == 200 and "user" in here, here
    # its address on the relay changes too often: the other player hears no more of it
    st, guest = post(f"/v1/rooms/{room['code']}/join", v=1, build="test", pub=pub)
    assert st == 200, guest
    for port in range(1000, 1070):
        post(f"/v1/rooms/{room['code']}/here", v=1, token=room["token"], relay=f"1.2.3.4:{port}")
    st, here = post(f"/v1/rooms/{room['code']}/here", v=1, token=guest["token"])
    assert here["peer_relay"] == "1.2.3.4:1058", here  # (60 in all, and the first was above)
    # and a line that renews all the time gets no more for a while
    many = [post("/v1/rooms", "203.0.113.30", v=1, build="test", pub=pub)[1] for _ in range(20)]
    got = []
    with ThreadPoolExecutor(8) as pool:
        for _ in range(6):
            time.sleep(1.1)
            again = lambda r: post(f"/v1/rooms/{r['code']}/here", "203.0.113.30", v=1, token=r["token"], renew=1)
            got += [r.get("renew_error", "") for _, r in pool.map(again, many)]
    assert got == [""] * 100 + [got[-1]] * 20 and "Too many tries" in got[-1], got
    for r in many:
        post(f"/v1/rooms/{r['code']}/leave", "203.0.113.30", v=1, token=r["token"])
    # a line can't try all day (here with another build, which is refused before anything else happens)
    with ThreadPoolExecutor(8) as pool:
        got = [
            no.get("error")
            for _, no in pool.map(
                lambda i: post(f"/v1/rooms/{room['code']}/join", "203.0.113.20", v=1, build="other", pub=pub),
                range(DAY_ASKS + 5),
            )
        ]
    assert got.count("build") == DAY_ASKS and got.count("slow") == 5, {e: got.count(e) for e in got}
    # asked for again and again, twenty at once: one after the other gets some, and a seat never has more than two
    st, room = new()
    assert st == 200, room
    had = [room["user"]]
    end = time.time() + 5
    with ThreadPoolExecutor(20) as pool:
        while time.time() < end:
            had += [r["user"] for _, r in pool.map(lambda i: renew(room), range(20)) if "user" in r]
            time.sleep(0.1)
    assert 4 <= len(had) <= 6, f"{len(had)} in five seconds"
    time.sleep(3.5)
    left = [u for u in had if u not in Cloudflare.revoked]
    assert left == had[-2:], (len(had), len(left))
    # one internet line can't have all the seats, asking for them at once either: past its share the others still get theirs
    with ThreadPoolExecutor(20) as pool:
        got = list(pool.map(lambda i: new(), range(SEATS + 9)))
    rooms = [room] + [r for st, r in got if st == 200]
    no = [r["text"] for st, r in got if st != 200]
    assert SEATS - 8 < len(rooms) <= SEATS and all("from your internet connection" in text for text in no), (
        len(rooms),
        no,
    )
    st, other = post("/v1/rooms", "203.0.113.5", v=1, build="test", pub=pub)
    assert st == 200, other
    rooms.append(other)
    # nor can everybody have more than there are, all asking at once; but a player who comes back has their place, and a new guest hasn't
    live = lambda: int(re.search(r"live=(\d+)", fetch("/v1/status")[1].decode()).group(1))
    there = live()
    with ThreadPoolExecutor(8) as pool:
        got = list(
            pool.map(
                lambda i: post("/v1/rooms", "203.0.113.6", v=1, build="test", pub=pub), range(MAX_LIVE - there + 9)
            )
        )
    rooms += [r for st, r in got if st == 200]
    no = [r["text"] for st, r in got if st != 200]
    assert len(no) == 9 and all("full right now" in text for text in no) and live() == MAX_LIVE, (
        there,
        len(got),
        no,
        live(),
    )
    st, back = post(f"/v1/rooms/{rooms[5]['code']}/join", v=1, build="test", pub=pub, token=rooms[5]["token"])
    assert st == 200 and back["seat"] == "host" and back["user"] != rooms[5]["user"], back
    for _ in range(2):  # (and doesn't keep the seat either: the next one hears the same)
        st, no = post(f"/v1/rooms/{rooms[6]['code']}/join", "203.0.113.7", v=1, build="test", pub=pub)
        assert st == 503 and "full right now" in no["text"], no
    rooms.append(back)
    Cloudflare.stuck = True
    again = [
        post(f"/v1/rooms/{rooms[7]['code']}/join", "203.0.113.8", v=1, build="test", pub=pub, token=rooms[7]["token"])
        for _ in range(14)
    ]
    Cloudflare.stuck = False
    assert [st for st, _ in again] == [200] * 11 + [503] * 3 and "Too many tries" in again[-1][1]["text"], again
    rooms += [r for st, r in again if st == 200]
    # today's traffic is past the day's limit: closed until tomorrow, and all the credentials that are out are taken back, more than one request may
    Cloudflare.used = 51e9
    time.sleep(6)
    missing = [r["user"] for r in rooms[1:] if r["user"] not in Cloudflare.revoked]
    assert not missing, f"{len(missing)} of {len(rooms) - 1} still good"
    st, no = new()
    assert st == 503 and no["error"] == "limit" and "tomorrow" in no["text"], no
    # the month's
    Cloudflare.used = 901e9
    urllib.request.urlopen(URL + "/cdn-cgi/handler/scheduled", timeout=10).read()
    st, no = new()
    later = now + datetime.timedelta(32)
    assert st == 503 and no["error"] == "limit" and no["text"].endswith(f"opens again on {later:%B} {later.day}."), no
    s = urllib.request.urlopen(URL + "/v1/status").read().decode()
    assert "state=closed" in s and 901 <= float(re.search(r"used_gb=(\S+)", s).group(1)) < 901.5 and "live=0" in s, s
    return f"a greedy line is cut off, a seat has two credentials at most, a line {SEATS} seats and the server {MAX_LIVE}, all are taken back at the day's limit, and past the month's: {no['text']!r}"


class GitHub(http.server.BaseHTTPRequestHandler):
    """The mod's releases on GitHub: /latest leads on to the newest one's page, and a download to where the file is."""

    files, latest, trouble = (
        {},
        0,
        "",
    )  # files: {name: content}; trouble: "down", or "cut" for downloads that end halfway

    def log_message(self, *a):
        pass

    def do_HEAD(self):
        self.lead_on(
            f"{HUB_URL}/tag/build-{GitHub.latest}"
        ) if self.path == "/releases/latest" and GitHub.trouble != "down" else self.nothing()

    def do_GET(self):
        m = re.fullmatch(r"/releases/download/build-(\d+)/([\w.-]+)", self.path)
        name = m.group(2) if m else self.path[len("/files/") :]
        data = GitHub.files.get(name)
        if data is None or GitHub.trouble == "down":
            return self.nothing()
        if m:
            return self.lead_on(f"http://127.0.0.1:{HUB}/files/{name}")
        self.send_response(200)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data[: len(data) // 2] if GitHub.trouble == "cut" else data)
        self.close_connection = True

    def lead_on(self, to):
        self.send_response(302)
        self.send_header("Location", to)
        self.send_header("Content-Length", "0")
        self.end_headers()

    def nothing(self):
        self.send_response(404)
        self.send_header("Content-Length", "0")
        self.end_headers()


def installs():
    """What a player does: unzip, install, play with newer builds coming by themselves, and take it out again; on Windows' script and Linux' (linux.py: that one on a real Linux)."""
    import io, zipfile

    sys.path.insert(0, TOOLS)
    import package

    root = os.path.join(TMP, "installs")
    desk = os.path.join(root, "Desktop")
    os.makedirs(desk)
    threading.Thread(
        target=http.server.ThreadingHTTPServer(("127.0.0.1", HUB), GitHub).serve_forever, daemon=True
    ).start()

    def put(folder, path, data):
        p = os.path.join(folder, *path.split("/"))
        os.makedirs(os.path.dirname(p), exist_ok=True)
        open(p, "wb").write(data)
        return p

    def get(folder, path):
        p = os.path.join(folder, *path.split("/"))
        return open(p, "rb").read() if os.path.exists(p) else None

    def tree(folder):
        return {
            os.path.relpath(os.path.join(d, n), folder).replace(os.sep, "/")
            for d, _, names in os.walk(folder)
            for n in names
        }

    # the installer, except that it only says what it would start: Steam or Epic, with the player's own game
    script = package.text(os.path.join(package.INSTALL, "coop.ps1")).decode()
    for a, b, n in (
        ("Start-Process ('steam:", "Say ('START steam:", 1),
        ("Start-Process ('com.epic", "Say ('START com.epic", 2),
        ("Start-Process $own[0].url", "Say ('START ' + $own[0].url)", 1),
        ("[Environment]::GetFolderPath('Desktop')", "$env:TEST_DESKTOP", 3),
        ("@(Get-SteamFolders) + @(Get-EpicFolders) + ", "", 1),  # (nor does it know of the player's own)
        ("Start-Sleep -Seconds 20", "Start-Sleep -Milliseconds 1", 1),
        ("Start-Sleep -Seconds 3 ", "Start-Sleep -Milliseconds 1 ", 1),
    ):
        assert script.count(a) == n, (a, script.count(a))
        script = script.replace(a, b)
    assert script.count("Start-Process") == script.count("Start-Process icacls.exe") == 2

    def build(n, edition="", **more):
        files = {
            "dxgi.dll": b"dll %d A:I Co-op %s" % (n, edition.encode()),
            "coop/recipes/animation.recipe": b"anim",
            "coop/recipes/taylor/A.recipe": b"a%d" % n,
        }
        files |= {"coop/" + name: package.text(os.path.join(package.INSTALL, name)) for name in package.SCRIPTS}
        files["coop/coop.ps1"] = script.encode()
        files |= {k.replace("__", "/").replace("_dot_", "."): v for k, v in more.items()}
        path = package.write(
            os.path.join(root, package.name_of(n, edition)),
            n,
            edition,
            files,
            {
                name: package.text(os.path.join(package.INSTALL, name), build=n)
                for name in ("Install.cmd", "README.txt")
            },
        )
        GitHub.files[os.path.basename(path)] = open(path, "rb").read()
        GitHub.latest = max(n, GitHub.latest)
        return path

    def unzip(path, folder):
        with zipfile.ZipFile(path) as z:
            z.extractall(folder)
        return folder

    env = dict(os.environ, COOP_RELEASES=HUB_URL, TEST_DESKTOP=desk)

    def windows(script, *args):
        r = subprocess.run(
            f'cmd /s /c ""{script}" {subprocess.list2cmdline(args)}"',
            capture_output=True,
            text=True,
            stdin=subprocess.DEVNULL,
            env=env,
            cwd=root,
            timeout=100,
            errors="replace",
        )
        return r.returncode, r.stdout + r.stderr

    def linux(folder, *args):
        r = subprocess.run(
            [sys.executable, os.path.join(folder, "coop", "coop.py"), *args],
            capture_output=True,
            text=True,
            stdin=subprocess.DEVNULL,
            env=env,
            cwd=root,
            timeout=60,
            errors="replace",
        )
        return r.returncode, r.stdout + r.stderr

    mod = lambda folder: sorted(
        p
        for p in tree(folder)
        if (p == "dxgi.dll" or p.startswith("coop/"))
        and not p.startswith("coop/logs/")
        and p not in ("coop/update.lock", "coop/reports.txt", "coop/start_coop", "coop/coop.ini")
    )
    settings = package.text(os.path.join(package.INSTALL, "coop.default.ini"))
    want = lambda path: sorted(p for p in zipfile.ZipFile(path).namelist() if p not in ("Install.cmd", "README.txt"))
    # a copy of the game whose folder's name isn't simple, with the closed test's version in it
    game = os.path.join(root, "Spiele [1] & Söhne's (x86) \u65e5\u672c", "Alien Isolation")
    put(game, "AI.exe", b"exe")
    put(game, "steam_api.dll", b"steam")
    put(game, "DATA/x.pak", b"data")
    own = tree(game)
    for path in (
        "dxgi.dll",
        "coop/coop_key.txt",
        "coop/coop_patches/ellen/A.recipe",
        "coop/coop_sfx/vox/a b.wav",
        "coop/DATA/GLOBAL/ANIMATION.PAK",
        "coop/pull_state_win.json",
        "coop/pull_coop.ps1",
        "README_COOP.txt",
    ):
        put(game, path, b"coop_console.log A:I Co-op old")
    put(game, "coop/coop.ini", b"player_name = Ann\r\n")
    first = build(45)
    from_zip = unzip(first, os.path.join(root, "Downloads", "alien-isolation-coop-45"))
    # not unzipped: Windows opens Install.cmd alone, out of the zip
    rc, out = windows(put(root, "temp/Install.cmd", get(from_zip, "Install.cmd")))
    assert rc == 1 and "Unzip the whole download" in out, out
    # nor does the installer know where the game is; then it is unzipped into a folder of its own in the game's
    rc, out = windows(os.path.join(from_zip, "Install.cmd"))
    assert rc == 1 and "was not found" in out, out
    moved = os.path.join(root, "moved")
    put(moved, "AI.exe", b"exe")
    put(moved, "steam_api.dll", b"steam")
    rc, out = windows(os.path.join(unzip(first, os.path.join(moved, "alien-isolation-coop-45")), "Install.cmd"))
    assert rc == 0 and "Build 45 is installed" in out and mod(moved) == want(first), out
    # a power cut left zeros for its shortcut: it is taken out all the same
    put(desk, "Alien Isolation Co-op.lnk", bytes(1500))
    rc, out = windows(os.path.join(moved, "coop", "Uninstall.cmd"))
    assert "The mod is out" in out and mod(moved) == [] and os.listdir(desk) == [], (out, mod(moved), os.listdir(desk))
    rc, out = windows(os.path.join(from_zip, "Install.cmd"), "-Game", game)
    assert rc == 0 and "Build 45 is installed" in out, out
    assert (
        mod(game) == want(first)
        and get(game, "dxgi.dll") == b"dll 45 A:I Co-op "
        and get(game, "coop/coop.ini") == b"player_name = Ann\r\n"
        and tree(game) - set(mod(game)) - own == {"coop/update.lock", "coop/coop.ini"}
    ), (sorted(set(mod(game)) ^ set(want(first))), sorted(tree(game) - own))
    links = (
        subprocess.run(
            [
                "powershell",
                "-NoProfile",
                "-Command",
                "[Console]::OutputEncoding = [Text.Encoding]::UTF8; (New-Object -ComObject Shell.Application).NameSpace($env:TEST_DESKTOP).Items() | % { $s = $_.GetLink; (Split-Path -Leaf $_.Path) + '|' + $s.WorkingDirectory + '|' + $s.Path }",
            ],
            capture_output=True,
            env=env,
        )
        .stdout.decode("utf-8", "replace")
        .split("\r\n")
    )
    assert links == [
        "|".join(
            ["Alien Isolation Co-op.lnk", os.path.join(game, "coop"), os.path.join(game, "coop", "coop_play.cmd")]
        ),
        "",
    ], links
    play = lambda folder=game: windows(os.path.join(folder, "coop", "coop_play.cmd"))
    note = lambda folder=game: get(folder, "coop/start_coop")
    rc, out = play()
    assert (
        rc == 0
        and "build 45 is the newest" in out
        and "START steam://rungameid/214490" in out
        and note() == b"-coop\r\n"
    ), out
    # a newer build: one file more, one gone, the player's settings stay
    second = build(46, coop__recipes__new_dot_recipe=b"new")
    rc, out = play()
    assert (
        rc == 0
        and "getting build 46 (you have 45)" in out
        and "START steam" in out
        and mod(game) == want(second)
        and get(game, "dxgi.dll") == b"dll 46 A:I Co-op "
    ), out
    third = build(47)
    rc, out = play()
    assert (
        rc == 0
        and mod(game) == want(third)
        and get(game, "coop/recipes/new.recipe") is None
        and get(game, "coop/coop.ini") == b"player_name = Ann\r\n"
    ), out
    # a download that breaks off, GitHub not there, and one whose content isn't what its list says: what is here is played
    build(48)
    GitHub.trouble = "cut"
    rc, out = play()
    assert rc == 0 and "no update:" in out and "START steam" in out and mod(game) == want(third), out
    said = re.search("no update: .*", out).group(0)
    GitHub.trouble = "down"
    rc, out = play()
    assert rc == 0 and "no update:" in out and "START steam" in out, out
    GitHub.trouble = ""

    def spoil(name, change):
        old = zipfile.ZipFile(io.BytesIO(GitHub.files[name]))
        new = io.BytesIO()
        with zipfile.ZipFile(new, "w") as z:
            for i in old.namelist():
                z.writestr(i, change(i, old.read(i)))
        GitHub.files[name] = new.getvalue()

    good = GitHub.files["alien-isolation-coop-48.zip"]
    spoil("alien-isolation-coop-48.zip", lambda name, data: b"dll 49 A:I Co-op " if name == "dxgi.dll" else data)
    rc, out = play()
    assert rc == 0 and "dxgi.dll is damaged" in out and get(game, "dxgi.dll") == b"dll 47 A:I Co-op ", out

    def outside(name, data):
        if name != "coop/build.json":
            return data
        b = json.loads(data)
        b["files"].append({"path": "coop/../AI.exe", "size": 3, "sha256": "0"})
        return json.dumps(b).encode()

    GitHub.files["alien-isolation-coop-48.zip"] = good
    spoil("alien-isolation-coop-48.zip", outside)
    rc, out = play()
    assert rc == 0 and "a file outside the mod" in out and mod(game) == want(third) and get(game, "AI.exe") == b"exe", (
        out
    )
    # another program has a file open: nothing is changed; then it goes on
    GitHub.files["alien-isolation-coop-48.zip"] = good
    if os.name == "nt":
        held = subprocess.Popen(
            [
                "powershell",
                "-NoProfile",
                "-Command",
                "$f = [IO.File]::Open($env:HELD, 'Open', 'Read', 'Read'); 'held'; Start-Sleep 60",
            ],
            env=dict(env, HELD=os.path.join(game, "dxgi.dll")),
            stdout=subprocess.PIPE,
        )
        held.stdout.readline()
        rc, out = windows(os.path.join(game, "coop", "coop_play.cmd"))
        held.kill()
        held.wait()
        assert (
            rc == 0
            and "another program is using" in out
            and [p for p in mod(game) if not p.endswith(".new")] == want(third)
            and get(game, "dxgi.dll") == b"dll 47 A:I Co-op "
        ), out
    rc, out = play()
    assert (
        rc == 0
        and "build 48 is installed" in out
        and mod(game) == want(os.path.join(root, "alien-isolation-coop-48.zip"))
    ), out
    # a virus scanner takes the DLL: it is fetched again; without GitHub the game isn't started on half a mod
    os.remove(os.path.join(game, "dxgi.dll"))
    GitHub.trouble = "down"
    os.remove(os.path.join(game, "coop", "start_coop"))
    rc, out = play()
    assert "dxgi.dll is missing" in out and "START" not in out and note() is None, out
    GitHub.trouble = ""
    rc, out = play()
    assert rc == 0 and get(game, "dxgi.dll") == b"dll 48 A:I Co-op ", out
    # the player doesn't want newer ones
    build(49)
    put(game, "coop/coop.ini", b"auto_update = 0 ; not now\r\n")
    rc, out = play()
    assert rc == 0 and "START steam" in out and get(game, "dxgi.dll") == b"dll 48 A:I Co-op ", out
    # a power cut left a file of zeros, another one is gone: this build again, and not the newer one
    put(game, "dxgi.dll", bytes(17))
    os.remove(os.path.join(game, "coop", "coop.default.ini"))
    rc, out = play()
    assert (
        rc == 0
        and "getting build 48" in out
        and get(game, "dxgi.dll") == b"dll 48 A:I Co-op "
        and get(game, "coop/coop.default.ini") == settings
    ), out
    # the game runs
    running = os.path.join(game, "AI.exe")
    shutil.copyfile(os.path.join(os.environ["SystemRoot"], "System32", "PING.EXE"), running)
    p = subprocess.Popen([running, "-n", "60", "127.0.0.1"], stdout=subprocess.DEVNULL)
    time.sleep(0.5)
    rc, out = windows(os.path.join(from_zip, "Install.cmd"), "-Game", game)
    assert rc == 1 and "close Alien: Isolation first" in out, out
    rc, out = play()
    assert rc == 0 and "is running already" in out and "START" not in out, out
    p.kill()
    p.wait()
    time.sleep(0.3)
    put(game, "AI.exe", b"exe")
    # out again: the game's own files stay, and nothing else does
    rc, out = windows(os.path.join(game, "coop", "Uninstall.cmd"))
    assert "The mod is out" in out and tree(game) == own and os.listdir(desk) == [], (out, tree(game), os.listdir(desk))
    # Epic's copy, the telemetry edition, unzipped straight into the game's folder; its updates are of the same edition
    epic = os.path.join(root, "AlienIsolation")
    put(epic, "AI.exe", b"exe")
    put(epic, "EOSSDK-Win32-Shipping.dll", b"eos")
    own = tree(epic)
    fourth = build(50, "telemetry")
    unzip(fourth, epic)
    rc, out = windows(os.path.join(epic, "Install.cmd"), "-Reports", "yes")
    assert (
        rc == 0
        and "Build 50 is installed" in out
        and get(epic, "coop/reports.txt") == b"yes\r\n"
        and os.listdir(desk) == ["Alien Isolation Co-op (Epic).lnk"]
    ), out
    assert get(epic, "coop/coop.ini") == settings
    fifth = build(51, "telemetry")
    main = build(51)
    rc, out = play(epic)
    assert (
        rc == 0
        and "START com.epicgames.launcher://apps/" in out
        and get(epic, "dxgi.dll") == b"dll 51 A:I Co-op telemetry"
        and mod(epic) == want(fifth)
        and get(epic, "coop/reports.txt") == b"yes\r\n"
    ), out
    # the other edition over it: the answer to its question goes too, or a repair would bring it back
    rc, out = windows(os.path.join(unzip(main, os.path.join(root, "Downloads", "main")), "Install.cmd"), "-Game", epic)
    assert rc == 0 and get(epic, "coop/reports.txt") is None and mod(epic) == want(main), out
    os.remove(os.path.join(epic, "coop", "build.json"))
    rc, out = play(epic)
    assert (
        rc == 0
        and "nothing is installed" in out
        and get(epic, "dxgi.dll") == b"dll 51 A:I Co-op "
        and mod(epic) == want(main)
    ), out
    # and the telemetry edition over the standard one: it asks, and its next updates are of its own kind
    rc, out = windows(
        os.path.join(unzip(fifth, os.path.join(root, "Downloads", "telemetry")), "Install.cmd"),
        "-Game",
        epic,
        "-Reports",
        "yes",
    )
    assert rc == 0 and get(epic, "coop/reports.txt") == b"yes\r\n" and mod(epic) == want(fifth), out
    assert json.loads(get(epic, "coop/build.json"))["edition"] == "telemetry"
    # another mod's dxgi.dll: neither replaced nor removed
    put(epic, "dxgi.dll", b"MZ ReShade")
    rc, out = windows(os.path.join(epic, "Install.cmd"))
    assert rc == 1 and "belongs to another mod" in out and get(epic, "dxgi.dll") == b"MZ ReShade", out
    rc, out = windows(os.path.join(epic, "coop", "Uninstall.cmd"))
    assert (
        "left dxgi.dll" in out
        and tree(epic) - {"Install.cmd", "README.txt"} == own | {"dxgi.dll"}
        and os.listdir(desk) == []
    ), (out, tree(epic))
    # the Linux script, as far as Windows can run it
    deck = os.path.join(root, "deck", "Alien Isolation")
    put(deck, "AI.exe", b"exe")
    own = tree(deck)
    rc, out = linux(from_zip, "install", "--game", deck)
    assert rc == 0 and "%command%" in out and mod(deck) == want(first) and get(deck, "coop/coop.ini") == settings, out
    rc, out = linux(deck, "update")
    assert (
        rc == 0
        and "Build 51 is installed (you had 45)" in out
        and mod(deck) == want(os.path.join(root, "alien-isolation-coop-51.zip"))
    ), out
    build(52)
    GitHub.trouble = "cut"
    rc, out = linux(deck, "play")
    assert rc == 0 and "no update" in out and get(deck, "dxgi.dll") == b"dll 51 A:I Co-op ", out
    GitHub.trouble = ""
    rc, out = linux(deck, "play")
    assert rc == 0 and "Build 52 is installed" in out, out
    os.remove(os.path.join(deck, "dxgi.dll"))
    GitHub.trouble = "down"
    rc, out = linux(deck, "play")
    assert rc == 3 and "not whole" in out, (rc, out)
    GitHub.trouble = ""
    put(deck, "coop/coop.ini", b"auto_update=0\n")
    put(deck, "dxgi.dll", bytes(17))
    build(53)
    rc, out = linux(deck, "play")
    assert rc == 0 and "Build 52 is installed" in out and get(deck, "dxgi.dll") == b"dll 52 A:I Co-op ", out
    rc, out = linux(from_zip, "remove", "--game", deck)
    assert rc == 0 and tree(deck) == own, (out, tree(deck))
    rc, out = linux(unzip(first, os.path.join(deck, "alien-isolation-coop-45")), "install")
    assert rc == 0 and mod(deck) == want(first), out
    return f"installed over the closed test's version, updated, broken off ({said!r}), mended, both editions, and out again"


def reports():
    """The telemetry edition's log: what the game sends of it, the server's limits, and the developers' side."""
    sys.path.insert(0, TOOLS)
    import reports as R

    R.SERVER = URL
    os.environ["COOP_ADMIN_KEY"] = ADMIN_KEY
    folder = os.path.join(TMP, "reports")
    logs = os.path.join(folder, "logs")
    os.makedirs(logs)
    exe = os.path.join(OUT, "reporttest.exe")
    if subprocess.run([exe], capture_output=True).returncode == 3:
        return "this edition sends none"

    def send(server=URL):
        r = subprocess.run([exe, "send", server, logs + "\\", "coop.log"], capture_output=True, text=True, timeout=60)
        assert r.returncode == 0, r
        return r.stdout.strip()

    noise = lambda n: b"".join(secrets.token_hex(40).encode() + b" the partner\n" for _ in range(n))
    path = os.path.join(logs, "coop.log")
    text = b"=== A:I Co-op\n" + noise(60000) + b"half a li"  # (5.6 MB that zip badly: more parts than usual)
    open(path, "wb").write(text)
    said = [send("http://127.0.0.1:9")]
    assert ": 0 part(s), 0 bytes" in said[0], said  # (no server: later)
    said.append(send())
    parts = int(re.search(r": (\d+) part", said[1]).group(1))
    assert 2 <= parts <= 4, said
    said.append(send())
    assert said[2] == said[1], said
    got = R.fetch(os.path.join(folder, "in"))
    session = said[1].split()[1].rstrip(":")
    assert (
        len(got) == 1
        and re.search(r"build 45\\\d{4}-\d\d-\d\d_\d{4}_" + session + r"\.log$", got[0])
        and open(got[0], "rb").read() == text[:-9]
    ), got
    text += b"ne\nand more\n"
    open(path, "wb").write(text)
    said.append(send())
    assert (
        f": {parts + 1} part(s)" in said[-1]
        and R.fetch(os.path.join(folder, "in")) == got
        and open(got[0], "rb").read() == text
        and R.fetch(os.path.join(folder, "in")) == []
    ), said
    # fetching breaks off when a part is written and the server hasn't heard of it yet: it isn't written twice. And too many requests: again in a while
    text += b"more yet\n"
    open(path, "wb").write(text)
    said.append(send())
    ask_ = R.ask
    waits = []
    R.time = type("T", (), dict(strftime=time.strftime, localtime=time.localtime, time=time.time, sleep=waits.append))

    def broken(what, data=None):
        assert what != "fetched", "broken off"
        return ask_(what, data)

    R.ask = broken
    try:
        R.fetch(os.path.join(folder, "in"))
        assert False, "it didn't break off"
    except AssertionError as e:
        assert str(e) == "broken off", e
    R.ask = ask_
    assert (
        open(got[0], "rb").read() == text
        and R.fetch(os.path.join(folder, "in")) == []
        and open(got[0], "rb").read() == text
        and waits == []
    )
    open_, busy = urllib.request.urlopen, [2]

    def slow(q, timeout=0):
        if busy[0]:
            busy[0] -= 1
            raise urllib.error.HTTPError(q.full_url, 429, "slow", {}, None)
        return open_(q, timeout=timeout)

    urllib.request.urlopen = slow
    # (and the logs that are too old go, but nothing else that is there)
    days = lambda back: time.strftime("%Y-%m-%d", time.localtime(time.time() - back * 86400))
    kept = [f"{days(59)}_1200_0000abcd.log", f"{days(70)}_notes.txt"]
    for name in kept + [f"{days(62)}_1200_0000abcd.log"]:
        open(os.path.join(folder, "in", "build 45", name), "w").close()
    assert R.fetch(os.path.join(folder, "in")) == [] and waits == [11, 11]
    assert sorted(os.listdir(os.path.join(folder, "in", "build 45"))) == sorted(kept + [os.path.basename(got[0])])
    urllib.request.urlopen = open_
    # what isn't a report, too long a one, one that grows without end when it is opened, and one that comes twice
    ask = lambda data, about="session=0000000a&part=1&build=45", line="198.51.100.7": fetch(
        "/v1/report?" + about, data, CF_Connecting_IP=line
    )
    z = gzip.compress(b"x\n")
    assert (
        [
            ask(z, a)[0]
            for a in (
                "",
                "session=xyz&part=1&build=45",
                "session=0000000a&part=0&build=45",
                "session=0000000a&part=1&build=x",
            )
        ]
        == [400] * 4
        and ask(b"plain")[0] == 400
        and ask(b"\x1f\x8b" + os.urandom(1_900_000))[0] == 413
    )
    assert (
        ask(z)[0] == 200
        and ask(gzip.compress(b"another\n"))[0] == 200
        and ask(b"\x1f\x8b" + b"junk" * 9, "session=0000000b&part=1&build=45")[0] == 200
        and ask(gzip.compress(bytes(100 << 20)), "session=0000000c&part=1&build=45")[0] == 200
    )
    got = {os.path.basename(p)[-12:-4]: open(p, "rb").read() for p in R.fetch(os.path.join(folder, "in"))}
    assert (
        got["0000000a"] == b"x\n"
        and got["0000000b"].startswith(b"(part 1 arrived broken")
        and len(got["0000000c"]) == R.MOST
    ), {k: v[:60] for k, v in got.items()}
    # one line's share of a day, by number and by size; another line's
    many = [ask(z, f"session=000000ff&part={n}&build=45", "198.51.100.8")[0] for n in range(1, 63)]
    assert many == [200] * 60 + [429] * 2, many
    big = [
        ask(b"\x1f\x8b" + os.urandom(1_800_000), f"session=000000fe&part={n}&build=45", "198.51.100.9")[0]
        for n in range(1, 16)
    ]
    assert big == [200] * 13 + [429] * 2, big
    # no more room: what the developers have makes some, and nothing else does
    more = [ask(z, f"session=000000fd&part={n}&build=45", "198.51.100.10")[0] for n in range(1, 41)]
    assert more == [200] * more.count(200) + [503] * more.count(503) and 0 < more.count(200) < 40, more
    R.fetch(os.path.join(folder, "in"))
    assert ask(z, "session=000000fc&part=1&build=45", "198.51.100.11")[0] == 200
    assert (
        fetch("/v1/admin/reports", X_Coop_Admin="wrong key")[0] == 403
        and fetch("/v1/admin/reports")[0] == 403
        and fetch("/v1/admin/testers", X_Coop_Admin=ADMIN_KEY)[0] == 404
    )
    return f"{said[1]}, then {said[-1].split(': ')[1]}"


def fetch(path, data=None, base=URL, **headers):
    q = urllib.request.Request(base + path, data, {k.replace("_", "-"): v for k, v in headers.items()})
    try:
        with urllib.request.urlopen(q, timeout=20) as r:
            return r.status, r.read()
    except urllib.error.HTTPError as e:
        return e.code, e.read()


# each group's all at once, one group after the other
GROUPS = [
    [first_reading],
    [flood],
    [installs, reports],
    [relay_restart],
    [bad_way],
    [
        clean,
        rough,
        awful,
        guest_crash,
        host_crash,
        leave_and_next,
        host_leaves,
        goodbye,
        refusals,
        lobby,
        empty_seat,
        long_uptime,
        renewals,
        silent_relay,
        line_down,
    ],
    [spending],
]
PARTS = [(0, 1, 6), (2, 3), (4,), (5,)]


def everything():
    """All of it: each part in a run of its own, on other ports."""

    def one(i):
        names = [test.__name__ for g in PARTS[i] for test in GROUPS[g]]
        ports = int(os.environ.get("LINKTEST_PORTS", 0)) + 10 * (i + 1)
        own = os.path.join(TMP, f"part{i}")
        os.makedirs(own, exist_ok=True)  # (one folder for all would be one database for all: "database is locked")
        r = subprocess.run(
            [sys.executable, os.path.abspath(__file__), *names, *(["-v"] if VERBOSE else [])],
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            errors="replace",
            env=dict(os.environ, LINKTEST_PORTS=str(ports), LINKTEST_TMP=own),
        )
        print(r.stdout, end="", flush=True)
        return r.returncode == 0

    t = time.time()
    with ThreadPoolExecutor(len(PARTS)) as pool:
        ok = all(list(pool.map(one, range(len(PARTS)))))
    print(f"\n{'EVERYTHING OK' if ok else 'NOT ALL OF IT IS OK'} in {time.time() - t:.0f} s")
    return ok


def run(test):
    t = time.time()
    try:
        note, ok = test(), True
    except Exception as e:
        note, ok = f"{type(e).__name__}: {e}", False
    print(
        f"{'  ok ' if ok else ' FAIL'} {test.__name__} ({time.time() - t:.0f} s){': ' + note if note else ''}",
        flush=True,
    )
    return ok


def stop(p):
    if p:
        subprocess.run(
            ["taskkill", "/T", "/F", "/PID", str(p.pid)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL
        )


def main():
    names = [a for a in sys.argv[1:] if not a.startswith("-")]
    if not names:
        sys.exit(0 if everything() else 1)
    if names != ["serve"] and set(names) - {test.__name__ for group in GROUPS for test in group}:
        sys.exit("no such scenario; there are: " + " ".join(test.__name__ for group in GROUPS for test in group))
    for old in glob.glob(
        os.path.join(SERVER_DIR, ".wrangler", "tmp", "*-*")
    ):  # (wrangler leaves its folders there when it is ended from outside)
        if time.time() - os.path.getmtime(old) > 86400:
            shutil.rmtree(old, True)
    Cloudflare.relay = Relay()
    for port, what in ((FAKE, Cloudflare), (WAY, Way)):
        threading.Thread(
            target=http.server.ThreadingHTTPServer(("127.0.0.1", port), what).serve_forever, daemon=True
        ).start()
    settings = dict(
        TURN_KEY_ID="relaykey",
        TURN_KEY_API_TOKEN="relaytoken",
        ANALYTICS_TOKEN="analytics",
        ACCOUNT_ID="account",
        TURN_API=f"http://127.0.0.1:{FAKE}",
        GRAPHQL_API=f"http://127.0.0.1:{FAKE}/graphql",
        TURN_SERVER=f"127.0.0.1:{TURN}",
        CHECK_MS="1500",
        RENEW_MS="1000",
        ASKS="1000",
        DAY_ASKS=str(DAY_ASKS),
        HOUR_ASKS=str(HOUR_ASKS),
        SEATS=str(SEATS),
        STOP_GB="900",
        DAY_GB="50",
        LINE_GB="10",
        MAX_LIVE=str(MAX_LIVE),
        MAX_REPORTS=str(MAX_REPORTS),
        ADMIN_KEY=ADMIN_KEY,
    )
    args = [
        "node",
        WRANGLER,
        "dev",
        "--port",
        str(WEB),
        "--ip",
        "127.0.0.1",
        "--persist-to",
        os.path.join(TMP, "state"),
        "--show-interactive-dev-session=false",
    ]
    for k, v in settings.items():
        args += ["--var", f"{k}:{v}"]
    log = open(os.path.join(TMP, "wrangler.log"), "w+", encoding="utf-8", errors="replace")
    web = subprocess.Popen(
        args,
        cwd=SERVER_DIR,
        stdout=log,
        stderr=subprocess.STDOUT,
        stdin=subprocess.DEVNULL,
        env=dict(os.environ, WRANGLER_SEND_METRICS="false", CI="1"),
    )
    ok = True
    try:
        for _ in range(150):
            try:
                urllib.request.urlopen(URL + "/v1/status", timeout=2).read()
                break
            except Exception:
                time.sleep(0.2)
        else:
            raise SystemExit(
                "the server didn't start:\n" + open(log.name, encoding="utf-8", errors="replace").read()[-3000:]
            )
        if names == ["serve"]:
            print(f"The co-op server runs on this PC at {URL}. Close this window to end it.", flush=True)
            while web.poll() is None and Cloudflare.relay.p.poll() is None:
                time.sleep(1)
            raise SystemExit("the server stopped by itself")
        t = time.time()
        for group in GROUPS:
            tests = [x for x in group if x.__name__ in names]
            if tests:
                with ThreadPoolExecutor(len(tests)) as pool:
                    ok = all(list(pool.map(run, tests))) and ok
        print(f"{'ALL OK' if ok else 'FAILED'} in {time.time() - t:.0f} s")
    finally:
        stop(web)
        Cloudflare.relay.p.kill()
        log.flush()
        for p in Program.every:
            p.kill()
        text = open(log.name, encoding="utf-8", errors="replace").read()
        errors = [l for l in text.splitlines() if "rror" in l]
        if errors:
            print("the server's own errors:\n  " + "\n  ".join(sorted(set(errors))[:12]))
        log.close()
        shutil.rmtree(TMP, ignore_errors=True)
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
