# mtprealloc7601Usta -> open_mtprealloc7601Usta.ko

Preallocated USB buffers for the vendor MT7601U Wi-Fi driver
(`mt7601Usta.ko`), handed out through `RTMPQMemAddr()`. The NA51068 module
has the same slot layout as NA51103's `mtprealloc.ko` (types 0..4 x 14
buffers of 0x3804 bytes, 0x46/0x47 of 0xF04, 0x48..0x4F of 0x6000, 0x50 of
0x400), so this is NA51103's `open_mtprealloc` built under the NA51068 name
(sources shared from `../../na51103/mtprealloc/`; see its README).

Needed only with the vendor `mt7601Usta.ko`: the OpenIPC 4.9 kernel has the
mainline `mt7601u` driver (`CONFIG_MT7601U=m`, firmware `mt7601u.bin` in the
firmware image), which needs neither.
