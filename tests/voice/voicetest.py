#!/usr/bin/env python3
"""Tests the voice chat (src/audio/mic.h) without the game and without anybody's microphone.

    python voicetest.py [chain] [words] [device] [duck] [list]     (none named: chain, words and device)

    chain    computer-made speech (Windows' own text-to-speech; whispers are made of it) at every kind of microphone rate and
             level, with hiss, hum, a fan and keys, over a link that loses packets. What comes out at the other end is measured
             (voicetest.cpp)
    words    Windows' speech recognition listens to what came out: are the words still there?
    device   the code that reads Windows' sound devices, on what this PC plays; nothing is recorded
    duck     what makes Windows turn other sounds down (silent sounds only)
    list     the microphones Windows has here, and which one the mod takes

The speech and the results are in build/tests/speech and build/tests/heard. The exit code is 1 if something is wrong."""

import concurrent.futures, os, re, subprocess, sys, wave

sys.stdout.reconfigure(encoding="utf-8", errors="replace")
HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "..", "build", "tests")
SPEECH, HEARD, EXE = os.path.join(OUT, "speech"), os.path.join(OUT, "heard"), os.path.join(OUT, "voicetest.exe")
LINES = [
    "The door on the left is locked. I am going to look for the key card in the next room.",
    "Stop. Do not move. It is right above us, in the vent.",
    "Can you hear me now? I have two medical kits and one flare.",
    "Wait for me at the elevator. I will be there in twenty seconds.",
]
RATES = (8000, 16000, 44100, 48000, 96000)


def powershell(script, *args):
    r = subprocess.run(
        ["powershell", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-Command", script],
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        env={**os.environ, **dict(args)},
    )
    return r.returncode, r.stdout, r.stderr


def speech():  # once; two voices, four lines, five rates
    os.makedirs(SPEECH, exist_ok=True)
    os.makedirs(HEARD, exist_ok=True)
    if len([f for f in os.listdir(SPEECH) if f.startswith("voice")]) >= len(RATES) * len(LINES):
        return
    rc, out, err = powershell(
        """Add-Type -AssemblyName System.Speech; $s = New-Object System.Speech.Synthesis.SpeechSynthesizer; $n = 0
foreach ($v in @($s.GetInstalledVoices())[0..1]) { if (-not $v) { continue }; $s.SelectVoice($v.VoiceInfo.Name); $n++
  foreach ($r in $env:VT_RATES -split ',') { $f = New-Object System.Speech.AudioFormat.SpeechAudioFormatInfo([int]$r, [System.Speech.AudioFormat.AudioBitsPerSample]::Sixteen, [System.Speech.AudioFormat.AudioChannel]::Mono); $k = 0
    foreach ($l in $env:VT_LINES -split '\\|') { $k++; $s.SetOutputToWaveFile((Join-Path $env:VT_OUT ('voice{0}_{1}_{2}.wav' -f $n, $k, $r)), $f); $s.Speak($l); $s.SetOutputToNull() } } }
$s.Dispose()""",
        ("VT_RATES", ",".join(map(str, RATES))),
        ("VT_LINES", "|".join(LINES)),
        ("VT_OUT", SPEECH),
    )
    if rc or not os.listdir(SPEECH):
        sys.exit("no speech made: " + err[-500:])


def whispers():  # once; four of the lines whispered: each piece keeps its sound (its spectrum's shape), breath noise takes the place of the voice
    path = os.path.join(SPEECH, "whisper.wav")
    if os.path.isfile(path):
        return
    import numpy as np

    def whisper(x, rate, order=20, seed=3):
        rng = np.random.default_rng(seed)
        n, hop = int(rate * 0.025), int(rate * 0.0125)
        win = np.hanning(n)
        out, norm = np.zeros(len(x) + n), np.zeros(len(x) + n)
        y = np.append(x[0], x[1:] - 0.9 * x[:-1])  # (a whisper has little below 500 Hz)
        for i in range(0, len(y) - n, hop):
            f = y[i : i + n] * win
            r = np.correlate(f, f, "full")[n - 1 : n + order]
            if r[0] < 1e-7:
                continue
            a = np.zeros(order + 1)
            a[0] = 1
            e = r[0] * 1.0001  # (linear prediction: the mouth's shape)
            for k in range(1, order + 1):
                q = -(r[k] + np.dot(a[1:k], r[k - 1 : 0 : -1])) / e
                b = a.copy()
                b[1:k] += q * a[k - 1 : 0 : -1]
                b[k] = q
                a = b
                e *= 1 - q * q
            u = rng.standard_normal(n + 60) * np.sqrt(max(e, 0) / n)
            z = np.zeros(n + 60)
            for s in range(n + 60):
                z[s] = u[s] - np.dot(a[1 : min(s, order) + 1], z[s - 1 :: -1][: min(s, order)] if s else [])
            out[i : i + n] += z[60:] * win
            norm[i : i + n] += win**2
        return out[: len(x)] / np.maximum(norm[: len(x)], 0.3)

    parts, rate = [], 16000
    for v, k in ((1, 1), (2, 2), (1, 3), (2, 4)):
        f = os.path.join(SPEECH, "voice%d_%d_%d.wav" % (v, k, rate))
        f = f if os.path.isfile(f) else f.replace("voice2", "voice1")  # (a PC with one voice)
        w = wave.open(f)
        x = np.frombuffer(w.readframes(w.getnframes()), np.int16) / 32768
        parts += [whisper(x, rate), np.zeros(int(rate * 0.8))]
    y = np.concatenate([np.zeros(rate)] + parts)
    loud = np.abs(y) > 0.02 * np.abs(y).max()
    y *= 10 ** (-38 / 20) / np.sqrt(np.mean(y[loud] ** 2))
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(rate)
        w.writeframes((np.clip(y, -1, 1) * 32767).astype(np.int16).tobytes())


def words():  # what Windows' recogniser makes of each result: the count of the words that were said
    names = [
        f
        for f in (
            "speech48",
            "rate48000",
            "rate16000",
            "rate8000",
            "quiet",
            "with_rush",
            "with_fan",
            "with_keys",
            "loss5",
            "loss15",
            "lobby0",
        )
        if os.path.isfile(os.path.join(HEARD, f + ".wav"))
    ]
    script = """Add-Type -AssemblyName System.Speech; [Console]::OutputEncoding = [Text.Encoding]::UTF8; $none = 0; $t = ''
$e = New-Object System.Speech.Recognition.SpeechRecognitionEngine([Globalization.CultureInfo]'en-US'); $e.LoadGrammar((New-Object System.Speech.Recognition.DictationGrammar)); $e.SetInputToWaveFile($env:VT_FILE)
while ($none -lt 3) { $r = $null; try { $r = $e.Recognize([TimeSpan]::FromSeconds(8)) } catch { break }; if ($r) { $t += ' ' + $r.Text; $none = 0 } else { $none++ } }; $t"""
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        res = dict(
            zip(
                names,
                pool.map(
                    lambda n: re.findall(
                        r"[a-z0-9']+", powershell(script, ("VT_FILE", os.path.join(HEARD, n + ".wav")))[1].lower()
                    ),
                    names,
                ),
            )
        )
    said = re.findall(r"[a-z0-9']+", " ".join(LINES * 2).lower().replace("twenty", "20"))

    def right(got):  # the longest common run of words, in order
        n = [0] * (len(got) + 1)
        for a in said:
            prev = 0
            for j, b in enumerate(got):
                prev, n[j + 1] = n[j + 1], prev + 1 if a == b else max(n[j + 1], n[j])
        return n[-1]

    base = right(res.pop("speech48", []))
    bad = 0
    if base < len(said) // 2:
        print("  no speech recognition here (%d words): not tested" % base)
        return 0
    print("  the speech itself: %d of its %d words understood" % (base, len(said)))
    for f, got in res.items():
        k = right(got)
        ok = k >= base * (0.7 if f == "rate8000" else 0.75 if f.startswith(("with", "loss15")) else 0.88)
        bad += not ok
        print("  %s %-14s %3d words (%d%%)" % ("ok  " if ok else "BAD ", f, k, 100 * k / base))
    return bad


def main():
    what = [a for a in sys.argv[1:] if not a.startswith("-")] or ["chain", "words", "device"]
    r = subprocess.run(["cmd", "/c", os.path.join(HERE, "build.cmd")], capture_output=True, text=True, errors="replace")
    if r.returncode:
        sys.exit("voicetest: it does not build\n" + r.stdout[-3000:])
    bad = 0
    aside = (
        subprocess.Popen([EXE, "device"], stdout=subprocess.PIPE, text=True, errors="replace")
        if "device" in what and len(what) > 1
        else None
    )  # (beside the others: it uses nothing of theirs)
    speech()
    whispers()
    for w in what:
        print(w + ":", flush=True)
        if w == "words":
            bad += words()
        elif w == "chain":  # its parts side by side
            for p in [
                subprocess.Popen(
                    [EXE, "chain%d" % k, SPEECH, HEARD], stdout=subprocess.PIPE, text=True, errors="replace"
                )
                for k in (1, 2, 3, 4, 5)
            ]:
                out = p.communicate()[0]
                print(out.rstrip(), flush=True)
                bad += p.returncode != 0
        elif w == "device" and aside:
            out = aside.communicate()[0]
            print(out.rstrip(), flush=True)
            bad += aside.returncode != 0
        else:
            bad += subprocess.run([EXE, w]).returncode != 0
    print("the voice chat: %s" % ("%d BAD" % bad if bad else "all good"))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
