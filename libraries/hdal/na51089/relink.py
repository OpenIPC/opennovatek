"""Links dce_lut_sync.o into kdrv_videoprocess.ko and sends it the one call
that takes the 2D table's address. relink.py <ld> <in.ko> <fix.o> <out.ko>"""
import struct, subprocess, sys
ld, src, fix, out = sys.argv[1:]
# add r0, r4, #568; bl vos_cpu_get_phy_addr; mov r3, #1; str r3, [fp, #-456]
BEFORE = struct.pack("<I", 0xE2840F8E)
AFTER = struct.pack("<2I", 0xE3A03001, 0xE50B31C8)
OLD, NEW = b"vos_cpu_get_phy_addr", b"dce_2dlut_phy_addr"
subprocess.run([ld, "-r", "-o", out, src, fix], check=True)
b = bytearray(open(out, "rb").read())
shoff, = struct.unpack_from("<I", b, 32)
n, = struct.unpack_from("<H", b, 48)
sec = [struct.unpack_from("<10I", b, shoff + 40 * i) for i in range(n)]
names = sec[struct.unpack_from("<H", b, 50)[0]][4]
def cstr(o): return bytes(b[o:b.index(0, o)])
by = {cstr(names + s[0]): s for s in sec}
text, rel, sym, strs = (by[k] for k in (b".text", b".rel.text", b".symtab", b".strtab"))
idx = {}
for i in range(sym[5] // 16):
    name = cstr(strs[4] + struct.unpack_from("<I", b, sym[4] + 16 * i)[0])
    if name in (OLD, NEW): idx[name] = i
code = bytes(b[text[4]:text[4] + text[5]])
hits = []
for o in range(rel[4], rel[4] + rel[5], 8):
    at, info = struct.unpack_from("<2I", b, o)
    if info >> 8 == idx[OLD] and info & 255 in (28, 1) and code[at - 4:at] == BEFORE and code[at + 4:at + 12] == AFTER:
        hits.append((o, at, info & 255))
if len(hits) != 1:
    sys.exit("expected one call, found %d" % len(hits))
o, at, kind = hits[0]
struct.pack_into("<I", b, o + 4, idx[NEW] << 8 | kind)
open(out, "wb").write(b)
print("call at .text+0x%x now goes to dce_2dlut_phy_addr" % at)
