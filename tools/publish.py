#!/usr/bin/env python3
"""Makes a release: builds both editions from their branches, packs the two downloads and, with --release, publishes them.

    python tools/publish.py              the two downloads, in out/
    python tools/publish.py --release    and a release on GitHub with them (it needs the GitHub CLI, `gh`, signed in)

Before that: a new number in VERSION and a section "## Build <number>" in CHANGELOG.md, committed on main, and main merged
into telemetry. Players' copies fetch the new build at their next start, so test the downloads first."""

import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EDITIONS = (("main", ""), ("telemetry", "telemetry"))
DIFFERS = "src/core/telemetry.h"  # the one file in which the branches differ
PAGE = "https://github.com/Lannom-Studios/alien-isolation-coop"
HOW = """

**To install:** download one of the two files below, unzip it into a folder and run `Install.cmd` in it.

- `alien-isolation-coop-{build}-telemetry.zip` helps us most. It sends us the mod's log while you play, so that we can find bugs nobody \
reports. The installer asks you first.
- `alien-isolation-coop-{build}.zip` is the same mod and sends nothing.

The two play together ([more about them]({page}#the-two-editions)). If you have build 45 or newer, just start the game with the co-op \
shortcut: it fetches this build by itself."""
os.chdir(ROOT)


def git(*args):
    return subprocess.run(["git", *args], check=True, capture_output=True, text=True).stdout.strip()


def make(branch, edition, build):
    git("switch", branch)
    print(f"building {branch} ...", flush=True)
    if subprocess.run(["cmd", "/c", r"src\build.cmd"], stdout=subprocess.DEVNULL).returncode:
        sys.exit(f"{branch} doesn't build: run src\\build.cmd on it")
    pack = [sys.executable, os.path.join("tools", "package.py"), build, os.path.join("build", "dxgi.dll")]
    subprocess.run(pack + (["--edition", edition] if edition else []), check=True)
    return os.path.join("out", f"alien-isolation-coop-{build}{'-' + edition if edition else ''}.zip")


def main():
    with open("VERSION") as f:
        build = f.read().strip()
    if git("status", "--porcelain"):
        sys.exit("there are changes that aren't committed")
    if git("branch", "--show-current") != "main":
        sys.exit("switch to main first")
    if git("diff", "--name-only", "main", "telemetry") != DIFFERS:
        sys.exit(f"the branches must differ in {DIFFERS} and nothing else: merge main into telemetry")
    with open("CHANGELOG.md", encoding="utf-8") as f:
        notes = re.search(rf"^## Build {build}\n(.*?)(?=^## |\Z)", f.read(), re.M | re.S)
    if not notes:
        sys.exit(f"CHANGELOG.md has no section for build {build}")
    try:
        downloads = [make(branch, edition, build) for branch, edition in EDITIONS]
    finally:
        git("switch", "main")
    if "--release" not in sys.argv:
        return
    git("push", "origin", "main", "telemetry")
    release = ["gh", "release", "create", f"build-{build}", *downloads, "--target", "main", "--title", f"Build {build}"]
    text = notes.group(1).strip() + HOW.format(build=build, page=PAGE)
    subprocess.run(release + ["--latest", "--notes", text], check=True)


if __name__ == "__main__":
    main()
