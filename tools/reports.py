#!/usr/bin/env python3
"""Fetches the logs that the telemetry edition's players sent, from the co-op server: one file for each session.

    python reports.py [<folder>]          into <folder>\\build <n>\\<date>_<session>.log (default: reports\\)

A session's log arrives in parts, and later ones are added to the file. <folder>\\fetched.txt has the numbers of those that are in it, so
use the same folder each time. Logs older than 60 days are deleted there at each run: the readme promises the players that.
The admin key is in the environment as COOP_ADMIN_KEY, or in %LOCALAPPDATA%\\ai_coop\\cloud.json."""

import json, os, re, sys, time, urllib.error, urllib.request, zlib

SERVER = os.environ.get("COOP_SERVER", "https://aicoop.lannomstudios.com")
MOST = 5 << 20  # of one part, unzipped: it is 4 MB at most, if the mod sent it
KEEP_DAYS = 60


def key():
    if os.environ.get("COOP_ADMIN_KEY"):
        return os.environ["COOP_ADMIN_KEY"]
    try:
        with open(os.path.join(os.environ["LOCALAPPDATA"], "ai_coop", "cloud.json"), encoding="utf-8") as f:
            return json.load(f)["admin_key"]
    except (OSError, KeyError, ValueError):
        sys.exit("set COOP_ADMIN_KEY to the server's admin key first")


def ask(what, data=None):
    request = urllib.request.Request(
        f"{SERVER}/v1/admin/{what}", data, {"X-Coop-Admin": key(), "User-Agent": "alien-isolation-coop"}
    )
    for wait in (11, 11, 11, 0):
        try:
            with urllib.request.urlopen(request, timeout=60) as r:
                return r.read()
        except urllib.error.HTTPError as e:
            if e.code != 429 or not wait:  # (Cloudflare's rule for the server: 20 requests in ten seconds)
                raise
            time.sleep(wait)


def add(folder, report):
    """One part into its session's file; the file."""
    try:
        text = zlib.decompressobj(31).decompress(ask(f"reports/{report['id']}"), MOST)
    except zlib.error as e:
        text = f"(part {report['part']} arrived broken: {e})\n".encode()
    name = f"{report['session']}.log"
    place = os.path.join(folder, f"build {report['build']}")
    os.makedirs(place, exist_ok=True)
    path = next((os.path.join(place, n) for n in os.listdir(place) if n.endswith("_" + name)), None)
    path = path or os.path.join(place, time.strftime("%Y-%m-%d_%H%M", time.localtime(report["at"] / 1000)) + "_" + name)
    with open(path, "ab") as f:
        f.write(text)
    return path


def forget(folder):
    oldest = time.strftime("%Y-%m-%d", time.localtime(time.time() - KEEP_DAYS * 86400))
    for place, _, names in os.walk(folder):
        for name in names:
            if re.fullmatch(r"\d{4}-\d\d-\d\d_\d{4}_[0-9a-f]{8}\.log", name) and name < oldest:
                os.remove(os.path.join(place, name))


def fetch(folder):
    """What waits on the server, into files. Returns the files that got something."""
    changed, listed = set(), os.path.join(folder, "fetched.txt")
    os.makedirs(folder, exist_ok=True)
    with open(listed, "a+") as f:
        f.seek(0)
        have = set(f.read().split())
        while waiting := json.loads(ask("reports")):
            for report in sorted(waiting, key=lambda r: (r["session"], r["part"])):
                if str(report["id"]) not in have:  # (else it broke off before the server heard that it is here)
                    changed.add(add(folder, report))
                    print(report["id"], file=f, flush=True)
            ask("fetched", json.dumps([r["id"] for r in waiting]).encode())
    forget(folder)
    return sorted(changed)


if __name__ == "__main__":
    for path in fetch(sys.argv[1] if len(sys.argv) > 1 else "reports") or ["nothing new"]:
        print(path)
