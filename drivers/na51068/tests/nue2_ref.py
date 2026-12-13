#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
# NUE2's arithmetic for tools/nue2_run (NA51103's docs/ai.md "NUE2 on
# silicon"; NA51068 scales between rows first, --vfirst; kdrv_ai/README.md):
# gen makes a random NV12 picture, ref computes the three R, G, B planes
# nue2_run writes for it, cmp compares two outputs.
#   ref.py gen IW IH SEED OUT.yuv
#   ref.py ref IW IH OW OH IN.yuv OUT.rgb [--nv21] [--mean R,G,B] [--signed] [--vfirst]
#   ref.py cmp A B OW OH
import sys
import numpy as np

def gen(iw, ih, seed, out):
    r = np.random.default_rng(seed)
    r.integers(0, 256, iw * ih * 3 // 2, dtype=np.uint8).tofile(out)

def scale_axis(a, n_out, axis):
    n_in = a.shape[axis]
    step = ((n_in - 1) << 16) // (n_out - 1) if n_out > 1 else 0x10000
    o = np.arange(n_out, dtype=np.int64)
    p = o * step
    i0 = p >> 16
    i1 = np.minimum(i0 + 1, n_in - 1)
    w = (p & 0xFFFF) >> 8
    A = np.take(a, i0, axis=axis).astype(np.int64)
    B = np.take(a, i1, axis=axis).astype(np.int64)
    shp = [1, 1]
    shp[axis] = n_out
    w = w.reshape(shp)
    v = (A * (256 - w) + B * w + 128) >> 8
    s = A + B
    half = np.where(s & 1, (s >> 1) & ~1, s >> 1)
    return np.where(w == 128, half, v)

def ref(iw, ih, ow, oh, inp, out, nv21=False, mean=(0, 0, 0), signed=False, vfirst=False):
    d = np.fromfile(inp, dtype=np.uint8)
    y = d[: iw * ih].reshape(ih, iw).astype(np.int64)
    c = d[iw * ih : iw * ih * 3 // 2].reshape(ih // 2, iw // 2, 2).astype(np.int64)
    u, v = (c[..., 1], c[..., 0]) if nv21 else (c[..., 0], c[..., 1])
    u = np.repeat(np.repeat(u - 128, 2, 0), 2, 1)
    v = np.repeat(np.repeat(v - 128, 2, 0), 2, 1)
    R = np.clip(y + ((12 * u + 5733 * v + 2048) >> 12), 0, 255)
    G = np.clip(y + ((-1409 * u - 2938 * v + 2048) >> 12), 0, 255)
    B = np.clip(y + ((7259 * u - 26 * v + 2048) >> 12), 0, 255)
    res = []
    for k, P in enumerate((R, G, B)):
        if vfirst:  # NA51068: between rows first, then along each row
            P = scale_axis(scale_axis(P, oh, 0), ow, 1)
        else:       # NA51103: along each row first
            P = scale_axis(scale_axis(P, ow, 1), oh, 0)
        P = P - mean[k]
        P = np.clip(P, -128, 127) if signed else np.clip(P, 0, 255)
        res.append(P.astype(np.int8 if signed else np.uint8))
    np.concatenate([p.ravel() for p in res]).tofile(out)

def cmp(a, b, ow, oh):
    x = np.fromfile(a, dtype=np.uint8)
    z = np.fromfile(b, dtype=np.uint8)
    if x.size != z.size:
        print(f"size {x.size} vs {z.size}")
        return 1
    n = ow * oh
    bad = 0
    for k, name in enumerate("RGB"):
        p, q = x[k * n:(k + 1) * n].astype(int), z[k * n:(k + 1) * n].astype(int)
        dd = np.abs(p - q)
        nb = int((dd != 0).sum())
        bad += nb
        print(f"{name}: {nb} of {n} differ, max {int(dd.max())}")
    return 1 if bad else 0

if __name__ == "__main__":
    a = sys.argv
    if a[1] == "gen":
        gen(int(a[2]), int(a[3]), int(a[4]), a[5])
    elif a[1] == "ref":
        mean, nv21, sg, vf = (0, 0, 0), False, False, False
        rest = a[8:]
        i = 0
        while i < len(rest):
            if rest[i] == "--nv21": nv21 = True
            elif rest[i] == "--signed": sg = True
            elif rest[i] == "--vfirst": vf = True
            elif rest[i] == "--mean": mean = tuple(int(t) for t in rest[i + 1].split(",")); i += 1
            i += 1
        ref(*map(int, a[2:6]), a[6], a[7], nv21, mean, sg, vf)
    elif a[1] == "cmp":
        sys.exit(cmp(a[2], a[3], int(a[4]), int(a[5])))
