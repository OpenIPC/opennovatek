#!/usr/bin/env python3
"""Stage the NT9832x SDK's prebuilt HDAL/VOS kernel objects with a Kbuild
each, for linking into modules against another 4.9.118 build tree."""
import os, subprocess, sys, shutil
sdk, kdir, out = sys.argv[1:4]
code = os.path.join(sdk, 'code')
roots = ['vos/drivers', 'hdal/drivers/k_driver/source', 'hdal/drivers/k_flow/source']
here = os.path.dirname(os.path.abspath(__file__))
mods = []
for r in roots:
    for d, subs, files in os.walk(os.path.join(code, r)):
        if 'Makefile' not in files:
            continue
        if any(x in d for x in ('/rtos_na51000', '/mt_verify', '/vg_verify', '/sample')):
            continue
        # objects under this dir (any depth)?
        p = subprocess.run(['make', '-s', '-f', os.path.join(here, 'print.mk'), 'VDIR=' + d,
                            'obj=' + d, 'src=' + d, 'KDIR=' + kdir, 'KERNELDIR=' + kdir,
                            'NVT_PRJCFG_CFG=Linux', 'NVT_HDAL_DIR=' + os.path.join(code, 'hdal'),
                            'NVT_VOS_DIR=' + os.path.join(code, 'vos'),
                            'CONFIG_NVT_IVOT_PLAT_NA51068=y', 'print-objs'],
                           capture_output=True, text=True, cwd=here)
        objs = {}
        for l in p.stdout.splitlines():
            if l.startswith('OBJS '):
                f = l.split()
                objs[f[1]] = f[2:]
        if not objs:
            continue
        rel = os.path.relpath(d, code)
        kb = []
        ok = True
        for m, ol in objs.items():
            ol = [o for o in ol if o.endswith('.o')]
            if len(ol) == 1 and ol[0] == m + '.o':
                pass
            miss = [o for o in ol if not os.path.exists(os.path.join(d, o))]
            if miss or not ol:
                print('SKIP %s %s missing %s' % (rel, m, ' '.join(miss) or 'objs'))
                ok = False
                continue
            for o in ol:
                dst = os.path.join(out, rel, o)
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                shutil.copy2(os.path.join(d, o), dst)
            kb.append('obj-m += %s.o\n%s-objs := %s\n' % (m, m, ' '.join(ol)))
            mods.append((rel, m))
        if kb:
            os.makedirs(os.path.join(out, rel), exist_ok=True)
            open(os.path.join(out, rel, 'Kbuild'), 'w').write(''.join(kb))
dirs = sorted({r for r, m in mods})
open(os.path.join(out, 'Kbuild'), 'w').write(''.join('obj-m += %s/\n' % r for r in dirs))
for r, m in mods:
    print('MOD %s %s' % (r, m))
