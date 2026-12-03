# mtprealloc -> open_mtprealloc.ko

Preallocates the USB buffers of the MediaTek MT7601U Wi-Fi driver
(`mt7601Usta.ko`) at load time and hands them out through `RTMPQMemAddr()`.
`/etc/loadpublic` loads it just before `mt7601Usta.ko`. Buffer layout:
[../docs/board-peripherals.md](../docs/board-peripherals.md#mt7601u-buffers-mtprealloc).

## Device nodes, ioctls, parameters

None.

## Exported symbols

    void *RTMPQMemAddr(int size, int index, dma_addr_t *dma_addr, int type);

(`include/xm/mtprealloc.h`, `EXPORT_SYMBOL`, not GPL-only, since the Wi-Fi
driver is a vendor binary.) Returns the buffer for (`type`, `index`) and
stores its physical address, which the Wi-Fi driver uses as the URB
`transfer_dma`, in `*dma_addr`; returns NULL if the type or index is
unknown or `size` is larger than the buffer. `dma_addr_t` is 32 bits on
this kernel (no LPAE), as the vendor binary expects.

| type | index | buffer size | count |
|---|---|---|---|
| 0..4 | 0..13 | 0x3804 | 70 |
| 0x46, 0x47 | ignored | 0xF04 | 2 |
| 0x48..0x4F | ignored | 0x6000 | 8 |
| 0x50 | ignored | 0x400 | 1 |

`mt7601Usta.ko` calls it from `RTMPAllocTxRxRingMemory` with types 0..3 x
index 0..13 (0x3804), 0x46 and 0x47 (0xF04), 0x48..0x4F (0x6000) and 0x50
(0x400), always index 0 for the last three groups. It never frees them.

## Differences from the vendor module

- Index bounds are checked for types 0..4, and a negative size is refused.
- The per-call `RTMPQMemAddr[slot]` log line is `pr_debug`; a refused
  request is logged at warning level.
- The physical address comes from `virt_to_phys()` instead of
  `virt - 0x80000000` (the same value on NA51103).
- The buffers are cacheable kernel memory, as with the vendor module;
  coherency with the USB controller is the Wi-Fi driver's concern.
