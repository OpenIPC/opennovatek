# VCAP316 video capture block (NA51103 / NT98331)

This is the hardware description of the Novatek VCAP316 capture engine as it
is found on the Xiongmai AHB80N04R-MH-V3 DVR (NA51103, AArch32 kernel 4.19).
It is the input for a clean-room open driver (`open_vcap316`) and for a QEMU
device model. Nothing here is copied code. It describes what the vendor
driver does to the hardware: registers, bits, sequences and memory formats.

Sources:

- `vcap316_common.ko` 0.4.3 (all `vcap_dev_*`, `vcap_lli_*`, `vcap_md_*`,
  `vcap_mask_*`, `vcap_palette_*`, `vcap_plat_*`, `vcap_kdrv_*` functions)
- `vcap316_host0.ko` 0.3.2 (the platform driver for `"nvt,vcap316"`)
- the vendor 4.19 board DT
- the NA51068 (NT98323) SDK headers `vcap_reg.h`, `vcap_dev.h`, `vcap_lli.h`,
  `vcap_plat.h` and `vcap_input.h`, used only for names. The NA51068 layout
  differs in places; the NA51103 binary wins where they disagree, and every
  such case is noted.

Each fact is tagged with where it comes from:

- **[read]**: taken from vendor code; the function is named.
- **[SDK]**: a name or meaning from the NA51068 headers that matches the binary.
- **[inf]**: an inference that a reviewer should check.

Offsets are relative to the block base 0xF0700000. "B" is the base of a
channel's register block (`ch * 0x240`). Channels are numbered `ch = vi*4 + sub`,
with vi = VI port 0..3 and sub = VI channel 0..3. Paths are `p = 0..3`
(four scaler/DMA outputs per channel).

---

## 1. Address map

DT: `vcap@f0700000 { compatible = "nvt,vcap316"; reg = <0xf0700000 0x1a000>;
interrupts = <GIC_SPI 4 IRQ_TYPE_LEVEL_HIGH>; host-id = <0>; clocks = ...; }`.
The driver ioremaps only **0x17000** bytes and never touches 0x17000..0x19FFF
[read: vcap_lli_construct].

| Range | Size | Contents | Stride |
|---|---|---|---|
| 0x00000..0x023FF | 16 x 0x240 | Per-channel parameter registers ("param memory"). Cleared to 0 at init | ch*0x240 (SDK NA51068: 0x280, does not apply) |
| 0x02400..0x05FFF | | not accessed | |
| 0x06000..0x0609F | 4 x 0x28 | VI port registers | vi*0x28 |
| 0x06200..0x0621F | 0x20 | VI input mux: clock delay/invert, data/clock routing | 0x6208 + vi*4 |
| 0x06300..0x0631F | 8 x 4 | Palette (8 YCbCr colours) | 4 |
| 0x06400..0x064AF | 0xB0 | Global control | |
| 0x06500..0x0655F | 0x60 | Status mask registers (1 = masked) | |
| 0x06600..0x067EF | 0x1F0 | Status flags (W1C), measure results, timers, capability | |
| 0x10000..0x16FFF | 0x7000 | LLI command SRAM: 0xE00 slots of 8 bytes | 8 |

The register dump in /proc (`vcap_dev_proc_dump_reg_show`) prints exactly
0x6000-0x609F, 0x6200-0x621F, 0x6300-0x631F, 0x6400-0x64AF, 0x6500-0x655F
and 0x6600-0x67EF. `vcap_dev_proc_dump_ch_show` prints 0x240 bytes per
channel [read].

### 1.1 Per-channel block (B = ch*0x240)

| Offset in B | Name | Contents |
|---|---|---|
| +0x000..+0x007 | SUBCH | Path control, one halfword per path (path p at B+p*2) |
| +0x008..+0x017 | SD_OUT[p] | Scaler output size per path |
| +0x018..+0x01F | DMA_W | DMA line width, halfword per path |
| +0x020..+0x027 | DMA_CW | Compressed line size, halfword per path |
| +0x028..+0x067 | MASK[w] | 8 mask windows x 8 bytes |
| +0x068..+0x087 | SC[p] | Source crop, 8 bytes per path |
| +0x088..+0x107 | SD[p] | Scaler, 0x20 per path |
| +0x138..+0x18F | MD | Motion-detection region, parameters, 4 level sets |
| +0x190..+0x1AF | TC[p] | Target crop, 8 bytes per path |
| +0x1B0..+0x1EF | DMA[p] | Frame DMA addresses, 0x10 per path |
| +0x1F0..+0x1FF | MD_DMA | MD buffer addresses |
| +0x200..+0x21F | EXT[p] | Border extension, 8 bytes per path |
| +0x230..+0x237 | LL_CUR[p] | LLI pointer, halfword per path |
| +0x238..+0x23F | LL_NEXT[p] | LLI pointer, halfword per path |

---

## 2. Registers

R = read, W = write, W1C = write 1 to clear. "Default" is the value that
`vcap_dev_set_reg_default` writes after reset [read]:

- 0x6400 = 0x8, and every other register 0x6404..0x64AC = 0, except
  0x6450 = 0x6454 = 0x40104010.
- VI word 0 of each port = 0x00080000; all other VI words = 0.
- 0x6200..0x621F = 0 and 0x6300..0x631F = 0.
- Masks 0x6500..0x655C = 0xFFFFFFFF.
- Flags 0x6600..0x667C = 0xFFFFFFFF (clears them), 0x6680..0x67EC = 0,
  except 0x6718 = 0xFFFFFFFF.
- Channel space 0x0000..0x23FC = 0.

### 2.1 Global control 0x6400 (GCTRL0)

| Bits | Name | Meaning |
|---|---|---|
| 0, 1 | FRMCNT_CLR | Written 1 together with [12:8] to clear the frame counters of the selected channel (`vcap_dev_set_frm_cnt_monitor_ch` with clear; `vcap_dev_reset` cycles ch 0..15 with bits 0,1,4 set) [read; exact split of 0/1/4 unknown] |
| 2 | SW_RESET | Soft reset pulse: set, wait about 1 ms, clear (`vcap_dev_reset`) |
| 3 | TIMER_GATING | 1 holds the sync and timestamp timers while they are programmed. Default 1 |
| 4 | | Set during the frame-counter clear loop in reset [read; meaning unknown] |
| 12:8 | FRMCNT_CH | Channel whose frame counter is monitored (`vcap_dev_global_set_param` id 3, values 0..15) |
| 25 | LL_LATCH_TRICK | 1 = keep the source channel enabled when all of its paths are parked on null tables [SDK]. `vcap_dev_global_setup` sets it |
| 26 | WAIT_MD_DONE | 1 = frame done waits for the MD DMA to finish. Set by global_setup |
| 27 | MD_TIMESTAMP | Cleared by global_setup (param id 23) |

### 2.2 0x6404 (GCTRL1)

| Bits | Name | Meaning |
|---|---|---|
| 8, 9, 10 | DMA0/1/2_STOP_REQ | Set together (0x700) by `vcap_dev_reset` when capture is on. HW answers with 0x6618 bits 2/10/18 |
| 21:20 | DEV_MODE | 1 = LLI mode (`vcap_dev_global_setup` writes 1 when the device runs LLI, which it always does here) |
| 24 | CAPTURE_EN | Global capture enable (`vcap_dev_capture_enable`/`_disable`) |
| 25 | PATGEN_EN | Pattern generator running (`vcap_dev_patgen_init`) |
| 28 | SINGLE_FIRE | Self-clearing "apply" pulse. The driver warns if it is still set when it wants to fire. Fired once at the end of init and after every reset, never per frame (`vcap_dev_single_fire`) |

Reset clears bits 24 and 28 (AND with 0xEEFFFFFF).

### 2.3 Other global registers

| Offset | Name | Fields | Writer [read] |
|---|---|---|---|
| 0x6408 | CH_EN | bit ch = channel ch enabled | `vcap_dev_ch_enable/disable/enable_toggle` |
| 0x6410, 0x6414 | PATH_STOP | for channel ch: register 0x6410+(ch/8)*4, bit (ch%8)*4+p = stop path p | `vcap_dev_set_path_stop`. `vcap_dev_ch_2nd_disable` pulses all 4 bits of a channel (set, then clear) |
| 0x6428 | DMA0_BURST | [15:0] line burst interval, [31:16] write burst interval | global param 7/8 |
| 0x642C | DMA1_BURST | same layout for DMA1 | param 9/10 |
| 0x6430 | DMA2_BURST | [15:0] write, [31:16] read burst interval (DMA2 = MD) | param 11/12 |
| 0x6438 | MD_EN | bit ch = MD enable | `vcap_md_enable/disable` |
| 0x643C | MD_RESET | bit ch = MD statistic reset; only ever set by the driver | `vcap_md_enable`, `vcap_kdrv_set_md_reset` |
| 0x6440..0x644C | | two 64-bit per-path masks (bit ch*4+p) mirrored from software by the tasklet when changed [read; meaning unknown] | `vcap_lli_host_tasklet` |
| 0x6450 | DMA0_WM | [7:0] FIFO low, [15:8] FIFO high, [22:16] job low, [30:24] job high watermark. Default 0x40104010 | param 13..16 |
| 0x6454 | DMA1_WM | same layout for DMA1 | param 17..20 |
| 0x6458 | TS_DIV | timestamp timer divider: tclk/(n+1) per tick | `vcap_dev_sync_and_timestamp_timer_init` |
| 0x645C | TS_PRESET | write: load the timestamp counter | `vcap_dev_timestamp_timer_time_sync` |
| 0x6460 | CH_MEM_SRC | bit ch: 1 = channel takes pixels from the pattern generator instead of its VI port | `vcap_dev_global_setup`, `vcap_dev_vi_ch_setup` |
| 0x6464 | CH_MEM_ROLL | 2 bits per even channel: bits [ch+1:ch], written for ch = 0,2,..14. Channel memory rolling 1x/2x/4x line [SDK name]. Value from the per-channel software field, 0 in practice [inf] | `vcap_dev_global_setup` |
| 0x6468 | SYNC_DIV | sync timer divider: tclk/(n+1) | timer init |
| 0x6474 | SD_DBG_CH | [5:0] SD debug channel | param 4 |
| 0x6480..0x648C | PATGEN_* | see 8.3 | |
| 0x6668, 0x666C | | per-channel bits (1<<ch) emitted through the LLI update list [read; meaning unknown, probably per-channel parameter sync] | tasklet |

### 2.4 Status masks 0x6500..0x655C

These are all 0xFFFFFFFF (masked) after reset. The only bit the driver ever
unmasks is **0x654C bit 16**, which pairs with flag 0x664C bit 16 (the sync-timer
tick, see section 3) [read: `vcap_lli_dev_init`]. The other mask
registers stay all-ones; the handler polls the flag registers instead of
relying on their interrupts.

### 2.5 Status flags and read-only registers 0x6600..0x67EF

| Offset | Type | Meaning [read: `vcap_lli_host_irq_handler`] |
|---|---|---|
| 0x6618 | W1C | Global DMA/MD errors: bit0 DMA0 overflow, 1 DMA0 job count overflow, 2 DMA0 stopped (reset handshake), 3 DMA0 write response fail, 4 DMA0 write prefix error, 5 DMA0 block width zero, 6 DMA0 TC prefix error; bits 8..14 the same for DMA1 (10 = DMA1 stopped); 16 MD job finish too late, 17 MD job count overflow, 18 DMA2 stopped, 19 DMA2 write response fail, 20 DMA2 write prefix error, 22 DMA2 read response fail, 23 MD read jam, 24 MD write jam, 25 DMA2 read prefix error |
| 0x6620 | W1C | bit ch: MD read traffic jam |
| 0x6624 | W1C | bit ch: MD write traffic jam |
| 0x6628 | W1C | bit ch: MD scene change |
| 0x662C | W1C | bit ch: MD tamper |
| 0x6630 | W1C | bit ch: MD done [inf] |
| 0x6634 | W1C | bit ch: MD DMA done [inf] |
| 0x663C | W1C | bit ch: the channel had a frame end since the last acknowledge. The handler uses it to decide which channels' LLI tables to inspect |
| 0x6640 | W1C | bit ch: VI no clock |
| 0x6644 | W1C | bit0 LL channel id mismatch (channel number in 0x6674 [29:24]), 1 LL command loaded too late, 2 SD job count overflow, 3 SD parallel job overflow |
| 0x664C | W1C/level | bits 0..7: demux sync ready, bit vi*2+d (a clear bit for an enabled demux is reported as "demux sync not ready"); bit 16 sync-timer tick (the IRQ source); bit 17 timestamp timer overflow |
| 0x6658 | W1C | read and written back; meaning unknown |
| 0x665C | W1C | bits 28/29: pattern generator frame start/end. Cleared by writing 0x30000000 |
| 0x6664 | W1C | bit ch: measure done |
| 0x6674 | R | [29:24] channel number of an LL id mismatch |
| 0x6680 + ch*4 | R | measure result: [13:0] H count, [28:16] V count |
| 0x6704 | R | timestamp counter (current time) |
| 0x6718 | W1C | per-channel MD-related flag (counted together with STATUS0-high bit 13); meaning unknown |
| 0x6734 | R | bit ch: channel "2nd enable" still active [SDK] |
| 0x6738 | R | bits 28/29: DMA0/DMA1 bandwidth request (warning only, not cleared) |
| 0x67D8 | R | HW version [SDK] |
| 0x67DC | R | capability: [23:20] VI count, [12:8] mask-window count, [7:4] scaling capability bits, [3:0] scaler count; [30:28] HW revision [SDK]. Read once by `vcap_dev_config_hw_capability` |

Software capability values are hard-coded in `vcap_kdrv_get_hw_ability`
(4 VI, 4 channels per VI, 4 paths, scaler max width 0xFF8, 8 mask windows,
8 palette entries, MD up to 256x256 MBs), so 0x67DC only fills the proc
"ability" node [read].

### 2.6 VI port registers (V = 0x6000 + vi*0x28)

**V+0x00 (VI_CTRL)** [read: `vcap_dev_vi_global_setup`, `vcap_dev_vi_demux_reset`, `vcap_dev_vi_global_set_hdr_watch`]

| Bits | Meaning |
|---|---|
| 2:0 | TDM mode: 0 1CH_BYPASS, 1 4CH_MUX, 2 2CH_DUALEDGE, 3 2CH_MUX, 4 2CH_2P_BYPASS (also used for input mode 8 "1CH_2P_DUP"), 5 4CH_2P_MUX, 6 3CH_2P_MIX1, 7 3CH_2P_MIX2 |
| 5:4 | demux reset: bit4 demux 0, bit5 demux 1. Pulse: set, wait about 1 ms, clear. `vi_global_setup` resets both (0x30) |
| 7:6 | channel-id extract: 0 none, 1 EAV/SAV 4th byte, 2 H-active in V-blank, 3 H-blank. Invalid values are forced to 1 |
| 13:12 | BT.656 header watch, one bit per demux (0: ch0/ch1, 1: ch2/ch3) |
| 19 | always 1 (default 0x80000 and written by `vi_global_setup`) [read; meaning unknown] |

**V+0x08 + sub*8 (VI_CH_CFG)** [read: `vcap_dev_vi_ch_setup`, `vcap_dev_ch_set_measure_region`, tasklet]

| Bits | Meaning |
|---|---|
| 2:0 | format: 0 BT656, 1 BT1120, 2 BT656 dual header, 3 BT656 dual edge, 5 and 7 further formats (5 requires a capability flag; the strings list "CSI_16BIT" and "BT1120DE") [5/7 inf] |
| 4 | 1 = progressive |
| 6:5 | YC swap: 0 none, 1 Y/C, 2 Cb/Cr, 3 both |
| 8 | dual-edge latch (set when format = 3) |
| 10:9 | measure: 00 off, 10 active region, 11 blanking region. `vi_ch_setup` always sets bit 10 |
| 14:12 | capture style: 1 = any field / progressive, 6 = odd field first, 7 = even field first |
| 17:16 | horizontal pre-scale: 0 off, 1 2:1 average, 2 2:1 skip, 3 4:1 skip (or 2x skip + 2x average) |
| 18 | DS2: 1/2 input down-sample |

**V+0x0C + sub*8 (VI_CH_SIZE)**: [12:0] capture width in pixels, multiple of
4; [28:16] capture height in lines (field lines for interlaced input).
`vi_ch_setup` computes the width as the source width, halved for DS2,
halved again for 2:1 horizontal scaling or quartered for 4:1. It then clamps
it by TDM mode: 4096 for 1CH bypass, 3840 for 2-channel modes (2/3/4),
1920 for 4-channel modes (1/5); for 3-channel modes the limit depends on
whether the sub-channel shares a demux [read].

### 2.7 VI input mux (0x6200, 0x6208 + vi*4)

These registers are programmed by `vcap_dev_vi_input_mux_set_param`; names
come from `/proc/vcap316/vcap0/cfg/input_mux`.

- **0x6200**: one byte per physical capture clock input XCAPn (n = 0..3).
  In each byte, [3:0] is the clock delay (0..15 steps of about 0.2 ns [SDK]),
  bit 7 enables the delay (set when the delay is non-zero) and bit 6 inverts
  the clock.
- **0x6208 + vi*4** (VI_MUX): routes the clock and data inputs of VI port vi.

  | Bits | Name | Values |
  |---|---|---|
  | 1:0 | CLK0_SEL0 | clock source for port P0: SRC0..SRC3 clock |
  | 2 | CLK0_SEL1 | 1 bit |
  | 5:4 | CLK2_SEL0 | clock source for port P1 |
  | 6 | CLK2_SEL1 | 1 bit |
  | 9:8 | DAT0_LO8_SEL0 | P0 low byte latch select, 0..3 |
  | 11:10 + bit 16 | DAT0_HI8_SEL0 | 3-bit value: [11:10] = value & 3, bit 16 = value >= 4 |
  | 13:12 + bit 17 | DAT2_LO8_SEL0 | same 3-bit encoding |
  | 15:14 | DAT2_HI8_SEL0 | 0..3 |
  | 24 | DAT0_LO8_SEL1 | bit-swap |
  | 25 | DAT0_HI8_SEL1 | bit-swap |
  | 26 | DAT2_LO8_SEL1 | bit-swap |
  | 27 | DAT2_HI8_SEL1 | bit-swap |

  The proc names for the data-select values are LATn_DAT0+/-,
  LATn_DAT1+/- (latch n, data byte, rising/falling edge). The exact
  numeric value for each name was not recovered (open question).

`vcap_plat_vi_init` derives the values from the VI source (XCAP0..3 single
8-bit, or XCAP0_1 / XCAP2_3 for 16-bit BT1120), the clock pin choice and the
latch edge. It does this through `vcap_plat_set_vi_clk_invert`,
`vcap_plat_set_vi_clk_delay`, `vcap_plat_set_vi_clk_src`,
`vcap_plat_set_vi_data_src` and `vcap_plat_set_vi_data_swap`. The steps for
an 8-bit source on VI n are [read]:

1. Clock delay and invert go into byte n of 0x6200.
2. CLK0/CLK2 select source n.
3. DAT0_LO8 = 0, DAT0_HI8 = 4, DAT2_LO8 = 4, DAT2_HI8 = 0 for the plain
   single-edge case. Other latch values are used for dual-edge and for
   sources borrowed from a neighbour port.

For BT1120 on VI0 from XCAP0_1 with clock pin 0 the result is the same data
values: DAT0_HI8 = 4 and DAT2_LO8 = 4, i.e. bits 16 and 17 set
[inf from the branch structure; verify on hardware].

### 2.8 Channel registers

The values below are what `vcap_dev_ch_param_init` writes on first start
and what the LLI job builder emits [read: ch_param_init, tasklet].

**SUBCH halfword, path p at B+p*2.** It is written only through LLI
(UPDATE/NULL) or by the CPU at stop.

| Bit | Meaning |
|---|---|
| 0 | scaler bypass (scaler input size == output size) |
| 1 | path enable / running. The SDK busy test reads this bit |
| 2, 9, 10 | job option flags [unknown] |
| 3 | field/progressive select derived from the VI channel mode [inf] |
| 4 | job flag [unknown] |
| 8 | compressed (DPCM/SCE) output |
| 11 | 1 = YUV420 semi-planar, 0 = YUV422 packed (2 bytes/pixel) |
| 12 | DMA block: capture runs but nothing is written (dummy frames, "keep LLI" stop mode) |
| 14 | border extension active |
| 15 | set when the VI channel mode is 7 |

The other channel registers:

| Register | Layout |
|---|---|
| B+0x08+p*4 SD_OUT | [15:0] scaler output width, [31:16] scaler output height |
| B+0x18+(p/2)*4 DMA_W | halfword per path (low half = even path, high half = odd path; written by LLI with byte enables 0x3 / 0xC). Output line width in pixels = left extension + TC width + right extension, aligned to 4 (YUV422) or 8 (YUV420). Compressed: (w/32)*24. Max 0x1FFC/0x1FF8/0x1FE0 |
| B+0x20+(p/2)*4 DMA_CW | halfword per path: compressed line size ((w+31) & ~31) * 3/4 |
| B+0x28+w*8 MASK_X | [11:0] x start (even), [14:12] palette index, [27:16] x end = x+w-1 (0 when width 0) |
| B+0x2C+w*8 MASK_Y | [11:0] y start, [14:12] alpha (0..7 = 0, 25, 37.5, 50, 62.5, 75, 87.5, 100 %), [27:16] y end, [31:28] path enable mask |
| B+0x68+p*8 SC_X | [15:0] x start, [31:16] width (width forced to a multiple of 4; init = VI width capped at 0xFF8) |
| B+0x6C+p*8 SC_Y | [15:0] y start, [31:16] height |
| B+0x88+p*0x20 SD_CTRL | [13:0] scaler algorithm and shrink fields from the ratio rule (map select, luma/chroma algorithms); [31:14] horizontal step offset = 0x800 - hstep/2. Init value (0x800 - 0x800) << 14 \| 0x100 |
| B+0x8C+p*0x20 SD_STEP | [15:0] hstep = (src_w-1)*4096/(out_w-1), saturated to 0xFFFF; [31:16] vstep, the same for height. 4.12 fixed point (the SDK header's 4.10 does not apply) |
| B+0x90+p*0x20 SD_DIV | [15:0] h divisor, [31:16] v divisor (table below) |
| B+0x94+p*0x20 SD_AVG | [7:0] h average mask, [15:8] v average mask |
| B+0x98/0x9C+p*0x20 SD_HCOEF | 4 horizontal LPF coefficients, two per word: [9:0] and [25:16], 10-bit signed |
| B+0xA0/0xA4+p*0x20 SD_VCOEF | 4 vertical coefficients, same packing |
| B+0x190+p*8 TC_X | [11:0] x start, [27:16] x end (= x+w-1) |
| B+0x194+p*8 TC_Y | [11:0] y start, [27:16] y end, [31:30] data-range conversion: 0 bypass, 2 to 240-level, 3 to 256-level |
| B+0x1B0+p*0x10 DMA_ADDR0 | physical write address of the first line (Y plane / field 0), 8-byte aligned |
| B+0x1B4+p*0x10 DMA_ADDR1 | second address: field-1 start for interlaced YUV422 into one frame buffer, otherwise equal to ADDR0 |
| B+0x1B8+p*0x10 DMA_SKIP | bytes skipped after each output line: (pitch_px - line_px)*2 for YUV422, plus one extra line when fields are interleaved; (pitch_px - line_px) for YUV420 |
| B+0x1BC+p*0x10 DMA_UVOFS | YUV420 only: byte distance from the Y write position to the UV write position, 8-aligned (UV plane follows the Y plane); 0 for YUV422 |
| B+0x1F0/1F4/1F8/1FC | MD GAU / LVL / EVT / EVT-again buffer addresses (see 8.1) |
| B+0x200+p*8 EXT_V | [2:0] extension colour (palette index), [7:4] format flag, [23:16] top lines, [31:24] bottom lines |
| B+0x204+p*8 EXT_H | [15:0] left pixels, [31:16] right pixels (even) |
| B+0x230+p*2 LL_CUR | LLI slot offset (byte offset from 0x10000, & 0xFFF8) |
| B+0x238+p*2 LL_NEXT | LLI slot offset (& 0xFFFE) |

The DMA start address is computed from a destination buffer (base, pitch
"bg_w", height "bg_h") and an (x, y) placement [read: tasklet]:

- YUV422: base + (bg_w*y + x)*2.
- YUV420: Y = base + bg_w*(y & ~1) + x. The UV plane is semi-planar right
  after the Y plane (base + bg_w*bg_h), interleaved CbCr, one chroma line per
  two luma lines. DMA_UVOFS = bg_w*bg_h - bg_w*y/2.

A path is **busy** when its SUBCH bit 1 is set, or when LL_CUR and
LL_NEXT differ (compared & 0xFFF8). The driver reads B+0x00/B+0x04 (mask
0x00020002) and B+0x230 vs B+0x238 (mask 0xFFF8FFF8) to decide [read:
tasklet, `vcap_mask_*`].

---

## 3. Interrupts

- One line: GIC SPI 4, level high. It is requested shared (IRQF_SHARED)
  with `vcap_lli_host_irq_handler` as the hard handler and no thread
  [read: `vcap_lli_construct`].
- Enable: after reset every mask is set. `vcap_lli_dev_init` clears only
  **0x654C bit 16** [read]. Its flag, 0x664C bit 16, is the sync-timer tick
  at tclk/(SYNC_DIV+1) = 12 MHz/133333 = 90 Hz on this board
  (`sync_time_div=90`) [inf, strong: it is the only unmasked source, the
  host keeps 1000/sync_time_div ms as its tick length, and no other enable
  is ever written].
- The interrupt is therefore a periodic poll, not a per-frame event.
  Frame completion is discovered from 0x663C and the LLI status words, with
  up to one tick (about 11 ms) of latency.
- Clear: all flags are W1C. The handler writes back what it read.

What `vcap_lli_host_irq_handler` does, in order [read]:

1. It builds a mask of *busy* channels (active channels with at least one
   linked normal table) and *idle* channels (active with none).
2. It reads 0x6618, 0x6620, 0x6624, 0x6628, 0x662C, 0x6630, 0x6634, 0x663C,
   0x6640, 0x6644, 0x664C, 0x6658, 0x6664, 0x6674, 0x6738, 0x665C and 0x6718.
3. It acknowledges:
   - 0x6618, 0x663C, 0x6640, 0x6644, 0x664C and 0x6658 get the value read;
   - 0x6664 gets the idle mask;
   - 0x665C gets 0x30000000;
   - the per-channel MD flags 0x6620..0x6634 and 0x6718 get only the idle
     mask (busy channels report the same information through LLI status
     words).
4. For each channel:
   - Idle channels: MD flags are decoded. Scene change and tamper are only
     looked at when the MD-done bit (0x6630) is set. If 0x6664 is set, the
     measure result at 0x6680+ch*4 is read.
   - Busy channels: the tick length is added to a timeout counter.
   - If 0x663C bit ch is set: for each path the linked normal tables are
     walked from oldest to newest, retiring completed frames as described in
     section 7.4.
5. For each running VI, each enabled demux whose 0x664C bit (vi*2+d) is
   clear is logged as "demux sync not ready".
6. Global errors are decoded:
   - 0x6618 when non-zero or when any STATUS0-high bit 14 was seen;
   - 0x6640 (no clock) and 0x6644 (LL errors) when non-zero or STATUS0-high
     bit 15;
   - 0x664C bit 17 (timestamp overflow);
   - 0x6738 bandwidth warnings.
7. Paths in state STOPPING go to IDLE (software only).
8. The high-priority tasklet `vcap_lli_host_tasklet` is scheduled. It does
   all job building, linking, timeouts and the timestamp resync.

Per-frame error bits live in the LLI STATUS words (7.3). The `frame_filter`
module parameter of vcap316_common (default 0x80) chooses which of them
still deliver the frame [read: handler]:

- a **clear** bit fails the frame;
- a set bit only counts the error.

| frame_filter bit | Error |
|---|---|
| 0 | VI FIFO full |
| 1 | pixel lack |
| 2 | pixel fatal lack |
| 3 | line lack |
| 4 | channel-memory overflow |
| 5 | SD fail |
| 6 | SD job / parallel job overflow |
| 7 | DMA overflow |

---

## 4. Clocks, resets, power

### 4.1 Probe gating

1. host0 `init_module` sanitises the parameters into platform data [read]:
   - run_mode (default 1), sys_mode (default 1 = KDRV), power_mode (default 0);
   - vi_mode[4] (each 0..8, default 0);
   - mclk = {src 0, 450000000};
   - tclk_freq = 12000000; sync_time_div (default 60, board 90);
   - cap_md = {1, 128, 128, 0}; chid_chk = {1, 10};
   - cap_patgen = {1, 0, 3}; ts_sync_time (default 0, board 300 s).
2. `vcap_host_drv_probe` reads `host-id` from DT. It accepts only
   run_mode = 1 (LLI) and fails with -EINVAL otherwise. It then calls
   `vcap_drv_lli_init`.
3. `vcap_drv_lli_init` creates the proc nodes `vcap316/vcap0/{vg_info,
   scaler_rule, frame_filter}` and the videograph entity. With sys_mode = 1
   (the default) it stops there. The hardware is brought up later, when the
   HDAL library calls `vcap_kdrv_host_init`; that call carries its own
   vi_mode and MD settings (interface version 0x301) and then runs
   `vcap_drv_host_dev_construct` and `vcap_drv_host_dev_init` [read].
4. `vcap_drv_host_dev_construct` only creates the device if power_mode = 1
   or at least one vi_mode is non-zero. It also requires
   `vcap_plat_is_vcap_available()`, which calls
   `efuse_check_available_extend2(0x1005, 0, 0x22041508)` and must return 1.
   That eFuse check is the SKU gate saying "VCAP present". If it fails, no
   device, IRQ or clock is set up [read].

### 4.2 Bring-up of clocks and power (`vcap_lli_construct`) [read]

1. `ioremap(base, 0x17000)` and `request_threaded_irq(SPI4, shared)`.
2. Master clock:
   - get "vcap_mclk";
   - get its parent by `mclk[0]`: 0 = "pll19", 1 = "pll0";
   - for pll19, `clk_round_rate` + `clk_set_rate(pll19, mclk[1])`
     (450 MHz default);
   - `clk_set_parent(vcap_mclk, parent)` and prepare/enable.
3. "vcap_aclk_m0", "vcap_aclk_m1" and "vcap_aclk_m2" (AXI master ports of
   DMA0/1/2): prepare/enable. In DT they are gates at CG offset 0x78
   bits 0/1/2 on pll0, 500 MHz.
4. Pattern-generator clock:
   - get "vcap_patclk";
   - look up the timing of norm cap_patgen[2];
   - set its parent by cap_patgen[1]: 0 = "pll9", 1 = "pll6", 2 = "pll11";
   - round/set the rate to the norm's clock and prepare/enable;
   - read the rate back to compute the pattern frame rate.
5. `vcap_plat_set_sram_shutdown(0, 0)` calls `nvt_disable_sram_shutdown(20)`,
   which powers up the VCAP SRAMs.
6. `vcap_dev_config_hw_capability` reads 0x67DC.
7. The LLI SRAM 0x10000..0x16FFC is zeroed with 32-bit writes.
8. LLI slots are allocated (7.2), then the software queues are set up.

The DT lists all ten clocks (`vcap_aclk_m0..2, vcap_mclk, vcap_patclk, pll0,
pll6, pll9, pll11, pll19`). `vcap_plat_set_axiclk`,
`vcap_plat_set_mclk_gate`, `vcap_plat_set_reset`, `vcap_plat_set_mclk_src`,
`vcap_plat_set_dma_traffic_ctrl` and `vcap_plat_set_dma_qos` are empty on
this platform, so there is no separate reset line or CG register access
beyond the clk framework. The block reset is the soft reset 0x6400 bit 2
[read].

### 4.3 Power-down (`vcap_lli_deconstruct`, power_mode = 0 "auto power down") [read]

1. Stop all 4 paths of all 16 channels and disable MD on running channels.
2. Capture disable: 0x6404 bit 24 = 0.
3. Free the IRQ and the MD buffers.
4. Disable and put the clocks: patclk, aclk_m2, aclk_m1, aclk_m0, then mclk.
5. `nvt_enable_sram_shutdown(20)`.

In KDRV mode this runs from `vcap_kdrv_host_uninit` when the library closes
the device. power_mode = 1 creates the device at probe, without waiting for
the library, and keeps it on [inf from 4.1].

### 4.4 Pinmux (`vcap_plat_set_vi_pinmux`) [read]

The pinmux is owned by the TOP controller. The driver reads the pinmux word
for function id 8 (capture) with `nvt_pinmux_capture` and updates it with
`nvt_pinmux_update`.

With `cap_pinctrl` = 1 ("by device tree") the driver only compares the
pinmux word against the one it would want and warns if they differ. The
default is 0 (the driver writes it). The board DT has `top/vcap { pinmux =
<0>; }`.

Word layout:

| Bits | Meaning |
|---|---|
| 0..3 | capture port 0..3 enabled. BT1120 on VI0 sets bits 0 and 1; on VI2 bits 2 and 3 |
| 9:8 | VI0 clock pin: 0x100 = pin 0, 0x200 = pin 1, 0x400 = pin 2 (BT1120) |
| 11:10 | VI1 clock pin |
| 13:12 | VI2 clock pin |
| 15:14 | VI3 clock pin |
| 24 | alternate clock pin 3 |

### 4.5 vi_dup (vcap316_common param, board 0)

`vcap_plat_get_vi_dup_idx` maps a source VI to a shadow VI that receives the
same input, so that one camera can have 8 output paths:

- BT656 modes: VI0 to VI2, VI1 to VI3.
- BT1120: VI0 to VI1, VI2 to VI3.

The shadow VI is programmed like a normal VI. The kdrv mask calls mirror
windows onto it. It is disabled on this board.

---

## 5. VI port configuration

The VI settings come from the AD driver, which registers through
`vcap_input_device_register`. In KDRV mode vi_mode can also come from HDAL.
Each VI is applied by `vcap_dev_vi_global_setup` and each channel by
`vcap_dev_vi_ch_setup` [read].

**vi_mode** (host param / HDAL value) to the hardware TDM field: values
1..7 map to TDM 1..7; 4 and 8 both become 4; anything else becomes 0. The
input layer's TDM enum is the same list:

| Input TDM | Name | Channels used |
|---|---|---|
| 0 | 1CH_BYPASS | ch0 from P0 |
| 1 | 4CH_MUX | 0,1,2,3 from P0 |
| 2 | 2CH_DUALEDGE | ch0 rising, ch2 falling |
| 3 | 2CH_MUX | ch0, ch2 from P0 |
| 4 | 2CH_2P_BYPASS | ch0 from P0, ch2 from P1 |
| 5 | 4CH_2P_MUX | ch0, ch1 from P0; ch2, ch3 from P1 |
| 6 | 3CH_2P_MIX1 | ch0 from P0; ch2, ch3 from P1 |
| 7 | 3CH_2P_MIX2 | ch0, ch1 from P0; ch2 from P1 |
| 8 | 1CH_2P_DUP | duplicate of P0 on P1, hardware TDM 4 |

The module-parameter text (0 Disable, 1 1CH, 2 2CH, 3 4CH, 4 2CH_2P, 5 4CH_2P,
6 3CH_2P_0, 7 3CH_2P_1) is the host's own numbering. It is passed through
unchanged and only decides which channels exist [read: init_module, lli_construct].

**Sequence per VI** (`vcap_dev_vi_global_setup`):

1. Write VI_CTRL = tdm | chid << 6 | 0x80000.
2. For each active sub-channel, set the format bits [2:0] and dual-edge
   bit 8 of VI_CH_CFG.
3. Pulse both demux resets (VI_CTRL bits 4 and 5, about 1 ms).

**Per channel** (`vcap_dev_vi_ch_setup`):

1. Write VI_CH_CFG with format, progressive, YC swap, dual edge, measure
   enable, capture style, H scaling and DS2.
2. Write VI_CH_SIZE (2.6).
3. Set or clear 0x6460 bit ch from the channel's data source (VI or
   PatGen).
4. Software keeps the frame rate (default 30), the timeout (default
   1000 ms) and the original size.

**BT.656 vs BT.1120:**

- BT.656: 8-bit data on one capture port, format 0, YCbCr multiplexed.
  Up to 4 channels on one port by time multiplexing, separated by the
  channel id in the EAV/SAV 4th byte (chid mode 1), by a byte in the H-active
  part of V-blank (2) or by the H-blank (3).
- BT.1120: 16 bits on two capture ports (XCAP0_1 or XCAP2_3, pinmux
  mode 3), format 1, 1CH_BYPASS only.

**Clock edge and delay:**

- Delay: 0x6200 byte [3:0] plus enable bit 7.
- Inversion: 0x6200 byte bit 6.
- Dual-edge latching: VI_CH_CFG bit 8 for format 3, or TDM 2 (P0 rising
  edge, P1 falling edge).
- The clock divider has no register on this chip
  (`vcap_plat_set_vi_clk_divider` only validates).

**chid_chk (host param {1, 10}).** With channel-id extraction in a
multiplexed mode the tasklet counts disagreements between the detected id
and the expected channel. Beyond the threshold (10) it logs "vi#%d chid
detect swapped" and swaps the header-watch assignment (VI_CTRL bits 13:12,
`vcap_dev_vi_global_set_hdr_watch`) [read: strings and hdr_watch; inf on the
exact trigger].

**Sync loss.** 0x664C bits 0..7 report demux sync. 0x6640 reports "no
clock". The measure function (8.4) gives the incoming H and V counts.

---

## 6. Channels and paths

Every channel has 4 independent paths. The pipeline of one path is:

source crop (SC) -> scaler (SD) -> mask windows -> target crop (TC) ->
border extension -> DMA writer.

Parameters change only through the LLI update list (7.4), so they take
effect at a frame boundary. The CPU writes them directly only on first start
(`vcap_dev_ch_param_init`) and at stop.

**Defaults on first start** (`vcap_dev_ch_param_init`) [read]:

- B+0x00..0x0C = 0.
- MD buffer addresses at B+0x1F0..0x1FC.
- MD region set for the VI size (`vcap_md_switch_region`).
- For each path:
  - SC = full VI size (width & ~3, capped at 0xFF8);
  - SD identity: steps 0x1000, divisors 0x1000, h_avg 8, v_avg 2,
    coefficients {0,0,0,64};
  - SD_CTRL = 0x100;
  - SD_OUT is not written here;
  - TC = full size;
  - EXT = 0.

**Scaler math** [read]:

- `vcap_dev_scaler_get_h_divisor(src, dst)`: 0x1000, 0x800, 0x555, 0x400,
  0x333, 0x2AB, 0x249 or 0x200 for ratios up to 1, 2, 3, 4, 5, 6, 7, and
  above 7.
- `get_v_divisor` (YUV422): 0x1000, 0x800, 0x555 or 0x400 for ratios up to
  1, 2, 3, and above 3. For YUV420: 0x1000, 0x555 for ratios up to 1.5, and
  0x400 above.
- `get_h_average`: 0x08 (ratio up to 1), 0x18 (up to 2), 0x38 (below 3),
  0x1C (exactly 3), 0x3C (up to 4), 0x7C (below 5), 0x3E (exactly 5),
  0x7E (up to 6), 0xFE (below 7), 0x7F (exactly 7), 0xFF (above 7).
- `get_v_average` (YUV422): 2 (up to 1), 6 (up to 2), 0xE (below 3),
  7 (exactly 3), 0xF (above 3). For YUV420: 2 (up to 1), 0xE (below 1.5),
  7 (exactly 1.5), 0xF (above).
- Maximum down-scale is 16x in each direction [SDK]. Output width is a
  multiple of 4, minimum 64.

**scaler_rule (/proc/vcap316/vcap0/scaler_rule)** [read:
`vcap_dev_scaler_get_ratio_rule_param`, proc write/show]. There are 17
rules, one per down-scale ratio band:

| Rule | Ratio band |
|---|---|
| 0 | 1.00x (no down-scale) |
| 1..12 | up to 1/1.25, 1/1.5, 1/1.75, 1/2, 1/2.25, 1/2.5, 1/2.75, 1/3, 1/3.25, 1/3.5, 1/3.75, 1/4 |
| 13 | up to 1/5 |
| 14 | up to 1/6 |
| 15 | up to 1/7 |
| 16 | below 1/7 |

Each rule holds: map select, H/V luma algorithm (0 auto, 1 bypass, 2 LPF,
3 LPF+bilinear), H/V chroma algorithm (0 auto, 1 bypass, 2 bilinear,
3 average), H_COEF[4] and V_COEF[4].

For each path the H ratio picks the rule that supplies the H algorithms and
H_COEF. The V ratio picks the rule that supplies the V algorithms, V_COEF
and the map select. The four coefficients are a symmetric 7-tap filter
c0 c1 c2 c3 c2 c1 c0 with 2*(c0+c1+c2)+c3 = 64.

Built-in defaults:

- all rules: map 1, algorithms 0;
- V_COEF: {0,0,0,64} for rule 0, {0,0,20,24} for rules 1..16;
- H_COEF:

  | Rule | H_COEF |
  |---|---|
  | 0 | {0,0,0,64} |
  | 1 | {0,0,3,58} |
  | 2 | {0,0,7,50} |
  | 3 | {0,0,11,42} |
  | 4 | {0,1,13,36} |
  | 5 | {0,2,15,30} |
  | 6 | {1,4,15,24} |
  | 7 | {1,5,15,22} |
  | 8..10 | {2,7,14,18} |
  | 11 | {3,8,13,16} |
  | 12 | {4,8,13,14} |
  | 13 | {4,9,12,24} |
  | 14..16 | {6,9,11,12} |

Proc write syntax: `rule param v0 v1 v2 v3`, where param 0 = MAP,
1 = H/V luma algorithm, 2 = H/V chroma algorithm, 3 = H_COEF, 4 = V_COEF.

The board script sets V_COEF for rules 1..4 to {0,0,3,58}, {0,0,3,58},
{0,0,7,50} and {0,0,15,34} (`echo 1 4 0 0 3 58` and so on).

**Output formats** (SUBCH bit 11 and bit 8):

| Format | Layout | Alignment |
|---|---|---|
| YUV422 packed | 2 bytes per pixel, byte order from the VI YC swap [inf: UYVY/CbYCrY as on the BT.656 bus] | width multiple of 4 |
| YUV420 semi-planar | Y plane, then interleaved CbCr plane at DMA_UVOFS | width multiple of 8, height even |
| DPCM-compressed 422/420 | compressed lines | width multiple of 32 |

Start address, line skip and UV offset are 8-byte aligned (`& ~7`) [read].

**Field and frame:**

- The VI capture style picks which fields are captured (2.6).
- For interlaced input written as a frame, DMA_ADDR1 is the address of
  line 1 and DMA_SKIP includes one extra line, so the two fields
  interleave.
- STATUS0 bit 5 reports frame (1) or field (0); bit 4 reports top (0) or
  bottom (1).

**Frame-rate control.** It is done in software: each path has a rate
counter and threshold. The tasklet links tables only for frames it wants;
otherwise it parks the path on null tables or dummy tables. There is no
hardware frame-skip register [read: tasklet; SDK `vcap_path_t`].

**Enable, disable, shadow update** [read]:

- **Start a path** (`vcap_lli_start` and the tasklet):
  1. Run `vcap_dev_ch_param_init` on the first path of the channel.
  2. Mark the path RUN.
  3. The tasklet links the first job (7.4).
  4. If 0x6408 bit ch is clear, or every path reads idle, toggle the
     channel enable (`vcap_dev_ch_enable_toggle`): clear 0x6408 bit ch, set
     it again, and re-enable measure. If 0x6734 bit ch ("2nd enable") still
     reads 1, first pulse the channel's path-stop bits
     (`vcap_dev_ch_2nd_disable`).
- **Stop a path** (`vcap_lli_stop`):
  1. Set the PATH_STOP bit.
  2. Clear the SUBCH halfword.
  3. Fail the queued jobs.
  4. Replay any pending UPDATE commands by CPU (masked writes).
  5. Free its tables.
  6. Write a new NULL table into LL_NEXT and LL_CUR.
  7. Clear the PATH_STOP bit.

  An alternative "keep LLI, block DMA" mode instead sets SUBCH bit 12 in
  every pending table and in the live SUBCH.
- **Shadow update**: registers that changed are queued as UPDATE commands
  and executed by the hardware when it loads the next frame's list. The
  driver then commits its shadow copy (`vcap_dev_ch_param_sync`).

---

## 7. DMA and LLI

### 7.1 Run mode

`run_mode` 0 (SSF, single-shot fire) is **not implemented** in this build:
host0 refuses it, and common.ko contains no SSF frame path. Its only remnant
is the SINGLE_FIRE pulse (0x6404 bit 28) used once after init and reset. All
capture runs in LLI mode [read: `vcap_host_drv_probe`, `vcap_dev_single_fire`].

### 7.2 LLI memory

The LLI memory is the on-chip SRAM at block offset 0x10000..0x16FFF:
0xE00 slots of 8 bytes, accessed by the CPU with 32-bit MMIO.

Command pointers are **block offsets**: 0x10000 + slot*8, 17 bits. The
16-bit LL_CUR/LL_NEXT registers hold slot*8 with the 0x10000 implied. The
vendor gets them by masking the kernel virtual address of the slot, which
works because its mapping is 128 KiB aligned; an open driver should
compute them as offsets [read + inf].

Allocation is a software convention (`vcap_lli_construct`). For each channel
that exists, and each path:

- 4 **normal** tables of 8 slots each;
- 5 **null** tables of 1 slot each.

That is 37 slots per path and 148 per channel. The remaining slots, up to
0xE00, form a global pool of 12-slot **update** tables. The only alignment
needed is 8 bytes.

### 7.3 Command format (one slot)

| Word | Contents |
|---|---|
| +0 | DATA |
| +4 | CTRL: [31:29] opcode, [28:24] channel, [23:20] byte enables (UPDATE/NULL) or [23:22] path (STATUS/NEXT), [19:0] register offset or target pointer |

| Op | Name | Use |
|---|---|---|
| 0 | NULL | End of list / park point. CTRL = channel, byte enables and the offset of the path's SUBCH halfword (byte enables 0x3 for even paths, 0xC for odd); DATA = 0. [inf] It also writes 0 into that halfword, so a parked path stops writing |
| 1 | STATUS0 | Placeholder (DATA 0, CTRL = op \| ch \| path). Hardware overwrites both words at frame end |
| 2 | UPDATE | Masked register write: reg = (reg & ~M) \| (DATA & M), with M built from byte enables (bit n = byte n). Any block offset, including 0x6xxx globals |
| 3 | STATUS1 | Placeholder like STATUS0 |
| 4 | NEXT_LLI | Target = first command of the next frame's list. The hardware ends loading for this frame and remembers the target (into LL_NEXT) [inf] |
| 5 | NEXT_CMD | Jump: continue executing at target now |

**Hardware write-back of STATUS0** (slot 0 of each normal table) [read: irq
handler; names from SDK].

STATUS0 DATA:

| Bit | Meaning |
|---|---|
| 0 | ready |
| 1 | DMA FIFO overflow |
| 2 | SD parallel job overflow |
| 3 | pair 1st field |
| 4 | bottom field |
| 5 | frame mode |
| 6 | measure valid |
| 7 | measure region |
| 8 | VI FIFO full |
| 9 | pixel lack |
| 10 | pixel fatal lack |
| 11 | line lack |
| 12 | channel-memory overflow |
| 13 | SD fail |
| 14 | SD job overflow |
| 15 | 1st field error |
| 31:16 | channel hardware frame counter |

STATUS0 CTRL:

| Bits | Meaning |
|---|---|
| 12:0 | measured H count |
| 13 | MD-related, same counter as 0x6718 |
| 14 | check 0x6618 |
| 15 | check 0x6640/0x6644 |
| 16 | TC ping-pong memory error |
| 17 | TC prefix id mismatch |
| 18 | TC prefix authentication error |
| 19 | TC pre-stage error |
| 20 | SD prefix decode error |
| 21 | SD parameter error |
| 23:22 | path |
| 28:24 | channel |
| 31:29 | 1 |

**Hardware write-back of STATUS1** (slot 1):

- DATA: timestamp at frame end, the same counter as 0x6704 (ms) [inf unit].
- CTRL:

  | Bits | Meaning |
  |---|---|
  | 12:0 | measured V count |
  | 13 | MD DMA done |
  | 14 | SD done |
  | 15 | DMA write done |
  | 16 | MD done |
  | 17 | MD scene change |
  | 18 | MD tamper |
  | 19 | MD read jam |
  | 20 | MD write jam |
  | 21 | MD active for this frame |
  | 23:22 | path |
  | 28:24 | channel |
  | 31:29 | 3 |

### 7.4 Building, firing, chaining, done

`vcap_lli_putjob` only queues the job (16-entry FIFO per path). The tasklet
does the rest. For each path in RUN with a queued job and a free normal
table [read]:

1. Compute SC/SD/TC/EXT/DMA_W and the other parameters for the job. Every
   register whose shadow value changed goes into the channel's update list
   (at most 56 entries). The halfword registers B+0x18/0x20 use byte enables
   0x3 or 0xC.
2. Fill a normal table:

   | Slot | Command |
   |---|---|
   | 0 | STATUS0 placeholder |
   | 1 | STATUS1 placeholder |
   | 2 | UPDATE DMA_ADDR0 |
   | 3 | UPDATE DMA_ADDR1 |
   | 4 | UPDATE DMA_SKIP |
   | 5 | UPDATE DMA_UVOFS |
   | 6 | UPDATE the path's SUBCH halfword (byte enables 0x3/0xC; value << 16 for odd paths) with bit 1 set |
   | 7 | chain command |

3. If the update list is not empty, take ceil(n/11) update tables. Each
   holds up to 11 UPDATEs plus a NEXT_CMD to the next one. Slot 7 of the
   normal table jumps into the first update table with NEXT_CMD.
4. Take a fresh null table and write a NULL command into it.
5. End the chain (slot 7, or the last update table) with NEXT_LLI pointing at
   that null table.
6. **Fire**: overwrite the null table the path is currently parked on, the
   tail of its chain, with NEXT_CMD to the new normal table. This one 8-byte
   store hands the frame to the hardware.
7. Record the link time (from 0x6704). If the channel was idle, kick it
   through 0x6408 (section 6).

The resulting chain is

`null0 -NEXT_CMD-> normal1 [-NEXT_CMD-> upd...] -NEXT_LLI-> null1 -NEXT_CMD-> normal2 ... -NEXT_LLI-> nullN (NULL: parked)`.

**Dummy tables** (`vcap_lli_wrap_dummy`) have the same shape without buffer
addresses, and their SUBCH value has bits 1 and 12 set: the frame is
captured but not written. A dummy-loop table's null slot is NEXT_LLI back
to itself, so it repeats.

**Done condition** [read: irq handler]. A frame on (ch, p) is complete when
both of these hold:

- 0x663C bit ch was set since the last acknowledge;
- the oldest linked normal table's STATUS0 DATA has bit 0 set, with a
  matching channel/path in both STATUS words.

The handler then checks the frame:

- It fails the frame if a non-filtered error bit is set, or if the STATUS1
  timestamp is within 0..5 ms of the link time ("null frame").
- If the newest table is ready while an older one is not, it reports "jump
  table update" and fails the frame.
- The null slot that led into the table must hold DATA 0 and CTRL low 16
  bits equal to the table's slot offset. Then the null slot, the update
  tables and the normal table are freed and the job is finished with the
  STATUS1 timestamp.

**Timeouts.** A channel with linked tables and no completion for 1000 ms
(counted in ticks) is stopped and restarted. A "fatal reset" path runs a
full `vcap_dev_reset` and re-init; no trigger for it was found [read:
tasklet].

---

## 8. MD, mask, palette, pattern generator, measure, timers

### 8.1 Motion detection (cap_md = {1, 128, 128, 0})

Registers (C = ch*0x240) [read: `vcap_md_init`, `vcap_md_set_region`,
`vcap_md_set_param`; field names from proc strings; defaults match the SDK].

| Offset | Fields |
|---|---|
| C+0x138 | [11:0] x start (multiple of 8), [27:16] y start |
| C+0x13C | [5:0] MB width (16 or 32), [13:8] MB height (= width), [23:16] x_num-1, [31:24] y_num-1 (2..256 MBs) |
| C+0x140 | [15:0] DxDy = 8192/(size*size), [30:16] TBG. Default 0x73320020 |
| C+0x144 | [11:8] time period, [16] tamper type (0 edge, 1 intensity), [31:24] scene-change threshold. Default 0x40000A00 |
| C+0x148 | [7:0] tamper edge texture threshold, [15:8] edge window threshold, [23:16] average texture threshold, [31:24] average window threshold. Default 0x4646401E |
| C+0x14C | [1:0] output mode: 0 any, 1 odd field, 2 even field, 3 skip next |
| C+0x150+n*0x10 (level n = 0..3) | +0: [14:0] alpha, [30:16] 32768-alpha (default 0x7FE00020); +4: [0] model update, [5:1] TB, [10:6] sigma, [15:11] TG, [31:16] prune (default 0x00334E72); +8: [7:0] luma diff threshold, [15:8] texture ratio, [26:16] texture diff, [31:27] texture threshold bits 4:0 (default 0x00007F00); +C: [5:0] texture threshold bits 10:5, [17:6] GM_MD2 threshold, [31:18] init weight (default 0x00800C80) |
| C+0x1F0 | GAU buffer, 16-byte aligned |
| C+0x1F4 | LVL buffer |
| C+0x1F8 | EVT buffer |
| C+0x1FC | EVT buffer again (same value) |
| 0x6438 / 0x643C | enable / reset bit per channel |

**Region** (`vcap_md_switch_region`):

- MB size is 32 if the source is wider than 2048 or larger than 1080p,
  else 16 (or the user's choice).
- x_num = w/size and y_num = h/size, starting at origin 0.
- x_num is capped by the VI mode: 120 for modes 1 and 5; 240 for 2, 3 and 4;
  240 or 120 per sub-channel for 6 and 7.
- Both counts are then capped by cap_md (MB_X_NUM_MAX = cap_md[2],
  MB_Y_NUM_MAX = cap_md[1]).

**Buffers in DDR** (per channel; X, Y = cap_md maxima, by default one
allocation for all channels: all GAU, then all EVT, then all LVL) [read:
`vcap_md_buf_alloc`, event/level proc]:

| Buffer | Size | Layout |
|---|---|---|
| GAU | X*Y*32 + 16 bytes | 32 bytes of model state per MB, then a 16-byte trailer |
| EVT | Y*64 bytes | 64 bytes per MB row; 2 bits per MB, 16 MBs per LE 32-bit word; bit 0 = learning-based event, bit 1 = difference event, **active low**: 0 is the event, 1 none [read: `vendor_md_get_result` in the SDK's `libvendor_cv` (`vendor_md.o`), and the same code linked into NA51103's App and NA51068's Sofia, returns `~(evt[row*64 + x/4] >> (md_type + 2*(x%4))) & 1`, md_type 0 learning, 1 difference; the SDK sample counts a 1 there as motion] |
| LVL | Y*64 bytes | same 2-bit layout; the value selects level set 0..3 for the MB (written by software) |

**Enable** (`vcap_md_enable`): only when the channel was initialised and all
three buffers are set. Set 0x6438 bit ch and 0x643C bit ch.

**Disable**: clear 0x6438 bit ch.

**Status**: while the channel is busy MD status arrives in STATUS1; while it
is idle, in 0x6620..0x6634.

**What the parameters mean** [SDK `vcap_md.h` comments and defaults; the
algorithm is in hardware, the vendor module only moves the fields, so this
is the reading qemu-bench models, approximate]: the learning-based event
(EVT bit 0) is an adaptive mixture of Gaussians (Zivkovic): alpha / one
minus alpha the update rate, TB and TG the squared Mahalanobis thresholds
for "background" and for "this component takes the sample", TBG (29490 =
0.9 in Q15) the background ratio, sigma the deviation and the initial
weight the weight of a new component, prune (`alpha x CT x 32`, CT 0.05)
what a component loses each frame; the luma / texture thresholds and the
texture ratio gate it. The difference-based event (bit 1) is over GM_MD2
("md threshold for difference base"), updated every Time_Period MD frames
(default 10: tests that want it every frame set 1). Tamper: edge-based,
the windows whose edge strength is under the edge texture threshold;
intensity-based, those whose mean Y is under the average threshold;
tamper when they are at least the window threshold in 128ths (over 128:
off). Scene change: more than Scene_Change_Thres / 256 of the MBs
foreground; the models start again.

### 8.2 Mask windows and palette

- **Palette** at 0x6300 + i*4, i = 0..7: [23:16] Cr, [15:8] Cb, [7:0] Y.
  `vcap_palette_init` loads:

  | Index | Colour | Value |
  |---|---|---|
  | 0 | white | 0x8080EB |
  | 1 | black | 0x808010 |
  | 2 | red | 0xF05A52 |
  | 3 | blue | 0x6EF029 |
  | 4 | yellow | 0x9210D2 |
  | 5 | green | 0x515B51 |
  | 6 | brown | 0xA15B51 |
  | 7 | blue | 0x3FCB69 |

- **Mask windows**: 8 per channel, layout in 2.8. Coordinates are in the
  channel's capture frame (field lines when interlaced). Each window is
  drawn into the paths whose bit is set in MASK_Y[31:28], with the palette
  colour and alpha.
- `vcap_mask_set_vp_win` scales a window given on a virtual plane bg_w x
  bg_h to the source size:
  - x rounded down to even;
  - width rounded up to a multiple of 4;
  - y and height rounded up;
  - halved for interlaced input.
- While the channel is busy, mask changes go through the LLI update list
  instead of direct writes [read].

### 8.3 Pattern generator (cap_patgen = {1, 0, 3}) [read: `vcap_dev_patgen_*`]

| Offset | Fields |
|---|---|
| 0x6404 bit 25 | enable |
| 0x6480 | [1:0] mode (0 fixed, 1 LFSR, 2 random repeat), [2] load strobe (write 1 then 0), [7:4] pixel-out interval, [15:8] V-blank lines, [27:16] H-blank bytes |
| 0x6484 | [12:0] width, [28:16] height |
| 0x6488 | fixed pattern, YCrYCb with Cb in the LSB (SDK default 0x10801080, black) |
| 0x648C | LFSR seed (SDK default 0x12345678) |
| 0x6460 bit ch | channel ch takes PatGen data |
| 0x665C bits 28/29 | frame start / end flags |

**Init** (`vcap_dev_patgen_init`):

1. Clear the enable bit.
2. Write 0x6484, 0x6488 and 0x648C.
3. Write 0x6480 with the load strobe set, then with it clear.
4. Set the enable bit if cap_patgen[0] is set.

**Norm table:**

| Norm | Width x Height (0x6484) | V-blank | H-blank | Interval | Clock | fps |
|---|---|---|---|---|---|---|
| 0 | 640x480 | 20 | 640 | 4 | 24 MHz | 25 |
| 1 | 640x480 | 20 | 320 | 4 | 24 MHz | 30 |
| 2 | 640x720 | 30 | 700 | 2 | 37.125 MHz | 25 |
| 3 | 1280x720 | 30 | 740 | 4 | 74.25 MHz | 30 |
| 4 | 960x1080 | 45 | 720 | 2 | 74.25 MHz | 25 |
| 5 | 960x1080 | 45 | 280 | 2 | 74.25 MHz | 30 |
| 6 | 960x1080 | 45 | 720 | 4 | 74.25 MHz | 25 |
| 7 | 960x1080 | 45 | 280 | 4 | 74.25 MHz | 30 |
| 8 | 1920x1080 | 45 | 560 | 4 | 74.25 MHz | 15 |

fps = clk / ((H + V-blank) * (H-blank + 2*W)) holds for every row.

The default {1, 0, 3} free-runs 720p30 from pll9. It has no effect on
capture unless a channel's 0x6460 bit is set.

### 8.4 Measure [read: `vcap_dev_ch_set_measure_region`, irq handler]

- Enable with VI_CH_CFG [10:9] = 10 (active region) or 11 (blanking region).
- Done: 0x6664 bit ch, with the result at 0x6680+ch*4 (H [13:0],
  V [28:16]) while idle; while busy it comes in STATUS0/STATUS1 CTRL
  [12:0] with STATUS0 bit 6.
- The driver corrects the H count by format: -2 for format 1, raw for 3,
  +1 for 5, x2 for 7, -1 for the others.

### 8.5 Timestamp and sync timers [read: `vcap_dev_sync_and_timestamp_timer_init`, `vcap_lli_ts_timer_auto_sync`]

**Init:**

1. 0x6400 |= bit 3.
2. Write 0 to 0x6458, 0x645C and 0x6468.
3. 0x6458 = tclk_freq/1000 - 1 (11999: 1 kHz timestamp ticks).
4. 0x6468 = tclk_freq/sync_time_div - 1 (default 199999 at 60 Hz;
   board 133332 at 90 Hz).
5. 0x6400 &= ~bit 3.

After capture enable, 0x645C is loaded with `get_nvt_jiffies()` so that
frame timestamps follow system time.

**Resync.** Every ts_sync_time seconds (board 300) the tasklet writes
0x645C = `get_nvt_jiffies()` again. The proc node ts_timer accepts "98 N"
to set the period to N seconds and "99" to resync now.

The sync tick (0x664C bit 16) is the interrupt source (section 3).

---

## 9. Minimal bring-up: one channel, 1080p25 BT.1120 on VI0

This follows the vendor order [read: `vcap_lli_construct`,
`vcap_lli_dev_init`, `vcap_dev_vi_*`, `vcap_dev_ch_param_init`, tasklet].
Assumptions: VI0 = TDM 1CH_BYPASS, source XCAP0_1, clock pin 0, 1920x1080
progressive, path 0, YUV420 output to a buffer at PA `Y` with pitch 1920.
LL slot numbers assume channel 0 is the first channel that exists.
`delay` means about 1 ms.

**Platform**

1. eFuse check passes; pinmux function 8 bits 0, 1 and 0x100 set.
2. Clocks: vcap_mclk parent pll19 at 450 MHz, enabled; aclk_m0, aclk_m1,
   aclk_m2 enabled; vcap_patclk parent pll9 at 74.25 MHz, enabled.
3. `nvt_disable_sram_shutdown(20)`.
4. Read 0x67DC.
5. Write 0 to every word of 0x10000..0x16FFC.

**Reset** (`vcap_dev_reset`)

6. If 0x6404 bit 24 is set: 0x6404 |= 0x700, then poll until
   (0x6618 & 0x40404) == 0x40404 (at most 10 times with delays).
7. 0x6404 &= 0xEEFFFFFF.
8. 0x6400 |= 0x4; delay; 0x6400 &= ~0x4.
9. For i = 0..15: 0x6400 = (0x6400 & ~0x1F00) | i<<8 | 0x13. Then restore
   the original [12:8] (with 0x13 kept).
10. 0x6618 = 0x40404.

**Defaults** (`vcap_dev_set_reg_default`)

11. 0x6400 = 0x8; 0x6404..0x64AC = 0, with 0x6450 = 0x6454 = 0x40104010.
12. 0x6000, 0x6028, 0x6050, 0x6078 = 0x80000; the other VI words = 0.
13. 0x6200..0x621C = 0 and 0x6300..0x631C = 0.
14. 0x6500..0x655C = 0xFFFFFFFF.
15. 0x6600..0x667C = 0xFFFFFFFF; 0x6680..0x67EC = 0, with 0x6718 =
    0xFFFFFFFF.
16. 0x0000..0x23FC = 0.

**MD and palette**

17. For each existing channel: C+0x140 = 0x73320020, C+0x144 = 0x40000A00,
    C+0x148 = 0x4646401E, C+0x14C = 0; level n: 0x7FE00020, 0x00334E72,
    0x00007F00, 0x00800C80.
18. 0x6300..0x631C = the 8 palette colours (8.2).

**LL pointers and null tables**

19. For each path p of channel 0:
    - B+0x230+2p = 0 (halfword);
    - take null slot N_p and write [N_p] = {DATA 0, CTRL (0<<24) |
      (be<<20) | (p/2)*4} with be = 0x3 for even p, 0xC for odd p;
    - B+0x238+2p = N_p*8 (halfword).

    Channels with no LLI slots get LL_NEXT = 0.

**Global setup**

20. 0x6400 = (0x6400 | 0x02000000 | 0x04000000) & ~0x08000000.
21. 0x6404 = (0x6404 & ~0x00300000) | 0x00100000.
22. 0x6460 = 0 (no channel on PatGen).
23. 0x6464 = 0.

**Timers**

24. 0x6400 |= 0x8; 0x6458 = 0; 0x645C = 0; 0x6468 = 0.
25. 0x6458 = 11999; 0x6468 = 133332; 0x6400 &= ~0x8.

**PatGen** (cap_patgen default, norm 3)

26. 0x6404 &= ~bit 25.
27. 0x6484 = 720<<16 | 1280; 0x6488 = pattern; 0x648C = seed.
28. 0x6480 = 740<<16 | 30<<8 | 4<<4 | 0x4 | mode; then the same value
    without 0x4.
29. 0x6404 |= bit 25.

**Start**

30. 0x6404 |= bit 24 (capture enable).
31. 0x645C = current ms time.
32. 0x6404 |= bit 28 (single fire; self-clears).
33. 0x654C &= ~bit 16 (unmask the sync tick). The IRQ now fires at 90 Hz.

**VI configuration** (when the AD driver registers)

34. Input mux:
    - 0x6200 byte 0 = clock delay | 0x80 (if delay != 0) | 0x40 (if
      inverted);
    - 0x6208 = CLK0_SEL0 0, CLK2_SEL0 0, DAT0_LO8 0, DAT0_HI8 4 (bit 16),
      DAT2_LO8 4 (bit 17), DAT2_HI8 0 (= 0x00030000 plus any SEL1/swap
      bits) [inf, see 2.7].
35. 0x6000 = 0 (TDM) | 1<<6 (chid: forced to 1 when not 0/2/3) | 0x80000.
36. 0x6008 = (0x6008 & ~7) | 1 (BT1120), bit 8 clear.
37. Demux reset: 0x6000 |= 0x30; delay; 0x6000 &= ~0x30.
38. 0x6008 = 0x00001411 (format 1, progressive, measure on, style 1).
39. 0x600C = 1080<<16 | 1920.
40. 0x6460 bit 0 = 0.

**Channel 0 first start** (`vcap_dev_ch_param_init`)

41. B+0x00 = B+0x04 = B+0x08 = B+0x0C = 0.
42. B+0x1F0/0x1F4/0x1F8/0x1FC = MD GAU/LVL/EVT/EVT addresses (& ~0xF).
43. MD region: C+0x138 = 0; C+0x13C = (1080/16-1)<<24 | (1920/16-1)<<16 |
    16<<8 | 16 (x_num = 120, y_num = 67); C+0x140 low half = 32.
44. For p = 0..3:
    - B+0x68+8p = 1920<<16; B+0x6C+8p = 1080<<16;
    - B+0x88+0x20p = 0x100; B+0x8C+0x20p = 0x10001000;
      B+0x90+0x20p = 0x10001000; B+0x94+0x20p = 0x0208;
    - B+0x98+0x20p = 0; B+0x9C+0x20p = 0x00400000; B+0xA0+0x20p = 0;
      B+0xA4+0x20p = 0x00400000;
    - B+0x08+4p = 1080<<16 | 1920;
    - B+0x190+8p = 1919<<16; B+0x194+8p = 1079<<16;
    - B+0x200+8p = 0; B+0x204+8p = 0.
45. MD enable (optional): 0x6438 |= 1; 0x643C |= 1.

**First job** (tasklet)

46. Normal table T (8 slots), each written as {DATA, CTRL}:

    | Slot | DATA | CTRL |
    |---|---|---|
    | T+0 | 0 | 1<<29 \| 0<<24 \| 0<<22 |
    | T+1 | 0 | 3<<29 \| 0<<24 \| 0<<22 |
    | T+2 | Y | 2<<29 \| 0xF<<20 \| 0x1B0 |
    | T+3 | Y | 2<<29 \| 0xF<<20 \| 0x1B4 |
    | T+4 | 0 | 2<<29 \| 0xF<<20 \| 0x1B8 |
    | T+5 | 1920*1080 | 2<<29 \| 0xF<<20 \| 0x1BC |
    | T+6 | 0x0802 (YUV420, run, plus the vendor's mode bits) | 2<<29 \| 0x3<<20 \| 0x000 |
    | T+7 | 0 | 4<<29 \| 0<<22 \| (0x10000 + N1*8) |

    T+7 is NEXT_LLI to a new null slot N1. If update commands are pending
    (for example SD_OUT, DMA_W = 1920 at B+0x18 with byte enables 0x3),
    T+7 is instead a NEXT_CMD into an update table that ends with this
    NEXT_LLI.
47. [N1] = NULL for (ch 0, path 0).
48. **Fire**: [N_0] = {0, 5<<29 | 0<<22 | (0x10000 + T*8)}.
49. Kick: if 0x6408 bit 0 is clear, 0x6408 &= ~1, then 0x6408 |= 1; set
    0x6008 bit 10 again (measure).

**First frame**

50. At the next tick IRQ: read the flags; 0x663C bit 0 set.
51. Read T+0: STATUS0 bit 0 = 1, CTRL[28:22] = ch 0 / path 0.
52. Read T+1: timestamp, more than 5 ms after the link time.
53. Write back the flags (W1C). The frame is delivered.

That is 53 steps (about 130 individual register and SRAM writes with the
loops expanded).

---

## 10. QEMU model notes

What a model must provide for the vendor or open driver to run:

1. **Memory**:
   - 0x0..0x16FFF as read/write registers that latch writes, except where
     noted below;
   - 0x10000..0x16FFF as plain RAM accessed with 32-bit words;
   - 0x17000..0x19FFF may read as zero.
2. **Self-clearing and handshake bits**:
   - 0x6404 bit 28 must read back 0, immediately or after one frame;
   - 0x6400 bit 2 needs no effect;
   - when 0x6404 bits 8..10 are set, 0x6618 bits 2, 10 and 18 should read 1
     (otherwise reset waits 10 ms and logs an error);
   - VI_CTRL bits 4/5 (demux reset) need no effect.
3. **Flags**: 0x6600..0x667C and 0x6718 are W1C. Masks (0x6500..) are plain
   registers. Drive SPI 4 when any flag bit is set whose mask bit is clear.
   In practice only 0x664C bit 16 is unmasked.
4. **Timers**:
   - 0x6704 = ms counter: loads from writes to 0x645C and advances at
     tclk/(0x6458+1) with tclk = 12 MHz;
   - sync tick: every (0x6468+1)/12 MHz, set 0x664C bit 16 (the IRQ). Run it
     only while 0x6400 bit 3 is clear and 0x6468 is non-zero.

   Without the tick no frame is ever retired.
5. **Status reads**:
   - 0x664C bits 0..7 should read 1 for enabled demuxes (bit vi*2+d);
   - 0x6640, 0x6644 and 0x6618 error bits read 0;
   - 0x6734 reads 0;
   - 0x67DC should report 4 VI, 8 mask windows and 4 scalers (for example
     0x00400844) [inf: only used for proc output].
6. **LLI execution.** At each emulated frame period (for example 40 ms at
   25 fps, or tied to the VI_CH_SIZE norm), for each channel with 0x6408
   bit ch and 0x6404 bit 24 set, and each path p:
   1. Start at slot LL_NEXT (B+0x238+2p). Set LL_CUR to it.
   2. Execute the commands:
      - NULL: apply the masked write of DATA (0) to the SUBCH halfword and
        stop; the path is idle (LL_CUR == LL_NEXT, SUBCH bit 1 = 0).
      - UPDATE: masked register write.
      - NEXT_CMD: continue at the target.
      - STATUS0/STATUS1: remember the slot addresses.
      - NEXT_LLI: store the target & 0xFFF8 into LL_NEXT and stop loading.
   3. If SUBCH bit 1 is set and bit 12 is clear, write the frame into DDR:
      - YUV422 (SUBCH bit 11 = 0): 2 bytes per pixel. YUV420: a Y plane plus
        interleaved CbCr at ADDR0 + DMA_UVOFS.
      - Width: SD_OUT width or TC width; height: SD_OUT/TC height. The line
        pitch is the output line bytes plus DMA_SKIP.
      - A gradient or test pattern is enough; frame contents are never
        checked by the driver.
   4. Overwrite the STATUS0 slot: DATA = 1 | (1<<5 for progressive) |
      (frame_count<<16); CTRL = 1<<29 | ch<<24 | p<<22 | measured H count.
   5. Overwrite the STATUS1 slot: DATA = the current 0x6704 value, which must
      be more than 5 ms after the link and therefore after the driver's last
      write; CTRL = 3<<29 | ch<<24 | p<<22 | 1<<14 | 1<<15 | measured V count.
   6. Set 0x663C bit ch.
7. **Keep pointers coherent**:
   - SUBCH bit 1 should read 1 while the path has a frame in flight and 0
     once it is parked on a NULL;
   - after the hand-over at a NULL slot, the driver's next store turns that
     slot into NEXT_CMD, which the model must pick up at the next frame
     start.
8. **Measure** (optional): if VI_CH_CFG bit 10 is set and the channel is
   idle, set 0x6664 bit ch and 0x6680+ch*4 = V<<16 | H.
9. **MD** (optional): leave 0x6438 effects out. STATUS1 bits 13 and 16
   matter only if MD is enabled; set them when 0x6438 bit ch is set, or the
   driver counts "MD no frame done" (a counter, not a failure). Bits 17
   (scene change) and 18 (tamper) drive the driver's tamper alarm
   (`VG_TAMPER_ALARM` / `_RELEASE` on a change). qemu-bench computes all
   of it from its camera's picture (a covered or fogged camera through
   its `cover` / `fog` properties).
10. **PatGen** (optional): 0x6404 bit 25 may toggle 0x665C bits 28/29.

---

## 11. Open questions

1. Whether the NULL command really performs its masked write of 0 to the
   SUBCH halfword, or whether the offset is only an identifier. The driver's
   busy test is consistent with the write.
2. The exact LL_CUR vs LL_NEXT roles, and bit 0 of LL_NEXT (masked with
   0xFFFE). These are inferred from usage.
3. The IRQ source is inferred to be the sync-timer tick (0x664C bit 16). Is
   there a per-frame interrupt we could unmask instead (0x663C's mask is
   0x653C by position) [inf]?
4. SUBCH bits 2, 3, 4, 9, 10 and 15. The meaning of SD_CTRL [13:0]
   sub-fields beyond "algorithm and map select from the ratio rule".
5. 0x6400 bits 0, 1 and 4 (frame-counter clear variants), VI_CTRL bit 19,
   0x6464 (channel-memory rolling) encoding.
6. VI_CH_CFG format values 5 and 7 (CSI 16-bit and BT1120 dual-edge?).
7. Input-mux data-select value table (LATn_DAT0/1 +/-), CLKx_SEL1 meaning,
   and therefore the exact 0x6208 value for BT1120.
8. Flags 0x6630, 0x6634, 0x6658, 0x6718, 0x665C (PatGen frame start/end per
   the PatGen code); STATUS0-high bit 13; 0x6440..0x644C and 0x6668/0x666C.
9. MD:
   - whether 0x643C clears itself;
   - why C+0x1FC repeats the EVT address;
   - the GAU record format;
   - the x_num caps (120 vs 240).
10. PatGen width vs pixel-out interval (the register width is half the
    nominal width for norms 2, 4 and 5).
11. Timestamp unit (ms assumed from tclk/1000) and the sync tick's other
    consumers.
12. chid_chk swap trigger details (strings and hdr_watch only).
13. The YUV422 byte order in memory (UYVY assumed from the BT.656 bus order).
14. The fatal-reset trigger: no writer of that flag was found.
15. The 0x67DC values real silicon returns.
