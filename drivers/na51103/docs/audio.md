# Audio: the DAI blocks, the audio entities and /dev/kflow_audioio

What `open_nvt_audio` (vendor `kdrv_audioio/nvt_audio.ko`) programs and what
`open_kflow_audio` (vendor `kflow_audioio/kflow_audio.ko`) offers the HDAL
library. Worked out from the Xiongmai NA51103 builds of both modules (Linux
4.19, not stripped: the `dai_*` register functions carry their names), with
register and field names from the GPL `sound/soc/novatek/ns02302/dai_reg.h`
of the NS02501 SDK kernel (NA51102's DAI, the same block: every offset and
field the NA51103 module touches agrees with it; NA51102 adds a second
buffer set at 0x500-0x890 that NA51103's 0x500-byte windows do not have)
and the field enumerations of the GPL NA51089 `kdrv_builtin/audio/dai/dai.h`
(NT9856x SDK v1.01.007). QEMU's `nvt-dai` model (qemu-bench) implements the
DMA part described here.

## The DAI blocks: `"nvt,nvt_dai"`

One device-tree node carries all five:

| Index | Window | SPI | Clock (`clk_get(NULL, ...)`) | Use |
|---|---|---|---|---|
| 0 | `0xf0850000` | 15 | `f0850000.dai` | I2S/TDM port 0 |
| 1 | `0xf0860000` | 34 | `f0860000.dai2` | I2S/TDM port 1 |
| 2 | `0xf0220000` | 35 | `f0220000.dai3` | I2S/TDM port 2 |
| 3 | `0xf0230000` | 36 | `f0230000.dai4` | I2S/TDM port 3 |
| 4 | `0xf0870000` | 37 | `f0870000.dai5` | HDMI audio (48 kHz only; open_kflow_audio runs it stereo, mono sound left and right) |

Each window is 0x500 bytes. In master mode the port's clock is set to
256 x the sample rate (the vendor's `clk_set_rate(rate << 8)`), or to
`audio_i2s_mclk` when that is given.

### Registers

| Offset | Name | Fields |
|---|---|---|
| 0x000 | CTRL | [0] DAIEN; [4] [5] TX1/TX2 DMA enable; [6] RX DMA enable; [7] TXLB DMA enable; [12] [13] TX1/TX2 enable; [14] RX enable; [15] TXLB enable |
| 0x004 | CONFIG | [0] EXCODEC_EN (the I2S pins); [7] RX source mux; [8] TX mux; [9] TX mixer; [15:12] HDMI channel select; [20] AVSYNC; [21] TXLB sync; [27:24] AVSYNC source. The vendor sets bits 0, 7 and 27 at every open (not for the HDMI port) |
| 0x008 | I2SCONFIG | [0] SLAVE; [1] clock detect status; [6:4] CKRATIO: bit clock / frame sync, 0 = 32, 1 = 64, 2 = 128, 3 = 256, 4 = 320 (NA51103 adds 320 for 20-slot TDM); [8] CHANNEL_LEN: 32 bit clocks a slot (else 16); [12] clock ratio match; [18:16] current ratio; [28:20] frame sync width |
| 0x010 | FMTCFG0 | TX1 [15:0], TX2 [31:16]: [1:0] sound mode (0 dual mono, 1 stereo, 2 mono left, 3 mono right); [7:4] TDM channel code; [9:8] PCM length (0 8-bit, 1 16-bit, 2 32-bit); [11] DRAM data mono |
| 0x014 | FMTCFG1 | RX, as one half of FMTCFG0 |
| 0x018 | FMTCFG2 | TXLB (TX loopback record), as one half of FMTCFG0 |
| 0x020 | INTEN | the bits of INTSTATUS |
| 0x024 | INTEN2 | the bits of INTSTATUS2 |
| 0x028 | INTSTATUS | write 1 to clear: [0] [1] TX1/TX2 buffer done; [2] [3] RX1/RX2 buffer done; [4] [5] TX1/TX2 load; [6] RX load; [8..10] stop; [12..15] bandwidth errors; [16] TX1 time code hit; [18] RX time code hit; [28] I2S clock change |
| 0x02c | INTSTATUS2 | TXLB: [0] done, [4] load, [8] stop, [12] bandwidth error |
| 0x030 / 0x0c0 | INTEN3 / INTSTATUS3 | multi-channel DMA k (bit k, 0..19): buffer done |
| 0x034 / 0x0c4 | INTEN4 / INTSTATUS4 | multi-channel DMA k: load |
| 0x038 / 0x0c8 | INTEN5 / INTSTATUS5 | multi-channel DMA k: bandwidth error |
| 0x0a0 / 0x0a4 / 0x0a8 | TX1 time code offset / trigger / value | |
| 0x0b0 / 0x0b4 / 0x0b8 | RX time code offset / trigger / value | |
| 0x0d0..0x0e0 | TDM order | one byte a slot, 20 slots: which slot goes where (the vendor's three order tables, `audio_i2s_dataorder_type`) |
| 0x100 + 0x20 n | TX(n+1) DMA | +0 address [31:0], +4 address [35:32], +8 current address (read), +0x10 size in words, 19 bits |
| 0x140 + 0x20 n | RX(n+1) DMA (single channel) | as TX |
| 0x180 | TXLB DMA | as TX |
| 0x200 + 0x20 k | RX multi-channel DMA k, k = 0..20 | as TX |

A TDM channel code is 0 for 1 or 2 channels, 1 for 4, 2 for 6, 3 for 8,
4 for 10, 7 for 16, 9 for 20.

### DMA, as the drivers use it

The address and size registers hold the *next* buffer. Enabling a path's
DMA (CTRL) makes the hardware take the programmed buffer, and the driver
writes the one after it at once. When the running buffer is full (record)
or played (playback) the hardware raises "done" and takes what the
registers hold; the driver then completes the finished buffer and writes
the next. If nothing new was written, the hardware would take the old
address again: open_nvt_audio then stops the path and counts an
over/underrun instead of overwriting a buffer it already returned (the
vendor keeps a pseudo/real queue pair for the same purpose).

"Done" comes from INTSTATUS (TX1 bit 0, RX bit 2) and from INTSTATUS3, in
the vendor ISR's mapping: bit 0 is TX1, bits 1..20 the record channels.
The "load" bits (INTSTATUS 4/6, INTSTATUS4) are not needed and stay
disabled. Because INTSTATUS3 mixes the two paths, a done is taken only
when the path's current-address register (plane 0 for record) has left
the buffer the driver thinks is current.

Multi-channel DMA k signals on bit k. The vendor (`aud_record_rx`,
`aud_playback_tx1`, `dai_isr`: the per-DAI ops' `set_rx_muti_ch_dma_para`
called with channel 0 for TX1 and slot + 1 for record slots) plays TX1 of
DAI0 and DAI1 on multi-channel DMA 0 (0x200, done bit 0), never on 0x100,
and records slot k on multi-channel DMA k + 1 (0x220 + 0x20 k, bit
k + 1); DAI2..4 play TX1 on 0x100. open_nvt_audio does the same.

Recording always uses the multi-channel DMAs, one per TDM slot (two for
plain I2S, `(code + 1) * 2` as the vendor sets it up): a record buffer of
`size` bytes is split in `slots` planes, slot k at `k * size / slots`,
taken by multi-channel DMA k + 1. The
Xiongmai DVR board (AHB80N04R-MH-V3) records 16-slot TDM at 8 kHz on port
1 as a slave (from the AD chip); its HDMI port plays 48 kHz.

### The TX loopback record (TXLB)

What a port plays, recorded: engines 0x6010..0x6013 (DAI 0..3; the HDMI
port has none). EXACT, from the vendor's `aud_record_txlb()`,
`aud_stop_txlb()` and `dai_isr()`:

- FMTCFG2 is written once per DAI, at the first open of any of its
  paths: 0x0101 (16-bit stereo) when `audio_is_stereo`, else 0x0902
  (16-bit, two channels on the wire, mono left, DRAM mono). A TXLB
  handle reports 1 channel and `audio_is_stereo`.
- A trigger queues one plain buffer (no planes); recording starts once
  two are queued. The start: CTRL bit 7 already set is busy (-66); with
  CONFIG bit 0, I2SCONFIG bit 0 (slave) and not I2SCONFIG bit 12 the
  vendor warns "I2S CKRatio Not Match" and goes on; 0x180 = address,
  0x184 = 0, 0x190 = (size >> 2) & 0x7ffff; INTSTATUS2 cleared; INTEN2
  bit 4 (load) off; CTRL bit 7 (DMA); the raw INTSTATUS2 bit 4 polled
  ("txlb polling dma load done timeout"); the second buffer into
  0x180/0x184/0x190; INTEN2 bit 0 (done) on; CTRL bit 15 (loopback).
- INTSTATUS2 bit 0 (the ISR's event 0x01000000): the done buffer is
  handed back and the next queued one goes into 0x180/0x190. Bit 8 is
  the stop, bit 12 a bandwidth error.
- The stop the vendor means (its code has copy-paste slips: it clears
  the RX enable, bit 14, instead of bit 15): CTRL bit 15 off and waited
  for, then bit 7;
  INTEN2 &= ~0x1111; INTSTATUS2 cleared. open_nvt_audio does that.

The vendor's kflow numbers the loopbacks as record devices after each
DAI's RX ("LB" rows in `vg_info`, `tx(0x7001)` naming the playback they
record); FD_OPEN of one fails unless its RX device is open.

### TX2 and the TX mixer

The `dai_*` layer has a second playback channel, EXACT as registers:
FMTCFG0 [31:16], CTRL bits 5 (DMA) / 13 (enable), 0x120 address, 0x124
= 0, 0x130 words, 0x128 the address in use; done in INTSTATUS bit 1 (no
INTSTATUS3 bit). The vendor's engines never reach it (every `dai_*` call
passes channel 0). CONFIG bit 9 is the "TX mixer" (the GPL `dai_debug()`
prints a "Playback Mixer output"): INFERRED, TX1 + TX2 summed into the
one output. open_nvt_audio offers TX2 as its own engine 0x7010 + DAI and
sets the mixer bit while TX2 runs; qemu-bench's `nvt-dai` sums the two
(saturating) with the bit, and does not play TX2 without it.

### Configuration

Module parameters (arrays of 5, one per DAI) give the configuration, and
the device tree's `audio_i2s_part { i2s = <...>; }` replaces it when present
(as in the vendor module): five entries of `i2s_num, enable, tdm_chan,
is_stereo, sample_size, sample_rate, bit_clock, master` and, with 45 cells,
`data_order`. The AHB80N04R-MH-V3 tree:

    i2s = <0 0 16 0 16 8000 2048000 1    1 1 16 0 16 8000 2048000 0
           2 0 16 0 16 8000 2048000 1    3 0 16 0 16 8000 2048000 1
           6 1 1 0 16 48000 3072000 1>;

## The kdrv interface (open_nvt_audio -> open_kflow_audio)

Only the two open modules use it, so it is their own
(`include/audioio/kdrv_audioio.h`); it keeps the vendor's engine ids,
parameter ids and return codes:

- engines: `0x6000 + dai` record, `0x6010 + dai` TX loopback record
  (dai 0..3), `0x7000 + dai` playback; ours: `0x7010 + dai` playback on
  TX2; a handle is `dai << 2 | path` (path 0 RX, 1 TX, 2 TXLB, 3 TX2);
- `kdrv_audioio_trigger(handle, {buffer, user, callback})` queues one
  physical buffer (16 per path); the callback runs in the interrupt
  thread with status 0 (filled/played) or -1 (dropped by a stop);
- parameter ids `0x0100000x` (whole DAI), `0x0200000x` (record),
  `0x0400000x` (playback), listed in the header.

## The em entities

| Entity | Type | Engines | Jobs |
|---|---|---|---|
| `acap` | `TYPE_AU_GRAB` (0x81) | 8 record devices: 0..3 the RX of DAI 0..3, 4..7 their TX loopback | the output buffer is filled |
| `aout` | `TYPE_AU_RENDER` (0x80) | 10 playback devices: 0..4 TX1 of DAI 0..4, 5..9 their TX2 | the input buffer is played |

The DAIs' own devices keep dev = DAI. The loopback and TX2 numbers are
ours: the vendor numbers its record devices densely (each enabled DAI's
RX, then its loopback; on the stock board dev 0 = DAI 1's RX, dev 1 its
loopback) and has no TX2 devices. A loopback device opens only while its
RX device is open, takes no SET_BASIC (skipped) or SET_ONE / INIT
parameters (refused), and records one plain plane (mono, or stereo
interleaved).

A device must be opened first (`KFLOW_AUDIOIO_IOC_FD_OPEN`); jobs for a
closed device fail at once.

Record jobs read `au_frame_samples` (0xc02, samples per channel, default
1024) and `au_channel_bmp` (0xc03) from their input properties. The output
buffer holds one plane per slot up to the highest channel the bitmap asks
for, slot k at `k * size / planes` (the vendor's layout: a job for channel
0 of a two-slot DAI is one plane, the whole buffer), or, when the job
gives per-channel `au_buf_offset` (0xc05) values
as open_usr_proc's au grab trigger does, the channels at those offsets.
Finished jobs report, in the vendor's layout, `au_buf_offset` (0xc05, pch
0) = the plane distance and `au_buf_length` (0xc06, pch = channel) for each
channel; with offsets from the job, 0xc05 and 0xc06 for each channel.

Playback jobs play `in_buf.buf[0]` as it is (volume applied in place) and
report `bitstream_size` (0x700) = the bytes played and `bitstream_offset`
(0x701) = 0.

## /dev/kflow_audioio

Magic `'a'`, every command `_IOWR`; every structure starts with
`is_tx, chip, dev` (`include/audioio/kflow_audioio.h`):

| Number | Name | Size | |
|---|---|---|---|
| 0xc0046101 | FD_OPEN | 4 | an em fd: type 0x81 record / 0x80 playback, engine = device. Opens the engine, waits until it is ready (`kflow_au_open_timeout_ms`), starts recording |
| 0xc0046102 | FD_CLOSE | 4 | |
| 0xc0086103 | HW_SPEC_INFO | 8 | in / out address alignment: 4, 4 |
| 0xc0206104 | GET_DEV_PARAM | 32 | sample rate, size, type (1 mono, 2 stereo), TDM channels, master |
| 0xc0206105 | SET_DEV_PARAM | 32 | accepted and ignored (as the vendor) |
| 0xc0186106 | DEV_STATUS | 24 | jobs in the flow, over/underruns, buffers in the engine |
| 0xc0106114 | VOLUME | 16 | playback volume 0..100 (50 unchanged) |
| 0xc0186115 | LIVESOUND | 24 | `rx_chip, rx_dev, rx_ch, tx_chip, tx_dev, enable`: rx_dev a record device (RX or loopback), tx_dev a playback device (TX1 or TX2); converted from the record rate to the playback rate when one is an integer multiple of the other (linear interpolation up, averaging down), `-EINVAL` otherwise |
| 0xc0206116 | GET_BASIC | 32 | `rate, size, type, minor, target_rate` |
| 0xc0206117 | SET_BASIC | 32 | 0 leaves a field as it is |
| 0xc0146118 | GET_ONE_PARAM | 20 | `id, value` on an open device: id 2 TDM channels, 3 master, 4 bit clock ratio |
| 0xc0146119 | SET_ONE_PARAM | 20 | |
| 0xc014611a | GET_INIT_PARAM | 20 | the same, on a device that need not be open |
| 0xc014611b | SET_INIT_PARAM | 20 | |
| 0xc010611c | KDRV_STATUS | 16 | `ready` of the open engine |

## /proc

`/proc/nvt_audio/`: `dump_dts` (the configuration per DAI), `dump_ch_cfg`
(registers and queues of each DAI), `dump_buf` (not implemented),
`kdrv_audioio_debug_level`.

`/proc/videograph/kflow_audioio/`: `param` (per device; `echo r|t DEV
s|w|t|r|m|n|a VALUE > param` sets rate, width, type, bit clock ratio,
master, channels, accumulation ms), `acap_job`, `aout_job`, `acap_param`,
`aout_param`, `vg_info` (the vendor's device table, a line per present RX,
LB (loopback, with the `tx(0x700n)` it records) and TX1 device; open_vpd
builds the platform info's audio entries from it; TX2 devices are not
listed),
`live_info`,
`engine_spec`, `dbglevel`, `dump_data` (not implemented).
