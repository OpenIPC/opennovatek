# open_nvt_hdmi20 (vendor `hdal/kdrv_videoout/hdmi/nvt_hdmi20.ko`)

The HDMI transmitter (`hdmi@0`, `"nvt,hdmi_top"`, 0xF0880000, SPI 52) behind
LCD310. Registers, PHY settings and the start sequence:
[docs/videoout-lcd310-hdmi.md](../docs/videoout-lcd310-hdmi.md#hdmi-transmitter-registers).
Load after `open_lcd_codec.ko` (the vendor's order: `lcd_codec`, `nvt_tve100`,
`nvt_hdmi20`).

It registers the vendor's 22 HDMI codecs with lcd_codec. When LCD310's driver
sets a mode it hands the timing over; the transmitter starts for it as soon as
a monitor is plugged in (a work item checks the hotplug bit every 100 ms and on
the hotplug interrupt): EDID over DDC (I2C bus `hdmi_i2c_bus`), PHY for the
TMDS clock with the eFuse trims, AVI InfoFrame, HDMI or DVI (from the EDID),
audio, unmute. On unplug it stops; unloading leaves a running picture on. A
hotplug interrupt with the monitor in at both looks (out and in again
faster than the work item ran) reads the EDID again and restarts the
transmitter if it is another monitor's. A re-read that fails (DDC not
answering, a bad header) keeps the EDID and the running set-up and is
tried again at the next looks, up to five.

## Audio

An HDMI monitor whose EDID says it takes two-channel LPCM at 48 kHz (CEA
basic audio, or an LPCM audio descriptor with 48 kHz; also a monitor
without EDID, taken for HDMI) gets the sound of the SoC's HDMI audio port
(NA51068 SSP 6, NA51103 DAI 5, 48 kHz 16-bit stereo frames, a mono
player's sound left and right, played by the audio driver through
`/dev/nvt_audev` or HDAL audioout): N 6144 with the CTS measured
by the transmitter, IEC 60958 channel status 48 kHz / 16 bits, the audio
InfoFrame (two channels), sample packets on. A DVI monitor, and an HDMI
one without sound, get none of it. Register sequence and source:
[docs/videoout-lcd310-hdmi.md](../docs/videoout-lcd310-hdmi.md#hdmi-transmitter-registers).
Nothing to set: the rate is the port's, and silence is what the port
plays when nothing writes to it.

## /dev/hdmi20 (misc)

| ioctl | number | |
|---|---|---|
| `HDMI_IOC_GET_EDID` | `0xD4086901` | `struct edid_info` (0x1408 bytes): the monitor's modes as the vendor's list (`is_valid`, `w`, `h`, `refresh_rate`, `is_progress`, `aspect_rate`), `bEdidValid`, the raw EDID; all zero without a monitor |
| `HDMI_IOC_GET_SVD` | `0xC0206902` | 32 bytes: the CEA short video descriptors (VICs) |
| `HDMI_IOC_SET_SRC` | `0xC0046903` | `int`: the video source, HDMI +0x500 [1:0] (1 LCD310 #0, 2 LCD310 #1) |

Other `'i'` commands return 0, other magics `-ENOIOCTLCMD`, as the vendor's.
Header: [`include/videoout/hdmi20.h`](../include/videoout/hdmi20.h).

## Exported symbols

- `nvt_hdmitx_get_edid_info(struct edid_info *)`: the table, for
  `LCD300_IOC_GET_DEVICE_CAPABILITY` / `GET_EDID` (open_flcd300-pip looks it up
  at run time).
- `platform_hdmi_config(item, value)`: 0 sets the source, 1 reads it.

The vendor's other 19 exports (CEC, the dispdev object, its thread and proc
helpers) had no users and are not provided.

## Parameters

`hdmi_i2c_bus` (3, new), `skip_edid`, `print_edid`, `edid_print`,
`Termination_enhance`, `hdmi_dbg_en` (log every register write),
`hdmi_ddc_init_delay`; accepted and ignored: `hdmi20_fmt`, `hdmi_cts_test`,
`hdmi_hotfix_en`, `hdmi_mpll_rg_test_en`, `hdmi_vid144_support`,
`hdmitx_debug_level`.

## /proc/flcd_codec/hdmi20

Monitor and transmitter state, the mode, the trim source, the monitor's modes.

## Differences from the vendor module

- Audio only for a monitor whose EDID takes it (the vendor sent it to every
  HDMI monitor); 48 kHz only, the rate of the SoCs' HDMI audio ports (the
  vendor's table also had 32 and 44.1 kHz; `ht_audio_rate()` keeps them).
- No CEC, HDCP or SCDC scrambling (LCD310 stops at 297 MHz, below
  HDMI 2.0's 340); no per-monitor PHY "hotfix" table.
- VESA timings go out with VIC 0; the vendor wrote its private ids (163..) into
  the AVI VIC field.
- All waits are bounded (the vendor spun 0x1800000 reads on the clock and mute
  status); a thread-free work item instead of a polling kthread.
- Not run on hardware: tested on the host (`tests/nvt_hdmi20_test.c`: EDID
  parsing, the register sequence per clock band) and in qemu-bench (`nvt-hdmi`
  with `hotplug=on`: start, AVI, mute status) and `tests/hdmi_selftest`: the
  host plugs monitors in, swaps and pulls them out (`nvt-hdmi`'s run-time
  `hotplug` / `edid`, through the smoke harness's `=== qom` lines) and the
  test checks the EDID table after each (HDMI 1080p, DVI 1024x768, none,
  HDMI 720p, back to QEMU's).
- Audio on hardware (NT98332 and NT98321, no monitor on either: the
  transmitter started by a test build that took the hotplug as set): the
  registers read back as written, the CTS the transmitter measures is
  148500 at 1080p (f_TMDS · 6144 / (128 · 48 kHz)) while the HDMI audio
  port plays and 0 while it is stopped, the audio FIFO moves, no audio
  clock regeneration overrun. No monitor has played it yet. qemu-bench's
  `nvt-hdmi` does not model the audio registers.

`/proc/flcd_codec/hdmi20` also counts unplugs, monitor changes and failed
EDID re-reads and shows
the EDID's size and HDMI / DVI, the monitor's audio (basic, LPCM rates)
and, while the transmitter runs with sound, N, the CTS it measures (and
the one expected for the TMDS clock), the audio FIFO level and the audio
clock regeneration overruns.
