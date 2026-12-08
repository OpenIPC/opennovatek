#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
# Writes h26xdec_data.h for h26xdec_test.c: small H.264 streams made with
# ffmpeg/libx264 from its test source, one access unit per array:
#   bp  176x144 Baseline, CAVLC, 6 frames, 1 reference, IDR then P
#   hp  64x72 High, CABAC, 8x8 transform, 6 frames, 3 references (cropped
#       from 64x80 coded)
#   b   176x144 Main with 2 B-frames
#   hevc    176x144 H.265 Main (libx265), 6 frames, IDR then P, 2 references
#   hevcb   176x144 H.265 Main with B-frames (b-pyramid), 6 frames
# and, for h26xdec_selftest (the qemu run), ffmpeg's decode of bp and b
# (display order) as FNV-1a
# hashes per frame of the Y plane and of the interleaved chroma plane (rows
# of the picture width, the pairs V then U: NA51103's and NA51068's YUV420 is
# NV21, the NT9832x SDK's vendor_common.h), the layout the decoder writes.
# h26xdec_more.h, for h26xdec_selftest only: 176x144, 8 frames each, the
# pictures in display order (FNV-1a as above), streams that exercise what
# the decoder model checks of the register image (qemu-bench's
# nvt-h26xdec-check.c):
#   hpm   H.264 High, CABAC, 8x8, 3 references with list reordering, two
#         slices a picture, the JVT matrices (PPS lists all left to
#         fall-back rule A)
#   bpyr  H.264 High, B-pyramid (B references, MMCO, reordering),
#         weighted P prediction, POC type 0, explicit PPS scaling lists
#         (two left to fall-back)
#   hsl   H.265, B-pyramid, 3 references, weighted prediction, two slices
#         a picture, the default scaling lists
#   hcra  H.265 in GOPs of 4 (an IDR, then CRAs), explicit SPS scaling
#         lists (some predicted from others, DC values)
# Run: python3 -I gen_h26xdec_data.py [data|more]  (needs ffmpeg with
# libx264 and libx265; both files without an argument). rehash: only the
# hashes again, from the access units already in both files (ffmpeg's
# decoders alone; the streams stay as they are).
import os
import subprocess
import sys
import tempfile

STREAMS = [
    ('bp', '176x144', ['-profile:v', 'baseline', '-x264-params',
                       'keyint=100:ref=1:bframes=0']),
    ('hp', '64x72', ['-profile:v', 'high', '-x264-params',
                     'keyint=100:ref=3:bframes=0:8x8dct=1:cabac=1']),
    ('b', '176x144', ['-profile:v', 'main', '-x264-params',
                      'keyint=100:ref=2:bframes=2:b-pyramid=0:b-adapt=0']),
]


HEVC = [
    ('hevc', '176x144', ['-x265-params',
                         'keyint=100:bframes=0:ref=2:log-level=error']),
    ('hevcb', '176x144', ['-x265-params',
                          'keyint=100:bframes=2:b-adapt=0:b-pyramid=1:ref=3:log-level=error']),
]


MORE = [
    ('hpm', False, ['-profile:v', 'high', '-x264-params',
                    'keyint=100:ref=3:bframes=0:8x8dct=1:cabac=1:cqm=jvt:'
                    'slices=2']),
    ('bpyr', False, ['-profile:v', 'high', '-x264-params',
                     'keyint=100:ref=3:bframes=3:b-pyramid=normal:b-adapt=0:'
                     'weightp=2:cqmfile=%(dir)s/x264.cqm']),
    ('hsl', True, ['-x265-params',
                   'keyint=100:bframes=3:b-adapt=0:b-pyramid=1:ref=3:'
                   'scaling-list=default:slices=2:log-level=error']),
    ('hcra', True, ['-x265-params',
                    'keyint=4:min-keyint=4:open-gop=1:bframes=2:b-adapt=0:'
                    'ref=2:scaling-list=%(dir)s/x265.sl:log-level=error']),
]


def scaling_files(d):
    """A cqm file for x264 (four lists; the chroma ones left out) and a
    scaling list file for x265 (every list, DC values)."""
    def mat(n, base, step):
        return ','.join(str(min(255, base + (i * step) // n))
                        for i in range(n))
    with open(os.path.join(d, 'x264.cqm'), 'w') as f:
        f.write('INTRA4X4_LUMA =\n%s\nINTER4X4_LUMA =\n%s\n'
                'INTRA8X8_LUMA =\n%s\nINTER8X8_LUMA =\n%s\n' %
                (mat(16, 6, 24), mat(16, 10, 20), mat(64, 8, 40),
                 mat(64, 12, 30)))
    out = []
    for size, n in (('4X4', 16), ('8X8', 64), ('16X16', 64), ('32X32', 64)):
        for pm in ('INTRA', 'INTER'):
            for c in (('LUMA',) if size == '32X32' else
                      ('LUMA', 'CHROMAU', 'CHROMAV')):
                b = (7 if pm == 'INTRA' else 11) + \
                    (3 if c != 'LUMA' else 0) + len(size)
                out.append('%s%s_%s =\n%s' % (pm, size, c, mat(n, b, 30)))
                if size in ('16X16', '32X32'):
                    out.append('%s%s_%s_DC =\n%d' % (pm, size, c, b + 1))
    with open(os.path.join(d, 'x265.sl'), 'w') as f:
        f.write('\n'.join(out) + '\n')


def encode(size, opts, hevc=False, frames=6):
    cmd = ['ffmpeg', '-v', 'error', '-f', 'lavfi', '-i',
           'testsrc=size=%s:rate=25' % size, '-frames:v', str(frames),
           '-pix_fmt', 'yuv420p', '-c:v', 'libx265' if hevc else 'libx264'] + opts + \
          (['-f', 'hevc', '-'] if hevc else
           ['-bsf:v', 'h264_mp4toannexb', '-f', 'h264', '-'])
    return subprocess.run(cmd, check=True, capture_output=True).stdout


def access_units_hevc(bs):
    starts, i = [], 0
    while True:
        i = bs.find(b'\x00\x00\x01', i)
        if i < 0:
            break
        s = i - 1 if i > 0 and bs[i - 1] == 0 else i
        t = (bs[i + 3] >> 1) & 0x3f
        first = bs[i + 5] & 0x80 if i + 5 < len(bs) else 0
        starts.append((s, t, first))
        i += 3
    aus, cur, seen = [], None, False
    for s, t, first in starts:
        new = (t in (32, 33, 34, 35, 39) and seen) or (t < 32 and first and seen)
        if new or cur is None:
            if cur is not None:
                aus.append(cur)
            cur, seen = s, False
        if t < 32:
            seen = True
    aus.append(cur)
    return [bs[a:b] for a, b in zip(aus, aus[1:] + [len(bs)])]


def access_units(bs):
    """Split at each access unit: a new AU starts at SPS/PPS/AUD/SEI or a
    slice with first_mb_in_slice 0 (first bit of the payload set)."""
    starts, i = [], 0
    while True:
        i = bs.find(b'\x00\x00\x01', i)
        if i < 0:
            break
        s = i - 1 if i > 0 and bs[i - 1] == 0 else i
        starts.append((s, bs[i + 3] & 0x1f, bs[i + 4] if i + 4 < len(bs) else 0))
        i += 3
    aus, cur, seen_slice = [], None, False
    for s, t, b in starts:
        new = False
        if t in (6, 7, 8, 9) and seen_slice:
            new = True
        if t in (1, 5) and (b & 0x80) and seen_slice:
            new = True
        if new or cur is None:
            if cur is not None:
                aus.append(cur)
            cur, seen_slice = s, False
        if t in (1, 5):
            seen_slice = True
    aus.append(cur)
    return [bs[a:b] for a, b in zip(aus, aus[1:] + [len(bs)])]


def fnv(data, h=0x811c9dc5):
    for c in data:
        h = ((h ^ c) * 0x01000193) & 0xffffffff
    return h


def decode_hashes(bs, w, h, fmt='h264'):
    raw = subprocess.run(['ffmpeg', '-v', 'error', '-f', fmt, '-i', '-',
                          '-f', 'rawvideo', '-pix_fmt', 'yuv420p', '-'],
                         input=bs, check=True, capture_output=True).stdout
    fs = w * h * 3 // 2
    ys, uvs = [], []
    for f in range(len(raw) // fs):
        fr = raw[f * fs:(f + 1) * fs]
        y, u, v = fr[:w * h], fr[w * h:w * h * 5 // 4], fr[w * h * 5 // 4:]
        uv = bytearray()
        for i in range(len(u)):
            uv += bytes((v[i], u[i]))     # NV21
        ys.append(fnv(y))
        uvs.append(fnv(uv))
    return ys, uvs


def array(out, name, aus):
    for n, au in enumerate(aus):
        out.append('static const unsigned char %s_au%d[] = {' % (name, n))
        for i in range(0, len(au), 16):
            out.append('\t' + ', '.join('0x%02x' % c for c in au[i:i + 16]) + ',')
        out.append('};')
    out.append('static const unsigned char *const %s_aus[] = { %s };' %
               (name, ', '.join('%s_au%d' % (name, n) for n in range(len(aus)))))
    out.append('static const unsigned int %s_lens[] = { %s };' %
               (name, ', '.join('sizeof(%s_au%d)' % (name, n) for n in range(len(aus)))))
    out.append('#define %s_N %d' % (name.upper(), len(aus)))


def data():
    out = ['/* generated by gen_h26xdec_data.py: do not edit */']
    for name, size, opts in STREAMS:
        bs = encode(size, opts)
        aus = access_units(bs)
        if name in ('bp', 'b'):
            # display order
            ys, uvs = decode_hashes(bs, 176, 144)
            out.append('static const unsigned int %s_y_fnv[] = { %s };' %
                       (name, ', '.join('0x%08x' % x for x in ys)))
            out.append('static const unsigned int %s_uv_fnv[] = { %s };' %
                       (name, ', '.join('0x%08x' % x for x in uvs)))
        for n, au in enumerate(aus):
            out.append('static const unsigned char %s_au%d[] = {' % (name, n))
            for i in range(0, len(au), 16):
                out.append('\t' + ', '.join('0x%02x' % c for c in au[i:i + 16]) + ',')
            out.append('};')
        out.append('static const unsigned char *const %s_aus[] = { %s };' %
                   (name, ', '.join('%s_au%d' % (name, n) for n in range(len(aus)))))
        out.append('static const unsigned int %s_lens[] = { %s };' %
                   (name, ', '.join('sizeof(%s_au%d)' % (name, n) for n in range(len(aus)))))
        out.append('#define %s_N %d' % (name.upper(), len(aus)))
    for name, size, opts in HEVC:
        bs = encode(size, opts, True)
        aus = access_units_hevc(bs)
        ys, uvs = decode_hashes(bs, 176, 144, 'hevc')
        out.append('static const unsigned int %s_y_fnv[] = { %s };' %
                   (name, ', '.join('0x%08x' % x for x in ys)))
        out.append('static const unsigned int %s_uv_fnv[] = { %s };' %
                   (name, ', '.join('0x%08x' % x for x in uvs)))
        for n, au in enumerate(aus):
            out.append('static const unsigned char %s_au%d[] = {' % (name, n))
            for i in range(0, len(au), 16):
                out.append('\t' + ', '.join('0x%02x' % c for c in au[i:i + 16]) + ',')
            out.append('};')
        out.append('static const unsigned char *const %s_aus[] = { %s };' %
                   (name, ', '.join('%s_au%d' % (name, n) for n in range(len(aus)))))
        out.append('static const unsigned int %s_lens[] = { %s };' %
                   (name, ', '.join('sizeof(%s_au%d)' % (name, n) for n in range(len(aus)))))
        out.append('#define %s_N %d' % (name.upper(), len(aus)))
    open('h26xdec_data.h', 'w').write('\n'.join(out) + '\n')
    print('wrote h26xdec_data.h', file=sys.stderr)


def more():
    out = ['/* generated by gen_h26xdec_data.py: do not edit */']
    with tempfile.TemporaryDirectory() as d:
        scaling_files(d)
        for name, hevc, opts in MORE:
            opts = [o % {'dir': d} for o in opts]
            bs = encode('176x144', opts, hevc, 8)
            aus = access_units_hevc(bs) if hevc else access_units(bs)
            ys, uvs = decode_hashes(bs, 176, 144, 'hevc' if hevc else 'h264')
            out.append('static const unsigned int %s_y_fnv[] = { %s };' %
                       (name, ', '.join('0x%08x' % x for x in ys)))
            out.append('static const unsigned int %s_uv_fnv[] = { %s };' %
                       (name, ', '.join('0x%08x' % x for x in uvs)))
            array(out, name, aus)
    open('h26xdec_more.h', 'w').write('\n'.join(out) + '\n')
    print('wrote h26xdec_more.h', file=sys.stderr)


def rehash(path):
    """the _y_fnv / _uv_fnv lines of a generated file, from its own access
    units; the Y hashes must come out as they were"""
    import re
    text = open(path).read()
    for name in re.findall(r'static const unsigned int (\w+)_y_fnv\[\]', text):
        aus = re.findall(r'static const unsigned char %s_au\d+\[\] = \{(.*?)\};' % name,
                         text, re.S)
        bs = b''.join(bytes(int(v, 16) for v in re.findall(r'0x([0-9a-f]{2})', a))
                      for a in aus)
        hevc = b'\x00\x00\x01\x40\x01' in bs[:64]          # a VPS first
        ys, uvs = decode_hashes(bs, 176, 144, 'hevc' if hevc else 'h264')
        line = 'static const unsigned int %s_y_fnv[] = { %s };' % (
            name, ', '.join('0x%08x' % x for x in ys))
        if line not in text:
            sys.exit('%s: %s: the Y hashes differ, not rewritten' % (path, name))
        text = re.sub(r'static const unsigned int %s_uv_fnv\[\] = \{[^}]*\};' % name,
                      'static const unsigned int %s_uv_fnv[] = { %s };' % (
                          name, ', '.join('0x%08x' % x for x in uvs)), text)
    open(path, 'w').write(text)
    print('rehashed', path, file=sys.stderr)


if __name__ == '__main__':
    what = sys.argv[1:] or ['data', 'more']
    if 'rehash' in what:
        rehash('h26xdec_data.h')
        rehash('h26xdec_more.h')
        sys.exit(0)
    if 'data' in what:
        data()
    if 'more' in what:
        more()
