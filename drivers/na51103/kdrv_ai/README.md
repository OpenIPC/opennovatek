# open_kdrv_ai (vendor `hdal/kdrv_ai/kdrv_ai.ko`, 01.04.2212210): device and version, no engines

The NA51103's neural-network engines' driver as far as user space sees it.
The engines themselves are **not implemented yet**: see
[docs/ai.md](../docs/ai.md).

Load order (`Load_NT98331`): after the media drivers, before
`open_kflow_ai`: `insmod open_kdrv_ai.ko`.

## What it does

- Binds the board's `ai@f0420000` node (`"nvt,kdrv_ai"`: NUE `0xF0420000`,
  NUE2 `0xF0430000`, CNN `0xF0400000`, SPI 72 / 73 / 75) and creates
  `/dev/nvt_ai_module0` (class `nvt_ai_module`), as the vendor.
- `AI_IOC_GET_VER` (`'M'` 35, `0xc0044d23`): copies the vendor's version
  string, `"01.04.2212210"`, into the caller's buffer (the argument is the
  buffer). libvendor_ai parses it as hex `major.minor` and wants major 1,
  minor 2 or more; without the node it read an uninitialised word
  (`kdrv version(0x20015)`) and refused to open any network.
- Every other `'M'` command drives the engines (open / trigger / wait done
  of a link list in the vendor's `nvt_ai_drv_ioctl`); the App's
  libvendor_ai does not issue them. They fail with `-EIO`, logged once
  each ("the AI engines are not implemented").
- `/proc/kdrv_ai/info`: version, the engines' windows and interrupts, and
  how often each command was called.

The device layout follows Novatek's GPL `kdrv_ai` (`ai_main.c`,
`ai_ioctl.c` of the NT9856x SDK, kdrv_ai 01.16); the version and the
command number are the AHB80N04R-MH-V3 module's.
