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
  registers, the DDR arbiter's commands → registers, the `/dev/vpd`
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
- Not testable in QEMU: the video-input chips, the RTC and ES8310 (absent,
  so `open_rtc_BM`/`open_es8310` refuse to load there, by design), TSE's
  data path, and the DDR arbiter's priority register read-back (qemu-bench
  maps a generic DDR-controller model there).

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

Not replaced: `kflow_cpu.ko` (needs `kdrv_ai`, which no board ships: it
cannot load), `mt7601Usta.ko` (mainline `mt7601u`, in OpenIPC's config),
`rtc-na51068.ko` (built into the OpenIPC kernel), and the older builds
`ms1`, `gs1`, `vpdw`, `h26xenc11`, `kflow_videodec11`, `flcd300-pip1`,
`flcd200-pip1111111` that no board loads (see the survey).

The load order is `vg_boot.sh`'s, file names prefixed with `open_`:
kwrap, nvt_dmasys, nvtmem, log, ms, em, (display, capture, video process,
audio, codecs, OSG), at24c, rtc_BM, mtprealloc7601Usta, gm2d, gs,
usr_proc, vpd, ddr_arb, kdrv_irdet; fvideo before capture, es8310 on NBD.
