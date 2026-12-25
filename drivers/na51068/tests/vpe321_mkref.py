#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""
vpe321_mkref.py LOG TRACE OUT

Turns a vpe321_selftest probe run under qemu-bench (the guest's console
LOG, and the TRACE written by -d unimp -D TRACE with
-global nvt-engine.trace=on) into the reference file vpe321_test.c reads:
  R <probe parameters>     one insmod
  G <case> ret=.. col=..   kdrv_vpe321_get() of each job
  S <case> st=..           the job statuses
  L <hi> <lo>              each command of the list the engine ran
The probe marks each job list by writing its index to 0xFE2B0000, an
unmodelled address -d unimp logs.
"""
import re
import sys

log = open(sys.argv[1], errors='replace').read().replace('\r', '').split('\n')
runs = []
cur = None
pend = []
for line in log:
    if line.startswith('PROBE-END'):
        break
    m = re.match(r'RUN (.*)', line)
    if m:
        cur = {'args': m.group(1), 'cases': []}
        runs.append(cur)
        pend = []
        continue
    if cur is None:
        continue
    if line.startswith('G ret='):
        pend.append(line[2:].strip())
        continue
    m = re.match(r'C (\d+) (st=\S*|timeout)(.*)', line)
    if m:
        if any(c['i'] == int(m.group(1)) for c in cur['cases']):
            pend = []
            continue
        cur['cases'].append({'i': int(m.group(1)), 'G': pend, 'S': m.group(2) + m.group(3), 'L': []})
        pend = []
ri = -1
ci = None
for line in open(sys.argv[2], errors='replace'):
    m = re.search(r'offset 0x2b0000, value 0x([0-9a-f]+)', line)
    if m:
        v = int(m.group(1), 16)
        if v == 0:
            ri += 1
        ci = runs[ri]['cases'][v] if v < len(runs[ri]['cases']) else None
        continue
    m = re.match(r'nvt-vpe321: job \d+ ll ([0-9a-f]+) ([0-9a-f]+)', line)
    if m and ci is not None:
        ci['L'].append(m.group(1) + ' ' + m.group(2))
with open(sys.argv[3], 'w') as o:
    for r in runs:
        o.write('R %s\n' % r['args'])
        for c in r['cases']:
            for g in c['G']:
                o.write('G %d %s\n' % (c['i'], g))
            o.write('S %d %s\n' % (c['i'], c['S']))
            for x in c['L']:
                o.write('L %s\n' % x)
print(len(runs), [len(r['cases']) for r in runs])
