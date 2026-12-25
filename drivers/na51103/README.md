# NA51103 (NT98331, NT98332): open kernel modules

Open-source replacements for the closed kernel modules that Xiongmai ships on
its NA51103 DVR/NVR boards, written for Linux 5.10 (the NS02501 SDK kernel
that OpenIPC uses for NA51103 in AArch32). The vendor modules are built for
Xiongmai's 4.19.148 kernel and cannot load on 5.10; these take their place
and keep the interfaces that the vendor's user space (`Sofia`/`App`,
`libXmDvr.so`, the HDAL libraries) and the remaining modules use: device
names, ioctl numbers and structures, `/proc` files, module parameters and
exported symbols.

Reference boards:

| Board | SoC | Role |
|---|---|---|
| AHB80N04R-MH-V3 | NT98331 | 4/8-channel AHD DVR (video capture, PoE PSE) |
| YK_HZXM_NBD80N32RA-KL-V3 | NT98332 | 32-channel NVR (no capture) |

## How these were written

Clean-room: each module's behaviour was worked out from the vendor binary
(register offsets, bit meanings, sequences, the user-space ABI) and written
down; the code here is written from that description against the 5.10 kernel
APIs. No decompiled vendor code is copied. Structure layouts and ioctl
numbers come from the vendor's user space and from the GPL headers of the
Novatek HDAL SDK, since they are the ABI that has to be kept.

Register maps and chip sequences are in [docs/](docs/): [pinmux and GPIO](docs/pinmux-gpio.md)
(TOP pin-select registers, pad table, XM GPIO naming), [em and ms](docs/em-ms.md) (entity
manager and memory service: entities, jobs, properties, object caches), [board peripherals](docs/board-peripherals.md)
(BM8563/RSM4337 RTC, ES8310, DS18B20, AT24C08 and XM's licence block,
LT8619C + NVP6201, IP808AR/TME7628R PSE), [HDAL core](docs/hdal-core.md) (timer
block, DDR arbiter priorities, hwcopy engine), [H.26x encoder](docs/h26x-enc.md)
(register map, link lists, report, picture sequence), [JPEG codec](docs/jpeg.md)
(register map, tables, start/finish), [VPE](docs/vpe.md), [DEI](docs/dei.md),
[OSG](docs/osg.md) and [2D engines](docs/gfx2d.md) (SSCA, AGE, `/dev/kflow_gfx`): registers,
link lists, job flows, ioctls, [LCD310 and HDMI](docs/videoout-lcd310-hdmi.md)
(display controller, HDMI transmitter and PHY, codec ids), [LCD210 and TVE100](docs/videoout-lcd210-tve.md)
(CVBS/VGA path, video DACs), [audio](docs/audio.md) (DAI I2S/TDM engines, em
audio entities), [video input chips](docs/xmvideo.md) (`/dev/fvideodev`),
[AI engines (the ABI layer; engines not implemented)](docs/ai.md).
The capture block has its own pair: [VCAP316 hardware](docs/vcap316-hw.md)
(registers, LLI commands, interrupt, bring-up) and
[vcap316 software interface](docs/vcap316-sw.md) (exports, em entity,
ioctls, `/proc`).

## Building

    make KERNELDIR=/path/to/linux-5.10 CROSS_COMPILE=arm-openipc-linux-musleabihf-
    make test     # host unit tests
    make tools    # static exercisers for the character devices
    make selftest # the test modules under tests/ (SELFTESTS), for the qemu smoke test

    make KERNELDIR=/path/to/linux-5.10-arm64 CROSS_COMPILE=aarch64-openipc-linux-musl-

`KERNELDIR` is a built 5.10 tree for NA51103: OpenIPC/linux `novatek-na51103`
in AArch32 (`na51103_evb_defconfig_nor_release`, the AHB80N04R-MH-V3 and
NBD80N32RA-KL-V3) or AArch64 (`na51103_a64_evb_defconfig_nor_release`, the
NBD80N36RA-KL-V3, whose stock kernel, modules and App are 64-bit); `ARCH`
follows `CROSS_COMPILE`. Every module is built in one pass (see `Kbuild`),
so the symbols they export to each other resolve.

**Both widths.** The vendor's AArch64 modules are the same source built LP64,
so every user structure that carries a pointer, long or size_t is laid out
differently there, and the ioctl numbers that encode its size change with it.
The headers use pointers / `unsigned long` / `uintptr_t` where the vendor
does and fixed-width types elsewhere; `include/nvt_abi.h` pins each
structure's size, offsets and numbers for both widths (`NVT_ABI_SIZE(type,
s32, s64)`), checked by the kernel the module is built for and, as AArch64,
by the host tests (an x86-64 host lays them out like AArch64). On the
AArch64 kernel every device also answers 32-bit callers (an ARMv7 HDAL
library or App) through `compat_ioctl` with the AArch32 numbers and layouts
(`include/nvt_compat.h`: compat_ptr_ioctl where the layouts agree, a
translating handler where they differ). The kernel needs `CONFIG_FB` (the
HDAL opens /dev/fb0 of open_flcd300-pip) and, for vpd's compat layer,
`CONFIG_SET_FS` without `CONFIG_ARM64_PAN`. Without the kernel's OTP driver
(the SDK ships its core for AArch32 only) the display drivers use default
trims (`include/nvt_efuse.h`).

Notes from building the AArch32 tree:

- GCC 13 (OpenIPC's `arm-openipc-linux-musleabihf` toolchain) builds it;
  GCC 15 does not (5.10's enums grow past `long`).
- The SDK's `nvtversion.h` rule uses `echo -e`, which `/bin/sh` (dash)
  writes literally; generate it with `printf`. Its AHCI driver trips a
  `BUILD_BUG_ON` with GCC 13 and was left out of the test builds.
- With GCC plugin support detected, `GCC_PLUGINS` has to be turned off or
  the plugin build fails.
- The SDK's Makefiles write symlinks into the source tree even with `O=`:
  build in a copy.
- Xiongmai's App needs `INITIAL_JIFFIES` 0 (`include/linux/jiffies.h`),
  as their 4.19 kernel has it (jiffies reads 1494 at 14.9 s uptime there,
  4294937448 at 1.5 s on a stock 5.10). The App's millisecond clock is
  `times() * 10` in 32 bits; with the stock -300 s offset that wraps 300 s
  after boot, and for the 41 s before it uClibc returns -1 from `times()`
  (the raw value is in the errno range), so the clock jumps from
  0xFFFFFFF6 to 0 and the App reboots ("CTimerManager::Check() MSCount
  Overflowed", "CTime::getCurrentMicroSecond OverFlow!"). OpenIPC/linux's
  `novatek-na51103` and `novatek-nt9832x` branches have it (e6f1731,
  2296a13); a stock-SDK kernel needs the same change.

The modules build without warnings against the config OpenIPC's NA51103
kernel uses (`FORCE_MAX_ZONEORDER=10`, which nvtmem needs for the boards'
2 MiB-aligned memory split; the SDK's `na51103_evb_defconfig_release` has 11).

## Testing

- `make test`: host unit tests of the hardware-independent parts (string
  and pin parsing, GPIO-I2C bit sequences, BM8563/RSM4337 date encoding,
  DS18B20 CRC and conversion, ES8310/LT8619C sequences, AT24 paging, PSE
  `/proc/pseinfo` format against `libXmDvr`'s own `sscanf` format,
  `sscanf_s`, flag waits, perf lists, `dram_info` commands, the printm
  ring, hwcopy register programming against a fake register file, usr_proc's
  em job layout, em's property lists and names, fd slots, user-job
  building and results, ms object caches, LCD310/LCD210 timings and
  plane registers, HDMI EDID parsing and PHY sequences, TVE100 DAC fields,
  DAI register values and audio job filling, fvideodev command decoding).
- `tests/qemu-boot.sh QEMU ZIMAGE DTB ROOTDIR [LOG]` boots qemu-bench's
  `nt98331` (AArch32) on an initramfs of ROOTDIR plus this tree's modules,
  tools and selftests, runs `tests/qemu-smoke.sh` and, through
  `tests/qemu-shots.py`, checks the screens the guest announces
  (`=== shot NAME`): `cvbs`, LCD210 through the TV encoder (qemu-bench's
  `lcd210` console), must show `flcd200_selftest`'s video bars at NTSC
  (and `flcd200 bars`' GUI bars over them on a kernel with
  framebuffers: the nt98331 / nt98332 kernels have CONFIG_FB since
  firmware #3068, and the smoke test then sets LCD310 up through
  `lcd300mp` and runs `flcd300_selftest`); `cvbswb`, the same
  console, `wb_selftest`'s HD -> CVBS mirror (LCD310's write-back of its
  desktop shown by LCD210: four colour stripes); `cvbsiq` (LCD210's
  brightness over the GUI bars), `cvbscursor` and `hdcursor` (the two
  controllers' hardware cursors). A line `=== qom PATH PROP VALUE` the
  guest prints is run as HMP `qom-set` on the model: `hdmi_selftest`
  plugs HDMI monitors in, swaps and pulls them out this way, and the
  smoke test the CVBS TV for `open_nvt_tve100`'s plug detection. The guest cannot
  power off: QEMU is stopped once `SMOKE-RC=` is out. `QEXTRA` adds QEMU
  options (`-global nvt-h26xdec.hevc-16x2=on` for the H.265 decoder
  test).
- `tests/qemu-smoke.sh` on the target: in qemu-bench's `nt98331` machine
  (`-M nt98331,aarch32=on -m 1G -kernel zImage -dtb <board tree> -initrd
  <cpio of the stock AHB80N04R-MH-V3 rootfs plus the modules>`), all the
  modules load in the vendor scripts' order and unload without a warning;
  `/dev/nvt_vos` (semaphores, flags, perf), `/dev/log_vg`, `/proc/videograph`,
  `/proc/hdal`, `/proc/nvt_drv_sys/dram_info` (`w dy_pri 5 1 0` from
  `Load_NT98331`) and `/dev/dma_util` (memset and memcpy through the hwcopy
  model) work, and the stock firmware's own `XmGpio` and `XmDemux` tools
  run against `open_XmGpio` and `open_XmDemux`. With `em_selftest.ko`
  (`make selftest`), two test entities run em's job flows: trigger jobs
  through usr_proc (synchronous and with a callback), and gs-style jobs
  with parameters, pre/postprocess hooks, buffer reservation,
  notifications and stop.
  The video process, OSG and 2D modules load with the vendor parameters;
  qemu-bench's `nvt-engine` models run their link lists and raise the
  done interrupts, so `vpe_selftest.ko`, `osg_selftest.ko`,
  `dei_selftest.ko` and the `vpe_ioctl`, `osg_test`, `dei_ioctl` and
  `gfx_test` tools exercise the ioctls and the job paths end to end; the
  VPE model also scales and fills, and its output pixels are checked.
  The OSG model draws masks and the SSCA model scales, which
  `osg_selftest.ko` and `gfx_test pixels` check; the DEI model
  deinterlaces (weave, motion-adaptive, bob, TMNR), which
  `dei_selftest.ko pixels=1` checks, and the capture model crops, masks,
  scales and runs motion detection on its moving test object, which
  `vcap_selftest.ko` checks. These need qemu-bench's
  NA51103 media-model fixes (qemu-bench branch `na51103-hdal-models`): with older
  builds the OSG list checks and AGE jobs (status read as busy) fail.
  The display, audio and video-input modules: `tools/flcd300`,
  `tools/flcd200`, `tools/kflow_audioio`, `tools/xm_video` exercise their
  devices; `flcd300_selftest.ko`, `flcd200_selftest.ko` and
  `au_selftest.ko` put frames and audio blocks through em to the display
  and audio entities (`flcd300_selftest` also reads plane 0's colour
  blocks back through the write-back, `au_selftest` the TX loopback);
  `wb_selftest.ko` checks LCD310's write-back and its mirror on LCD210;
  `hdmi_selftest.ko` the HDMI hotplug and EDID changes. qemu-bench models
  LCD310 and LCD210 (planes, colour blocks, cursors, frame interrupts), the
  HDMI transmitter with a monitor that comes and goes, the TV encoder /
  DACs with plug detection, and the DAIs; the video input chips are
  unmodelled windows, where only loading, the ioctls and the absence of
  hangs are checked.
- The stock modules above em/ms (vcap316, kflow_videoenc, ...) cannot be
  tried against open_em/open_ms: they are 4.19.148 builds and 5.10
  refuses them (version magic); the smoke test shows that, uncounted, for
  any under `vendor/`.
- The boards fit no EEPROM (their hardware ID is the crypto HWID in the
  SPI NOR): loadpublic loads XmE2prom anyway, and the smoke test expects
  it to refuse with -ENODEV, as on the boards.
- Not testable in QEMU yet: the chips on the GPIO-I2C buses (PSE,
  LT8619C, ES8310) and any GPIO output read-back. qemu-bench's GPIO model
  uses NA51089's register spacing (DIR at 0x20, SET 0x40, CLR 0x60), while
  NA51103 has 12 banks (DIR 0x30, SET 0x60, CLR 0x90), so a pin driven high
  reads back low there, through sysfs as through these drivers.

## Conventions

- One directory per vendor module, building `open_<VendorName>.ko` from a
  `Kbuild`: the vendor's `XmGpio.ko` becomes `open_XmGpio.ko`, `kwrap.ko`
  becomes `open_kwrap.ko`, so a load script changes only the file name.
- `MODULE_LICENSE("GPL")`, SPDX `GPL-2.0` headers, `-Werror`.
- Interfaces exported to other modules are declared in `include/` (our own
  headers): `include/xm/` for the Xiongmai board drivers, `include/kwrap/`
  and friends for the HDAL core.
- Each module directory has a `README.md`: what the vendor module does, its
  device node(s), ioctls with numbers and structures, module parameters,
  `/proc` entries, and what is not implemented.
- Hardware-independent logic (parsers, conversions, protocol state) lives in
  files that also build on the host; `tests/<name>_test.c` includes them.
- `tools/<name>.c` exercises a device's ioctls on the board or in QEMU.

## Modules

Each directory's README has the device nodes, ioctls (numbers and
structures), `/proc` files, parameters, exports and the deliberate differences
from the vendor module.

| Vendor module | Open module | What | Boards |
|---|---|---|---|
| `XmCommon.ko` | [`open_XmCommon.ko`](XmCommon/) | string, time and I2C-ioctl helpers for the XM drivers | both |
| `XmDemux.ko` | [`open_XmDemux.ko`](XmDemux/) | `/dev/xm_demux`: pin function, pull and drive requests | both |
| `XmGpio.ko` | [`open_XmGpio.ko`](XmGpio/) | `/dev/xm_gpio`: handle-based GPIO with owners | both |
| `XmGpioI2c.ko` | [`open_XmGpioI2c.ko`](XmGpioI2c/) | `/dev/xm_gpioi2c`: bit-banged I2C on XM GPIOs | both |
| `XmE2prom.ko` | [`open_XmE2prom.ko`](XmE2prom/) | `/dev/at24c16`: AT24C08 on GPIO-I2C (`libXMcrypto`'s licence block) | both |
| `XmRtc.ko` | [`open_XmRtc.ko`](XmRtc/) | BM8563 / RSM4337 RTC on a hardware I2C bus | (not loaded by stock scripts) |
| `XmDs18b20.ko` | [`open_XmDs18b20.ko`](XmDs18b20/) | `/dev/XmDs18b20`: 1-Wire temperature sensor | (not loaded by stock scripts) |
| `XmPse.ko` | [`open_XmPse.ko`](XmPse/) | `/dev/xm_pse`, `/proc/pseinfo`: IP808AR / TME7628R PoE PSE | AHB |
| `XmEs8310.ko` | [`open_XmEs8310.ko`](XmEs8310/) | `/dev/xm_es8310`: ES8310 codec start-up | NBD |
| `XmLT8612C.ko` | [`open_XmLT8612C.ko`](XmLT8612C/) | `/dev/xmlt8612c`: LT8619C HDMI receiver + NVP6201 | both |
| `XmVideo.ko` | [`open_XmVideo.ko`](XmVideo/) | `/dev/fvideodev`: video input chips' clocks, reset, I2C register access | both |
| (kernel, `init/main.c`) | [`open_XmInfo.ko`](XmInfo/) | `/proc/xm/xminfo` from U-Boot's `xm_bootargs`, which the stock rcS mounts by | both |
| (kernel, `nvt_ir` / `xm_ir`) | [`open_XmIr.ko`](XmIr/) | the IR remote receiver (NEC) and its key device `/dev/Hi_IR` | both |
| `mtprealloc.ko` | [`open_mtprealloc.ko`](mtprealloc/) | `RTMPQMemAddr`: buffers for the MT7601U Wi-Fi driver | both |
| `vos/kwrap/kwrap.ko` | [`open_kwrap.ko`](kwrap/) | VOS kernel wrapper (90 exports), `/dev/nvt_vos` | both |
| `hdal/comm/drv_sys/nvt_drv_sys.ko` | [`open_nvt_drv_sys.ko`](nvt_drv_sys/) | hardware timers, hwclock, nvt jiffies | both |
| `hdal/comm/ddr_arb/ddr_arb.ko` | [`open_ddr_arb.ko`](ddr_arb/) | `/proc/nvt_drv_sys/dram_info`: DDR arbiter priorities | both |
| `hdal/comm/hwcopy/kdrv_hwcopy.ko` | [`open_kdrv_hwcopy.ko`](kdrv_hwcopy/) | hwcopy DMA engine | both |
| `hdal/comm/nvt_dmasys/nvt_dmasys.ko` | [`open_nvt_dmasys.ko`](nvt_dmasys/) | `nvtmem_dma_memcpy/memset`, `/dev/dma_util` | both |
| `hdal/comm/util/log.ko` | [`open_log.ko`](log/) | `printm`/`damnit`, `/dev/log_vg`, `/proc/videograph`, `/proc/hdal` | both |
| `hdal/kflow_common/ms/ms.ko` | [`open_ms.ko`](ms/) | object caches and buffer pools (fixed, hybrid, variable-length) | both |
| `hdal/kflow_common/em/em.ko` | [`open_em.ko`](em/) | entity manager: entities, fds, jobs, properties | both |
| `hdal/kflow_common/gs/gs.ko` | [`open_gs.ko`](gs/) | graph service: graph versions, frame buffers, jobs to entities ([docs](docs/gs.md)) | both |
| `hdal/kflow_common/vpd/vpd.ko` | [`open_vpd.ko`](vpd/) | `/dev/vpd`: HDAL graphs, pools, user triggers, bitstream transfer ([docs](docs/vpd.md)) | both |
| `hdal/kflow_common/usr/usr_proc.ko` | [`open_usr_proc.ko`](usr_proc/) | user-trigger jobs into em (resolved at run time) | both |
| `hdal/kflow_videocapture/vcap316/vcap316_common.ko`, `vcap316_host0.ko` | [`open_vcap316_common.ko`, `open_vcap316_host0.ko`](vcap316/) | video capture: em entity `vcap0`, `/dev/vcap0`, LLI engine | AHB |
| `hdal/kdrv_videojpeg/kdrv_jpg.ko` | [`open_kdrv_jpg.ko`](kdrv_jpg/) | JPEG encoder (+ rate control), decoder (baseline 4:2:0 on the engine, the rest via kdrv_jpgdec) | both |
| `hdal/kdrv_videoenc/kdrv_venc.ko` | [`open_kdrv_venc.ko`](kdrv_venc/) | H.264/H.265 encoder (kdrv_videoenc API, rate control hooks) | both |
| `hdal/nvt_vencrc/nvt_vencrc.ko` | [`open_nvt_vencrc.ko`](nvt_vencrc/) | H.26x rate control (own algorithm), `/proc/vencrc` | both |
| `hdal/kflow_videoenc/kflow_videoenc.ko` | [`open_kflow_videoenc.ko`](kflow_videoenc/) | encode flow: em entities `h26xenc`, `mje`; `/dev/videoenc` | both |
| `hdal/kdrv_videodec/h26xdec.ko` | [`open_h26xdec.ko`](h26xdec/) | H.264 / H.265 Main decoder hardware, [registers](docs/h26xdec.md) | both |
| `hdal/kflow_videodec/kflow_videodec.ko` | [`open_kflow_videodec.ko`](kflow_videodec/) | decoder entity (em), `/dev/vdodec_ioctl` | both |
| `hdal/kdrv_videojpeg/decoder_lib/kdrv_jpgdec.ko` | [`open_kdrv_jpgdec.ko`](kdrv_jpgdec/) | JPEG software decoder for kdrv_jpg (NS02501 SDK port, IJG libjpeg) | both |
| `hdal/kdrv_videoprocess/vpe/kdrv_vpe.ko` | [`open_kdrv_vpe.ko`](kdrv_vpe/) | VPE scaler engine: link-list jobs for kflow_vpe | both |
| `hdal/kflow_videoprocess/vpe/kflow_vpe.ko` | [`open_kflow_vpe.ko`](kflow_vpe/) | em scaler entity (`TYPE_VPE`), `/dev/kflow_vpe` (`VPE_IOC_*`) | both |
| `hdal/kdrv_videoprocess/dei/kdrv_dei.ko` | [`open_kdrv_dei.ko`](kdrv_dei/) | DEI engine: deinterlace/TMNR link lists | AHB |
| `hdal/kflow_videoprocess/dei/kflow_dei.ko` | [`open_kflow_dei.ko`](kflow_dei/) | em entity `TYPE_DI`, `/dev/kflow_dei` (`DI_IOC_*`) | AHB |
| (none) | [`open_dei_motion.ko`](dei_motion/) | the DEI's TMNR as a motion detector on progressive pictures, `/dev/dei_motion` (an NVR's detection gate) | NBD |
| `hdal/kdrv_videoosg/kdrv_osg.ko` | [`open_kdrv_osg.ko`](kdrv_osg/) | OSG engine: graphics/mask/mosaic link lists | both |
| `hdal/kflow_videoosg/kflow_osg.ko` | [`open_kflow_osg.ko`](kflow_osg/) | em entity `TYPE_OSG`, `/dev/kflow_osg` windows and tables | both |
| `hdal/kdrv_gfx2d/ssca/kdrv_ssca.ko` | [`open_kdrv_ssca.ko`](kdrv_ssca/) | SSCA 2D scaler: stripes, link lists | both |
| `hdal/kdrv_gfx2d/age/kdrv_age.ko` | [`open_kdrv_age.ko`](kdrv_age/) | AGE 2D engine: copy/rotate/fill/blend jobs, formats and colour conversion | both |
| `hdal/kflow_gfx/kflow_gfx.ko` | [`open_kflow_gfx.ko`](kflow_gfx/) | `/dev/kflow_gfx`: `hd_gfx_*` ioctls into SSCA/AGE jobs | both |
| `hdal/kdrv_videoout/lcd_codec/lcd_codec.ko` | [`open_lcd_codec.ko`](lcd_codec/) | display-to-encoder registry (HDMI, VGA, CVBS codecs) | both |
| `hdal/kdrv_videoout/tve100/nvt_tve100.ko` | [`open_nvt_tve100.ko`](nvt_tve100/) | TV encoder + CVBS/VGA DACs, `/dev/tve100` | both |
| `hdal/kdrv_videoout/hdmi/nvt_hdmi20.ko` | [`open_nvt_hdmi20.ko`](nvt_hdmi20/) | HDMI transmitter: hotplug, EDID, PHY, InfoFrames, `/dev/hdmi20` | both |
| `hdal/kdrv_videoout/lcd310/flcd300-common.ko`, `flcd300-drv.ko` | [`open_flcd300-common.ko`](flcd300-common/), [`open_flcd300-drv.ko`](flcd300-drv/) | LCD310 timings, pixel clock, registers, frame interrupt | both |
| `hdal/kflow_videoout/lcd310/flcd300-pip.ko` | [`open_flcd300-pip.ko`](flcd300-pip/) | LCD310: `/dev/hdal_lcd300_0`, `/dev/fb0..2`, em `lcd0vg`, HDMI/VGA outputs | both |
| `hdal/kdrv_videoout/lcd210/flcd200-common.ko`, `flcd200-drv.ko` | [`open_flcd200-common.ko`](flcd200-common/), [`open_flcd200-drv.ko`](flcd200-drv/) | LCD210 (CVBS/VGA) framebuffers, registers, frame interrupt | both |
| `hdal/kflow_videoout/lcd210/flcd200-pip.ko` | [`open_flcd200-pip.ko`](flcd200-pip/) | LCD210: `/dev/hdal_lcd200_0`, em `lcd200vg`, CVBS/VGA outputs | both |
| `hdal/kdrv_audioio/nvt_audio.ko` | [`open_nvt_audio.ko`](nvt_audio/) | the five DAI (I2S/TDM, HDMI audio) record/playback engines, the TX loopback record, TX2 | both |
| `hdal/kflow_audioio/kflow_audio.ko` | [`open_kflow_audio.ko`](kflow_audio/) | em audio entities `acap`/`aout` (with loopback and TX2 devices), `/dev/kflow_audioio`, live sound with rate conversion | both |

`open_usr_proc` looks up em when it needs it and ms's caches at load:
load it after `open_ms` and `open_em`, as `Load_NT98331` does.
`Load_NT98331` loads `gs.ko`, `usr_proc.ko` and `vpd.ko` last, after every
entity driver; `open_gs` and `open_vpd` take the same place (the smoke test
loads them earlier, over em_selftest's test entities).

The encoders load as `Load_NT98331` orders them: `open_kdrv_jpg`,
`open_kdrv_venc`, `open_nvt_vencrc`, `open_kflow_videoenc`. qemu-bench's
`nt98331` machine models both engines, so `tests/venc_selftest`,
`tests/jpg_selftest` and `tests/venc_e2e` (usr_proc → em → kflow → kdrv)
run there; with x264/x265 in the qemu build the H.26x slices are coded
under the driver's parameter sets and slice headers (`tests/venc_psnr.py`
decodes the selftests' logged pictures against their source), without
them the slice data is a filler NAL.

`open_kdrv_ai` and `open_kflow_ai` replace `hdal/kdrv_ai/kdrv_ai.ko` and
`hdal/kflow_ai/kflow_ai.ko` (the NPU) as far as user space sees them, in
`Load_NT98331`'s order after the media drivers: the App opens and runs
its networks on the CNN, NUE and NUE2, and nvtnpu-models' `.nvtm`
networks run through `tools/nvtm_run`; see [docs/ai.md](docs/ai.md). `mt7601Usta.ko` (the MT7601U USB
Wi-Fi driver) is not replaced either: mainline's `mt7601u` driver serves the
same chip (`CONFIG_MT7601U` and its firmware), and `open_mtprealloc` only
exists for the vendor driver's preallocation.

The framebuffers (`/dev/fbN`) need `CONFIG_FB` in the kernel, which the
NA51103 config used for the tests does not have: without it the display
modules work through `/dev/hdal_lcd300_0`, `/dev/hdal_lcd200_0` and the em
entities only.
