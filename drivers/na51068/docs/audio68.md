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
SSP6 (HDMI) playing, master, ×6 (48 kHz). AHB88N04R-LM's tree (packed in
its loader) has the same audio node (its older `nvt_audio.ko` build is not
covered).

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
  (linear), the volume (0..100, 50 unchanged) when `PB_VOLUME_ACTIVE`;
- the HDMI SSP (6) plays stereo frames, the same sample left and right,
  unlike the vendor's mono frame (CR0 0x3128 and CR3 bit 16, one TX sample
  a frame: what goes in the other half is not known, and an HDMI TV may
  sound from one speaker): CR0 0x312C (master stereo), CR3 bit 16 clear
  (two samples a frame), CR1 unchanged (a frame half is still 16 bits of
  32); its ring is twice as long in bytes (the same 16 periods of 40 ms),
  writers and live sound put every up-sampled sample twice. What an
  application writes stays 16-bit mono at the record rate. On NT98321
  the period counter keeps 25 periods a second with it (one TX sample a
  frame would halve that) and the HDMI transmitter measures CTS 148500 at
  1080p.

- live sound: below.

16-bit PCM only (every board). Noise reduction, the vendor's FIR
resampler and the 8/32-bit formats are not implemented.

## Live sound

The vendor's engine can play a record channel on a playback device by
itself ("live sound", `LV_SOUND_MODE`): no application moves the PCM.
What `nvt_audio.ko` 1.00.14 does (from its code; exact unless said):

- **Configuration.** The 9th column of `audio_in_part` is the slot's
  `live_sound_ch` (array 12, `AU_PARM_LV_SUND_CH`); `INIT_DSP`'s record
  carries it at 0xA0. At open each playing slot's live source
  `lv_src_chan` becomes record channel 0 when any slot records, else its
  `live_sound_ch`, written back to `live_sound_ch` (on the boards both
  playback devices start with source 0). `dsp_playmode[]` (array 14,
  `AU_PARM_PB_MODE`, per playback device, default {1,1,1,1}): 0
  `LV_SOUND_MODE`, 1 `PLACKBACK_MODE`. Nothing turns live sound on by
  default.
- **Parameters.** `PLAY_SSP` (10) selects the playback device;
  `PLAY_MODE` (8) = v sets `dsp_playmode[device]` (when its slot plays);
  `PLAYOUT_CH` (11) = v sets the device's source and its slot's
  `live_sound_ch` (the vendor checks no range); `get(11)` is the source
  when the slot plays, else 0; `PB_OWNER` (7) bit 0: 0 the driver owns
  the device, 1 an application writer does.
- **Commands.** `SET_RUNMODE` (8) → `PLAY_MODE`; `SET_PLAYBACK_CH` (10) →
  `PLAY_SSP` (below `MAXPB_CH`, else -EFAULT); `SET_LVSND_OUT_CH` (11) →
  `PLAYOUT_CH` (below `MAXREC_CH`, else -EFAULT); `GETMAXLIVE_CH` (12) is
  `MAXREC_CH` on `/dev/nvt_audev` but the constant 17 on `/dev/gm_audev`.
  `/proc/dsp/dsp_playmode` ("current play mode = %d"; writes 0..1 →
  `PLAY_MODE`) and `dsp_playch` ("current play ch = %d"; writes 0..15 →
  `PLAYOUT_CH`), both on the current device.
- **Engine** (`dsp_playback_timer_fn`, every 10 ms; N = 16 periods), for
  each playing device the driver owns: its write index becomes read index
  + N / 4; in live mode, when the source differs from the cached one
  (one cache for all devices), `lv_ridx` = the source's record write
  index; then while `lv_idx` mod N ≠ (write index + 2) mod N the record
  period (`lv_ridx` − 4) mod N is copied into playback period `lv_idx`
  mod N (memcpy, or the FIR ×ratio for HDMI), both indexes + 1. The copy
  replaces the ring's content (nothing is mixed), without the volume; the
  record channel's read index is untouched, so its readers see nothing.
  In playback mode with no writer the ring is zeroed every tick and the
  cache reset (`lv_idx` = write index − 1).
- **Delay.** Entering live sound the first period filled is the playing
  one + 3, from the record period 4 before the one being recorded: about
  7 periods (280 ms at 8 kHz), ±1 with the two DMAs' phases. (The single
  cache makes two devices with different sources resync at every tick, a
  vendor quirk.)
- **Writers.** `write()` / a TX trigger (`dsp_gm_write`) sets the owner
  bit: live sound stops on that device and the writer's data plays. When
  its data has run out (write index − read index ≤ 0 or ≥ N) the engine
  counts an underrun, clears the bit and zeroes the ring; live sound
  resumes at the next tick with its old indexes. Live sound runs while
  `PLAY_MODE` is 0, the driver owns the device and its slot plays; it
  stops on `PLAY_MODE` 1 (ring zeroed at the next tick), on a writer, on
  close.
- No register differs: SSP and DMA set-up are the same.
- `kflow_audio.ko`'s job-level live sound (`JOB_STS_LIVE_RUN/STOP`) cannot
  be reached in the vendor's module and is not implemented.

The open engine (`au68_pb_tick()` in `nvt_audio/au68_logic.h`, called
from the poll after the DMA counters advance) does the same with these
choices of its own:

- the source cache is per device (two devices with different sources
  each keep their delay);
- HDMI gets the record periods up-sampled ×ratio linearly (its own state,
  not the writers'), not through the vendor's FIR;
- fallen behind the playing period (polls missed, after a writer) both
  indexes skip ahead together to the playing period + 2, keeping the
  delay; a source period not yet recorded is waited for while more than
  two periods are filled ahead (the record and playback counters are
  read at different points of their periods), and resyncs when still
  missing after that or already overwritten (the vendor checks neither);
- a source that is not a record channel is refused by `kdrv_audioio_set`
  (the vendor stores it and its engine would read past its tables); a
  record channel whose period × ratio is not the device's plays nothing;
- `PB_OWNER` is the engine's owner bit (the vendor's): `PB_OWNER` 1
  without data holds the device N / 4 periods, then it counts an
  underrun and returns, as the vendor's write index would; the first
  write after live sound clears what live sound put ahead of it (the
  vendor overwrites it), so a writer's data never has live sound around
  it; the ring is zeroed when the writer's data has played, except the
  period playing;
- leaving live sound zeroes the ring once (the vendor every tick: the same
  output, the played periods being cleared anyway);
- the DMA's progress: the descriptor counter says how many periods
  went by modulo the ring's 16, the kernel's clock since the last poll
  how many rings: a poll a ring or more late (a guest its host starves)
  still counts every period, so the indexes, the delay and the live
  sound's place stay right (the vendor's counter-only progress loses a
  ring then);
- `/proc/dsp/dsp_dump_ssp_status` shows each device's mode, source, the
  engine's delay in periods, the periods copied and the resyncs, and what
  the DMA played in live sound mode: `played` (periods of live sound,
  rings gone round again included) and `gaps` (silence: a resync's first
  periods, the catch-up after late polls or a writer, past a writer's
  data before the poll saw it), and `stall`, the most periods between
  two polls.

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
record channel, max channels (`GETMAXLIVE_CH`: 17 on `gm_audev`), run
mode, playback device, live-sound channel, `INIT_DSP`/`UNINIT_DSP` (212 bytes), `GET_HW_SPEC_INFO` (4/4),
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

How the vendor's flow codes a job (kflow_audio.ko 1.00.08, its
`audio_in_handler` / `audio_out_handler`): the codec table holds five
functions per type (encode, decode, init, enc_destory, dec_destory). A
record job codes each channel of its bitmap whose type (the low half of
the channel's property word) is not PCM: `encode(setting, in_len, in,
out, &out_len)` from the channel's input offset to its output offset in
the job buffer, the next channel's output placed after this one's
(`panic` if they pass twice the buffer size); a non-zero return fails the
job ("Audio Type(%d) Encode Error!"). The setting is one static block per
direction, written per call: codec type − 2 at 0x08, the channel at
0x14; AAC: sample rate 0x18, the job's sample size field 0x1c, the
channel's bit rate 0x20, channels (1) 0x24; ADPCM: rate 0x28, block 256
at 0x2c; G.711: the law at 0x34 (encode 1 A-law, 3 µ-law; decode 2, 4),
1 at 0x38. A playback job is decoded per device into a fixed 32 KiB
buffer and that is played. The record stop calls each coded channel's
`enc_destory(ch)`, the playback stop each device's `dec_destory(dev)`.
`struct au68_codec_setting` (include/audioio/au68_codec.h) lays these
out.

## The open modules

`open_nvt_audio` and `open_kflow_audio` implement the configuration, the
interfaces above with the vendor's numbers and semantics, and the engine:
record and playback through `/dev/gm_audev`, `/dev/nvt_audev` and
`kdrv_audioio_trigger()`, live sound, and the em entities the HDAL's
audio jobs run on (au grab / au render through open_usr_proc), coding a
job's channels through the registry as the vendor's flow does (in place
for a record channel; a decoded buffer of the job's own for playback;
the 32 KiB buffer is not kept). `open_audcodec68` (ours) registers AAC-LC
and G.711 over drivers/common/audcodec.

Tests: `tests/audio68_test.c` (host: command numbers against both vendor
handlers, sizes, the boards' configuration laid out, the register values
against the vendor's), `tools/audio68` (the HDAL's set-up, record to a
file, a tone out, the commands) and `tests/au68_selftest` (an au grab of
two TDM channels and an au render through usr_proc and em), in qemu-bench
with nvt-ftssp010: TDM channel 0 and 5 recorded as their 250 Hz / 1500 Hz
tones, a 1 kHz tone out on SSP1 at 8 kHz and on SSP6 at 48 kHz, sample
for sample in the model's output file. Live sound: the host test runs
both rings through `au68_pb_tick()` in time (20 DMA phase pairs, polls
with jitter, ×1 and ×6): every played period is one record period 6..8
periods old (7.0..7.5 in practice), a late poll keeps the delay, a
writer's periods replace live sound with nothing mixed and it resumes
after the writer's underrun, `PB_OWNER` 1 holds N / 4 periods, a new
source resyncs once, playback mode is silence. In qemu-bench
`tools/audio68 live` plays channel 5 (1500 Hz) on device 0 (SSP1) and 1
(SSP6, ×6), a 1 kHz writer in between: the engine's delay reads 6 or 7
periods, the underrun count + 1 (the tone is one write: one owner, one
underrun, however late the guest runs), and `qemu-boot.sh` finds in the
model's output files (`tests/au68_live_check.py`) 1500 Hz, then the 1 kHz
tone without 1500 Hz in it, 1500 Hz again, then silence after
`SET_RUNMODE` 1 -- judged against the engine's own counts (`audio68
live` prints played / gaps / stall over the step and the live sound
played before the tone and after its underrun): the silence inside the
live sound at most what the guest counted as gaps, the 1500 Hz at least
what it counted as played, live sound before and after the tone when it
played some there. No wall-clock timing: a guest starved by a loaded
host (its polls late, the DMA going on in the machine's time) is judged
by what it did, and the six-board smoke passes with the host's CPUs
all busy; `au68_selftest` sets the parameters through `kdrv_audioio_set` and
grabs channels 0 and 5 while live sound runs (unchanged). The stock
vendor stack runs on the same models (that is where the register values
above come from). Nothing has run on a board.

AHB88N04R-LM ships older builds (nvt_audio 1.00.09, kflow_audio 1.00.04)
and a tree whose audio rows were not read here; they are not covered.
