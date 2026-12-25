#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Decode the H.264 / H.265 pictures venc_selftest / venc_e2e logged
(dump_bs=1, venc_bs_dump.h) with ffmpeg and compare each with the picture
it was coded from.

  venc_psnr.py [--min DB] LOG...

LOG is a kernel log or a serial console capture holding the "bs" lines
(dmesg | grep output is fine). Each stream (one encoder channel's pictures
in coding order) is put together, decoded, and every picture's luma and
chroma PSNR printed. A stream passes when ffmpeg decodes a picture for
each one logged and the worst luma PSNR is at least --min (30 dB). A
stream whose pictures are all filler NAL units (an engine model built
without x264 / x265) is reported and skipped.

Exit status: 0 all streams passed, 1 one failed, 2 nothing to check.
"""
import argparse
import math
import os
import re
import subprocess
import sys
import tempfile

HEAD = re.compile(r'(\w+): bs (\w+) pic (\d+) (H\.26[45]) (\w+) (\d+)x(\d+) len (\d+)')
DATA = re.compile(r'(\w+): bs (\w+) (\d+) @([0-9a-f]+) ([0-9a-f]+)')

# the regions of a source the encoder may overlay, left out of the PSNR:
# venc_selftest's OSD window and mask, which qemu-bench does not draw
SKIP = {'grad': [(16, 16, 48, 32), (100, 100, 161, 141)]}


def source(name, w, h, pic=0):
    """The Y plane of the named w x h picture, picture pic of its stream
    (its chroma is all 0x80)."""
    if name == 'move':      # venc_selftest's run_svc: a box moving 8 a picture
        y = bytearray(source('grad', w, h))
        for r in range(64, 96):
            o = r * w + 16 + 8 * pic
            y[o:o + 32] = bytes([235]) * 32
        return bytes(y)
    if name == 'grad':      # venc_selftest
        return bytes((i % w) * 255 // w // 2 + (i // w) * 255 // h // 2
                     for i in range(w * h))
    if name in ('grad_cw', 'grad_ccw'):
        # the gradient, h x w, coded a quarter turn clockwise / counter-
        # clockwise (venc_selftest's run_rotate)
        g = source('grad', h, w)
        if name == 'grad_cw':
            return bytes(g[(w - 1 - x) * h + y] for y in range(h) for x in range(w))
        return bytes(g[x * h + h - 1 - y] for y in range(h) for x in range(w))
    if name == 'diag':      # venc_e2e
        return bytes((x + y) & 0xFF for y in range(h) for x in range(w))
    if name == 'diag_sce':
        # venc_e2e's SCE source: the diagonal in qemu-bench's nvt-sce.h
        # stand-in (each line kept in ALIGN32(w) * 3 / 4 bytes, stand-in
        # byte i holding pixel ceil(i * w / n), pixel x read back from byte
        # x * n / w): the picture the encoder sees
        n = ((w + 31) & ~31) * 3 // 4
        return bytes((-(-(x * n // w) * w // n) + y) & 0xFF
                     for y in range(h) for x in range(w))
    raise KeyError(name)


def parse(paths):
    streams = {}
    for path in paths:
        with open(path, 'rb') as f:
            text = f.read().decode('latin-1')
        for line in text.splitlines():
            m = HEAD.search(line)
            if m:
                who, st, pic, codec, src, w, h, n = m.groups()
                s = streams.setdefault((who, st), {
                    'codec': codec, 'src': src, 'w': int(w), 'h': int(h),
                    'pics': {}})
                s['pics'][int(pic)] = {'len': int(n), 'data': {}}
                continue
            m = DATA.search(line)
            if m:
                who, st, pic, off, hx = m.groups()
                s = streams.get((who, st))
                if s and int(pic) in s['pics']:
                    s['pics'][int(pic)]['data'][int(off, 16)] = bytes.fromhex(hx)
    return streams


def nal_types(data, h265):
    types = []
    i = 0
    while True:
        i = data.find(b'\x00\x00\x01', i)
        if i < 0 or i + 3 >= len(data):
            return types
        b = data[i + 3]
        types.append((b >> 1) & 0x3F if h265 else b & 0x1F)
        i += 3


def psnr(a, b, skip, w):
    se = n = 0
    for i, (x, y) in enumerate(zip(a, b)):
        if skip:
            px, py = i % w, i // w
            if any(x0 <= px < x1 and y0 <= py < y1 for x0, y0, x1, y1 in skip):
                continue
        se += (x - y) * (x - y)
        n += 1
    return 99.0 if not se else 10 * math.log10(255 * 255 * n / se)


def check(key, s, mindb, tmp):
    name = '%s %s (%s)' % (key[0], key[1], s['codec'])
    h265 = s['codec'] == 'H.265'
    stream = b''
    coded = 0
    for pic in sorted(s['pics']):
        p = s['pics'][pic]
        data = b''.join(p['data'][o] for o in sorted(p['data']))
        if len(data) != p['len']:
            print('%s: picture %d: %d of %d bytes in the log' %
                  (name, pic, len(data), p['len']))
            return 1
        vcl = [t for t in nal_types(data, h265) if (t < 32 if h265 else t in (1, 5))]
        coded += bool(vcl)
        stream += data
    if not coded:
        print('%s: %d pictures, all filler: not coded (no x264 / x265?), skipped' %
              (name, len(s['pics'])))
        return 2
    if coded != len(s['pics']):
        print('%s: only %d of %d pictures have a slice' % (name, coded, len(s['pics'])))
        return 1
    w, h = s['w'], s['h']
    es = os.path.join(tmp, '%s-%s.%s' % (key[0], key[1], 'h265' if h265 else 'h264'))
    with open(es, 'wb') as f:
        f.write(stream)
    r = subprocess.run(['ffmpeg', '-v', 'error', '-f', 'hevc' if h265 else 'h264',
                        '-i', es, '-f', 'rawvideo', '-pix_fmt', 'yuv420p', '-'],
                       capture_output=True)
    fsz = w * h * 3 // 2
    frames = [r.stdout[i:i + fsz] for i in range(0, len(r.stdout) - fsz + 1, fsz)]
    err = r.stderr.decode(errors='replace').strip()
    c = bytes([0x80]) * (w * h // 4)
    worst = 99.0
    for i, f in enumerate(frames):
        y = source(s['src'], w, h, i)
        py = psnr(f[:w * h], y, SKIP.get(s['src']), w)
        pc = min(psnr(f[w * h:w * h * 5 // 4], c, None, w // 2),
                 psnr(f[w * h * 5 // 4:], c, None, w // 2))
        worst = min(worst, py)
        print('%s: picture %d: Y %.1f dB, chroma %.1f dB' % (name, i, py, pc))
    ok = len(frames) == len(s['pics']) and worst >= mindb and not r.returncode
    print('%s: %d bytes, %d/%d pictures decoded, worst Y %.1f dB (min %.1f): %s%s' %
          (name, len(stream), len(frames), len(s['pics']), worst, mindb,
           'PASS' if ok else 'FAIL', (' (ffmpeg: %s)' % err[:200]) if err else ''))
    return 0 if ok else 1


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('--min', type=float, default=30.0, help='worst luma PSNR, dB')
    ap.add_argument('logs', nargs='+')
    a = ap.parse_args()
    streams = parse(a.logs)
    if not streams:
        print('venc_psnr: no bitstreams in the log (dump_bs=1?)')
        return 2
    res = []
    with tempfile.TemporaryDirectory() as tmp:
        for key in sorted(streams):
            res.append(check(key, streams[key], a.min, tmp))
    if 1 in res:
        return 1
    return 0 if 0 in res else 2


if __name__ == '__main__':
    sys.exit(main())
