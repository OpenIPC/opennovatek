#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""Host side of the smoke tests' screen checks (qemu-bench).

    qemu-shots.py MONITOR LOG PREFIX PID [--stop-on TEXT] [--expect NAME ...]

While QEMU (PID) runs, watch its serial LOG for "=== shot NAME" lines and
take a screendump through its HMP MONITOR socket for each, as
PREFIX-NAME.ppm: of the lcd210 console (LCD210 through the TV encoder) for
names starting with "cvbs", of the first console (LCD310) otherwise.
After QEMU exits, check the shots this script knows and print one
PASS / FAIL line each; a NAME given with --expect that never came counts
as a failure. With --stop-on, QEMU (PID) is sent SIGTERM once TEXT is in
the LOG (a guest that cannot power off). Exit status: the number of
failures.

A guest line "=== qom PATH PROPERTY VALUE" is run as the HMP command
"qom-set PATH PROPERTY VALUE", once per line, in order: the guest's way
to have the host change a model at run time (hdmi_selftest: plugging
monitors in and out of qemu-bench's nvt-hdmi). A qom-set QEMU refuses
counts as a failure.

Known shots:
  cvbs  flcd200_selftest on NTSC: 720x480, plane 0's YUV422 video bars
        (black .. white); when the log has "=== cvbs gui" (flcd200 bars
        drew plane 1: a kernel with framebuffers), plane 1's ARGB1555
        bars (white .. black) over the top lines.
  cvbswb  wb_selftest: 720x480, LCD310's write-back of its 720p desktop
        (red, green, blue, white stripes) shown by LCD210; with "=== cvbs
        gui", only below plane 1's bars.
  cvbsiq  LCD210's brightness +60 (colour management) over the GUI bars
        (with "=== cvbs gui"): the black bar grey (~70), the white one
        white.
  cvbscursor  flcd200 cursor 100 100: LCD210's hardware cursor, a 16x16
        red square with a white border at (100, 100).
  hdcursor  flcd300 cursor 100 100: LCD310's hardware cursor, the same
        square on the first console.
  jpegview  jpgview_selftest: 1280x720, a decoded JPEG of four stripes
        (red, green, blue, white) shown 4x in the middle: its colours, the
        UV order through decoder, VPE and display.
"""
import os
import re
import socket
import sys
import time


def screendump(mon, ppm, device):
    if os.path.exists(ppm):
        os.unlink(ppm)
    c = socket.socket(socket.AF_UNIX)
    try:
        c.connect(mon)
        c.sendall(('screendump %s%s\n' % (ppm, ' ' + device if device else ''))
                  .encode())
        for _ in range(100):
            if os.path.exists(ppm) and ppm_complete(ppm):
                return True
            time.sleep(0.05)
    except OSError as e:
        print('qemu-shots: %s: %s' % (mon, e))
    finally:
        c.close()
    return False


def hmp(mon, line):
    """One HMP command; what QEMU answered (None: no monitor)."""
    c = socket.socket(socket.AF_UNIX)
    out = b''
    try:
        c.connect(mon)
        c.settimeout(5)
        c.sendall((line + '\n').encode())
        # the banner's prompt, the echo, the answer, the next prompt
        while out.count(b'(qemu)') < 2:
            d = c.recv(4096)
            if not d:
                break
            out += d
    except OSError as e:
        print('qemu-shots: %s: %s' % (mon, e))
        return None
    finally:
        c.close()
    return re.sub(r'\x1b\[[0-9;]*[A-Za-z]', '', out.decode('latin-1'))


def ppm_read(path):
    data = open(path, 'rb').read()
    parts = data.split(b'\n', 3)
    if len(parts) < 4 or parts[0] != b'P6':
        return None
    w, h = map(int, parts[1].split())
    px = parts[3]
    if len(px) < w * h * 3:
        return None
    return w, h, px


def ppm_complete(path):
    try:
        return ppm_read(path) is not None
    except (OSError, ValueError):
        return False


def near(p, q, tol):
    return all(abs(a - b) <= tol for a, b in zip(p, q))


BARS = [(255, 255, 255), (255, 255, 0), (0, 255, 255), (0, 255, 0),
        (255, 0, 255), (255, 0, 0), (0, 0, 255), (0, 0, 0)]


def check_cvbs(path, log):
    w, h, px = ppm_read(path)
    gui = '=== cvbs gui' in log

    def pix(x, y):
        o = (y * w + x) * 3
        return tuple(px[o:o + 3])
    fails = []
    if (w, h) != (720, 480):
        return ['size %dx%d, not 720x480 (NTSC)' % (w, h)]
    for i, want in enumerate(BARS):
        x = 45 + 90 * i
        got = pix(x, 120)
        if gui and not near(got, want, 8):
            fails.append('GUI bar %d at (%d, 120): %s, not %s' % (i, x, got, want))
        for y in (400,) if gui else (120, 400):
            got = pix(x, y)
            want = BARS[7 - i]
            if not near(got, want, 24):
                fails.append('video bar %d at (%d, %d): %s, not %s' % (i, x, y, got, want))
    return fails


def check_cvbswb(path, log):
    w, h, px = ppm_read(path)
    if (w, h) != (720, 480):
        return ['size %dx%d, not 720x480 (NTSC)' % (w, h)]
    fails = []
    want = [(255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 255)]
    # the stripes; with "=== cvbs gui", plane 1's bars over the top lines
    for y in (400,) if '=== cvbs gui' in log else (120, 400):
        for i in range(4):
            x = 90 + 180 * i
            o = (y * w + x) * 3
            got = tuple(px[o:o + 3])
            if not near(got, want[i], 24):
                fails.append('stripe %d at (%d, %d): %s, not %s' % (i, x, y, got, want[i]))
    return fails


def check_cvbsiq(path, log):
    w, h, px = ppm_read(path)
    if (w, h) != (720, 480):
        return ['size %dx%d, not 720x480 (NTSC)' % (w, h)]
    if '=== cvbs gui' not in log:
        return []                       # no GUI bars to look at
    fails = []
    for i, want, tol in ((7, (70, 70, 70), 10), (0, (255, 255, 255), 8)):
        o = (120 * w + 45 + 90 * i) * 3
        got = tuple(px[o:o + 3])
        if not near(got, want, tol):
            fails.append('bar %d at (%d, 120): %s, not %s' % (i, 45 + 90 * i, got, want))
    return fails


def check_cursor(path, log):
    w, h, px = ppm_read(path)

    def pix(x, y):
        o = (y * w + x) * 3
        return tuple(px[o:o + 3])
    fails = []
    for (x, y), want in (((108, 108), (255, 0, 0)), ((100, 100), (255, 255, 255)),
                         ((115, 108), (255, 255, 255))):
        if not near(pix(x, y), want, 12):
            fails.append('cursor at (%d, %d): %s, not %s' % (x, y, pix(x, y), want))
    return fails


def check_jpegview(path, log):
    w, h, px = ppm_read(path)
    if (w, h) != (1280, 720):
        return ['size %dx%d, not 1280x720' % (w, h)]
    fails = []
    want = [(255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 255)]
    for i in range(4):
        x, y = 448 + 128 * i, 360
        o = (y * w + x) * 3
        got = tuple(px[o:o + 3])
        if not near(got, want[i], 32):
            fails.append('stripe %d at (%d, %d): %s, not %s' % (i, x, y, got, want[i]))
    return fails


CHECKS = {'cvbs': check_cvbs, 'cvbswb': check_cvbswb, 'cvbsiq': check_cvbsiq,
          'cvbscursor': check_cursor, 'hdcursor': check_cursor,
          'jpegview': check_jpegview}


def alive(pid):
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        pass
    # exited but not yet reaped by the boot script (it waits after us): a zombie
    try:
        stat = open('/proc/%d/stat' % pid).read()
        return stat[stat.rindex(')') + 2] not in 'ZX'
    except (OSError, ValueError, IndexError):
        return True


def main():
    a = sys.argv[1:]
    if len(a) < 4:
        print(__doc__)
        return 2
    mon, log, prefix, pid = a[0], a[1], a[2], int(a[3])
    expect, stop, i = [], None, 4
    while i < len(a):          # --expect NAME... (more than once), --stop-on TEXT
        if a[i] == '--stop-on' and i + 1 < len(a):
            stop = a[i + 1]
            i += 2
            continue
        if a[i] == '--expect':
            i += 1
            while i < len(a) and not a[i].startswith('--'):
                expect.append(a[i])
                i += 1
            continue
        i += 1
    stopped = False
    taken = {}
    qoms = 0
    qom_fails = 0
    while True:
        running = alive(pid)
        try:
            text = open(log, 'rb').read().decode('latin-1')
        except OSError:
            text = ''
        # whole lines only: the guest may be half-way through writing one
        for name in re.findall(r'=== shot ([A-Za-z0-9_]+)\r?\n', text):
            if name in taken or not running:
                continue
            ppm = '%s-%s.ppm' % (prefix, name)
            ok = screendump(mon, ppm, 'lcd210' if name.startswith('cvbs') else None)
            taken[name] = ppm if ok else None
            print('qemu-shots: %s -> %s' % (name, ppm if ok else 'no screendump'))
        cmds = re.findall(r'=== qom (\S+) (\S+) (\S+)\r?\n', text)
        while running and qoms < len(cmds):
            path, prop, value = cmds[qoms]
            qoms += 1
            ans = hmp(mon, 'qom-set %s %s %s' % (path, prop, value))
            bad = ans is None or 'Error' in ans
            print('qemu-shots: qom-set %s %s %s%s' % (path, prop, value,
                  ': ' + (ans or 'no monitor').strip().splitlines()[-1]
                  if bad else ''))
            qom_fails += bad
        if not running:
            break
        if stop and stop in text and not stopped:
            time.sleep(1)
            os.kill(pid, 15)
            stopped = True
        time.sleep(0.2)
    fails = qom_fails
    if qom_fails:
        print('FAIL qom-set: %d refused' % qom_fails)
    for name in sorted(set(taken) | set(expect)):
        ppm = taken.get(name)
        if not ppm:
            print('FAIL shot %s: %s' % (name, 'no screendump' if name in taken else 'never shown'))
            fails += 1
            continue
        if name not in CHECKS:
            print('---- shot %s: %s (not checked)' % (name, ppm))
            continue
        bad = CHECKS[name](ppm, text)
        for b in bad:
            print('FAIL shot %s: %s' % (name, b))
        if not bad:
            print('PASS shot %s: %s' % (name, ppm))
        fails += 1 if bad else 0
    return fails


if __name__ == '__main__':
    sys.exit(main())
