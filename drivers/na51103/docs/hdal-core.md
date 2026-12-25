# HDAL core: timer block and DDR arbiter

Register maps used by `open_nvt_drv_sys` and `open_ddr_arb`, worked out
from the vendor `nvt_drv_sys.ko` and `ddr_arb.ko` (Xiongmai NA51103 build,
Linux 4.19) and checked against what the 5.10 kernel itself reads. Offsets
are from the base of the device-tree `reg` range.

## Timer block: `timer@f0100000`, `"nvt,nvt_timer"`

`reg = <0xf0100000 0x300>`, `interrupts = <GIC_SPI 0 IRQ_TYPE_LEVEL_HIGH>`.
The 5.10 kernel does not drive this block (its clock source is the ARM
architected timer and `clocksource@f0140000`), but it reads timer 0:
`nvt_get_time()` in `drivers/soc/nvt/basic/nvt-info.c` returns the word at
`0xf0100108`.

### Global registers

| Offset | Name | Bits |
|---|---|---|
| 0x10 | STS | bit n: timer n reached its target. Write 1 to clear. |
| 0x20 | INTEN | bit n: timer n expiry raises the interrupt. |
| 0x30 | CLKCFG | [15:8] divider 1: clock = 3 MHz / (n + 1). [16] 1 MHz clock (divider 0) in use. [17] divider 1 clock in use. |

The vendor only ever sets bits 16/17 (whichever clock a timer is
configured for) and never clears them. Nothing is written at 0x00.

### Per-timer registers, timer n = 0..15

| Offset | Name | Bits |
|---|---|---|
| 0x100 + 0x10·n | CTRL | [0] EN, [1] FREE_RUN (restart at target; 0 = one shot), [2] CLKSRC (0 = 1 MHz, 1 = divider 1) |
| 0x104 + 0x10·n | TARGET | expiry count |
| 0x108 + 0x10·n | COUNT | current count, counting up |
| 0x10C + 0x10·n | RELOAD | [0] write 1: take TARGET at the next expiry; reads 1 until taken |

EN reads back the new value a few timer clocks after a write; the vendor
polls it after every enable and disable. The interrupt handler of the
vendor driver acknowledges `STS & INTEN` and only handles bits 0..19, but
`timer_open()` only hands out 1..15 and the register range is laid out for
16 timers, so the open driver uses 16.

### Sequences (as done by the vendor driver)

System timer (timer 0), at probe, only if CTRL0.EN is clear (the boot
loader normally starts it):

1. STS = 1 << 0; INTEN bit 0 cleared; CLKCFG |= bit 16.
2. TARGET0 = 0xFFFFFFFF.
3. CTRL0 = (CTRL0 & ~CLKSRC) | FREE_RUN | EN; wait for EN.

`timer_cfg(id, interval, mode, state)`:

1. If CTRL.EN: clear EN and wait until it reads 0.
2. STS = 1 << id (and forget any software expiry record).
3. INTEN bit id = mode & ENABLE_INT (0x40).
4. CLKCFG |= bit 17 if mode & CLKSRC_DIV1 (0x01), else bit 16.
5. TARGET = interval.
6. CTRL = CLKSRC from mode bit 0, FREE_RUN from mode bit 5 (0x20),
   EN = (state == PLAY). With PLAY, wait until EN reads 1 or STS bit id is
   already set (very short one-shot).

`timer_pause_play(PLAY)`: wait for a pending disable to settle, clear STS,
set EN, wait for EN. `PAUSE`: clear EN.

`timer_reload(id, interval)`: if RELOAD[0] is still set the previous reload
is pending (error); else TARGET = interval, RELOAD |= 1.

`timer_set_config(TIMER_CONFIG_ID_DIV1_CLK, hz)`: CLKCFG[15:8] = d - 1 for
the smallest d in 1..256 with 3 MHz / d <= hz (255 if none);
`timer_get_config` returns 3 MHz / (CLKCFG[15:8] + 1).

### Time bases built on timer 0

- `hwclock_get_counter()`: COUNT0, microseconds, wraps every 71.58 min.
- `hwclock_get_longcounter()`: the vendor opens a spare timer with a
  10^9 µs period and counts its wraps. The open driver instead extends
  COUNT0 to 64 bits in software and samples it every 10 minutes, so no
  timer channel is used; the value is the same microsecond count.
- `get_nvt_jiffies()`, `_us()`, `_u64()`: accumulated COUNT0 deltas, in ms
  (32 bit), µs (32 bit) and ms (64 bit). The first call sees the time since
  timer 0 started.
- kwrap's `vos_perf_mark()` reads COUNT0 through `nvt_get_time()` (the
  vendor ioremaps `0xf0100108` itself).

## DDR arbiter: `nvt_arb@f0080000`, `"nvt,nvt_arb"`

`reg = <0xf0080000 0xa000  0xf00a0000 0xa000  0xf0110000 0xa000
0xf0510000 0xa000  0xf0011100 0x100>`, `interrupts = <GIC_SPI 33 ...>`.
The first range is the arbiter of DRAM 1; the vendor's `arb2_is_exist()`
returns 0 on this chip, so only that range is used for priorities. The
`/proc/nvt_drv_sys/dram_info` file belongs to the vendor `ddr_arb.ko`, not
to `nvt_drv_sys.ko`.

| Offset | Name | Bits |
|---|---|---|
| 0x008 | CHIP_VER | [31:24] chip variant; `(v & 0x48) == 0x08` selects UTIL_B |
| 0x190 | INT_EN | vendor writes 0x00030000 at probe (protection/monitor interrupts; not used by the open driver) |
| 0x194 | INT_STS | write back to clear |
| 0x330 | MON_PERIOD | [31:4] monitor window in arbiter clocks (vendor: clock / 640), [0] enable |
| 0x540..0x54C | WPRI0..3 | write priority, 2 bits per DMA channel, 16 channels per register: channel c at 0x540 + 4·(c / 16), bits [2(c % 16)+1 : 2(c % 16)] |
| 0x550..0x55C | RPRI0..3 | read priority, same layout |
| 0x560 | DYN_EN | [7:0] write, [23:16] read: dynamic priority on for AXI channel 0..7 |
| 0x564 | DYN_PRI | [15:0] write, [31:16] read: 2 bits per AXI channel (c at bits 2c, read at 2(c + 8)) |
| 0x600 | UTIL_A | busy cycles in the last window |
| 0x604 | UTIL_B | the same on the other chip variant |
| 0x608 | EFF | data cycles in the last window |
| 0x61C | GRANT_A | 4 bits per channel 0..7: grant count |
| 0x620 | GRANT_B | written together with GRANT_A with the same value |

Priority values: 0 urgent, 1 high, 2 middle, 3 low. `dram_info` prints a
dynamic priority as U/H/M/L, or N when its DYN_EN bit is clear.

### `/proc/nvt_drv_sys/dram_info` commands

| Command | Registers |
|---|---|
| `w pri <ch> <pri>` | WPRI(ch) and RPRI(ch) field = pri |
| `w pri <ch> <pri> <rw>` | rw 1: WPRI(ch) only; rw 0: RPRI(ch) only |
| `w dy_pri <ch> <pri> <rw>` | DYN_EN bit (rw ? ch : ch + 16) set (never cleared); DYN_PRI field (rw ? 2ch : 2(ch + 8)) = pri |
| `w grant <dram> <ch> <cnt>` | GRANT_A and GRANT_B nibble ch = cnt |

The vendor checks none of the ranges; the open driver rejects channels
above 63 (static) or 7 (dynamic, grant), priorities above 3 and counts
above 15.

`Load_NT98331` runs `echo w dy_pri 5 1 0`: AXI channel 5, read, high —
DYN_EN |= bit 21, DYN_PRI[27:26] = 1. Its commented-out `echo w pri 55 1`
would set WPRI3[15:14] and RPRI3[15:14] to 1.

### DMA channel numbers

`ddr_arb.ko` has a table of 64 names, indexed like the priority fields
(used in its protection messages):

| ch | name | ch | name | ch | name | ch | name |
|---|---|---|---|---|---|---|---|
| 0 | CPU_S | 16 | USB | 32 | VPE_1 | 48 | – |
| 1 | CPU_NS | 17 | USB2 | 33 | – | 49 | – |
| 2 | HVYLD | 18 | SATA | 34 | – | 50 | – |
| 3 | – | 19 | SATA2 | 35 | – | 51 | – |
| 4 | AGE | 20 | LARB | 36 | VENC_0/VENC_1 | 52 | VCAP_0 |
| 5 | SSCA | 21 | SCE | 37 | HVYLD3 | 53 | VCAP_1 |
| 6 | OSG | 22 | HASH | 38 | – | 54 | VCAP_2 |
| 7 | GPE | 23 | HWCP | 39 | – | 55 | LCD_0 |
| 8 | GPE2 | 24 | HVYLD2 | 40 | – | 56 | LCD_1 |
| 9 | JPG | 25 | – | 41 | – | 57 | GPD |
| 10 | SMC | 26 | – | 42 | – | 58 | DAI |
| 11 | SDIO | 27 | – | 43 | – | 59 | DAI2 |
| 12 | DAI3 | 28 | CNN | 44 | VDEC_0 | 60 | DAI5 |
| 13 | DAI4 | 29 | NUE | 45 | VDEC_1/2/3 | 61 | – |
| 14 | ETHER | 30 | NUE2 | 46 | DEI | 62 | – |
| 15 | ETHER2 | 31 | VPE_0 | 47 | – | 63 | – |

So `w pri 55 1` raises the display (LCD_0). That the static priority
channel numbers follow this table is inferred, not proven. The AXI channel
numbering of `dy_pri` (0..7) is not known.

## HWCOPY engine: `hwcp@f0330000`, `"nvt,nvt_hwcopy"`

`reg = <0xf0330000 0x100>`, `interrupts = <GIC_SPI 70 IRQ_TYPE_LEVEL_HIGH>`,
clock `f0330000.hwcp` (mux PLL2 / other, gate in the CG block; the vendor
re-parents it to `pll2`, 400 MHz on the AHB board). Optional `device-id`
property: 0 for this chip, 1 for the engine of a PCIe endpoint chip
(`kdrv_hwcopy_ep0` in `/proc`); the boards have only 0. ddr_arb DMA
channel 23 (`HWCP`). Worked out from the vendor `kdrv_hwcopy.ko` 2.00.007
and its user `nvt_dmasys.ko`.

| Offset | Name | Bits |
|---|---|---|
| 0x00 | START | write 1: run the programmed operation |
| 0x04 | CTRL | [1:0] mode: 0 linear set, 1 block set, 2 linear copy, 3 block copy. [6] cleared by the vendor at first open, meaning unknown; other bits kept |
| 0x08 | INTEN | [0] done interrupt enable |
| 0x0C | INTSTS | [0] done; write 1 to clear |
| 0x14 | SRC_LOFF | [16:0] source line offset in bytes, multiple of 4 (block copy) |
| 0x18 | LINES | [13:0] block height in lines |
| 0x1C | WIDTH | [13:0] block width in bytes |
| 0x24 | DST_LOFF | [16:0] destination line offset, multiple of 4 (block set and copy) |
| 0x28 | LENGTH | [25:0] linear length in bytes (< 64 MiB) |
| 0x2C | PATTERN | 32-bit fill word (set modes) |
| 0x40 | SRC_ADDR_L | source physical address [31:0] |
| 0x44 | SRC_ADDR_H | [3:0] source address [35:32] |
| 0x48 | DST_ADDR_L | destination physical address [31:0] |
| 0x4C | DST_ADDR_H | [3:0] destination address [35:32] |

Addresses are physical; the engine does no cache maintenance (the vendor's
flush hooks are empty, callers sync). The block modes take width and
lines from the source buffer (block copy) or the destination (block set).

### Sequences

First open: INTSTS = 1, INTEN = 1, CTRL &= ~bit 6, clock on. Last close:
clock off.

One operation (vendor order): SRC_ADDR_L/H (and SRC_LOFF for block copy),
DST_ADDR_L/H (and DST_LOFF for the block modes), then by mode: LENGTH and
PATTERN (linear set), LINES, WIDTH, PATTERN (block set), LENGTH (linear
copy), LINES and WIDTH (block copy); CTRL = (CTRL & ~3) | mode; START = 1.
The done interrupt: read INTSTS, write it back with bit 0 set, start the
next queued operation.

`nvt_dmasys` cuts `nvtmem_dma_memcpy`/`memset` into linear operations of
at most 32 MiB (0x2000000), one after the other.
