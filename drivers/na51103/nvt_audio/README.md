# open_nvt_audio (vendor `hdal/kdrv_audioio/nvt_audio.ko`)

Driver for the five audio interfaces (DAI) of NA51103 (`"nvt,nvt_dai"`):
four I2S/TDM ports and the HDMI audio port, each with its own record and
playback DMA. Its only user is `open_kflow_audio`, through
[`include/audioio/kdrv_audioio.h`](../include/audioio/kdrv_audioio.h).
Registers and the DMA scheme: [docs/audio.md](../docs/audio.md).

Load after `open_kwrap.ko`, before `open_kflow_audio.ko` (as
`Load_NT98331` does: `insmod nvt_audio.ko`, no parameters).

## Exported symbols

The vendor's five: `kdrv_audioio_open(chip, engine)`, `kdrv_audioio_close`,
`kdrv_audioio_set`, `kdrv_audioio_get`, `kdrv_audioio_trigger`. The
signatures are this driver's own (only open_kflow_audio calls them); the
engine ids (0x6000 + DAI record, 0x6010 + DAI loopback, 0x7000 + DAI
playback), parameter ids and return codes (0x1000 not open / bad request,
0x2000 queue full) are the vendor's.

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

`dump_dts` (configuration per DAI), `dump_ch_cfg` (registers, queues,
counters), `dump_buf` (not implemented: says so), `kdrv_audioio_debug_level`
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
  (see docs/audio.md).
- Not implemented: the TX loopback record path (engine 0x6010 + DAI opens,
  triggers are refused), the TDM slot order tables (0xd0..0xe0 are left as
  the boot loader set them), TX2, time codes, the PCM dump to a file, and
  the `audio_mclk_part` device-tree node (no Xiongmai tree has one).

## Testing

`tests/nvt_audio_test.c` (host): engine ids, configuration checks and
register values against the AHB80N04R-MH-V3 tree, the queue. In QEMU
(qemu-bench `nvt-dai`), through open_kflow_audio: record and playback
buffers complete, a stopped path restarts; see
[../kflow_audio/README.md](../kflow_audio/README.md).
