# open_kflow_audio (vendor `hdal/kflow_audioio/kflow_audio.ko`, NA51068)

The HDAL's audio device and flow over open_nvt_audio. NA51068's module has
another ABI than NA51103's (no `/dev/kflow_audioio`): `/dev/nvt_audev` and
VG audio jobs ([docs/audio68.md](../docs/audio68.md)). New code; the job
layout helpers are NA51103's (`../../na51103/kflow_audio/kflow_logic.h`).

    insmod kflow_audio.ko           # after open_nvt_audio, open_em, open_log

- `/dev/nvt_audev` (magic `'f'`, the vendor's 18 commands): `INIT_DSP`
  (the HDAL's 212-byte set-up → open_nvt_audio's arrays, then open),
  `UNINIT_DSP`, `GET_DRV_CONFIG`, ownership, channel and device selection
  with the vendor's range checks (-EFAULT), `GET_HW_SPEC_INFO` (4/4),
  volume, underrun count; -515 before the set-up, as the vendor;
  `read()`/`write()`: PCM of the selected record channel / playback
  device, without waiting (as the vendor: O_NONBLOCK);
- the em entities (`au68_vg.c`): `acap68` (TYPE_AU_GRAB) and `aout68`
  (TYPE_AU_RENDER): a record device is the fd's engine (or its minor when
  the engine is 0), a playback device the fd's minor (the SDK's library
  opens playback device n as engine 1 minor n, record device n as engine
  0 minor n). A grab job takes `au_frame_samples` of each channel in
  `au_channel_bmp` at its `au_buf_offset` (open_usr_proc's layout) or in
  equal planes, and reports offsets and lengths; a render job's 16-bit
  mono PCM goes to the device and the job finishes once it is queued.
  Jobs move from a 10 ms work item; they fail before `INIT_DSP`. A
  grab job of a replaced graph version (a path started or stopped) that
  has no samples yet fails at once, so that the new version's jobs do not
  wait behind it (the first bitstream of a second channel came 2.5 s
  late with 1024-sample jobs);
- exports `gm_codec_register`, `gm_codec_deregister` (a codec's `init()`
  gets the record channels and SSPs, as the vendor), `au_audio_vg_init`,
  `au_audio_vg_exit`; parameter `au_vg_dal_mode`;
- `/proc/videograph/audio/info` (device state, em job counters (the
  failed ones of replaced versions too), codecs),
  `dbglevel`;
- `/proc/audio/au_info`, the vendor's table of record channels and
  playback devices (vch, chip, SSP, rate/size/channel/encoder bitmaps,
  description) that open_vpd builds the platform info's audio entries
  from; libhdal's audio capture counts its ports there.

Codecs: a record job's channel whose type (`ID_AU_TYPE_BUFLEN` [3:0]) is
not PCM is encoded in place by the registered codec's `encode()` with the
vendor's setting (`au68_codec.h`), its reported length (`ID_AU_BUF_LENGTH`)
the bitstream's; a playback job of another type than PCM
(`ID_AU_DEC_TYPE`) is decoded by `decode()` into a buffer of its own that
is played instead; `enc_destory` / `dec_destory` are called when the
device stops. A coded job whose codec is not registered fails (the
vendor's "no support encode function"). `open_audcodec68` registers AAC
and G.711 (`../audcodec68`).

Not implemented: ADPCM (no codec registers it), the vendor's job-level
live sound (`JOB_STS_LIVE_RUN/STOP`, unreachable in its
module; the engine's live sound is open_nvt_audio's) and resampling, its
`property`/`job`/`debug`/`au_job` /proc files.

Tested in qemu-bench (nt98323 AHB80N16T-LM-V2 and NBD80N32RA-KL, nt98321
AHB80N04R-MH; `nvt-ftssp010`, TDM channel k hears 250 (k + 1) Hz):

- `tools/audio68`: every command and its errors; `init` with the boards'
  configuration; `rec` channel 0 and 5 → 250 Hz and 1500 Hz; `tone` 1 kHz
  on device 0 (SSP1, 8 kHz) and 1 (SSP6, 48 kHz): 1600 and 9600 samples
  of it in the model's output files;
- `tests/au68_selftest` (`tone=1`): an au grab of channels 0 and 5 through
  usr_proc and em (offsets 0 / 640, the tones' zero crossings), live sound
  of channel 5 on device 0 set through `kdrv_audioio_set` (the refused
  source, `live_sound_ch` mirrored) with the grab again while it runs,
  and an au render of 200 ms on HDMI;
- `tools/audio68 live D 5 600 1000 300` on device 0 (SSP1) and 1 (SSP6,
  ×6): live sound of channel 5, a 1 kHz writer replacing it, live sound
  again after the writer's underrun, `SET_RUNMODE` 1; the engine's delay
  6 or 7 periods; `qemu-boot.sh` checks the model's output files for 1500 Hz →
  1 kHz alone → 1500 Hz → silence (`tests/au68_live_check.py`).

AHB88N04R-LM ships an older build (1.00.04), not covered.
