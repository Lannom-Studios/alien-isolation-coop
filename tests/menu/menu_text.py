#!/usr/bin/env python3
"""Tests the Multiplayer pages: do they work, and does every text fit the game's menu?

    python menu_text.py [--out <folder>] [--draw]

Builds menutest.exe (build.cmd), which makes every page there is with a stand-in for the game's menu, and collects every
message that can end up on a page (the server's, the link's and the lobby's). It lists each text that is too wide, that the
mod had to cut, that has a letter the font hasn't, or one of < > & (the menu takes a row's text for markup).

With the game's font, exported from FONTS_EN.GFX as a .ttf (JPEXS does that) and named in COOP_MENU_FONT, the widths are
measured a second time, independent of the mod's own table, and --draw makes pictures of the pages (pages_1.png ...)."""

import json, os, re, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import menu_font

REPO = os.path.normpath(os.path.join(HERE, "..", ".."))
BUILD = os.path.join(REPO, "build", "tests")
STR = r'"((?:[^"\\]|\\.)*)"'
WIDE = {"%d": "9999", "%u": "9999", "%s": "9999", "%lu": "9999"}


def read(*p):
    return open(os.path.join(REPO, *p), encoding="utf-8").read()


def texts():  # what can go wrong (a page's `err`), and the connection's troubles (`trouble`)
    ts, room, turn, lobby, main_, mode = (
        read("server", "src", "index.ts"),
        read("src", "net", "cloud_room.h"),
        read("src", "net", "cloud_turn.h"),
        read("src", "net", "lobby.h"),
        read("src", "coop.cpp"),
        read("src", "core", "mode.h"),
    )
    given = re.findall(r"\btext: " + STR, ts) + [
        re.sub(r"\$\{[^}]*\}", "September 30", t) for t in re.findall(r"\btext: `([^`]*)`", ts)
    ]
    errs = (
        re.findall(r'refuse\(\s*"\w+",\s*' + STR, ts) + given
    )  # (`given`: also with a renewal, which ends up as a trouble)
    errs += [re.sub(r"\$\{[^}]*\}", "9999", t) for t in re.findall(r'refuse\(\s*"\w+",\s*`([^`]*)`', ts)]
    errs += [
        t
        for call in re.findall(r"(?<!void )\bFail\((.*?)\);", room, re.S)
        for t in re.findall(STR, call)
        if t[:1].isupper()
    ]
    errs += re.findall(r"g_err, " + STR, lobby + main_)
    troubles = (
        re.findall(r"\bFail\(\w+, " + STR, turn)
        + re.findall(r"trouble, " + STR, room)
        + re.findall(r"strcpy_s\(\s*say,\s*" + STR, mode)
        + given
    )
    said = re.search(r'sprintf_s\(t, "(the relay refused %s [^"]*)",\s*(.*?),\s*e\);', turn, re.S)
    troubles += [said.group(1).replace("%s", x) for x in re.findall(STR, said.group(2))]
    fill = lambda t: re.sub(r"%\w+", lambda m: WIDE.get(m.group(0), "9999"), t)
    return sorted({fill(t) for t in errs if t}), sorted({fill(t) for t in troubles if t})


def rooms():
    return {k: int(v) for k, v in re.findall(r"#define (MT_\w+)\s+(\d+)", read("src", "menu", "menu_text.h"))}


def pages(out):
    r = subprocess.run(["cmd", "/c", os.path.join(HERE, "build.cmd")], capture_output=True, text=True, errors="replace")
    if r.returncode:
        return None, ["menutest does not build:"] + [l for l in (r.stdout + r.stderr).splitlines() if "error" in l]
    errs, troubles = texts()
    path = os.path.join(out, "menu_texts.txt")
    open(path, "w", encoding="utf-8", newline="\n").write(
        "".join("err %s\n" % t for t in errs) + "".join("trouble %s\n" % t for t in troubles)
    )
    exe = os.path.join(BUILD, "menutest.exe")
    bad = []
    for how in ([], ["saves"]):  # (every mission in the host's list; those of the player's saves)
        play = subprocess.run([exe] + how, capture_output=True, encoding="utf-8", errors="replace", timeout=300)
        bad += [l for l in play.stdout.splitlines() if l.startswith("!!")]
        if play.returncode and not bad:
            bad.append("menutest %s ended with %d" % (how, play.returncode))
    r = subprocess.run([exe, "pages", path], capture_output=True, encoding="utf-8", errors="replace", timeout=300)
    lines = r.stdout.splitlines()
    bad += [l for l in lines if l.startswith("!!")]
    if r.returncode and not bad:
        bad.append("menutest pages ended with %d" % r.returncode)
    return [json.loads(l) for l in lines if l.startswith('{"what"')], bad


def check(all_, font, room):
    bad = {}

    def say(t, why, page):
        bad.setdefault((t, why), page["what"])

    def text(t, px, limit, page, name=""):
        w, miss = font.width(t, px)
        miss = {
            c for c in miss if ord(c) < 0x400
        }  # (a friend's name may have any letter; the mod's own texts have these)
        if w > limit + 0.5:
            say(t, "is %.0f px wide, %d fit" % (w, limit), page)
        if miss:
            say(t, "has letters the menu's font has not: %s" % " ".join(sorted(miss)), page)
        if re.search("[<>&]", t):
            say(t, "has < > or &", page)

    for p in all_:
        text(p["title"], room["MT_TITLE_PX"], room["MT_TITLE"], p)
        text(p["line"], 14, room["MT_DESC"], p)
        if p["cut"]:
            say(p["cut"], "had to be cut", p)
        for r in p["rows"]:
            text(r["text"], 14, room["MT_ROW"], p)
            text(r["desc"], 14, room["MT_DESC"], p)
            text(
                r["value"],
                14,
                room["MT_OPTION"] if "Stepper" in r["kind"] or "CheckBox" in r["kind"] else room["MT_VALUE"],
                p,
            )
        if len(p["rows"]) > 10:
            say(p["title"], "has %d rows: ten are shown" % len(p["rows"]), p)
    return ['"%s" %s (%s)' % (t, why, page) for (t, why), page in bad.items()]


def draw(
    all_, out
):  # as the front end lays them out: rows from x 0, values from x 325, the title above, the line below (at 4x, scaled down: a font drawn small has its letters on whole pixels, the movie's have not)
    from PIL import Image, ImageDraw, ImageFont

    Z = 4
    f14, f18, small = (
        ImageFont.truetype(menu_font.FONT, 14 * Z),
        ImageFont.truetype(menu_font.FONT, 18 * Z),
        ImageFont.truetype("arial.ttf", 11 * Z),
    )
    seen, tiles = set(), []
    for p in all_:
        key = json.dumps([p["title"], p["rows"], p["cursor"], p["line"]])
        if key in seen:
            continue
        seen.add(key)
        im = Image.new("RGB", (700 * Z, 392 * Z), (9, 14, 17))
        d = ImageDraw.Draw(im)
        y = 46

        def write(x, y, t, font, fill):
            d.text((x * Z, y * Z), t, font=font, fill=fill)

        def box(x0, y0, x1, y1, fill):
            d.rectangle((x0 * Z, y0 * Z, x1 * Z, y1 * Z), fill=fill)

        write(12, 4, p["what"][:110], small, (120, 120, 90))
        write(24, 20, p["title"], f18, (150, 214, 190))
        for i, r in enumerate(p["rows"]):
            on = i == p["cursor"]
            box(16, y, 341, y + 27, (38, 74, 68) if on else (17, 27, 30))
            write(23, y + 6, r["text"], f14, (225, 245, 235) if on else (150, 190, 175))
            if "Option" in r["kind"]:
                wide = "Stepper" in r["kind"] or "CheckBox" in r["kind"]
                x, w = 345, 292 if wide else 180
                box(x, y, x + w, y + 27, (24, 42, 42))
                v = r["value"]
                tw = d.textlength(v, font=f14) / Z
                write(x + (w - tw) / 2 if wide else x + 7, y + 6, v, f14, (215, 235, 225))
                if wide:
                    for ax, bx in ((x + 8, x + 15), (x + w - 8, x + w - 15)):
                        d.polygon(
                            [(ax * Z, (y + 14) * Z), (bx * Z, (y + 9) * Z), (bx * Z, (y + 19) * Z)],
                            fill=(150, 214, 190),
                        )
            y += 30
        write(24, 358, p["line"], f14, (170, 200, 190))
        im = im.resize((700, 392), Image.LANCZOS)
        ImageDraw.Draw(im).rectangle((0, 0, 699, 391), outline=(50, 60, 60))
        tiles.append(im)
    names = []
    for k in range(0, len(tiles), 8):
        part = tiles[k : k + 8]
        sheet = Image.new("RGB", (1400, 392 * ((len(part) + 1) // 2)))
        for i, im in enumerate(part):
            sheet.paste(im, (700 * (i % 2), 392 * (i // 2)))
        names.append(os.path.join(out, "pages_%d.png" % (k // 8 + 1)))
        sheet.save(names[-1])
    return names, len(tiles)


def main():
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    a = sys.argv[1:]
    out = a[a.index("--out") + 1] if "--out" in a else BUILD
    os.makedirs(out, exist_ok=True)
    all_, bad = pages(out)
    if all_ is None:
        print("\n".join(bad))
        return 1
    if not os.path.isfile(menu_font.FONT):
        print("COOP_MENU_FONT is not set: the texts were measured by the mod alone")
    else:
        bad += check(all_, menu_font.Font(), rooms())
        if "--draw" in a:
            names, n = draw(all_, out)
            print("%d different pages drawn: %s ... %s" % (n, names[0], os.path.basename(names[-1])))
    errs, troubles = texts()
    print(
        "%d pages with %d messages: %s"
        % (
            len(all_),
            len(errs) + len(troubles),
            "every text fits, and the pages work" if not bad else "%d thing(s) wrong" % len(bad),
        )
    )
    for b in bad:
        print("  " + b)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
