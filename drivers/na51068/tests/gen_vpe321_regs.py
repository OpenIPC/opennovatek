#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0
"""
gen_vpe321_regs.py VPE321_DRV_KO VPE321_CFG_H > ../vpe321_drv/vpe321_regs.c

The VPE321 register fields, from the register-definition tables of the
vendor's vpe321_drv.ko (vpe321_*_reg_def: per field an index, offset,
width, lowest bit, limits and defaults; 44 bytes each) and the layout of
the register image (vpe321_cfg.h, the SDK's vpe321_drv_config.h): for each
field, the int of struct vpe321_cfg it takes. Needs ${CROSS_COMPILE}nm and
objcopy.
"""
import os
import re
import struct
import subprocess
import sys
import tempfile

ko, cfg_h = sys.argv[1], sys.argv[2]
cc = os.environ.get('CROSS_COMPILE', 'arm-linux-gnueabihf-')
with tempfile.TemporaryDirectory() as td:
    subprocess.check_call([cc + 'objcopy', '-O', 'binary', '--only-section=.data', ko, td + '/d'])
    data = open(td + '/d', 'rb').read()
syms = subprocess.check_output([cc + 'nm', '-S', ko]).decode().split('\n')
tabs = {}
for line in syms:
    t = line.split()
    if len(t) == 4 and t[2] in 'dD' and t[3].endswith('_reg_def'):
        off, size, name = int(t[0], 16), int(t[1], 16), t[3]
        n = name.replace('vpe321_', '').replace('_reg_def', '')
        ents = []
        for i in range(size // 44):
            e = struct.unpack_from('<IBxxxIIIii4i', data, off + i * 44)
            ents.append((e[0], e[2], e[4], e[3]))     # index, reg, lsb, width
        tabs[n] = ents
src=open(cfg_h).read()
src=re.sub(r'//[^\n]*','',src); src=re.sub(r'/\*.*?\*/','',src,flags=re.S)
structs={}
for m in re.finditer(r'struct\s+(\w+)\s*\{(.*?)\}\s*;',src,re.S):
    mem=[]
    for d in m.group(2).split(';'):
        d=' '.join(d.split())
        if not d: continue
        mm=re.match(r'(struct\s+\w+|unsigned int|long int|int|u8|u16|u32|s32|vpe321_\w+|vk_spinlock_t)\s+(\w+)((?:\[\w+\])*)$',d)
        if not mm: print('?',d,file=sys.stderr); continue
        dims=[int(x) if x.isdigit() else {'VPE321_LLCMD_NUM':85}.get(x,4) for x in re.findall(r'\[(\w+)\]',mm.group(3))]
        mem.append((mm.group(1),mm.group(2),dims))
    structs[m.group(1)]=mem
SZ={'int':4,'unsigned int':4,'long int':4,'u32':4,'s32':4,'u16':2,'u8':1}
def size_align(t):
    if t in SZ: return SZ[t],SZ[t]
    if t.startswith('vpe321_'): return 4,4
    if t=='struct vos_list_head': return 8,4
    n=t.split()[1]; off=0; al=1
    for ty,name,dims in structs[n]:
        s,a=size_align(ty); cnt=1
        for d in dims: cnt*=d
        off=(off+a-1)//a*a+s*cnt; al=max(al,a)
    return (off+al-1)//al*al,al
out=[]
def walk(t,base,path):
    if not t.startswith('struct') or t=='struct vos_list_head':
        out.append((base,path)); return
    n=t.split()[1]; off=0
    for ty,name,dims in structs[n]:
        s,a=size_align(ty); off=(off+a-1)//a*a
        cnt=1
        for d in dims: cnt*=d
        for i in range(cnt):
            idx=''; r=i
            for d in reversed(dims): idx='[%d]'%(r%d)+idx; r//=d
            walk(ty,base+off+i*s,path+'.'+name+idx)
        off+=s*cnt
walk('struct vpe321_cfg',0,'')
off={p[1:]: o for o, p in out}
def members(prefix):
    return [n for n in off if n.startswith(prefix)]
glo_ctl=[m.split('.')[1] for m in members('glo_ctl.')]
spec={
 'ctl_global':('glo','glo_ctl.',[x for x in glo_ctl if x not in ('early_terminate','fire','ll_fire','refr_h_flip','refr_v_flip','luma_msk_shrink_lv','src_type')]),
 'glo_size':('glo','glo_sz.',['src_width','src_height','refr_width','refr_height','refw_width','refw_height','proc_height','presca_merge_width','proc_y_start','refr_y_start','refw_y_start','md_win_width_num','md_win_y','md_win_y_num','tmnr_info_ynum','tmnr_info_yoft']),
 'ctl_pipe':('glo','pip_ctl.',None),
 'col_size':('col','col_sz[0].',None),
 'pal':('glo','palette[',None),
 'mrnr':('glo','mrnr.',None),
 'shp':('glo','sharpen.',None),
 'edge_smooth':('glo','edge_smooth.',None),
 'tmnr':('glo','tmnr.',None),
 'md':('glo','motion_detection.',None),
 'mask':('glo','mask.',None),
 'dma':('glo','dma.',None),
 'res_ctl':('res','res[0].res_ctl.',['sca_en','sca_bypass_en','sca_crop_en','tc_en',None,'des_drt','des_fast_mb','des_yuv420','des_duplicate','out_bg_sel']+['des_dp_%s[%d]'%(a,i) for a in ('scee_en','chrw','format') for i in range(3)]),
 'res_size':('res','res[0].res_size.',None),
 'sca':('res','res[0].res_sca.',None),
 'res_tc':('res','res[0].res_tc.',None),
 'res_sca_crop':('res','res[0].res_sca_crop.',None),
 'res_col_size':('rcol','res[0].res_col_size[0].',None),
}
md=['md_dxdy','md_tbg','md_win_size','md2_upd_type','md2_upd_on','md_time_period','md_tamper_type','md_scene_change_th','md_tamper_edg_tex','md_tamper_edg_th','md_tamper_avg_tex','md_tamper_avg_th']
lvf=['alpha','one_min_alpha','model_update','tb','sigma','tg','prune','lum_diff_th','tex_diff_th','tex_ratio_th','gm_md2_th','tex_th']
spec['md']=('glo','motion_detection.',md+['md_lv[%d].%s'%(k,f) for k in range(4) for f in lvf]+['md_lv[%d].init_weight'%k for k in range(4)])
base={'glo':0,'col':off['col_sz[0].proc_width'],'res':off['res[0].res_ctl.sca_en'],'rcol':off['res[0].res_col_size[0].sca_width']}
print('// SPDX-License-Identifier: GPL-2.0\n/*\n * VPE321 register fields: generated by tests/gen_vpe321_regs.py from the register\n * definition tables of the vendor vpe321_drv.ko (0.1.18): offset, lowest\n * bit, width, and the word of struct vpe321_cfg (relative to its block\n * instance) each field is taken from.\n */\n#include "vpe321_logic.h"\n')
skip_res=('res_sca','res_tc','res_sca_crop')
for t,(kind,pfx,names) in spec.items():
    fl=tabs[t]
    if names is None:
        if t=='sca': names=[m[len(pfx):] for m in members(pfx) if not m.endswith('sca_iq_en')]
        elif t=='res_ctl': pass
        else: names=[m[len(pfx):] for m in members(pfx)]
    names=names[:len(fl)]
    assert len(names)==len(fl),(t,len(names),len(fl))
    print('const struct vpe321_fld vpe321_%s_flds[%d] = {'%(t,len(fl)))
    for (i,reg,lsb,w),nm in zip(fl,names):
        src=-1 if nm is None else (off[pfx+nm]-base[kind])//4
        print('\t{ 0x%03x, %2d, %2d, %4d },\t/* %s */'%(reg,lsb,w,src,nm or '(none)'))
    print('};\n')
