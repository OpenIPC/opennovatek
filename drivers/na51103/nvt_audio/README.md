# open_nvt_audio (vendor `hdal/kdrv_audioio/nvt_audio.ko`)

Driver for the five audio interfaces (DAI) of NA51103 (`"nvt,nvt_dai"`):
four I2S/TDM ports and the HDMI audio port, each with its own record and
playback DMA, the TX loopback record (what the port plays, recorded) on
the four I2S ports, and a second playback channel (TX2). Its only user is `open_kflow_audio`, through
[`include/audioio/kdrv_audioio.h`](../include/audioio/kdrv_audioio.h).
Registers and the DMA scheme: [docs/audio.md](../docs/audio.md).

Load after `open_kwrap.ko`, before `open_kflow_audio.ko` (as
`Load_NT98331` does: `insmod nvt_audio.ko`, no parameters).

Each DAI's clock is the one the board tree names after its window
(`f0850000.dai`, `f0860000.dai2` .. `f0870000.dai5` on AArch32,
`2f0850000.dai` .. on AArch64): a master DAI's is set to `256 x rate`
(`audio_i2s_mclk`) at the start, so the clock generator's divider makes
the sample rate (8 kHz: 0xB3 on PLL12). Without the clock the DAI runs
at whatever the loader left (48 kHz).

## Exported symbols

The vendor's five: `kdrv_audioio_open(chip, engine)`, `kdrv_audioio_close`,
`kdrv_audioio_set`, `kdrv_audioio_get`, `kdrv_audioio_trigger`. The
signatures are this driver's own (only open_kflow_audio calls them); the
engine ids (0x6000 + DAI record, 0x6010 + DAI loopback for DAI 0..3,
0x7000 + DAI playback), parameter ids and return codes (0x1000 not open /
bad request, 0x2000 queue full) are the vendor's. 0x7010 + DAI (TX2) is
ours: the vendor has no engine for TX2.

## The paths

| Engine | Path | Buffers | Done |
|---|---|---|---|
| 0x6000 + DAI | RX: multi-channel DMA, one plane per TDM slot | `4 * planes`-byte multiples, split in planes | INTSTATUS bit 2, INTSTATUS3 bits 1..20 |
| 0x7000 + DAI | TX1 | plain | INTSTATUS bit 0, INTSTATUS3 bit 0 |
| 0x6010 + DAI (0..3) | TXLB: records what the DAI plays | plain, starts once two are queued | INTSTATUS2 bit 0 |
| 0x7010 + DAI (ours) | TX2, heard through the TX mixer | plain | INTSTATUS bit 1 |

The TX loopback is the vendor's, EXACT (`aud_record_txlb()`,
`dai_isr()`): FMTCFG2 is written once per DAI at the first open of any
path, 0x0101 when `audio_is_stereo` else 0x0902 (16-bit, mono left, DRAM
mono); a TXLB handle reports 1 channel (0x02000003) and
`audio_is_stereo` (0x02000004). The start: CTRL bit 7 already set is
busy (-66); the warning "I2S CKRatio Not Match" (I2S pins, slave, no
ratio match); the first buffer to 0x180/0x184/0x190, INTSTATUS2
cleared, its load interrupt off, CTRL bit 7 (DMA), the raw load bit
(INTSTATUS2 bit 4) polled, the second buffer, the done interrupt on,
CTRL bit 15. Each done completes a buffer and queues the next; with none
queued it stops and counts an overrun, like the other paths. A start
that fails (busy, or no load bit within the poll: the vendor only logs
"txlb polling dma load done timeout" and goes on) leaves the path
stopped, its DMA and interrupts off: the trigger that would have
started it returns an error with its buffer, and the buffer queued
before completes with an error, as at a stop.

TX2 uses the `dai_*` layer's TX channel 1, EXACT as registers (FMTCFG0
[31:16], CTRL bits 5 / 13, 0x120/0x124/0x130, 0x128 in use, INTSTATUS
bit 1 with no INTSTATUS3 bit). Its sound is INFERRED: CONFIG bit 9, the
"TX mixer" (the GPL `dai_debug()` prints a "Playback Mixer output"),
taken to sum TX1 and TX2 into the one output, so the driver sets it
while TX2 runs (TX2 alone included) and clears it when TX2 stops.

## Module parameters

All the vendor's, arrays of 5 (one per DAI); the device tree's
`audio_i2s_part` replaces them when it is there, as in the vendor module:

| Parameter | |
|---|---|
| `audio_enable` | DAI usable |
| `audio_i2s_num` | port number (informative) |
| `audio_tdm_chan` | TDM slots: 1, 2, 4, 6, 8, 10, 16, 20 |
| `audio_is_stereo` | DRAM data stereo |
| `audio_sample_size` | 16 or 32 |
| `audio_sample_rate` | 8000, 16000, 24000, 32000, 48000 (HDMI: 48000) |
| `audio_bit_clock` | Hz; bit clock / rate gives the clock ratio |
| `audio_i2s_master` | 1 master |
| `audio_i2s_dataorder_type` | TDM slot order type (kept, not applied, see below) |
| `audio_i2s_mclk` | clock rate to set in master mode (default 256 x rate) |
| `kdrv_audioio_debug_level` | messages |

## /proc/nvt_audio

`dump_dts` (configuration per DAI), `dump_ch_cfg` (CTRL, CONFIG,
I2SCONFIG, the RX / TX / TXLB formats; per open path rx, tx, txlb, tx2:
queue, buffers done, over/underruns), `dump_buf` (not implemented: says so), `kdrv_audioio_debug_level`
(read/write).

## Differences from the vendor module

- One driver for the five DAIs instead of five copies of the code
  (`dai_*`, `dai2_*` ... `dai5_*`).
- A path whose next buffer is not there when the current one finishes is
  stopped and counted, rather than letting the DMA refill a buffer that was
  already handed back; the next buffer restarts it.
- Buffers are checked when queued (alignment, size a multiple of 4 bytes a
  plane, within the 19-bit word count).
- Completions run in a threaded interrupt instead of a tasklet plus event
  flags.
- Load interrupts are not used: completions come from the done bits only
  (see docs/audio.md). The TXLB start polls its raw load bit as the
  vendor's does, for at most 10 ms (the vendor: a million tries).
- The TXLB stop does what the vendor's `aud_stop_txlb()` means to: CTRL
  bit 15 off and waited for, then bit 7, its interrupts off and cleared
  (the vendor's has copy-paste slips: it clears the RX enable, bit 14,
  instead of bit 15). A `set()` on a TXLB handle checks the TXLB path's own open flag
  (the vendor's checks the TX path's) and takes only the whole-DAI ids:
  the loopback's format is FMTCFG2, fixed at the first open.
- TX2 (engine 0x7010 + DAI) is ours: the vendor never uses it.
- Not implemented: the TDM slot order tables (0xd0..0xe0 are left as
  the boot loader set them), time codes, the PCM dump to a file, and
  the `audio_mclk_part` device-tree node (no Xiongmai tree has one).

## Testing

`tests/nvt_audio_test.c` (host): engine ids (TXLB on DAI 0..3 only, TX2),
configuration checks and register values against the AHB80N04R-MH-V3
tree, each path's registers, buffer unit and start depth, FMTCFG2, the
ratio warning, the queue. In QEMU (qemu-bench `nvt-dai`, which models
TXLB and TX2), through open_kflow_audio: record and playback buffers
complete, a stopped path restarts, the loopback gets back what TX1 and
TX2 played; see [../kflow_audio/README.md](../kflow_audio/README.md).
