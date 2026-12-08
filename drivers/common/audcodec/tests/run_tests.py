#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Compare the audcodec core with the host ffmpeg.

    run_tests.py [--work DIR] [--only g711,enc,dec,fuzz,build,speed]
                 [--arm-cc CC] [--a64-cc CC]

Needs ffmpeg/ffprobe in PATH and numpy. Builds actest (and actest-asan for
the fuzz part) with the Makefile next to this script; signals, streams and
logs go to DIR (default ./work). Prints one table per part.
"""
import argparse
import os
import re
import subprocess
import sys

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
SRC = os.path.dirname(HERE)
ACTEST = os.path.join(HERE, 'actest')
ACTEST_ASAN = os.path.join(HERE, 'actest-asan')
W = None


def run(cmd, check=True):
    p = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if check and p.returncode:
        sys.exit('failed: %s\n%s%s' % (' '.join(cmd), p.stdout, p.stderr))
    return p


def path(name):
    return os.path.join(W, name)


def save(name, x):
    np.asarray(np.clip(np.round(x), -32768, 32767), dtype='<i2').tofile(path(name))


def load(name):
    return np.fromfile(path(name), dtype='<i2').astype(np.float64)


# ---------------------------------------------------------------- signals
def signal(kind, rate, ch, secs=4.0):
    n = int(rate * secs)
    t = np.arange(n) / rate
    amp = 0.5 * 32768
    if kind == 'tone440':
        x = amp * np.sin(2 * np.pi * 440 * t)
    elif kind == 'tone1k':
        x = amp * np.sin(2 * np.pi * 1000 * t)
    elif kind == 'twotone':
        f2 = min(3000, rate * 0.35)
        x = 0.5 * amp * (np.sin(2 * np.pi * 440 * t) + np.sin(2 * np.pi * f2 * t))
    elif kind == 'sweep':
        f0, f1 = 50.0, rate * 0.45
        k = np.log(f1 / f0) / secs
        x = amp * np.sin(2 * np.pi * f0 * (np.exp(k * t) - 1) / k)
    elif kind == 'clicks':	# decaying bursts every 0.25 s: transients for short windows / TNS
        x = np.zeros(n)
        rng = np.random.default_rng(7)
        for s in range(int(0.1 * rate), n, int(0.25 * rate)):
            m = min(n - s, int(0.03 * rate))
            x[s:s + m] += 0.9 * 32768 * np.exp(-np.arange(m) / (0.004 * rate)) * rng.uniform(-1, 1, m)
        x += 0.1 * amp * np.sin(2 * np.pi * 700 * t)
    elif kind == 'noise':	# full-scale white noise, clipped
        x = np.random.default_rng(5).normal(0, 0.5, n).clip(-1, 1) * 32767
    elif kind == 'square':	# full-scale 100 Hz square wave
        x = np.where(np.sin(2 * np.pi * 100 * t) >= 0, 32767.0, -32768.0)
    else:
        raise ValueError(kind)
    if ch == 1:
        return x[:, None]
    # stereo: the right channel differs (phase and level), so IS / M/S may be used
    if kind.startswith('tone') or kind == 'twotone':
        y = 0.7 * np.roll(x, int(rate / 3000))
    else:
        y = 0.6 * x + 0.1 * np.roll(x, 37)
    return np.stack([x, y], axis=1)


def snr(ref, out):
    n = min(len(ref), len(out))
    ref, out = ref[:n], out[:n]
    e = np.sum((ref - out) ** 2)
    return 99.0 if e == 0 else 10 * np.log10(np.sum(ref ** 2) / e)


def aligned_snr(ref, out, ch, periodic=False, lo=0, hi=4096):
    """ref, out interleaved; the delay of out searched (periodic signals: the
    known AAC delay of 1024); skip the edges"""
    if periodic:
        lo, hi = 1024, 1025
    r = ref.reshape(-1, ch)[:, 0]
    o = out.reshape(-1, ch)[:, 0]
    n = len(r)
    seg = r[2048:n - 4096]
    best = None
    for d in range(lo, hi):
        p = o[2048 + d:2048 + d + len(seg)]
        if len(p) < len(seg):
            break
        c = np.dot(seg, p)
        if best is None or c > best[0]:
            best = (c, d)
    d = best[1]
    rr = ref.reshape(-1, ch)[2048:n - 4096]
    oo = out.reshape(-1, ch)[2048 + d:2048 + d + len(rr)]
    return d, snr(rr.ravel(), oo.ravel())


def ff_errors(f, fmt='aac'):
    a = run(['ffprobe', '-v', 'error', '-f', fmt, '-show_entries', 'stream=codec_name,profile', '-of', 'csv',
             '-i', f], check=False)
    b = run(['ffmpeg', '-v', 'error', '-f', fmt, '-i', f, '-f', 'null', '-'], check=False)
    return (a.stderr + b.stderr).strip(), a.stdout.strip()


def ff_decode(f, out):
    run(['ffmpeg', '-v', 'error', '-y', '-f', 'aac', '-i', f, '-f', 's16le', path(out)])
    return load(out)


def stats(text):
    m = dict(re.findall(r'(\w+(?:/\w+)?)=(\d+)', text))
    return m


# ---------------------------------------------------------------- G.711
def test_g711(log):
    out = ['## G.711 (8 kHz) vs ffmpeg pcm_alaw / pcm_mulaw']
    rate = 8000
    sigs = {
        'tone1k': signal('tone1k', rate, 1, 2)[:, 0],
        'sweep': signal('sweep', rate, 1, 2)[:, 0],
        'all-16-bit-values': np.arange(-32768, 32768, dtype=np.float64),
    }
    for law, fmt in (('a', 'alaw'), ('u', 'mulaw')):
        codes = np.arange(256, dtype=np.uint8)
        codes.tofile(path('codes.' + fmt))
        run([ACTEST, 'g711dec', law, path('codes.' + fmt), path('codes_our.s16')])
        run(['ffmpeg', '-v', 'error', '-y', '-f', fmt, '-ar', '8000', '-ac', '1', '-i', path('codes.' + fmt),
             '-f', 's16le', path('codes_ff.s16')])
        dd = np.sum(load('codes_our.s16') != load('codes_ff.s16'))
        out.append('%s decode of all 256 codes: %d differ from ffmpeg' % (fmt, dd))
        for name, x in sigs.items():
            save('g711_in.s16', x)
            run([ACTEST, 'g711enc', law, path('g711_in.s16'), path('g711_our.' + fmt)])
            run(['ffmpeg', '-v', 'error', '-y', '-f', 's16le', '-ar', '8000', '-ac', '1', '-i', path('g711_in.s16'),
                 '-f', fmt, path('g711_ff.' + fmt)])
            a = np.fromfile(path('g711_our.' + fmt), np.uint8)
            b = np.fromfile(path('g711_ff.' + fmt), np.uint8)
            diff = np.nonzero(a != b)[0]
            line = '%s encode %-18s %7d samples: %d bytes differ' % (fmt, name, len(a), len(diff))
            if len(diff):
                dec = np.fromfile(path('codes_our.s16'), '<i2').astype(np.int64)
                xs = x[diff].astype(np.int64)
                da, db = dec[a[diff]], dec[b[diff]]
                # distance of each input from the decision level between the two codes
                dist = np.abs(xs - (da + db) / 2.0)
                line += ('\n    inputs %d..%d (%d negative, %d positive); |our - ffmpeg| decoded: max %d; '
                         'input distance from the decision level between them: max %.1f' % (
                             xs.min(), xs.max(), np.sum(xs < 0), np.sum(xs >= 0), np.max(np.abs(da - db)),
                             dist.max()))
                if name == 'all-16-bit-values':
                    ea, eb = np.abs(x - dec[a]), np.abs(x - dec[b])
                    up = np.sum(np.abs(da) > np.abs(db))
                    line += ('\n    our code decodes farther from the input in %d cases, ffmpeg\'s in %d; '
                             'our code has the larger magnitude in %d of %d; max |x - decode|: ours %d, ffmpeg %d'
                             % (np.sum(ea > eb), np.sum(eb > ea), up, len(diff), ea.max(), eb.max()))
            out.append(line)
    log.write('\n'.join(out) + '\n\n')
    print('\n'.join(out))


# ---------------------------------------------------------------- AAC encoder
def test_enc(log):
    out = ['## AAC encode: ours -> ffmpeg decode (SNR vs input, aligned)',
           'sweeps: also the SNR of the part below 0.9 x the encoder cutoff (min(20 kHz, 3 kHz + bitrate per '
           'channel / 4)); the last column: our decoder vs ffmpeg on the same stream',
           '| rate | ch | signal | target kbit/s | actual kbit/s | delay | SNR dB | ffprobe/ffmpeg errors '
           '| ours vs ffmpeg decode dB |',
           '|---|---|---|---|---|---|---|---|---|']
    cases = []
    for rate, ch in ((8000, 1), (16000, 1), (48000, 1), (48000, 2)):
        for bpc in (16000, 32000, 64000):
            if bpc > 6 * rate:
                bpc = 6 * rate
            for sig in ('tone440', 'tone1k', 'twotone', 'sweep'):
                cases.append((rate, ch, sig, bpc * ch))
    # stress: full-scale noise and square waves at the lowest and highest bitrates
    for rate, ch in ((8000, 1), (44100, 2), (96000, 2)):
        for sig in ('noise', 'square'):
            for br in (1000 * ch, 6 * rate * ch):
                cases.append((rate, ch, sig, br))
    for rate, ch, sig, br in cases:
        x = signal(sig, rate, ch)
        save('enc_in.s16', x.ravel())
        r = run([ACTEST, 'aacenc', str(rate), str(ch), str(br), path('enc_in.s16'), path('enc.aac')])
        kbps = float(re.search(r'kbps ([\d.]+)', r.stdout).group(1))
        err, info = ff_errors(path('enc.aac'))
        y = ff_decode(path('enc.aac'), 'enc_ff.s16')
        d, s = aligned_snr(x.ravel(), y, ch, sig not in ('sweep', 'noise'))
        sn = '%.1f' % s
        if sig == 'sweep':
            cut = min(20000, 3000 + br // ch // 4, rate / 2)
            secs, f0, f1 = 4.0, 50.0, rate * 0.45
            tmax = np.log(min(0.9 * cut, f1) / f0) / (np.log(f1 / f0) / secs)
            nb = int(tmax * rate)
            xx = x[2048:nb]
            yy = y.reshape(-1, ch)[2048 + d:nb + d]
            sn += ' (%.1f below %.1f kHz)' % (snr(xx.ravel(), yy.ravel()), 0.9 * cut / 1000)
        # our decoder on our stream, against ffmpeg's decode
        run([ACTEST, 'aacdec', path('enc.aac'), path('enc_our.s16')])
        z = load('enc_our.s16')
        s2 = snr(y, z)
        out.append('| %d | %d | %s | %d | %.1f | %d | %s | %s | %.1f |' % (
            rate, ch, sig, br // 1000, kbps, d, sn, err or 'none', s2))
        print(out[-1])
    log.write('\n'.join(out) + '\n\n')


# ---------------------------------------------------------------- AAC decoder
def dec_case(x, rate, ch, coder, opts):
    save('dec_in.s16', x.ravel())
    cmd = ['ffmpeg', '-v', 'error', '-y', '-f', 's16le', '-ar', str(rate), '-ac', str(ch), '-i',
           path('dec_in.s16'), '-c:a', 'aac', '-aac_coder', coder]
    if '-b:a' not in opts:
        cmd += ['-b:a', str(min(64000, 3 * rate) * ch)]
    run(cmd + opts + ['-f', 'adts', path('dec.aac')])
    res = {'kbps': os.path.getsize(path('dec.aac')) * 8 / (len(x) / rate) / 1000}
    y = ff_decode(path('dec.aac'), 'dec_ff.s16')
    r = run([ACTEST, 'aacdec', path('dec.aac'), path('dec_our.s16')])
    z = load('dec_our.s16')
    res['stats'] = stats(r.stdout)
    res['errs'] = re.search(r'errors (\d+)', r.stdout).group(1)
    res['len_ok'] = len(y) == len(z)
    res['snr'] = snr(y, z)
    res['maxdiff'] = int(np.max(np.abs(y[:len(z)] - z[:len(y)]))) if len(y) and len(z) else -1
    res['power'] = np.sum(z ** 2) / max(np.sum(y ** 2), 1)
    res['z'] = z
    return res


def test_dec(log):
    out = ['## AAC decode: ffmpeg -c:a aac (ADTS) -> ours vs ffmpeg decode',
           'default = ffmpeg defaults (PNS/IS/TNS/MS on); no-PNS = -aac_pns 0 (PNS noise is random, '
           'so only the power can match)',
           '| rate | ch | signal | coder / options | kbit/s | default: ours vs ffmpeg dB, max diff, power ratio '
           '| no-PNS: ours vs ffmpeg dB, max diff | ours vs input dB (no-PNS stream) | tools in the default stream |',
           '|---|---|---|---|---|---|---|---|---|']
    cases = []
    for rate in (8000, 16000, 44100, 48000):
        for ch in (1, 2):
            for sig in ('tone1k', 'twotone', 'sweep', 'clicks'):
                for coder in ('twoloop', 'fast'):
                    cases.append((rate, ch, sig, coder, []))
    cases += [(48000, 2, 'twotone', 'twoloop', ['-aac_ms', '1']),
              (48000, 2, 'tone1k', 'twoloop', ['-aac_pce', '1']),
              (48000, 2, 'sweep', 'twoloop', ['-b:a', '256k']),
              (16000, 1, 'sweep', 'twoloop', ['-b:a', '16k']),
              (32000, 2, 'clicks', 'fast', []),
              (22050, 1, 'twotone', 'twoloop', []),
              (24000, 2, 'sweep', 'twoloop', []),
              (11025, 1, 'clicks', 'twoloop', []),
              (96000, 2, 'sweep', 'twoloop', [])]
    worst = 99.0
    for rate, ch, sig, coder, extra in cases:
        x = signal(sig, rate, ch)
        a = dec_case(x, rate, ch, coder, extra)
        b = dec_case(x, rate, ch, coder, extra + ['-aac_pns', '0'])
        worst = min(worst, b['snr'])
        d, s_in = aligned_snr(x.ravel(), b['z'], ch, sig.startswith('tone') or sig == 'twotone')
        tools = ','.join('%s=%s' % (k, v) for k, v in a['stats'].items() if k not in ('kbd',))
        for r in (a, b):
            if r['errs'] != '0' or not r['len_ok']:
                tools += ' ERRORS=%s len_ok=%s' % (r['errs'], r['len_ok'])
        out.append('| %d | %d | %s | %s%s | %.0f | %.1f, %d, %.4f | %.1f, %d | %.1f (%d) | %s |' % (
            rate, ch, sig, coder, ' ' + ' '.join(extra) if extra else '', a['kbps'], a['snr'], a['maxdiff'],
            a['power'], b['snr'], b['maxdiff'], s_in, d, tools))
        print(out[-1])
    out.append('worst no-PNS ours vs ffmpeg: %.1f dB' % worst)
    print(out[-1])
    # the same stream with a CRC (protection_absent 0) and as raw access units
    x = signal('clicks', 44100, 2)
    a = dec_case(x, 44100, 2, 'twoloop', ['-aac_pns', '0'])
    data = open(path('dec.aac'), 'rb').read()
    crc, raw, pos, nfr = bytearray(), bytearray(), 0, 0
    while pos + 7 <= len(data):
        fl = (data[pos + 3] & 3) << 11 | data[pos + 4] << 3 | data[pos + 5] >> 5
        h = bytearray(data[pos:pos + 7])
        h[1] &= 0xfe
        fl2 = fl + 2
        h[3] = (h[3] & 0xfc) | (fl2 >> 11)
        h[4] = (fl2 >> 3) & 0xff
        h[5] = (h[5] & 0x1f) | ((fl2 & 7) << 5)
        crc += h + b'\0\0' + data[pos + 7:pos + fl]
        raw += data[pos + 7:pos + fl]
        pos += fl
        nfr += 1
    open(path('dec_crc.aac'), 'wb').write(crc)
    open(path('dec_raw.bin'), 'wb').write(raw)
    r1 = run([ACTEST, 'aacdec', path('dec_crc.aac'), path('dec_crc.s16')]).stdout.split(' short')[0]
    r2 = run([ACTEST, 'aacdec', '-r', '44100', '2', path('dec_raw.bin'), path('dec_raw.s16')]).stdout.split(' short')[0]
    zc, zr = load('dec_crc.s16'), load('dec_raw.s16')
    out.append('ADTS with CRC (9-byte headers), %d frames: %s; identical to the plain ADTS decode: %s' % (
        nfr, r1, len(zc) == len(a['z']) and np.array_equal(zc, a['z'])))
    out.append('raw access units (headers stripped, -r 44100 2), %d frames: %s; identical: %s' % (
        nfr, r2, len(zr) == len(a['z']) and np.array_equal(zr, a['z'])))
    print('\n'.join(out[-2:]))
    # pulse_data: ffmpeg's encoder never writes it; actest-pulse moves amplitudes into pulses
    run(['make', '-C', HERE, 'actest-pulse'])
    out.append('pulse_data (actest-pulse: our encoder with pulses) -> ours vs ffmpeg decode, ffmpeg vs input:')
    for rate, ch, sig, br in ((48000, 2, 'twotone', 128000), (16000, 1, 'sweep', 48000), (8000, 1, 'tone1k', 24000)):
        x = signal(sig, rate, ch)
        save('pl_in.s16', x.ravel())
        run([os.path.join(HERE, 'actest-pulse'), 'aacenc', str(rate), str(ch), str(br), path('pl_in.s16'),
             path('pl.aac')])
        err, _ = ff_errors(path('pl.aac'))
        y = ff_decode(path('pl.aac'), 'pl_ff.s16')
        r = run([ACTEST, 'aacdec', path('pl.aac'), path('pl_our.s16')])
        z = load('pl_our.s16')
        d, s_in = aligned_snr(x.ravel(), y, ch, sig != 'sweep')
        out.append('    %d Hz %d ch %s: %s; ours vs ffmpeg %.1f dB, ffmpeg vs input %.1f dB, ffmpeg errors: %s' % (
            rate, ch, sig, ' '.join(t for t in r.stdout.split() if t.startswith('pulses')), snr(y, z), s_in,
            err or 'none'))
        print(out[-1])
    log.write('\n'.join(out) + '\n\n')


# ---------------------------------------------------------------- robustness
def test_fuzz(log):
    out = ['## Robustness (ASan/UBSan build, exact-size input copies)']
    run(['make', '-C', HERE, 'actest-asan'])
    out.append(run([ACTEST_ASAN, 'selftest']).stdout.strip())
    streams = []
    x = signal('clicks', 44100, 2)
    save('fz_in.s16', x.ravel())
    run(['ffmpeg', '-v', 'error', '-y', '-f', 's16le', '-ar', '44100', '-ac', '2', '-i', path('fz_in.s16'),
         '-c:a', 'aac', '-b:a', '96k', '-f', 'adts', path('fz1.aac')])
    streams.append('fz1.aac')
    x = signal('sweep', 16000, 1)
    save('fz_in.s16', x.ravel())
    run(['ffmpeg', '-v', 'error', '-y', '-f', 's16le', '-ar', '16000', '-ac', '1', '-i', path('fz_in.s16'),
         '-c:a', 'aac', '-b:a', '24k', '-f', 'adts', path('fz2.aac')])
    streams.append('fz2.aac')
    x = signal('twotone', 48000, 2)
    save('fz_in.s16', x.ravel())
    run([ACTEST, 'aacenc', '48000', '2', '128000', path('fz_in.s16'), path('fz3.aac')])
    streams.append('fz3.aac')
    for s in streams:
        r = run([ACTEST_ASAN, 'fuzz', path(s), '3000'], check=False)
        out.append('%s: exit %d %s %s' % (s, r.returncode, r.stdout.strip(), r.stderr.strip()[-2000:]))
        r = run([ACTEST_ASAN, 'aacdec', path(s), path('fz_dec.s16')], check=False)
        out.append('%s: clean decode under ASan: exit %d %s' % (s, r.returncode, r.stdout.strip()))
    # random bytes
    np.random.default_rng(3).integers(0, 256, 200000, dtype=np.uint8).tofile(path('fz_rand.bin'))
    r = run([ACTEST_ASAN, 'aacdec', path('fz_rand.bin'), path('fz_dec.s16')], check=False)
    out.append('random bytes: exit %d %s %s' % (r.returncode, r.stdout.strip(), r.stderr.strip()[-500:]))
    r = run([ACTEST_ASAN, 'aacdec', '-r', '48000', '2', path('fz_rand.bin'), path('fz_dec.s16')], check=False)
    out.append('random bytes as one raw AU: exit %d %s %s' % (r.returncode, r.stdout.strip(),
                                                              r.stderr.strip()[-500:]))
    log.write('\n'.join(out) + '\n\n')
    print('\n'.join(out))


# ---------------------------------------------------------------- build check
FLOAT_RE = re.compile(r'\b(v(add|sub|mul|div|mla|mls|cvt|mov|ldr|str|cmp|abs|neg|sqrt)\.f(32|64)|'
                      r'vcvt|vmrs|vmsr|fadd|fsub|fmul|fdiv|fmadd|fmov\s+[sd]\d|fcvt|scvtf|ucvtf|'
                      r'ldr\s+[sdq]\d|str\s+[sdq]\d|__aeabi_[fdi]?[fd]|__(add|sub|mul|div|fix|float|extend|trunc)'
                      r'[sdt]f|__aeabi_[fd])')


def test_build(log, arm_cc, a64_cc):
    out = ['## Cross builds: -O2 -Wall -Wextra -Werror, float-free check (objdump)']
    srcs = sorted(f for f in os.listdir(SRC) if f.endswith('.c'))
    for name, cc, flags, od in (
            ('ARMv7 soft-float', arm_cc, ['-march=armv7-a', '-mfloat-abi=soft', '-mfpu=vfpv3-d16'], 'objdump'),
            ('AArch64 general-regs-only', a64_cc, ['-mgeneral-regs-only'], 'objdump'),
            ('x86_64 host', 'gcc', [], 'objdump')):
        if not cc or not os.path.exists(cc.split()[0]) and cc != 'gcc':
            out.append('%s: compiler not found (%s)' % (name, cc))
            continue
        objdump = cc[:-3] + od if cc.endswith('gcc') and cc != 'gcc' else 'objdump'
        bad, warn, sizes = [], [], []
        for s in srcs:
            obj = path(s.replace('.c', '.%s.o' % name.split()[0]))
            r = run([cc, '-std=gnu11', '-O2', '-Wall', '-Wextra', '-Werror', '-ffreestanding'] + flags +
                    ['-c', os.path.join(SRC, s), '-o', obj], check=False)
            if r.returncode:
                warn.append('%s: %s' % (s, r.stderr.strip()))
                continue
            d = run([objdump, '-d', '-r', obj]).stdout
            hits = [ln for ln in d.splitlines() if FLOAT_RE.search(ln)]
            if name.startswith('x86'):
                hits = [ln for ln in hits if re.search(r'__\w+[sd]f\d|cvtsi2s|mulsd|mulss|addsd', ln)]
            bad += ['%s: %s' % (s, h.strip()) for h in hits[:5]]
            sz = run(['size', obj]).stdout.splitlines()[-1].split()
            sizes.append('%s text %s data %s' % (s, sz[0], sz[1]))
        out.append('%s (%s): %d files, compile errors: %s, float instructions/helpers: %s' % (
            name, os.path.basename(cc), len(srcs), warn or 'none', bad or 'none'))
        out.append('    ' + '; '.join(sizes))
        if not name.startswith('x86'):
            out.append('    deepest stack per API call: ' + stack_depth(cc, flags, srcs))
        # control: the same check flags a float multiply
        open(path('flt.c'), 'w').write('float f(float a, float b) { return a * b; }\n')
        fl = [f for f in flags if f != '-mfloat-abi=soft' and f != '-mgeneral-regs-only']
        if name.startswith('ARM'):
            fl += ['-mfloat-abi=hard']
        run([cc, '-O2', '-c', path('flt.c'), '-o', path('flt.o')] + fl)
        hits = [ln for ln in run([objdump, '-d', path('flt.o')]).stdout.splitlines() if FLOAT_RE.search(ln)]
        if not name.startswith('x86'):
            out.append('    control (float a * b, FPU allowed): the check finds %s' % (
                ' '.join(hits[0].split('\t')[2:]).strip() if hits else 'NOTHING (check broken)'))
    log.write('\n'.join(out) + '\n\n')
    print('\n'.join(out))


def stack_depth(cc, flags, srcs):
    """the deepest call chain of each API function, from gcc -fcallgraph-info=su"""
    frame, calls = {}, {}
    for s in srcs:
        obj = path(s.replace('.c', '.cg.o'))
        run([cc, '-std=gnu11', '-O2', '-ffreestanding', '-fcallgraph-info=su'] + flags +
            ['-c', os.path.join(SRC, s), '-o', obj])
        ci = open(obj[:-2] + '.ci').read()
        for t, lab in re.findall(r'node: \{ title: "([^"]+)" label: "([^"]+)"', ci):
            m = re.search(r'\\n(\d+) bytes', lab)
            if m:
                frame[t.split(':')[-1]] = int(m.group(1))
        for a, b in re.findall(r'edge: \{ sourcename: "([^"]+)" targetname: "([^"]+)"', ci):
            calls.setdefault(a.split(':')[-1], set()).add(b.split(':')[-1])

    def depth(f, seen=()):
        if f in seen:
            return 0
        return frame.get(f, 0) + max([depth(c, seen + (f,)) for c in calls.get(f, ())] or [0])
    api = ['ac_g711_encode', 'ac_g711_decode', 'ac_aacenc_init', 'ac_aacenc_frame', 'ac_aacdec_init',
           'ac_aacdec_frame']
    return ', '.join('%s %d' % (f, depth(f)) for f in api) + ' bytes (+ memset/memcpy/__aeabi_uidiv)'


def test_speed(log):
    r = run([ACTEST, 'speed'])
    log.write('## Speed (host)\n' + r.stdout + '\n')
    print(r.stdout)


def main():
    global W
    ap = argparse.ArgumentParser()
    ap.add_argument('--work', default='work')
    ap.add_argument('--only', default='g711,enc,dec,fuzz,build,speed')
    ap.add_argument('--arm-cc', default=os.environ.get('ARM_CC', 'arm-linux-gnueabihf-gcc'))
    ap.add_argument('--a64-cc', default=os.environ.get('A64_CC', 'aarch64-linux-gnu-gcc'))
    a = ap.parse_args()
    W = os.path.abspath(a.work)
    os.makedirs(W, exist_ok=True)
    run(['make', '-C', HERE, 'actest'])
    parts = a.only.split(',')
    with open(os.path.join(W, 'results.md'), 'w') as log:
        log.write(run(['ffmpeg', '-version']).stdout.splitlines()[0] + '\n\n')
        if 'g711' in parts:
            test_g711(log)
        if 'enc' in parts:
            test_enc(log)
        if 'dec' in parts:
            test_dec(log)
        if 'fuzz' in parts:
            test_fuzz(log)
        if 'build' in parts:
            test_build(log, a.arm_cc, a.a64_cc)
        if 'speed' in parts:
            test_speed(log)


if __name__ == '__main__':
    main()
