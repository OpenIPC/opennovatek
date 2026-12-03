# open_kflow_audio (vendor `hdal/kflow_audioio/kflow_audio.ko`)

The HDAL audio flow: the em entities `acap` (record, `TYPE_AU_GRAB` 0x81,
devices 0..3) and `aout` (playback, `TYPE_AU_RENDER` 0x80, devices 0..4)
on the `open_nvt_audio` engines, `/dev/kflow_audioio` to configure the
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
- **Live sound** (`KFLOW_AUDIOIO_IOC_LIVESOUND`): one recorded channel is
  played on up to 5 playback devices, one block behind the recording.

## Exported symbols

None (the vendor module exports none either).

## Module parameters

All the vendor's names. Acting: `kflow_au_open_timeout_ms` (wait for the
engine at open, 2000), `kflow_audio_start_accum_ms` (playback start, 80),
`au_ls_fps` (record blocks a second, 25), `au_ls_max_rx_ch_num` (highest
live-sound channel, 16). Accepted without effect: `rs_lib_buf_size`,
`rx_resample`, `ls_resample` (no resampler), `kflow_audio_flow_time`,
`audioio_tx_checker_duration`, `audioio_rx_checker_duration` (no checker
tasks), `kflow_audio_dbg_data`, `au_rx_show_delay_en`, `rx_buffer_size`,
`audio_tx_run_buffer_size`, `au_ls_blk_counts`, `au_ls_blk_bits`,
`au_ls_blk_track`, `au_ls_blk_samples`.

## Differences from the vendor module

- No resampling: a channel's target rate (`SET_BASIC` `minor` /
  `target_rate`) is kept and shown but the data stays at the device rate;
  live sound needs the same rate and 16-bit PCM on both sides
  (`-EINVAL` otherwise).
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
  the NA51103 build, record job filling in both layouts, output
  properties, volume, live sound's channel copy.
- `tools/kflow_audioio`: `test` opens record and playback devices, checks
  the ring is queued, basic/one/init parameters, volume, live sound, close.
- `tests/au_selftest/au_selftest.ko` (build: `make -C $KERNELDIR
  M=$PWD/tests/au_selftest KBUILD_EXTRA_SYMBOLS=$PWD/Module.symvers
  modules`): an au grab job and an au render job through open_usr_proc and
  open_em, with callbacks; insmod fails if a check fails.
- QEMU (qemu-bench `nt98331`, `nvt-dai`): the stock tree enables DAI 1
  (16-slot TDM, 8 kHz) and DAI 4 (HDMI); record blocks complete (silence),
  the grab job comes back with both channels filled and the right
  offsets, the render job completes, live sound plays and stops, every
  module unloads without a warning.
