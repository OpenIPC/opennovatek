# NA51068 vendor kernel modules: survey

The closed modules Xiongmai ships on its NA51068 (NT98321/NT98323) DVR/NVR
boards, what each does, and how it maps onto the NA51103 open modules
(`drivers/na51103`). Written from the boards' module packages, their
`vg_boot.sh`, the board device trees, the App (`Sofia`), the NT9832x SDK
v1.02.024 GPL headers and the module binaries themselves.

## Boards and chips

| Board | Chip | How it shows | DDR | CPU | Firmware |
|---|---|---|---|---|---|
| AHB80N04R-MH | NT98321 | tree `/nvt_info/BIN_NAME = "FW98321A"` | 256 MiB (`dram` 0x10000000; Linux 0x65C9000, media 0x9A37000) | 1.2 GHz (`clock-frequency` 0x47868C00) | V4.03.R11 2023-09-18 |
| AHB80N16T-LM-V2 | NT98323 | `FW98323A` | 512 MiB (media 0x19A37000) | 1.4 GHz (0x53724E00) | 2021-11-05 |
| NBD80N32RA-KL | NT98323 | `FW98323A` | 512 MiB | 1.4 GHz | 2022-02-11 |
| AHB88N04R-LM | NT98321 | `FW98321A`: its tree is BCL1 LZ (algorithm 9) in the loader partition at flash 0xE7B4 (no `fdt` partition in the 8 MiB layout); `osmem=0x4600000`; older SDK build of every module | 128 MiB (`dram` 0x8000000; Linux 0x5000000, media 0x3000000) | 1.2 GHz | 2021-12-02 |

The App knows "NVT98321" / "NVT98323" (`CPU CHIP TYPE IS ...` in its
`Fvideo` code) but decides from its own product tables, not from a kernel
module: no module has a chip-type query. Xiongmai builds the board drivers
per chip instead (two `fvideo.ko`, two `rtc_BM.ko` builds); the open ones
read `BIN_NAME` from the tree. NT98321 and NT98323 boards use the same
kernel (OpenIPC's `nt98321.generic.config` and `nt98323.generic.config` are
identical) and the same HDAL module builds.

All four load their modules from `/usr/lib/modules.tar.lzma` through
`/usr/etc/loadmod` → `vg_boot.sh`. Module vermagic `4.9.118 SMP mod_unload ARMv7`.

## Inventory

94 distinct files (by content) across the four boards, 55 module names.
The AHB88N04R-LM package is an older SDK build of most HDAL modules (it
uses the kernel's `fmem_*` directly where the later ones go through kwrap's
`vos_*`; vpd v1.14 vs v2.67, h26xenc 0.2.71 vs 0.2.77 ...): the user ABI
differs only where noted. The others share one build per module except
where a board needs its own (at24c, fvideo, rtc_BM, h26xdec/h26xenc minor versions).

Loaded: L = in `vg_boot.sh` of AHB80N04R-MH (A04), AHB80N16T-LM-V2 (A16),
AHB88N04R-LM (A88), NBD80N32RA-KL (N32). Verdicts against NA51103's open
modules: **same** (same ABI, NA51103 code as is), **shim** (same IP, NA51103
code + NA51068 layer), **new**, **none** (not replaced, reason given).

### Core and framework (this branch)

| Vendor module | L | Role | Exports | Device / proc / params | NA51103 | Verdict | Open module |
|---|---|---|---|---|---|---|---|
| `vos/kwrap/kwrap.ko` 1.00.005 | all | VOS wrapper | 84 (`vos_mem_*_from_cma` instead of NA51103's `vos_mem_alloc_cma`/`_contiguous`, no tasklets) | `/dev/nvt_vos` (same ioctls), `/proc/nvt_vos`, `max_*_count`, `rtos_*_debug_level` | `kwrap` | shim: NA51103 code, NA51068 memory names | `kwrap/` |
| `hdal/comm/nvt_dmasys` 1.0.4 | all | DMA memcpy/memset | `nvtmem_dma_memcpy/memset` | `/dev/dma_util` (same ioctls) | `nvt_dmasys` (HWCOPY) | shim: same ABI, FTDMAC030 engine, DDR map from the tree | `nvt_dmasys/` |
| `hdal/comm/nvtmem` 0.0.5 | all | HDAL memory library (in the kernel on NA51103) | 8 `nvtmem_*` | `/dev/nvtmem0` (`NVTMEM_*`, magic 'M'; Sofia: `GET_DTS_HDAL_BASE`), mmap, `/proc/nvtmem/{dram_map,version}` | — | new | `nvtmem/` |
| `hdal/comm/util/log` v2.7 | all | printm, vg info | 61 (= NA51103) | `/dev/log_vg`, `/proc/videograph`, `/proc/hdal`; `log_ksize crash_notify mode feature` | `log` | same | `log/` |
| `hdal/comm/ddr_arb` v1.1 | all | DDR arbiter ("MAU") | 14 (`arb_*`, `dma_*`, `mau_ch_mon_*`) | `/proc/nvt_drv_sys/{dram_info,dram_heavyload,dram_protect}`, `/dev/nvt_ddr_arb0`; `w pri/dynamic_pri/grant <ch> <v>` | `ddr_arb` (other registers and commands) | new (same IP family, different ABI) | `ddr_arb/` |
| `hdal/comm/irdet/kdrv_irdet` 1.0.2 | all | IR receiver | — | `/dev/nvt_irdet0` ('M' 1..16), `/proc/irdet/{cmd,help}` (Sofia: `w ch 8`), `irdet_debug_level`; `irdet@fe540000` | — | new | `kdrv_irdet/` |
| `hdal/comm/busmon/nvt_busmon` | — | bus monitor debug | — | `/dev/nvt_busmon0`, `/proc/busmon/cmd`; `busmon@fe000000` | — | new (reduced) | `nvt_busmon/` |
| `hdal/comm/tse/nvt_tse` 1.00.000 | — | TS demux engine | 7 `tse_*` | `/dev/nvt_drv_tse0`, `/proc/nvt_tse/cmd`; `tse@fe6e0000` | — | new | `nvt_tse/` |
| `hdal/comm/drvdump` | — | empty hook | — | `/proc/nvt_info/drvdump/info` | — | new | `drvdump/` |
| `hdal/comm/fdt/kdrv_fdt` | — | libfdt as a module | 49 `fdt_*` | — | — | new (libfdt, dual BSD/GPL) | `kdrv_fdt/` |
| `vos/dummy`, `hdal/dummy`, `hdal/comm/dummy` `drvdummy.ko` | — | SDK template, does nothing | — | — | — | new, one module for all three | `drvdummy/` |
| `hdal/kflow_cpu/kflow_cpu` | — | AI CPU flow | 10 `kflow_*` | — | — | **none**: imports `kdrv_ai_drv_get_net_supported_num` from `kdrv_ai`, which no board ships, so it cannot load | — |
| `hdal/kflow_common/ms` v2.33 | all | caches, pools | 46 (subset of NA51103's 51) | `/dev/ms`: `USR_MS_ALLOC/FREE_BUFFER` 0xC0404D01/02 with a 64-byte struct (NA51103 0xC0604D01/02, 96); `max_channels` | `ms` | shim | `ms/` |
| `hdal/kflow_common/em` v2.21 | all | entity manager | 47 | `/dev/em` (same), `/proc/videograph/em/*`; `max_vch max_channels latency_debug` | `em` | same | `em/` |
| `hdal/kflow_common/gs` v2.45 | all | graph service | 42 (`sch_adjust_timestamp` not provided) | `/dev/gs`: `GS_IOC_GET_LEFT_FRAMES` 0xC0104701, 16 bytes (NA51103 24); `max_channels preset_frame_* def_* dbg_*` | `gs` | shim | `gs/` |
| `hdal/kflow_common/usr/usr_proc` v2.13 | all | user triggers into em | 17 | `/dev/usr_proc` (no ioctls) | `usr_proc` | same | `usr_proc/` |
| `hdal/kflow_common/vpd` v2.67 | all | `/dev/vpd` | 18 | `/dev/vpd`: 26 numbers differ from NA51103, 4 NA51068-only, 6 same number with another layout; `quiet max_channels ...` | `vpd` | shim: conversion front, shared core | `vpd/` |
| `extdrv/fvideo.ko` (2 builds; `modules/fvideo.ko` is a copy) | A04 A16 A88 | NVP61xx clocks, reset, I2C | — | `/dev/fvideodev` (ioctls 0..6 = NA51103 XmVideo); NT98321: I2C1, 0x30/0x31; NT98323: I2C0, 0x30-0x33 | `XmVideo` | shim: shared decoding, FTIIC010 transport | `fvideo/` |
| `extdrv/at24c.ko` (2 builds) | all | AT24C08 at 0x50, I2C2 | — | `/dev/at24c16` (XmE2prom's old-type commands 7..13) | `XmE2prom` | shim | `at24c/` |
| `extdrv/rtc_BM.ko` (2 builds) | all | BM8563 / RSM4337 | — | `/dev/rtc_BM8563` (misc, `RTC_RD/SET_TIME`, raw 7/8); bus 0 (NT98321) / 1 (NT98323) | `XmRtc` (rtc class) | shim: shared register coding, misc front | `rtc_BM/` |
| `extdrv/es8310.ko` | N32 | ES8310 codec on GPIO-I2C | — | `/dev/ES8310dev` (0xC0044800/0x40044801/0x4802) | `XmEs8310` | shim: shared sequence | `es8310/` |
| `extdrv/mtprealloc7601Usta.ko` | A04 A16 N32 | buffers for the MT7601U driver | `RTMPQMemAddr` | — | `mtprealloc` | same | `mtprealloc7601Usta/` |
| `extdrv/mt7601Usta.ko` | A04 A16 N32 | MT7601U Wi-Fi | — | `mac` | — | **none**: mainline `mt7601u` (`CONFIG_MT7601U=m` in OpenIPC's 4.9 config, `mt7601u.bin` in the image) | — |
| `extdrv/rtc-na51068.ko` | A88 | the SoC RTC | — | — | — | **none**: in the OpenIPC kernel (`CONFIG_RTC_DRV_NA51068=y`) | — |

### Hardware groups (planned)

| Vendor module | L | NA51103 | Verdict (first estimate; identifier overlap with the NA51103 binary) |
|---|---|---|---|
| `vcap316_common`, `vcap316_host0` | all | `vcap316` | same IP, 64/67 exports (0.96 / 0.92) |
| `h26xenc` 0.2.77 | all | `kdrv_venc` | same exports; older encoder generation (0.58): shim or new |
| `kdrv_jpg` 1.00.022 | all | `kdrv_jpg` | different driver, also does JPEG decode (0.15): new |
| `nvt_vencrc` 0.1.51 | all | `nvt_vencrc` | same (0.90) |
| `kflow_videoenc` | all | `kflow_videoenc` | same (0.82) |
| `h26xdec` | all | `h26xdec` | same IP, other params (0.74) |
| `kflow_videodec` | all | `kflow_videodec` | same (0.91) |
| `vpe321_drv` | all | `kdrv_vpe` | different IP: new (0.06) |
| `kflow_vpe` | all | `kflow_vpe` | partly (0.39) |
| `dei321_drv`, `kflow_di` | A04 A16 N32 | `kdrv_dei`, `kflow_dei` | different IP and ABI (`/dev/kflow_di`): new |
| `kdrv_osg`, `kflow_osg` | all | same names | same (0.85) / older ABI (0.32) |
| `gm2d` (`/dev/gm2d`, `/proc/ssca`) | A04 A16 N32 | `kdrv_ssca`, `kflow_gfx` | new (0.09) |
| `lcd_codec`, `nvt_tve100`, `nvt_hdmi20` | all | same names | same IP, fewer exports, other params (0.69-0.72) |
| `flcd300-common`, `flcd300-pip` | all | `flcd300-common/-drv/-pip` | same LCD310, no `-drv` split; older pip ABI (0.77 / 0.56) |
| `flcd200-common`, `flcd200-pip` | all | same | same LCD210 (0.92 / 0.62) |
| `nvt_audio` (`/dev/nvt_audev`, `/dev/ssp`), `kflow_audio` | all | same names | different (SSP + DSP path): new (0.06 / 0.10) |

Plan for these: SP/na51068-plan.md (handed to the lead, not in the repo).

### The `*1` / `*11` modules

Only the AHB80N04R-MH package has them, and no script loads them:
`ms1.ko`, `gs1.ko`, `vpdw.ko` (v1.14), `h26xenc11.ko` (0.2.57),
`kflow_videodec11.ko` (0x01000600), `flcd300-pip1.ko` (2.1.5),
`flcd200-pip1111111.ko` (2.0.23). Each is an older version of the module
next to it (lower version string, smaller or different export set, e.g.
`ms1` has `ms_user_alloc_buf` and unit-test symbols, `gs1` lacks
`preset_frame_*`), left in the tarball by Xiongmai's packaging. They are
not replaced.

## Kernel interfaces the modules need

Every kernel symbol the vendor modules import is in the OpenIPC 4.9 kernel
(`fmem_*`, `nvt_pinmux_*`, `pad_set_drivingsink`, `get_nvt_jiffies*`,
`ftiic010_set_clock_speed`, `ftdmac030_chan_filter`, ...) except
`kdrv_ai_drv_get_net_supported_num` (kflow_cpu, above). NA51068 has no
`nvt_drv_sys.ko`, `kdrv_hwcopy.ko`, `kdrv_jpgdec.ko`, `kdrv_ssca/age.ko`,
`kflow_gfx.ko` or AI modules: the timers and nvt jiffies are in the kernel,
DMA is the FTDMAC030, 2D is GM2D.

The board trees declare no CMA area, so `fmem_alloc_from_cma()` (and
`vos_mem_alloc_from_cma()`) fail on these boards with the vendor modules as
with the open ones; the HDAL memory is the trees' `hdal-memory/media` area.
