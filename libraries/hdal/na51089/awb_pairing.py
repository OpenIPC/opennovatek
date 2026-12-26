"""Has nvt_awb read the lens pairing before it asks whether this lens is the
paired one. awb_pairing.py <in.ko> <out.ko>"""
import struct, sys
src, out = sys.argv[1:]
# awb_flow_process(), r5 the lens, r7 .bss, r7+208 the pair's higher lens
OLD = [
    0xE59720D0,  # ldr r2, [r7, #208]
    0xE3550000,  # cmp r5, #0
    0xE0423005,  # sub r3, r2, r5
    0xE16F3F13,  # clz r3, r3
    0xE1A032A3,  # lsr r3, r3, #5
    0x03A03000,  # moveq r3, #0
    0xE3530000,  # cmp r3, #0
    0x0A000005,  # beq read
    0xE3A06000,  # mov r6, #0
    0xEA00004B,  # b out
    0xE2822001, 0xE3520005, 0x1AFFFFD5, 0xEAFFFFDC,  # another loop's end
    0xE1A00005,  # read: mov r0, r5
    0xEBFFFFFE,  # bl awb_flow_stitch_mode
]
NEW = [
    0xE1A00005,  # mov r0, r5
    0xEBFFFFFE,  # bl awb_flow_stitch_mode
    0xE59720D0,  # ldr r2, [r7, #208]
    0xE3550000,  # cmp r5, #0
    0x0A00000A,  # beq go on, after the old call
    0xE1520005,  # cmp r2, r5
    0x1A000008,  # bne go on
    0xE1A00000,  # nop
] + OLD[8:15] + [0xE1A00000]
CALL = b"awb_flow_stitch_mode"
b = bytearray(open(src, "rb").read())
shoff, = struct.unpack_from("<I", b, 32)
n, strndx = struct.unpack_from("<2H", b, 48)
sec = [struct.unpack_from("<10I", b, shoff + 40 * i) for i in range(n)]
def cstr(o): return bytes(b[o:b.index(0, o)])
by = {cstr(sec[strndx][4] + s[0]): s for s in sec}
text, rel, sym, strs = (by[k] for k in (b".text", b".rel.text", b".symtab", b".strtab"))
code = bytes(b[text[4]:text[4] + text[5]])
old = struct.pack("<16I", *OLD)
at = code.find(old)
if at < 0 or code.find(old, at + 1) >= 0:
    sys.exit("not the nvt_awb.ko this was written for")
calls = []
for o in range(rel[4], rel[4] + rel[5], 8):
    where, info = struct.unpack_from("<2I", b, o)
    if at <= where < at + len(old):
        name, = struct.unpack_from("<I", b, sym[4] + 16 * (info >> 8))
        calls.append((o, where - at, cstr(strs[4] + name)))
if [c[1:] for c in calls] != [(60, CALL)]:
    sys.exit("expected one call to awb_flow_stitch_mode, found %r" % calls)
struct.pack_into("<16I", b, text[4] + at, *NEW)
struct.pack_into("<I", b, calls[0][0], at + 4)
open(out, "wb").write(b)
print("awb_flow_process: pairing read first, at .text+0x%x" % at)
