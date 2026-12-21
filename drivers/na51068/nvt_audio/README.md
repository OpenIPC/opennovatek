# open_nvt_audio (vendor `hdal/kdrv_audioio/nvt_audio.ko`, NA51068)

NA51068's audio engine: Faraday FTSSP010 I2S/TDM ports recorded through
the two FTDMAC020s (one DMA channel per TDM channel) and played through the
FTDMAC030, programmed with the vendor's register values. The vendor's
module is GM8220's audio "DSP" firmware compiled in and run on the ARM: no
firmware is loaded, and the DSP at 0xF8800000 is not involved. Nothing is
shared with NA51103's DAI driver. Hardware, configuration, engine and ABI:
[docs/audio68.md](../docs/audio68.md).

    insmod nvt_audio.ko             # vg_boot.sh: no parameters (au_dal_mode=1)

- the 17 parameters and their defaults; the tree's `audio_in_part` /
  `audio_out_part` rows replacing the slot arrays at load;
- `kdrv_audioio_open/close` (validate, lay out the record channels and
  playback devices, the SSP clocks, start/stop the engine),
  `kdrv_audioio_set/get` (the 19 scalar `AU_PARM_*` and the 17 slot
  arrays), `kdrv_audioio_trigger` (record: copy each named channel's
  recorded PCM to the caller's buffer, waiting up to the timeout unless
  `O_NONBLOCK`; playback: queue PCM for a device, up-sampled for HDMI),
  exported for open_kflow_audio with `nvt_audio68_rec_dev()` (a record
  device's channels, for its em entities); `au_dal_mode=0` opens at load;
- `/dev/gm_audev` (magic `'d'`, commands 1..14, read/write;
  `GETMAXLIVE_CH` the vendor's constant 17);
- `/proc/dsp/`: `dsp_dump_ssp_status` (slots, the channel layout, each
  ring's DMA channel, request, progress, over/underruns, owner, live
  sound mode, source, delay), `dsp_playch` and `dsp_playmode` (the
  current device's live source and mode, as the vendor's),
  `dsp_drv_dbg`, `playback_volume_active`.

The engine (`au68_engine.c`): rings of 16 periods, progress from the DMA
descriptor counter on a 10 ms timer (no interrupts, as the vendor),
playback two periods ahead with played periods cleared (silence, not a
loop, when a writer stops), linear ×ratio up-sampling for HDMI, the HDMI
SSP in stereo frames with the same sample left and right (the vendor's
plays it mono: a TV may sound from one speaker), volume 50 = unchanged; live sound (`PLAY_MODE` 0: the device's source record
channel copied into its ring by the poll, about 7 periods late, replacing
the content, no volume; a writer takes the device over until its data
has played; the logic is `au68_pb_tick()` in `au68_logic.h`). Memory: `dma_alloc_coherent()` on the tree's `audio` node.
FTDMAC030 channels from 7 down (the kernel's dmaengine uses 0..4, the
tree's `nvt,dma-channel-mask`; the vendor took 0 and 1).

Unlike the vendor's: rates above 96 kHz, record or playback (rate ×
ratio), are refused at open; `kdrv_audioio_close()` waits for the
transfers under way (woken, they return) before it frees the rings; live
sound keeps a source cache per device (the vendor's single one resyncs
every tick with two sources), up-samples linearly, skips ahead keeping
its delay when it fell behind, and refuses a source that is not a record
channel (details: [docs/audio68.md](../docs/audio68.md#live-sound)).

Not implemented: noise reduction, 8/32-bit samples, stereo record, the
vendor's FIR resampler. The vendor's other
exports (`au_set/get_param(_array)`, `dsp_gm_read/write`, ...) had no users
outside the two audio modules.

Tested: `tests/audio68_test.c` (host; live sound simulated in time: the
delay, a writer, `PB_OWNER`, a new source, playback mode), qemu-bench
nt98323 / nt98321 with nvt-ftssp010 (`tools/audio68`, `tests/au68_selftest`,
live sound checked in the model's output by `tests/au68_live_check.py`
against the engine's own played / gaps counts, not wall-clock timing, see
[../kflow_audio/README.md](../kflow_audio/README.md)). Not run on a board.
AHB88N04R-LM ships an older build (1.00.09), not covered.
