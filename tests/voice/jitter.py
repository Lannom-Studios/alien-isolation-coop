#!/usr/bin/env python3
"""How big a cushion does the partner's voice need before it plays (coopvoice::CUSHION_MS, src/audio/voice.h)?

    python jitter.py        (a few seconds)

A calculation, not a measurement: talks of 0.6 to 5 s in 20 ms packets, sent and taken by two main loops that sleep 15 ms,
over lines from good to poor, into the logic of WvPush and WvFill (src/audio/wwvoice.h). It prints how often a talk breaks
off for a moment, and how late its start is heard, for four cushions."""

import random


def loop_times(
    rng, end, coarse
):  # the main loop: Sleep(15) and some work; with Windows' coarse clock now and then two ticks
    t = rng.random() * 16
    while t < end:
        yield t
        t += (15.6 if rng.random() < 0.8 else 31.2) if coarse else 15 + rng.random() * 3
        if rng.random() < 0.002:
            t += rng.uniform(20, 80)  # a busy pass


def talk(rng, length, jitter, spike, loss, coarse, cushion, fill=21.333):
    made = [20.0 * k for k in range(1, int(length / 20) + 1)]
    sent, it, now = [], loop_times(rng, length + 500, coarse), None
    now = next(it)
    for m in made:
        while now < m:
            now = next(it)
        sent.append(now)
    arr = [
        (
            s + 30 + abs(rng.gauss(0, jitter)) + (rng.uniform(20, 120) if rng.random() < spike else 0),
            rng.random() < loss,
        )
        for s in sent
    ]
    it = loop_times(rng, length + 2000, coarse)
    passes = list(it)
    got = []  # (when, ms of sound): a lost one comes with the next (rebuilt)
    k = 0
    hole = 0
    order = sorted(range(len(arr)), key=lambda i: arr[i][0])
    nxt = 0
    events = []
    for i in order:
        if arr[i][1]:
            continue
        if i < nxt:
            continue
        n = i - nxt + 1
        n = n if n <= 6 else 1
        nxt = i + 1
        events.append((arr[i][0], 20.0 * n))
    avail, primed, short, gapms, t, last = 0.0, False, 0, 0.0, rng.random() * fill, 0
    ev = []
    j = 0
    for p in passes:
        while j < len(events) and events[j][0] <= p:
            ev.append((p, events[j][1]))
            j += 1
    total = sum(e[1] for e in ev)
    j = 0
    played = 0.0
    gaps = 0
    started = False
    first = None
    while played < total - 1 and t < length + 4000:
        while j < len(ev) and ev[j][0] <= t:
            avail += ev[j][1]
            last = ev[j][0]
            j += 1
        if not primed and (avail >= cushion or (avail > 0 and t - last > 150)):
            primed = True
        if primed:
            n = min(avail, fill)
            avail -= n
            played += n
            if first is None:
                first = t
            if avail <= 0 and played < total - 1:
                primed = False
                gaps += 1
        t += fill
    return gaps, (first or 0)


rng = random.Random(5)
print("gaps per minute of talk (talks of 0.6 to 5 s), and how late a talk starts")
for name, jitter, spike, loss in (
    ("a good line", 2, 0, 0),
    ("an ordinary one", 6, 0.002, 0.003),
    ("Wi-Fi", 12, 0.01, 0.01),
    ("a poor one", 25, 0.02, 0.03),
):
    for coarse in (False, True):
        row = []
        for cushion in (60, 100, 140, 180):
            g, secs, late, n = 0, 0.0, 0.0, 0
            for _ in range(700):
                l = rng.uniform(600, 5000)
                a, b = talk(rng, l, jitter, spike, loss, coarse, cushion)
                g += a
                secs += l / 1000
                late += b
                n += 1
            row.append("%3d ms: %5.2f (%3.0f ms)" % (cushion, g / secs * 60, late / n))
        print("%-16s %-12s %s" % (name, "coarse clock" if coarse else "fine clock", "   ".join(row)))
