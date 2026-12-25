# NA51068 (NT98321, NT98323): open kernel modules

Open-source replacements for the closed kernel modules Xiongmai ships on
its NA51068 DVR/NVR boards, built for OpenIPC's Linux 4.9.118
(OpenIPC/linux `novatek-nt9832x`). They keep the interfaces the vendor's
user space (`Sofia`, with the HDAL statically linked) and the other modules
use: device names, ioctl numbers and structures, `/proc` files, module
parameters and exported symbols.

Reference boards ([docs/survey.md](docs/survey.md) has the details):

| Board | SoC | Role |
|---|---|---|
| AHB80N04R-MH | NT98321, 256 MiB | 4-channel AHD DVR |
| AHB80N16T-LM-V2 | NT98323, 512 MiB | 16-channel AHD DVR |
| NBD80N32RA-KL | NT98323, 512 MiB | 32-channel NVR |
| AHB88N04R-LM | NT98321 (older SDK build) | 4-channel DVR |

[docs/survey.md](docs/survey.md) lists every vendor module of these boards,
what it does and how it maps onto the NA51103 open modules. This tree so far
has the core, the HDAL framework and the board drivers; the media blocks
(capture, codecs, video process, display, audio) follow.

## How these were written

As for NA51103 ([../na51103/README.md](../na51103/README.md)): clean-room,
from the vendor binaries' behaviour, the board trees and the GPL headers of
the NT9832x SDK v1.02.024; no decompiled code. libfdt (`kdrv_fdt/libfdt`)
is the upstream dual-licensed library.

## Sharing code with NA51103

Many NA51068 blocks are the same IP as NA51103's, and the HDAL framework is
the same code base. The sources stay in `../na51103/<module>/` and are
compiled here:

- `chip.mk` (included by every Kbuild here) puts `include/` before
  `../na51103/include/`, force-includes `../common/kcompat/kcompat.h` and
  defines `CHIP_NA51068`.
- A shared source is a one-line wrapper here,
  `#include "../../na51103/<module>/x.c"`, so its object is built in this
  tree with these flags and the NA51103 tree is not touched.
- What differs on NA51068 sits next to the wrappers (e.g.
  `nvt_dmasys/nvt_dmasys.c`, `vpd/vpd_abi68.c`) or in `include/` (headers
  with NA51068's layouts win over NA51103's).
- Kernel 4.9 vs 5.10 (proc_ops, timer_setup, kernel_read, kvmalloc, ...)
  is [../common/kcompat](../common/kcompat/README.md); NA51068's own kernel
  interfaces under NA51103's header names (`<linux/soc/nvt/fmem.h>` is
  `<mach/fmem.h>`, `nvtmem` is a module, `nvt_get_time()` is
  `get_nvt_jiffies_us()`) are in `include/linux/soc/nvt/`.
- Where a shared file needed a seam, NA51103 got a no-op hook
  (`VPD_IOCTL_ENTRY`, `GS_IOCTL_ENTRY`; kwrap's tasklets in their own file);
  its build and host tests are unchanged.

## Building

    make KERNELDIR=/path/to/linux CROSS_COMPILE=arm-openipc-linux-musleabihf-
    make test     # host unit tests
    make tools    # static exercisers (NA51068's and the shared NA51103 ones)
    make selftest # tests/*_selftest modules, for the smoke test

`KERNELDIR` is a built OpenIPC/linux `novatek-nt9832x` tree with OpenIPC's
`nt98323.generic.config` (`nt98321.generic.config` is identical): the
firmware's `output/build/linux-custom` after an `nt98321_lite` or
`nt98323_lite` build is one. GCC 13 (`arm-openipc-linux-musleabihf`)
builds it. The kernel config must keep the layout the vendor objects were
built for only when vendor modules are mixed in
([../../libraries/hdal/na51068/README.md](../../libraries/hdal/na51068/README.md));
the open modules are built against the running kernel's headers.

## Testing

- `make test`: host tests of the NA51068-specific logic: the DMA DDR map,
  nvtmem's map and mmap ranges, IR presets and proc parsing, TSE
  registers and payload rules, the DDR arbiter's commands → registers, the `/dev/vpd`
  NA51068 ↔ NA51103 conversions, the board drivers' chip plans, AT24
  addressing, BM8563/RSM4337 coding, ES8310 framing. The shared code is
  covered by `make -C ../na51103 test`.
- `tests/qemu-boot.sh QEMU ZIMAGE DTB ROOTDIR [nt98323|nt98321]` boots
  qemu-bench's machine on the kernel and a board's own tree (flash dump
  offset 0x10000) with an initramfs of that board's stock root filesystem
  plus the modules, and runs `tests/qemu-smoke.sh`: every module loads in
  `vg_boot.sh`'s order with its parameters, the devices and `/proc` files
  answer (`nvt_vos`, `log_vg`, `dma_util` memset/memcpy through the
  FTDMAC030 model, `nvtmem`, IR, DDR arbiter commands with read-back, the
  `/dev/vpd` NA51068 ABI including a capture → MJPEG graph over
  `em_selftest`'s test entities, AT24 on the modelled EEPROM), em_selftest
  passes, and everything unloads without a kernel warning. Passes on
  `nt98323` (AHB80N16T-LM-V2) and `nt98321` (AHB80N04R-MH).
- The media groups need qemu-bench's NA51068 models (branch
  `na51068-hdal-models`: VCAP316, the H.26x and FTMCP100 codecs, the
  decoder, VPE321, DEI321, OSG, GM2D/SSCA, FTSSP010/FTDMAC020 audio and
  the HDMI monitor's EDID). With them `qemu-smoke.sh` also runs, in
  this order: the display and video-process loads after `em`
  (`vg_boot.sh`'s), audio; after the board drivers `open_kdrv_jpg` and
  `jpg68_selftest`, `open_h26xenc` and `venc_selftest` (with and
  without `open_nvt_vencrc`) -- kdrv_jpg's encode and decode callbacks
  are global, so these run before `open_kflow_videoenc` --, then
  `open_h26xdec` with `h26xdec_selftest` / `h26xdec68_selftest`, and
  only then `open_kflow_videodec` (it sets the decoder's callbacks and
  kdrv_jpg's last) and `vdec68_e2e`; after the `/dev/vpd` checks (which
  need `em_selftest`'s test entities) `em_selftest` is unloaded, since
  it holds em's capture and JPEG types, and capture (`vcap_selftest`),
  `open_kflow_videoenc` with `venc_e2e`, the display, audio and
  video-process interface checks and selftests follow. `qemu-boot.sh`'s
  `BOARD=` picks the board's `vg_boot.sh` parameters (else by the tree's
  chip); the machine option `audio-out=<prefix>` keeps the played
  samples, where `qemu-boot.sh` checks the audio live sound steps
  (`tests/au68_live_check.py`). Passes on all four boards: AHB80N16T-LM-V2 and NBD80N32RA-KL
  (`nt98323`), AHB80N04R-MH and AHB88N04R-LM (`nt98321`, the
  AHB80N04R-MH tree and root file system: AHB88N04R-LM's has no `grep`).
- Screens: for each `=== shot NAME` the guest prints, `qemu-boot.sh` has
  NA51103's `tests/qemu-shots.py` take a screendump through QEMU's
  monitor (next to the log, `-NAME.ppm`) and check the ones it knows:
  `cvbs` (qemu-bench's LCD210 / TV encoder console, `nvt-lcd210`) must
  show `flcd200 bars`' GUI bars over `flcd200_selftest`'s video bars at
  NTSC; `cvbswb` (with `wb_selftest.ko`) LCD310's write-back shown by
  LCD210, the HD -> CVBS mirror; `cvbsiq`, `cvbscursor`, `hdcursor`
  LCD210's brightness and the two hardware cursors. A failed or missing
  check fails the run. `=== qom` lines have the host change a model:
  `hdmi_selftest` swaps HDMI monitors, the smoke test's CVBS plug
  detection pulls the TV out and puts it back.
- Not testable in QEMU: the video-input chips, the RTC and ES8310 (absent,
  so `open_rtc_BM`/`open_es8310` refuse to load there, by design), and
  the DDR arbiter's priority register read-back (qemu-bench maps a
  generic DDR-controller model there). TSE's data path is: the smoke
  runs `w demux` (qemu-bench's `nvt-tse`).

## Conventions

Those of NA51103: one directory per vendor module building
`open_<VendorName>.ko`, `MODULE_LICENSE("GPL")`, SPDX headers, `-Werror`,
a README per module, host tests in `tests/<name>_test.c`, tools in
`tools/<name>.c`.

## Modules

| Vendor module | Open module | What | Shared with NA51103 |
|---|---|---|---|
| `vos/kwrap/kwrap.ko` | [`open_kwrap`](kwrap/) | VOS wrapper, `/dev/nvt_vos` | all but the memory names |
| `hdal/comm/nvt_dmasys/nvt_dmasys.ko` | [`open_nvt_dmasys`](nvt_dmasys/) | DMA memcpy/memset (FTDMAC030), `/dev/dma_util` | interface, splitting |
| `hdal/comm/nvtmem/nvtmem.ko` | [`open_nvtmem`](nvtmem/) | HDAL memory, `/dev/nvtmem0`, `/proc/nvtmem` | — |
| `hdal/comm/util/log.ko` | [`open_log`](log/) | printm, `/dev/log_vg`, `/proc/videograph`, `/proc/hdal` | all |
| `hdal/kflow_common/ms/ms.ko` | [`open_ms`](ms/) | caches and pools, `/dev/ms` | all but two ioctls |
| `hdal/kflow_common/em/em.ko` | [`open_em`](em/) | entity manager | all |
| `hdal/kflow_common/gs/gs.ko` | [`open_gs`](gs/) | graph service, `/dev/gs` | all but one ioctl |
| `hdal/kflow_common/usr/usr_proc.ko` | [`open_usr_proc`](usr_proc/) | user triggers | all |
| `hdal/kflow_common/vpd/vpd.ko` | [`open_vpd`](vpd/) | `/dev/vpd` (NA51068 ABI converted) | core |
| `hdal/comm/ddr_arb/ddr_arb.ko` | [`open_ddr_arb`](ddr_arb/) | DDR arbiter, `/proc/nvt_drv_sys/dram_info` ([docs](docs/ddr-arb.md)) | — |
| `hdal/comm/irdet/kdrv_irdet.ko` | [`open_kdrv_irdet`](kdrv_irdet/) | IR receiver, `/dev/nvt_irdet0`, `/proc/irdet` | — |
| `hdal/comm/busmon/nvt_busmon.ko` | [`open_nvt_busmon`](nvt_busmon/) | bus monitor, `/proc/busmon` (not loaded by the boards) | — |
| `hdal/comm/tse/nvt_tse.ko` | [`open_nvt_tse`](nvt_tse/) | TS demux engine (not loaded) | — |
| `hdal/comm/drvdump/drvdump.ko` | [`open_drvdump`](drvdump/) | empty hook (not loaded) | — |
| `hdal/comm/fdt/kdrv_fdt.ko` | [`open_kdrv_fdt`](kdrv_fdt/) | libfdt (not loaded) | — |
| `drvdummy.ko` (three copies) | [`open_drvdummy`](drvdummy/) | SDK template (not loaded) | — |
| `extdrv/fvideo.ko` | [`open_fvideo`](fvideo/) | `/dev/fvideodev`: NVP61xx clocks, reset, I2C | XmVideo's command decoding |
| `extdrv/at24c.ko` | [`open_at24c`](at24c/) | `/dev/at24c16`: AT24C08 on I2C 2 | XmE2prom's addressing |
| `extdrv/rtc_BM.ko` | [`open_rtc_BM`](rtc_BM/) | `/dev/rtc_BM8563`: BM8563 / RSM4337 | XmRtc's register coding |
| `extdrv/es8310.ko` | [`open_es8310`](es8310/) | `/dev/ES8310dev` (NBD) | XmEs8310's sequence |
| `extdrv/mtprealloc7601Usta.ko` | [`open_mtprealloc7601Usta`](mtprealloc7601Usta/) | `RTMPQMemAddr` | all |
| `hdal/kflow_videocapture/vcap316/vcap316_common.ko`, `vcap316_host0.ko` | [`open_vcap316_common`, `open_vcap316_host0`](vcap316/) | video capture, `/dev/vcap0`, `/proc/vcap316` ([docs](docs/vcap316-68.md)) | all but the chip header, `vcap_plat.c`, host0 |
| `hdal/kdrv_videoenc/h26xenc.ko` | [`open_h26xenc`](h26xenc/) | H.264 / H.265 encoder ([docs](docs/h26x-enc68.md)) | `kdrv_venc` but the chip header and TMNR |
| `hdal/kdrv_videojpeg/kdrv_jpg.ko` | [`open_kdrv_jpg`](kdrv_jpg/) | FTMCP100 JPEG encode and decode ([docs](docs/jpeg68.md)) | the IJG decoder |
| `hdal/nvt_vencrc/nvt_vencrc.ko` | [`open_nvt_vencrc`](nvt_vencrc/) | H.26x rate control | all |
| `hdal/kflow_videoenc/kflow_videoenc.ko` | [`open_kflow_videoenc`](kflow_videoenc/) | encode em entities, `/dev/videoenc` | all |
| `hdal/kdrv_videodec/h26xdec.ko` | [`open_h26xdec`](h26xdec/) | H.264 / H.265 decoder ([docs](docs/h26xdec.md)) | all but the lists, reduced copies, H.265 FIFO flow |
| `hdal/kflow_videodec/kflow_videodec.ko` | [`open_kflow_videodec`](kflow_videodec/) | decode em entities, `/dev/vdodec_ioctl` | the flow; NA51068's properties and JPEG backend |
| `hdal/kdrv_videoout/lcd_codec/lcd_codec.ko` | [`open_lcd_codec`](lcd_codec/) | display output registry | all |
| `hdal/kdrv_videoout/tve100/nvt_tve100.ko` | [`open_nvt_tve100`](nvt_tve100/) | TV encoder / video DACs, `/dev/tve100` | all |
| `hdal/kdrv_videoout/hdmi/nvt_hdmi20.ko` | [`open_nvt_hdmi20`](nvt_hdmi20/) | HDMI transmitter, `/dev/hdmi20` | all but the parameters |
| `hdal/kdrv_videoout/lcd310/flcd300-common.ko` | [`open_flcd300-common`](flcd300-common/) | LCD310 (with NA51103's `flcd300-drv`) | all |
| `hdal/kflow_videoout/lcd310/flcd300-pip.ko` | [`open_flcd300-pip`](flcd300-pip/) | `/dev/hdal_lcd300_0`, `/dev/fb0..2` from SET_MP_INIT | all but the NA51068 parameters |
| `hdal/kdrv_videoout/lcd210/flcd200-common.ko` | [`open_flcd200-common`](flcd200-common/) | LCD210 framebuffers | all |
| `hdal/kflow_videoout/lcd210/flcd200-pip.ko` | [`open_flcd200-pip`](flcd200-pip/) | LCD210, `/dev/hdal_lcd200_0` (with `flcd200-drv`) | all |
| `hdal/kdrv_audioio/nvt_audio.ko` | [`open_nvt_audio`](nvt_audio/) | FTSSP010 / FTDMAC020 audio engine, `/dev/nvt_audev`, `/dev/gm_audev` ([docs](docs/audio68.md)) | — |
| `hdal/kflow_audioio/kflow_audio.ko` | [`open_kflow_audio`](kflow_audio/) | audio em entities | job layout helpers |
| (none: codec modules register with `gm_codec_register()`, none ships) | [`open_audcodec68`](audcodec68/) (ours) | AAC-LC, G.711 for the audio flow | NA51103's codec glue, drivers/common/audcodec |
| `hdal/kdrv_videoprocess/vpe321/vpe321_drv.ko` | [`open_vpe321_drv`](vpe321_drv/) | VPE321 scaler ([docs](docs/vpe321.md)) | — |
| `hdal/kflow_videoprocess/vpe/kflow_vpe.ko` | [`open_kflow_vpe`](kflow_vpe/) | VPE em entity, `/dev/kflow_vpe` | — |
| `hdal/kdrv_videoprocess/dei321/dei321_drv.ko` | [`open_dei321_drv`](dei321_drv/) | DEI321 ([docs](docs/dei321.md)) | — |
| `hdal/kflow_videoprocess/di/kflow_di.ko` | [`open_kflow_di`](kflow_di/) | DI em entity, `/dev/kflow_di` | — |
| (none) | [`open_dei_motion`](dei_motion/) | the DEI321's TMNR as a motion detector on progressive pictures, `/dev/dei_motion` (a recorder's detection gate) | the ABI and the engine's use |
| `hdal/kdrv_videoosg/kdrv_osg.ko` | [`open_kdrv_osg`](kdrv_osg/) | OSG | kdrv_osg logic |
| `hdal/kflow_videoosg/kflow_osg.ko` | [`open_kflow_osg`](kflow_osg/) | OSG em entity (NA51068 ioctl layer) | kflow_osg core |
| `extdrv/gm2d.ko` | [`open_gm2d`](gm2d/) | GM2D + SSCA, `/dev/gm2d` ([docs](docs/gm2d.md)) | — |
| (none: the SDK's `vendor/ai` `kdrv_ai.ko`, which no board ships) | [`open_kdrv_ai`](kdrv_ai/) | CNN, NUE, NUE2 link lists, `/dev/nvt_ai_module0` | all but the register table |

Not replaced: `kflow_cpu.ko` (it imports
`kdrv_ai_drv_get_net_supported_num` from `kdrv_ai`, which no board ships;
`open_kdrv_ai` exports it, but kflow_cpu has not been tried on it), `mt7601Usta.ko` (mainline `mt7601u`, in OpenIPC's config),
`rtc-na51068.ko` (built into the OpenIPC kernel), and the older builds
`ms1`, `gs1`, `vpdw`, `h26xenc11`, `kflow_videodec11`, `flcd300-pip1`,
`flcd200-pip1111111` that no board loads (see the survey).

The load order is `vg_boot.sh`'s, file names prefixed with `open_`:
kwrap, nvt_dmasys, nvtmem, log, ms, em, (display, capture, video process,
audio, codecs, OSG), at24c, rtc_BM, mtprealloc7601Usta, gm2d, gs,
usr_proc, vpd, ddr_arb, kdrv_irdet; fvideo before capture, es8310 on NBD.

### AHB88N04R-LM's older builds

AHB88N04R-LM (NT98321, older SDK build) ships older builds of the display,
capture and audio modules than the other three boards: vcap316_common
0.2.11 and vcap316_host0 0.2.3 (ioctl structures of version 0x202, which
open_vcap316_common serves beside 0.2.12's 0x203), lcd_codec, nvt_tve100
1.00.08, nvt_hdmi20 1.1.14, flcd300-common 1.1.17, flcd300-pip 2.1.19
(same command numbers as 2.1.24, checked), flcd200-common 1.0.12,
flcd200-pip 2.0.31, nvt_audio 1.00.09, kflow_audio 1.00.04. The open
modules follow the newer builds; for AHB88N04R-LM they have run only in
QEMU, with its vg_boot.sh parameters on the AHB80N04R-MH tree. Its own
tree is in its loader partition, packed (BCL1 LZ at flash 0xE7B4): 128 MiB
of DDR, Linux 0x5000000. The dump's HWID belongs to another device: CPU
type 31 (production model 0x11a, 10 video channels), which the board's
Sofia rejects ("System CPU type[16] or [18] is not maching saved CPU
type[31]"), so it sets up no analog channel. On an emulated image with
the HWID edited for the board (CPU type 16, model 0x10B, 4 video / 4 audio
channels; qemu-bench docs/novatek.md) its stock Sofia runs on the open
modules through the board's loader and U-Boot with live view.

### NBD80N32RA-KL's builds

The NBD80N32RA-KL (NT98323 NVR) ships the AHB80N16T-LM-V2's builds of
every module but three: `vpd.ko` (also v2.67, a later build of Feb 2022
with the clear-window and indirect-display threads), `at24c.ko` and
`es8310.ko` (NBD only). Its Sofia decodes its IP cameras' H.264 into
720x576 backgrounds with 691200-byte buffers, the H.265 size; that is
why open_kflow_videodec checks no H.264 MB info (kflow_videodec/README).
Its stock Sofia runs on the open modules through the board's loader and
U-Boot (flash env: `xmuart=0` and the boot command only; `XmAuto` stays
U-Boot's default, so `dvrHelper` starts Sofia and the watchdog is armed)
with live view of an IP camera on channel 0 (qemu-bench docs/novatek.md).
