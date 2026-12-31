#!/usr/bin/env python3
"""Fetches and builds the voice chat's two audio libraries, as 32-bit static libraries for the mod:

    Opus 1.6.1, the voice codec                      third_party/opus/opus32.lib
    RNNoise 0.1.1, which takes the noise out         third_party/rnnoise/rnnoise32.lib

    python tools/third_party.py [--force]

src/build.cmd runs this when a library isn't there. The archives come from the projects' own pages and have to have the hashes
below. Two things need care: RNNoise has arrays of a variable length, which Microsoft's compiler doesn't know, and it has
functions with the same names as Opus. A changed copy of its source gets _alloca and names of its own, and the script checks that no
name is left in both libraries: the linker would quietly take the wrong one."""
import glob
import hashlib
import os
import re
import subprocess
import sys
import tarfile
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
THIRD_PARTY = os.path.join(os.path.dirname(HERE), "third_party")
BUILD = os.path.join(os.path.dirname(HERE), "build", "third_party")

ARCHIVES = {
    "opus": (
        "https://downloads.xiph.org/releases/opus/opus-1.6.1.tar.gz",
        "6ffcb593207be92584df15b32466ed64bbec99109f007c82205f0194572411a1",
    ),
    "rnnoise": (
        "https://github.com/xiph/rnnoise/archive/refs/tags/v0.1.1.tar.gz",
        "1641712c9ae31f3b364e8b2f2e0ec3ce24330e76055c151f695941b0ea5d3987",
    ),
}
OPUS = os.path.join(THIRD_PARTY, "opus", "opus-1.6.1")
RNNOISE = os.path.join(THIRD_PARTY, "rnnoise", "rnnoise-0.1.1")


def library(name):
    return os.path.join(THIRD_PARTY, name, name + "32.lib")


def fetch(name):
    url, sha256 = ARCHIVES[name]
    folder = os.path.join(THIRD_PARTY, name)
    source = {"opus": OPUS, "rnnoise": RNNOISE}[name]
    archive = source + ".tar.gz"
    if not os.path.exists(archive):
        print("getting", url)
        os.makedirs(folder, exist_ok=True)
        with urllib.request.urlopen(url, timeout=60) as answer:
            data = answer.read()
        with open(archive, "wb") as f:
            f.write(data)
    with open(archive, "rb") as f:
        if hashlib.sha256(f.read()).hexdigest() != sha256:
            sys.exit(f"{archive} is not the archive this script was written for")
    if not os.path.isdir(source):
        with tarfile.open(archive) as t:
            t.extractall(folder, filter="data")


def run(commands, what):
    """Commands with the compiler's environment; their output."""
    script = os.path.join(BUILD, "step.cmd")
    lines = ["@echo off", f'call "{os.path.join(HERE, "vcvars.cmd")}" || exit /b 1'] + [c + " || exit /b 1" for c in commands]
    with open(script, "w", newline="\r\n") as f:
        f.write("\n".join(lines) + "\n")
    r = subprocess.run(["cmd", "/c", script], capture_output=True, text=True, errors="replace", cwd=BUILD)
    if r.returncode:
        sys.exit(f"{what}: failed\n" + "\n".join((r.stdout + r.stderr).splitlines()[-30:]))
    return r.stdout


def compile_library(name, sources, flags):
    """Builds the library, and returns the names it gives to others."""
    # An object folder for each source folder: some files have the same name.
    folders = sorted({os.path.dirname(s) for s in sources})
    for old in glob.glob(os.path.join(BUILD, name, "*", "*.obj")):
        os.remove(old)
    commands = []
    for i, folder in enumerate(folders):
        out = os.path.join(BUILD, name, str(i))
        os.makedirs(out, exist_ok=True)
        listed = os.path.join(out, "files.rsp")
        with open(listed, "w") as f:
            f.write("\n".join(f'"{s}"' for s in sources if os.path.dirname(s) == folder))
        commands.append(f'cl /nologo /c /O2 /MT /W0 /MP8 /D_CRT_SECURE_NO_WARNINGS {flags} /Fo"{out}\\\\" @"{listed}"')
    run(commands, name)
    objects = os.path.join(BUILD, name, "objects.rsp")
    with open(objects, "w") as f:
        f.write("\n".join(f'"{o}"' for o in glob.glob(os.path.join(BUILD, name, "*", "*.obj"))))
    run([f'lib /nologo /out:"{library(name)}" @"{objects}"'], name + "32.lib")
    names = set()
    for line in run([f'dumpbin /nologo /symbols "{library(name)}"'], "its names").splitlines():
        # (Names with an @ are the compiler's own constants.)
        if re.search(r"SECT\w+\s+notype.*External", line) and "@" not in line.split("|")[1]:
            names.add(line.split("|")[1].split()[0])
    return names


def opus():
    def listed(makefile, name):
        with open(os.path.join(OPUS, makefile), encoding="utf-8") as f:
            found = re.search(r"^%s\s*=\s*((?:.*\\\n)*.*)" % name, f.read(), re.M)
        return [x for x in found.group(1).replace("\\\n", " ").split() if x.endswith(".c")]

    sources = (
        listed("opus_sources.mk", "OPUS_SOURCES")
        + listed("opus_sources.mk", "OPUS_SOURCES_FLOAT")
        + listed("celt_sources.mk", "CELT_SOURCES")
        + listed("silk_sources.mk", "SILK_SOURCES")
        + listed("silk_sources.mk", "SILK_SOURCES_FLOAT")
    )
    includes = " ".join(f'/I"{os.path.join(OPUS, x)}"' for x in ("include", "celt", "silk", "silk\\float", "src", "."))
    flags = r"/DOPUS_BUILD /DUSE_ALLOCA /DHAVE_LRINTF /DHAVE_LRINT /DPACKAGE_VERSION=\"1.6.1\" " + includes
    return compile_library("opus", [os.path.join(OPUS, *s.split("/")) for s in sources], flags)


def rnnoise(taken):
    source = os.path.join(BUILD, "rnnoise_source")
    os.makedirs(source, exist_ok=True)
    changed = 0
    for path in glob.glob(os.path.join(RNNOISE, "src", "*.[ch]")):
        with open(path, encoding="utf-8", errors="replace") as f:
            text = f.read()
        if path.endswith(("celt_lpc.c", "pitch.c")):
            text, n = re.subn(
                r"^(\s*)(opus_val\d\d) (xx|x_lp4|y_lp4|xcorr|yy_lookup)\[([^\]]*[a-z][^\]]*)\];",
                r"\1\2 *\3 = (\2*)_alloca(sizeof(\2) * (\4));",
                text,
                flags=re.M,
            )
            changed += n
            text = "#include <malloc.h>\n" + text
        with open(os.path.join(source, os.path.basename(path)), "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
    if changed != 5:
        sys.exit(f"RNNoise has {changed} arrays of a variable length, not 5")
    names = ("celt_lpc.c", "denoise.c", "kiss_fft.c", "pitch.c", "rnn.c", "rnn_data.c", "rnn_reader.c")
    sources = [os.path.join(source, n) for n in names]
    flags = f'/DWIN32 /D_USE_MATH_DEFINES /I"{os.path.join(RNNOISE, "include")}"'
    # Everything but its interface gets a name of its own.
    own = sorted(n[1:] for n in compile_library("rnnoise", sources, flags) if not n.startswith("_rnnoise_"))
    left = compile_library("rnnoise", sources, flags + " " + " ".join(f"/D{n}=rnn_own_{n}" for n in own)) & taken
    if left:
        sys.exit("names in both libraries: " + " ".join(sorted(left)))


def main():
    if all(os.path.exists(library(n)) for n in ARCHIVES) and "--force" not in sys.argv:
        print("both libraries are there (--force builds them again)")
        return
    os.makedirs(BUILD, exist_ok=True)
    for name in ARCHIVES:
        fetch(name)
    rnnoise(opus())
    print("built", ", ".join(library(n) for n in ARCHIVES))


if __name__ == "__main__":
    main()
