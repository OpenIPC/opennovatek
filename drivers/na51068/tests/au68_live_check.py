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
S silence, O anything else (edges). Two mixed windows in a row anywhere
fail the check.

    au68_live_check.py FILE RATE

Exit status 0 when the sequence is there, 1 when not, 2 on a bad file.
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


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    path, rate = sys.argv[1], int(sys.argv[2])
    try:
        data = open(path, "rb").read()
    except OSError as e:
        print("au68_live_check: %s" % e)
        return 2
    pcm = struct.unpack("<%dh" % (len(data) // 2), data[:len(data) // 2 * 2])
    c = classes(pcm, rate)
    runs = re.findall(r"((.)\2*)", c)
    print("au68_live_check: %s: %d samples, %d windows: %s" %
          (path, len(pcm), len(c), " ".join("%s%d" % (r[1], len(r[0])) for r in runs if r[1] != "S" or len(r[0]) < 50)))
    ok = True
    if "MM" in c:
        print("au68_live_check: 1500 Hz and 1 kHz mixed")
        ok = False
    m = re.search(r"L{10,}[^LT]{0,6}T{5,}[^LT]{0,8}L{10,}[^LT]{0,6}S{5,}", c)
    if not m:
        print("au68_live_check: no live sound -> writer -> live sound -> silence")
        ok = False
    else:
        seq = re.findall(r"((.)\2*)", m.group(0))
        print("au68_live_check: found %s" % " ".join("%s%d" % (r[1], len(r[0])) for r in seq))
    print("au68_live_check: %s" % ("ok" if ok else "FAILED"))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
