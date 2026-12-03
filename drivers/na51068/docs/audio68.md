# NA51068 audio: SSP + DMA engine, the HDAL device

How NA51068 (NT98321/NT98323) records and plays sound on the Xiongmai
boards, from the vendor modules `nvt_audio.ko` 1.00.14 and
`kflow_audio.ko` 1.00.08 (4.9.118, not stripped), the boards' trees and
the NT9832x SDK v1.02.024 headers. What the open modules implement is at
the end.

## No firmware

The vendor's `nvt_audio.ko` is the **GM8220 "audio DSP" firmware compiled
into the kernel module**: its strings still say "GM8220 Audio DSP",
"Firmware v%s", "DSP: ..." and it keeps the DSP's host interface (a
"register file" with the states `0x66660000` DSP ready ... `0x66660008`
host remove, the version `0x20200716` and register-file size 6708 checks, `ssp_change`
bits) — but both sides run on the ARM, in the same module: the "host"
writes the register file and calls `audio_subsystem_set()`, the
"DSP" (`ftssp010_*`, `dmac_*`, `toggle_*`) reacts in the same call or
from kernel timers. Nothing is loaded into another processor.

The device tree's `dsp@f8800000` (`"nvt,nvt_dsp"`, clock `f8800000.dsp`,
600 MHz, 8 MiB at 0xFB000000) is the CEVA DSP the SDK's `vendor/dsp`
(`nvt_dsp.ko`, `vendor_dsp`) and the AI stack (`kflow_cpu`, `kdrv_ai`)
use. No Xiongmai board loads those, and nothing in the audio modules
touches 0xF8800000.

## Hardware

| Block | Base | Clock | |
|---|---|---|---|
| SSP 0 | 0xFA300000 | `fa300000.ssp0` | FTSSP010 (I2S / TDM) |
| SSP 1 | 0xFA320000 | `fa320000.ssp1` | the boards' 16-channel TDM from the AHD decoders |
| SSP 2 | 0xFE500000 | `fe500000.ssp2` | |
| SSP 3, 4, 5 | 0xFA360000, 0xFE480000, 0xFE4A0000 | — | in the vendor's table, not on these packages' trees |
| SSP 6 | 0xFE4C0000 | `fe4c0000.ssph`, `fe4c0000.ssphm` | the HDMI transmitter's audio |
| FTDMAC020 #0, #1 | 0xFA100000, 0xFA200000 | `fa100000.dma200`, `fa200000.dma201` | |
| FTDMAC030 | 0xFCA00000 | `fca00000.dma030` | shared with `nvt_dmasys` (memcpy) |

At load the vendor enables all those clocks and initialises the DMACs'
channel registers (channels 0..7 of each: control and configuration
words, the 030's interrupt mask), then picks one of three DMA request
routing tables (`dma_route_sel` 0/1/2: which DMAC and handshake serves
each SSP's RX and TX; 2 when both SSP0 and SSP1 record, 1 when SSP1
does).

FTSSP010 registers (the SDK's `ssp_reg.h`): CR0 0x00 (format, I2S = 3 <<
12, master/slave, mono/stereo [3:2], FS distance, polarity), CR1 0x04
(SCLK divider [15:0], serial data length [22:16], padding [31:24]), CR2
0x08 (enable, FIFO clears, reset, RX/TX enable, data output), status
0x0C, interrupt/DMA control 0x10 (TX/RX DMA enable, FIFO thresholds),
interrupt status 0x14, data 0x18, CR3 0xB0 (RX data length, channel
expand, TX channel count), FIFO pack 0xD0. A TDM frame of N slots is one
I2S frame with N × sample-size bits (16 channels × 16 bit at 8 kHz =
2.048 MHz BCLK on SSP1, the decoders driving it: slave).

## Configuration

Four slots, each an SSP and its use. The tree's rows replace the module
parameters at load:

- `audio_in_part { ssp = <4 rows × 9>; }`: SSP id, record enable, TDM
  channels, sample size, sample rate, SSP clock, bit clock, master, live
  sound channel;
- `audio_out_part { ssp = <4 rows × 3>; }`: playback enable, resample
  ratio (playback rate / record rate), playback map.

AHB80N04R-MH, AHB80N16T-LM-V2, NBD80N32RA-KL: slot 0 = SSP1, 16 channels
recorded at 8 kHz / 16 bit (slave, BCLK 2.048 MHz), and played; slot 1 =
SSP6 (HDMI) playing, master, ×6 (48 kHz). AHB88N04R-LM's tree could not
be read from its dump (its older `nvt_audio.ko` build is not covered).

The module parameters are the slots' arrays (`audio_ssp_num`,
`audio_in_enable`, `audio_out_enable`, `audio_ssp_chan`, `sample_size`,
`sample_rate`, `ssp_clock`, `bit_clock`, `audio_ssp_master`,
`audio_nr_enable`, `audio_is_stereo`, `resample_ratio`, `nr_bitmap`) and
`dma_route_sel`, `au_dal_mode` (1: wait for the HDAL), `dsp_logsz`,
`dbg_en`. The vendor's defaults: `audio_ssp_num` -1, `resample_ratio` 1,
the rest 0; `au_dal_mode` 1, `dsp_logsz` 0x40000.

The HDAL's `AU_DEV_INIT_DSP` sets the arrays again (13 of them, in the
order of `dsp_init_parm_t`) and opens the engine. Opening lays the
channels out:

- record channels: every recording slot's TDM channels, in slot order (on
  the boards channel *n* is SSP1's TDM slot *n*); `MAXREC_CH` is their
  number;
- playback devices: every playing slot, in slot order (`MAXPB_CH`);
- a ring per record channel and per playback device: 16 periods of
  `640 << (rate / 16000)` bytes (40 ms of 16-bit mono at 8 kHz);
- the vendor's checks: sample size 8/16/32, rate, clocks, at most 16
  channels on an SSP, stereo only for one channel, playback rate a
  multiple of the record rate.

## The engine

What the vendor writes (traced in qemu-bench, where the stock stack runs on
the nvt-ftssp010 / nvt-ftdmac020 models; the open module writes the same):

- **SSP set-up** per used slot: ICR 0, CR2 0x40 (reset), CR0 `0x3120 |
  master 0x8 | (channels > 1) 0x4` (I2S, frame sync distance 1, active
  low; a TDM port is a stereo frame), CR1 `padding << 24 | (bits - 1) <<
  16 | divider` with bits = sample size × channels / 2 (one frame half),
  padding = bclk / (2 rate) − bits, divider = sspclk / (2 bclk) − 1 when
  master (SSP1: 0x007F0000; SSP6: 0x100F0001), CR3 `(size − 1) << 8 |
  0x18000` (sample length, **channel expand**: each TDM slot gets its own
  FIFO, data register — 0x18, then 0x70 + 4 (k − 1) — and DMA request; one
  TX channel).
- **Record**: CR2 0x04 (RX FIFO clear), ICR 0x210 (RX DMA, threshold 4),
  CR2 0x81. Each TDM channel has an FTDMAC020 channel (the routing: SSP1
  channels 0..7 on #1 requests 8..15, 8..15 on #0 requests 8..15; SSP0 the
  other way round on requests 0..7), CFG `0x80 | request << 3` (source
  handshake), SRC the channel's data register, CSR 0x90010AC0 (TC masked,
  burst 4, 16-bit source, 32-bit destination, handshake, source fixed),
  SIZE period / 2, and a looping chain of 16 descriptors {SRC, DST, LLP,
  CTRL 0x12A00000, SIZE}: a ring of 16 periods of 640 << (rate / 16000)
  bytes. Then CSR bit 0 on each.
- **Playback**: CR2 |= 0x08 (TX FIFO clear), 64 zero words into the TX
  FIFO, ICR |= 0xC020 (TX DMA, threshold 12), CR2 0x183; an FTDMAC030
  channel (requests: SSP0 2, SSP1 3, SSP2 4, SSP6 6) with CFG `1 << 13 |
  request << 9`, CTRL 0x32480000 (16-bit, destination fixed, TC masked)
  and a looping chain of 16 descriptors {SRC, DST, LLP, CTRL, CYC, 0} over
  the device's ring (periods × ratio for HDMI); CTRL bit 16 starts it.
  Stopping: the FTDMAC020's CSR abort bit, the FTDMAC030's CH_ENABLED bit
  written 0.
- **Progress**: no interrupts; a timer reads each channel's descriptor
  counter, CFG [19:16], which counts the descriptors loaded and so names
  the period in use (the open module polls every 10 ms, starting from the
  counter's value at start: it does not restart at 0).

The open module's engine (`nvt_audio/au68_engine.c`) then:

- record: a period is complete once the counter has passed it; readers
  take bytes behind it (a transfer's channels in step, so a multi-channel
  frame stays aligned); a reader more than a ring behind loses the oldest
  periods (counted);
- playback: writers fill from two periods past the one in use (the
  counter is up to a poll late) to a ring ahead; periods the DMA has
  played are cleared, so a writer that stops leaves silence (counted as
  an underrun); the HDMI device gets the input up-sampled ×ratio
  (linear), the volume (0..100, 50 unchanged) when `PB_VOLUME_ACTIVE`.

16-bit PCM only (every board). The vendor's live sound (a record channel
copied to a playback device in the engine), noise reduction, its FIR
resampler and the 8/32-bit formats are not implemented.

## The interface

`nvt_audio.ko` exports `kdrv_audioio_open/close/set/get/trigger` with the
SDK's records:

- `set/get(KDRV_AUDIO_CONFIG_TYPE_NORMAL, {param, value})`: the scalar
  parameters `AU_PARM_*` (0 BUF_NUM → 16, 1 BUF_SZ → period bytes, 2
  DMA_ROUTE_SEL, 3 SSP_USED, 4 MAXREC_CH, 5 REC_OWNER, 6 MAXPB_CH, 7
  PB_OWNER, 8 PLAY_MODE, 9 REC_CH, 10 PLAY_SSP, 11 PLAYOUT_CH, 12 ADC_CH,
  13 DAC_CH, 14 REC_OVERCNT, 15 PB_UNDERCNT, 16 DRV_DBG, 17 SSP_DUMP, 18
  PB_VOLUME_ACTIVE); `get` returns the value. REC_CH / PLAY_SSP select
  the channel / device the owner, mode and live-sound settings apply to.
- `set/get(..._ARRAY, {param_array, p_array, len})`: the slot arrays
  `AU_PARM_*` 0..16; `get` hands out the module's own array pointer.
- `trigger(RX|TX, {ctrl, count, timeout_ms, f_flags})`: `ctrl` is the
  412-byte `ssp_buf_t` (channel bitmap; per channel length, offset and
  position in the caller's buffer at `kbuf_ptr`, a user pointer below
  0x7E800000); RX copies each requested channel's recorded bytes there,
  waiting up to `timeout_ms` unless `O_NONBLOCK`; TX queues PCM for the
  device in `bitmap`.

`/dev/gm_audev` (`nvt_audio.ko`, magic `'d'`) and `/dev/nvt_audev`
(`kflow_audio.ko`, magic `'f'`) carry the same commands (1..14; 15..18 on
`nvt_audev` only): get/set playback and record ownership, block size,
record channel, max channels, run mode, playback device, live-sound
channel, `INIT_DSP`/`UNINIT_DSP` (212 bytes), `GET_HW_SPEC_INFO` (4/4),
`GET_DRV_CONFIG`, `SET_PLAYBACK_VOLUME`, `GETUNDERRUN_CNT`; `read()` /
`write()` move PCM of the selected record channel / playback device
(timeout 500 ms, non-blocking). Before `INIT_DSP` every command but
INIT/UNINIT/GET_DRV_CONFIG fails with -515.

`kflow_audio.ko` also registers the em entities for the HDAL's audio
jobs (`audio_enc_entity`, `audio_dec_entity`: VG audio jobs with codec
types PCM/AAC/ADPCM/A-law/µ-law, served by two kernel threads), exports
`gm_codec_register/deregister` (codec modules — none ship on the boards)
and `au_audio_vg_init/exit`, and has `/proc/videograph/audio/{property,
job, debug, au_job, dbglevel}`. `/dev/ssp`, which the App also names, is
not created by any NA51068 module.

## The open modules

`open_nvt_audio` and `open_kflow_audio` implement the configuration, the
interfaces above with the vendor's numbers and semantics, and the engine:
record and playback through `/dev/gm_audev`, `/dev/nvt_audev` and
`kdrv_audioio_trigger()`, and the em entities the HDAL's audio jobs run on
(au grab / au render through open_usr_proc).

Tests: `tests/audio68_test.c` (host: command numbers against both vendor
handlers, sizes, the boards' configuration laid out, the register values
against the vendor's), `tools/audio68` (the HDAL's set-up, record to a
file, a tone out, the commands) and `tests/au68_selftest` (an au grab of
two TDM channels and an au render through usr_proc and em), in qemu-bench
with nvt-ftssp010: TDM channel 0 and 5 recorded as their 250 Hz / 1500 Hz
tones, a 1 kHz tone out on SSP1 at 8 kHz and on SSP6 at 48 kHz, sample
for sample in the model's output file. The stock vendor stack runs on the
same models (that is where the register values above come from). Nothing
has run on a board.

AHB88N04R-LM ships older builds (nvt_audio 1.00.09, kflow_audio 1.00.04)
and a tree whose audio rows were not read here; they are not covered.
