#!/usr/bin/env python3
"""Tests the link over the real server and Cloudflare's relay, without the game: what run.py's stand-ins can't show.

  python online.py            two players talk for 20 s; newer credentials while they play; what taking credentials back does to a
                              connection that is running; whether they are taken back at all, which the server's limits count on
                              (a minute and a half in all, about 30 MB of the relay's free traffic)
  python online.py --long     the last one until the next refresh of the address on the relay, about ten minutes, and how late
                              Cloudflare's figures are, which the guard goes by (half an hour at most)
  python online.py <url>      another server (run.py serve: the one on this PC)
Build first: build.cmd."""

import glob, os, shutil, sys, time, urllib.parse, urllib.request
from concurrent.futures import ThreadPoolExecutor

sys.path.insert(0, os.environ.get("LINKTEST_DIR") or os.path.dirname(os.path.abspath(__file__)))
import run

URL = next((a.rstrip("/") for a in sys.argv[1:] if a.startswith("http")), "https://aicoop.lannomstudios.com")
LONG = "--long" in sys.argv


def ask(path, form=None):
    q = urllib.request.Request(
        URL + path, urllib.parse.urlencode(form).encode() if form else None, {"User-Agent": "alien-isolation-coop-test"}
    )  # (Cloudflare turns away Python's own)
    with urllib.request.urlopen(q, timeout=15) as r:
        return r.read().decode().strip().replace("\n", ", ")


def pair(name, **opts):
    files = [os.path.join(run.TMP, f"{name.replace(' ', '')}_{n}.txt") for n in ("host", "guest")]
    a = run.Player(name + " host", "host", url=URL, file=files[0], **opts)
    code = a.code()
    return a, run.Player(name + " guest", "join", code, url=URL, file=files[1], **opts), code, files


def talk():
    """Two players for 20 s, with the traffic of the mod and more."""
    a, b, _, _ = pair("talk", seconds=20)
    return run.both(a, b, f"linked after {a.wait('^LINKED (.*)').group(1)}")


def renewal():
    """Credentials that seem old after 30 s: the relay is asked to keep the address with the newer ones."""
    a, b, _, _ = pair("renew", seconds=45, creds=40)
    r = run.both(a, b)
    text = "\n".join(a.lines + b.lines)
    return (
        "the relay refuses them for a running address (441): the game takes a new address, a gap of a few seconds"
        if "(441)" in text
        else "the relay takes them, and the address stays"
    ) + r


def taken_back():
    """The guest's credentials are taken back while both play: does the relay cut the guest off?"""
    span = 660 if LONG else 60
    a, b, code, files = pair("taken back", seconds=span, wait=60)
    a.wait("^LINKED")
    b.wait("^LINKED")
    time.sleep(3)
    said = ask(f"/v1/rooms/{code}/leave", dict(v=1, token=open(files[1]).read().split()[1]))
    assert "state=left" in said, said
    t = time.time()
    gone = None
    while time.time() - t < span - 6 and gone is None:
        if any("PARTNER lost" in l for l in a.lines + b.lines):
            gone = time.time() - t
        time.sleep(0.2)
    for p in (a, b):
        p.kill()
    return (
        f"the running connection ended {max(gone - 10, 0):.0f} s later"
        if gone is not None
        else f"the running connection was still there {span - 6} s later"
    )


status = lambda what: float(ask("/v1/status").split(what + "=")[1].split(",")[0])
used = lambda: status("used_gb")


def figures():
    """The traffic of the others: how long until Cloudflare's figures, which the guard reads every minute, show some of it?"""
    t = time.time()
    while time.time() - t < 1800:
        if used() > before:
            return f"some of this traffic is in Cloudflare's figures after {(time.time() - t) / 60:.1f} min"
        time.sleep(15)
    raise AssertionError("none of this traffic is in Cloudflare's figures after half an hour")


if __name__ == "__main__":
    before = used()
    live = status("live")
    print(f"{URL}: {ask('/v1/status')}")
    with ThreadPoolExecutor(4) as pool:
        ok = all(list(pool.map(run.run, [talk, renewal, taken_back] + [figures] * LONG)))
    for f in glob.glob(
        os.path.join(run.TMP, "*_host.txt")
    ):  # (one internet line has eight seats, and a lobby that nobody leaves keeps two of them for ten minutes)
        code, token = open(f).read().split()[:2]
        ask(f"/v1/rooms/{code}/leave", dict(v=1, token=token))
    t = time.time()
    while status("live") > live and time.time() - t < 60:
        time.sleep(1)  # (more may be a player who came meanwhile)
    if status("live") > live:
        ok = False
        print(
            "!! 60 s after everybody left, not all credentials are taken back. If nobody else is playing, Cloudflare doesn't do it: each then counts until it is ten minutes old"
        )
    else:
        print(f"  ok  the credentials are taken back ({time.time() - t:.0f} s after everybody left)")
    print(ask("/v1/status"))
    shutil.rmtree(run.TMP, ignore_errors=True)
    sys.exit(0 if ok else 1)
