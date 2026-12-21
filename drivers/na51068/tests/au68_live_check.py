#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Host side of the NA51068 live sound smoke step: what qemu-bench's
nvt-ftssp010 played (the raw s16le file of one SSP's TX, its "audio-out"
prefix + "-ssp<n>.raw") must show the sequence tools/audio68's
`live DEV 5 MS 1000 TMS` makes, TDM channel 5 heard as 1500 Hz:

    live sound (1500 Hz) -> the writer's 1 kHz tone (no 1500 Hz in it)
    -> live sound again -> silence (SET_RUNMODE 1)

Windows of 20 ms (whole periods of both tones) are classed by the two
tones' amplitudes: L 1500 Hz alone, T 1000 Hz alone, M both (mixed),
S silence, O anything else (edges).

    au68_live_check.py FILE RATE[/2] [PLAYED GAPS STALL BEFORE AFTER [WPP]]

RATE/2: the file is stereo frames (the HDMI SSP plays the same sample
left and right): every frame's halves must be equal, the left is judged.

The numbers are the guest's ("live: device D played ... gaps ... stall
... before ... after ...", the engine's own count of what the DMA played
in live sound mode, in periods of WPP windows, 2: 40 ms): the file is
judged against them, not against wall-clock timing, so a guest its host
starves (late polls: gaps, a stall of a ring or more: the DMA going round
again) is judged by what it reports. The checks:

  - never two mixed windows in a row (the writer replaces live sound);
  - the writer's tone is there; after the last window that is not silence,
    only silence (at least 5 windows);
  - live sound before the tone when the guest played some there (BEFORE
    of at least 2 periods), and after it when it did (AFTER);
  - no live sound inside the tone, unless the guest stalled a ring or
    more (the DMA then replays what the ring held);
  - silence inside the live sound (before the tone back to a silence
    longer than all the gaps: earlier steps' sound lies beyond it; after
    the tone up to the end) at most WPP x GAPS + 2 windows, and 1500 Hz
    windows at least WPP x PLAYED - 2 for each run of them - 2, at most
    WPP x (PLAYED + 2 + STALL + 2) + 2 (the live periods kept ahead of
    the tone, those played between SET_RUNMODE 1 and the poll that saw
    it): what the guest says it played, and nothing silent it did not
    count.

Without the numbers (an older guest), the timing-sensitive form: L{10,}
.. T{5,} .. L{10,} .. S{5,}.

Exit status 0 when the file agrees, 1 when not, 2 on a bad file.
"""
import math
import re
import struct
import sys


def amp(x, f, rate):
    """a tone's amplitude in x (Goertzel; f a whole number of periods in x)"""
    w = 2 * math.pi * f / rate
    c = 2 * math.cos(w)
    s1 = s2 = 0.0
    for v in x:
        s1, s2 = v + c * s1 - s2, s1
    re_ = s1 - s2 * math.cos(w)
    im = s2 * math.sin(w)
    return 2 * math.hypot(re_, im) / len(x)


def classes(pcm, rate):
    n = rate // 50
    out = []
    for i in range(0, len(pcm) - n + 1, n):
        x = pcm[i:i + n]
        rms = math.sqrt(sum(v * v for v in x) / n)
        if rms < 30:
            out.append("S")
            continue
        a15, a10 = amp(x, 1500, rate), amp(x, 1000, rate)
        if a15 > 4000 and a10 < 400:
            out.append("L")
        elif a10 > 4000 and a15 < 400:
            out.append("T")
        elif a15 > 400 and a10 > 400:
            out.append("M")
        else:
            out.append("O")
    return "".join(out)


def judge(c, played, gaps, stall, before, after, wpp):
    """the checks above; a list of what is wrong"""
    bad = []
    if "MM" in c:
        bad.append("1500 Hz and 1 kHz mixed")
    t1 = c.rfind("T")
    if t1 < 0:
        return bad + ["no writer's tone"]
    # the writer's tone: the last run of 1 kHz (edges O / M in it)
    t0 = t1
    while t0 > 0 and c[t0 - 1] in "TOM":
        t0 -= 1
    end = len(c.rstrip("S")) - 1
    if len(c) - 1 - end < 5:
        bad.append("not silent at the end")
    # the step's live sound before the tone: back from it to a silence
    # longer than every gap the guest counted (earlier steps' sound, the
    # playback mode's silence, lie beyond it)
    allow = wpp * gaps + 2
    x = t0
    for run in reversed(re.findall(r"((.)\2*)", c[:t0])):
        if run[1] == "S" and len(run[0]) > allow:
            break
        x -= len(run[0])
    pre = c[x:t0]
    if pre.startswith("S"):
        pre = pre.lstrip("S")           # the resync's silence, before any
    post = c[t1 + 1:end + 1]
    if before >= 2 and "L" not in pre:
        bad.append("no live sound before the tone (the guest played %d periods)" % before)
    if after >= 2 and "L" not in post:
        bad.append("no live sound after the tone (the guest played %d periods)" % after)
    if stall < 14 and "L" in c[t0:t1 + 1]:
        bad.append("live sound inside the tone (no stall to explain it: %d)" % stall)
    region = pre + post
    runs = len(re.findall(r"L+", pre)) + len(re.findall(r"L+", post))
    nl, ns = region.count("L"), region.count("S")
    if ns > allow:
        bad.append("%d silent windows in the live sound, the guest counted %d gap periods" %
                   (ns, gaps))
    if nl < wpp * played - 2 * runs - 2:
        bad.append("%d live windows, the guest played %d periods" % (nl, played))
    # beyond the count: the live periods kept ahead of the tone (LEAD, 2),
    # those played between SET_RUNMODE 1 and the poll that saw it (a stall)
    if nl > wpp * (played + 2 + stall + 2) + 2:
        bad.append("%d live windows, more than the %d periods the guest played" % (nl, played))
    return bad


def main():
    if len(sys.argv) not in (3, 8, 9):
        print(__doc__)
        return 2
    path, rate = sys.argv[1], sys.argv[2]
    ch = int(rate.split("/")[1]) if "/" in rate else 1
    rate = int(rate.split("/")[0])
    try:
        data = open(path, "rb").read()
    except OSError as e:
        print("au68_live_check: %s" % e)
        return 2
    pcm = struct.unpack("<%dh" % (len(data) // 2), data[:len(data) // 2 * 2])
    if ch == 2:
        pcm = pcm[:len(pcm) // 2 * 2]
        lr = sum(1 for i in range(0, len(pcm), 2) if pcm[i] != pcm[i + 1])
        pcm = pcm[0::2]
        if lr:
            print("au68_live_check: %d stereo frames with left != right" % lr)
            return 1
    c = classes(pcm, rate)
    runs = re.findall(r"((.)\2*)", c)
    print("au68_live_check: %s: %d samples, %d windows: %s" %
          (path, len(pcm), len(c), " ".join("%s%d" % (r[1], len(r[0])) for r in runs if r[1] != "S" or len(r[0]) < 50)))
    if len(sys.argv) >= 8:
        n = [int(v) for v in sys.argv[3:8]]
        wpp = int(sys.argv[8]) if len(sys.argv) > 8 else 2
        print("au68_live_check: the guest: played %d gaps %d stall %d before %d after %d" % tuple(n))
        bad = judge(c, *n, wpp)
    else:
        bad = []
        if "MM" in c:
            bad.append("1500 Hz and 1 kHz mixed")
        if not re.search(r"L{10,}[^LT]{0,6}T{5,}[^LT]{0,8}L{10,}[^LT]{0,6}S{5,}", c):
            bad.append("no live sound -> writer -> live sound -> silence")
    for b in bad:
        print("au68_live_check: %s" % b)
    print("au68_live_check: %s" % ("FAILED" if bad else "ok"))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
