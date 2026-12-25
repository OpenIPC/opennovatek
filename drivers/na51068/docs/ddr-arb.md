# NA51068 DDR arbiter (`nvt_arb@fc400000`)

From the NA51068 vendor `ddr_arb.ko` (v1.1, every board) and the NT9832x SDK's
GPL `ddr_arb_reg.h`. Tree: `reg = <0xfc400000 0xa000 0xfd600000 0xa000>`,
`interrupts = <GIC_SPI 83>`. The first range is the arbiter; the vendor
keeps the second as the heavy-load generator's. Register reads and writes
are plain 32-bit accesses.

| Offset | Name | Bits |
|---|---|---|
| 0x004 | MAU_LEVEL | 2 bits per master m at [2m+1:2m]: 0 high, 1 mid, 2 low (dram_info shows 3 as X) |
| 0x008 | MAU_SETTING | [31:24] variant; `(v & 0x48) == 0x08`: busy count at 0x604, window from pll3 as is (else 2 × pll3) |
| 0x0CC / 0x0D0 | IN_RANGE info | 6 bits per master: which set a hit was in |
| 0x118 + 8s / 0x11C + 8s | PROTECT s START / END | in-range set s 0..4: first and last byte |
| 0x190 | INT_ENABLE | [7:0] protect hit, [15:8] write, [16] read timeout, [17] monitor update; vendor writes 0x30000 at probe |
| 0x194 | INT_STATUS | write back to clear |
| 0x330 | MON_PERIOD | [31:4] window (pll3-based clock / 640), [0] start |
| 0x334 + 4n | MON n SETTING | [0] level-3 id enable, [5:4] 0 W / 1 R / 2 RW, [10:8] master, [14:12] channel, [19:16] level-3 id |
| 0x344 + 4n | MON n COUNTER | words in the last window |
| 0x360 / 0x364 | OUT PROTECT START / END | set 5 (out of range) |
| 0x440 + 8s | PROT EN0 | set s (5: out of range), masters 0..3, 8 channel bits each |
| 0x444 + 8s | PROT EN1 | masters 4..7 |
| 0x480 / 0x484 / 0x488 | PROT LV3 EN | 16 level-3 id bits per set: sets 0/1, 2/3, 4/out (low/high half) |
| 0x48C | PROT MODE | 2 bits per set at 4s, out-of-range at [21:20]: 0 WP, 1 WD, 2 RP, 3 RD |
| 0x600 | BUSY_COUNT | busy cycles in the window |
| 0x604 | BUSY_COUNT_DDR4_1X | the same on the other variant |
| 0x608 | DATA_COUNT | data cycles in the window |
| 0x61C / 0x620 | W / R GRANT_CNT | 4 bits per master; the vendor writes both with the same value |
| 0x62C | CHANNEL_DISABLE | [7:0] write, [15:8] read per master; [23:16]/[31:24] idle status |
| 0x630 | DYNAMIC_PRI | 2 bits per master: 0 off, 1 mid, 2 high (masters 1, 3, 7) |

Clock generator `0xfe000024`: per-master dynamic priority enable — master 1
bit 5, master 3 bit 7, master 7 bit 1; set when its dynamic priority is
non-zero.

## Masters (vg_boot.sh's comment, the SDK's DMA_CH_MSK)

| m | channels (DMA channel = 8m + bit) |
|---|---|
| 0 | MCP100, VCAP316_M2, OSG, LV3 (level-3 ids 64..79: SATA, crypto, THINK2D, USB, ETH, GPE), AUDIO/SPI/SDC/DMAC020, VPE316 |
| 1 | LCD310_0/1, LCD210, HEAVYLOAD_0 |
| 2 | DEC (H.264), VDEC (H.265) 0..2 |
| 3 | VPE536_0/1, SSCA200, HEAVYLOAD_2 |
| 4 | CNN, NUE, NUE2, TSDE, HEAVYLOAD_1 |
| 5 | CPU_0..2, DSP_0/1, DMA030 |
| 6 | VENC (H.265) 0/1 |
| 7 | VCAP316_0/1 |

## Monitors

The vendor accumulates each monitor's counter into a 64-bit total on every
monitor-update interrupt and `mau_ch_mon_stop()` returns total × 4 (bytes).
`mau_ch_mon_start()` ids: 0 → channel 40 (CPU_0), 1 → 32 (CNN), 3 → 33
(NUE), 4 → 34 (NUE2), 6 → 43 and 44 (DSP_0, DSP_1, two monitors).

## Protection

`arb_enable_wp()`: start and size 256-byte aligned; with the low 16
interrupt enables off and the status cleared, it writes START/END (end =
start + size − 1), the mode field, EN0/EN1 from bytes 0..7 of the channel
mask and the level-3 field from bytes 8..9 when bit 5 of byte 0 (LV3) is
set (else 0), then sets the low 16 interrupt enables. `arb_disable_wp()`
clears EN0/EN1 and the level-3 field of the set and the low 16 interrupt
enables (of every set).
