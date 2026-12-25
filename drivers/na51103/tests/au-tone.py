#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""au-tone.py FILE RATE[/2] HZ: does FILE (s16le mono, what qemu-bench's
nvt-dai played: audio-out's <prefix>-dai<n>.raw) hold a HZ tone at RATE
samples a second? RATE/2: stereo frames (the HDMI port plays mono sound
left and right), every frame's halves equal, the left one judged. Its strongest frequency (Goertzel, 5 Hz steps up to
8 kHz, over the 100 ms after the leading silence) must be within 5 % of
HZ: an 8 kHz recording played at 48 kHz without conversion would show
6 x HZ. Exit 0 yes, 1 no."""
import math
import struct
import sys


def power(x, rate, f):
    w = 2 * math.pi * f / rate
    c = 2 * math.cos(w)
    s1 = s2 = 0.0
    for v in x:
        s1, s2 = v + c * s1 - s2, s1
    return s1 * s1 + s2 * s2 - c * s1 * s2


def main():
    path, rate, hz = sys.argv[1], sys.argv[2], float(sys.argv[3])
    ch = int(rate.split('/')[1]) if '/' in rate else 1
    rate = int(rate.split('/')[0])
    data = open(path, 'rb').read()
    x = struct.unpack('<%dh' % (len(data) // 2), data[:len(data) // 2 * 2])
    if ch == 2:
        x = x[:len(x) // 2 * 2]
        lr = sum(1 for i in range(0, len(x), 2) if x[i] != x[i + 1])
        if lr:
            print('au-tone: %s: %d stereo frames with left != right' % (path, lr))
            return 1
        x = x[0::2]
    first = next((i for i, v in enumerate(x) if v), len(x))
    x = x[first:first + rate // 10]
    if len(x) < rate // 50:
        print('au-tone: %s: %d samples of sound, too few' % (path, len(x)))
        return 1
    best = max(range(5, min(rate // 2, 8000), 5), key=lambda f: power(x, rate, f))
    ok = abs(best - hz) <= hz * 0.05
    print('au-tone: %s: %d samples at %d Hz, strongest %d Hz, want %g: %s'
          % (path, len(x), rate, best, hz, 'ok' if ok else 'FAIL'))
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
