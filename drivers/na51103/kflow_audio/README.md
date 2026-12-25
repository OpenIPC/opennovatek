# open_kflow_audio (vendor `hdal/kflow_audioio/kflow_audio.ko`)

The HDAL audio flow: the em entities `acap` (record, `TYPE_AU_GRAB` 0x81,
devices 0..3 the DAIs' RX, 4..7 their TX loopback) and `aout` (playback,
`TYPE_AU_RENDER` 0x80, devices 0..4 the DAIs' TX1, 5..9 their TX2) on the
`open_nvt_audio` engines, `/dev/kflow_audioio` to configure the
devices, live sound, and `/proc/videograph/kflow_audioio`. Job layouts,
ioctls and /proc: [docs/audio.md](../docs/audio.md); ioctl structures:
[`include/audioio/kflow_audioio.h`](../include/audioio/kflow_audioio.h).

Load after `open_em.ko`, `open_log.ko` (for `/proc/videograph`) and
`open_nvt_audio.ko`, as `Load_NT98331` does.

## How it works

- **Record**: `KFLOW_AUDIOIO_IOC_FD_OPEN` on a record fd opens the engine
  and keeps it recording into a ring of 4 driver-owned blocks
  (1/`au_ls_fps` s each, one plane per TDM slot). Each finished block is
  copied into the queued record jobs in order; a job finishes when it holds
  `au_frame_samples` samples of each channel. The vendor records straight
  into the job buffers instead (and only copies when it resamples); the
  ring keeps the recording continuous between jobs and lets live sound and
  jobs share one recording.
- **Playback**: jobs are played from their own buffer, in order. With the
  engine idle, the first job waits until `kflow_audio_start_accum_ms` of
  PCM is queued (or that long has passed).
- **The HDMI port** (playback devices 4 and 9, DAI 4) runs stereo frames
  whatever the application asks: its mono PCM jobs are played from a
  buffer of their own with each sample left and right, live sound and
  decoded streams are made stereo the same way. The DAI's mono mode
  (FMTCFG 0x0902, mono left) puts the sound in one slot of the I2S frame,
  so a TV sounded from one speaker; the vendor's driver refuses the dual
  mono mode for TX. `SET_BASIC` / `GET_BASIC` keep the application's
  channels (1 or 2) for those devices; the DAI says stereo (FMTCFG
  0x0101).
- **Loopback** (record device 4 + DAI, engine 0x6010 + DAI): records what
  the DAI plays, as the vendor's LB device. FD_OPEN fails unless the DAI's
  RX device is open ("this is a loopback device. Open the corresponding
  RX ... first", the vendor's); SET_BASIC is skipped on it and
  SET_ONE_PARAM / SET_INIT_PARAM refused (the vendor's messages); its
  ring is one plain plane a block (mono, or stereo interleaved, as
  `audio_is_stereo`), so a job's channel 0 gets it all.
- **TX2** (playback device 5 + DAI, engine 0x7010 + DAI, ours): jobs play
  as on TX1, mixed into the DAI's output (open_nvt_audio sets the TX mixer
  while TX2 runs).
- **Live sound** (`KFLOW_AUDIOIO_IOC_LIVESOUND`): one recorded channel
  (of an RX device, or of a loopback device: channel 0, or 1 of a stereo
  one) is played on up to 5 playback devices, one block behind the
  recording, converted to each one's rate: up by an integer factor with
  linear interpolation (8 kHz -> 48 kHz for the HDMI port, as the stock
  board's DAI 1 to DAI 4), down by one averaging. Rates that are not
  integer multiples of each other (16 <-> 24 kHz, 32 <-> 48 kHz) are
  refused with `-EINVAL`.

## Codecs (ours)

The vendor's NA51103 module has no codec: whatever codec the HDAL graph
names, it records and plays PCM. NA51068's kflow_audio codes in the
kernel (codec modules registered with it); this module does the same,
with drivers/common/audcodec (integer-only G.711 and AAC-LC) built in
(`au_codec.c`, `au_codec_logic.h`):

- **Record**: a record job's input properties name each channel's codec
  (`ID_AU_TYPE_BUFLEN` 0xc0e: type in [3:0], record channel in [15:4];
  1 PCM, 2 AAC, 3 ADPCM, 4 A-law, 5 mu-law, the NA51068 SDK's numbers).
  A job with a G.711 or AAC channel is finished by an ordered work queue
  after those channels are encoded in place and their `au_buf_length`
  set to the bitstream's: G.711 one byte a sample; AAC-LC ADTS frames of
  1024 samples (audcodec's default rate, at most 64 kbit/s a channel),
  samples (and frames that do not fit yet) carried to the channel's next
  job, so a job of fewer than 1024 samples may carry no frame (an empty
  bitstream: open_vpd hands it out empty). 16-bit PCM only.
- **Playback**: a job whose `ID_AU_DEC_TYPE` (0xc0f) is G.711 or AAC is
  decoded, its `ID_BITSTREAM_SIZE` bytes (ADTS frames, or one raw access
  unit at the device's rate), into a buffer of its own that the engine
  plays (mono doubled for a stereo device, stereo averaged for a mono one;
  volume applied there). The first AAC frame decodes to silence.
- ADPCM is neither encoded nor decoded (PCM / played as it is).

## Exported symbols

None (the vendor module exports none either).

## Module parameters

All the vendor's names. Acting: `kflow_au_open_timeout_ms` (wait for the
engine at open, 2000), `kflow_audio_start_accum_ms` (playback start, 80),
`au_ls_fps` (record blocks a second, 25), `au_ls_max_rx_ch_num` (highest
live-sound channel, 16). Accepted without effect: `rs_lib_buf_size`,
`rx_resample`, `ls_resample` (live sound always converts, with its own
integer-ratio converter; record jobs are not resampled), `kflow_audio_flow_time`,
`audioio_tx_checker_duration`, `audioio_rx_checker_duration` (no checker
tasks), `kflow_audio_dbg_data`, `au_rx_show_delay_en`, `rx_buffer_size`,
`audio_tx_run_buffer_size`, `au_ls_blk_counts`, `au_ls_blk_bits`,
`au_ls_blk_track`, `au_ls_blk_samples`. The AArch64 firmware's v1.0.46
renames two of them, `show_delay` (`au_rx_show_delay_en`) and
`tx_buffer_size` (`audio_tx_run_buffer_size`), and adds `user_multich`
(multi-channel user buffers, not implemented): all three are accepted
too, without effect. Its ioctls are the v1.0.32 set with the same
numbers (fixed-width structures, unchanged in AArch64; the 64-bit App
issues 0x01..0x03, 0x06, 0x14..0x1b).

`struct kdrv_audio_buf` between open_nvt_audio and this module carries a
kernel pointer in `addr_va`, so the field is pointer-sized (it was
truncated to 32 bits in AArch64).

## Differences from the vendor module

- Device numbers: the vendor numbers record devices densely (each enabled
  DAI's RX, then its loopback: on the stock board acap dev 0 is DAI 1's
  RX, dev 1 its loopback). Here a DAI's RX keeps dev = DAI and its
  loopback is dev 4 + DAI (the stock board's: 1 and 5), so the numbers
  of the existing devices do not move; `vg_info`'s LB rows carry them,
  and open_vpd / libhdal take the devices from there. TX2 devices
  (5 + DAI) are ours and are not in `vg_info` (libhdal's outputs stay
  the vendor's).
- Record jobs are not resampled: a channel's target rate (`SET_BASIC`
  `minor` / `target_rate`) is kept and shown but the data stays at the
  device rate. Live sound converts integer ratios only (the vendor's
  GM resampler takes any) and needs 16-bit PCM on both sides (`-EINVAL`
  otherwise).
- Errors are errnos (`-EINVAL`, `-ENODEV`, `-EBUSY`, `-EFAULT`); the
  vendor returned -14 for every failure and 0 for an unknown command
  (here `-ENOTTY`). Closing an fd of the wrong type is `-EINVAL` (the
  vendor returned 0).
- `ONE_PARAM` id 2 (channels) goes to the playback parameter for a
  playback device; the vendor's table sent the record id for both.
- A record job may give per-channel `au_buf_offset` (0xc05) inputs, as
  open_usr_proc's au grab trigger does: then those offsets are used and
  reported (0xc05 and 0xc06 per channel). Without them the vendor layout
  and properties are kept (one 0xc05 plane distance, 0xc06 per channel).
- No checker tasks, PCM dump (`dump_data` says so) or job timing logs.

## Testing

- `tests/kflow_audio_test.c` (host): ioctl numbers and structure sizes of
  the NA51103 build (unchanged), the device numbering, record job filling
  in both layouts, output properties, volume, live sound's channel copy,
  rate conversion (8 -> 48 kHz values, 48 -> 16 kHz, refusals) and
  stereo channel extraction.
- `tests/kflow_audio_codec_test.c` (host): the codec types in a job's
  properties, G.711 in place (equal to out of place) and decoded to two
  channels, AAC across jobs of 320, 512, 1024 and 4096 samples (whole
  ADTS frames in every job, decoded back: the tone above 30 dB).
- `tools/kflow_audioio`: `open` / `close` / `status` / `basic` take
  `rx|tx|lb|tx2 N` (N the DAI); `test` opens record and playback devices,
  checks the ring is queued, basic/one/init parameters, volume, live
  sound (and to the HDMI port at 48 kHz when there is one), the loopback
  (refused before its RX is open, 1 channel, its parameters not
  settable, its ring queued, live sound from it onto TX2), TX2, close.
- `tests/au_selftest/au_selftest.ko` (build: `make -C $KERNELDIR
  M=$PWD/tests/au_selftest KBUILD_EXTRA_SYMBOLS=$PWD/Module.symvers
  modules`): an au grab job and an au render job through open_usr_proc and
  open_em, with callbacks; with `lb_dev` (and `tx2_dev`) a 300 ms grab job
  on the loopback while a 100 ms render job plays on TX1 (then TX2): the
  played samples, as played, must be in the grab in one piece; insmod
  fails if a check fails.
- QEMU (qemu-bench `nt98331`, `nvt-dai`): the stock tree enables DAI 1
  (16-slot TDM, 8 kHz) and DAI 4 (HDMI); record blocks complete (silence),
  the grab job comes back with both channels filled and the right
  offsets, the render job completes, the loopback gets back what TX1 and
  TX2 played, live sound plays and stops, every module unloads without a
  warning. With `tests/qemu-boot.sh`'s `AUDIO_OUT` and `AUDIO_TONE`, live
  sound from DAI 1 (8 kHz) to the HDMI port (48 kHz) is checked on the
  host: `tests/au-tone.py` finds the recording's tone at 48 kHz in what
  the HDMI port played.
