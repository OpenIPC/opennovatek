# open_kdrv_ai (vendor `hdal/kdrv_ai/kdrv_ai.ko`, 01.04.2212210): the CNN, NUE and NUE2 engines

The NA51103's neural-network engines' driver: it sets the three engines
up and runs link lists on them for `open_kflow_ai`, and answers the
version check libvendor_ai makes on `/dev/nvt_ai_module0`. The hardware,
the list format and what the networks look like: [docs/ai.md](../docs/ai.md).

Load order (`Load_NT98331`): after the media drivers, before
`open_kflow_ai`: `insmod open_kdrv_ai.ko` (`ai_net_supported_num=16`,
`timeout_ms=2000`: a list's default timeout).

## What it does

- Binds the board's `ai@f0420000` node (`"nvt,kdrv_ai"`: NUE
  `0xF0420000`, NUE2 `0xF0430000`, CNN `0xF0400000`, SPI 72 / 73 / 75)
  and creates `/dev/nvt_ai_module0` (class `nvt_ai_module`), as the vendor.
- Each engine: its clock from the tree (`f0400000.ai` ...) on `pll8`
  (600 MHz, as the vendor's `cnn_pt_set_clock_rate`), its SRAM out of
  shutdown (`nvt_disable_sram_shutdown`, ids 13 / 14 / 15), a reset, its
  interrupt (`kdrv_ai_eng.c`). The CNN also gets the shared SRAM: the
  clock mux `cnn_shared_sram` boots on `cnn_sram_cpu` and is moved to
  `cnn_sram_cnn`, as the vendor's `cnn_init` does (`cnn_pt_sram_switch`).
  Without that the CNN still finishes its lists, but its results are
  wrong and differ from run to run, so a CNN that cannot have it is not
  set up (the other engines are); unloaded, the mux goes back.
- Jobs (`include/kdrv_ai/kdrv_ai.h`): `kdrv_ai_submit()` queues a link
  list on an engine; the engine runs them in order, one at a time: the
  list's address (NA51103's bits 35:32 too), the list interrupts on, list
  fire. List end completes the job (status 0), list error fails it
  (`-EIO`), a list past its timeout fails it (`-ETIMEDOUT`); both reset
  the engine (DMA disable, wait for idle, software reset) before the next
  job. `kdrv_ai_run()` runs one and waits; `kdrv_ai_cancel()` ends a
  submitter's jobs (the running list stopped with a reset, the queued
  ones taken back, each one's `done()` called with `-ECANCELED`); the
  reset runs with the engine's lock dropped (the DMA idle wait can take
  10 ms), nothing starting on it meanwhile; `kdrv_ai_engine_reset()` is the recovery path. The
  sequences follow Novatek's GPL kdrv_ai of the NT9856x SDK (rtos tree:
  `cnn_lib.c` `cnn_ll_setmode` / `cnn_ll_isr_start` / `cnn_ll_pause` /
  `cnn_reset` / `cnn_isr`, and the `nue_lib.c` / `nue2_lib.c` ones), the
  register offsets the vendor 01.04 module's (`kdrv_ai_regs.h`, a table
  per SoC: NA51068 builds these sources with its own,
  [../../na51068/kdrv_ai](../../na51068/kdrv_ai/)).
- `AI_IOC_GET_VER` (`'M'` 35, `0xc0044d23`): the vendor's version string,
  `"01.04.2212210"`, into the caller's buffer (libvendor_ai parses it as
  hex `major.minor` and wants major 1, minor 2 or more).
- The vendor's user-space link-list commands (`include/kflow_ai/kflow_ai_net_abi.h`,
  the structures of the GPL NT9856x `ai_ioctl.h`), for a program that
  builds its own lists in memory it owns, such as `tools/nvtm_run`:
  `AI_IOC_SET_MAP_ADDR` (the caller's mapping of its memory: list
  addresses are translated through it), `AI_IOC_ENG_INIT` / `UNINIT`
  and `OPEN` / `CLOSE` (accepted; the engines are always set up),
  `AI_IOC_SET_MODE` (link-list mode only), `AI_IOC_SET_LL` (one list
  head: its address, a size that is a multiple of 8, its engine; the
  head array is read through a 32-bit pointer from AArch32 callers and a
  64-bit one from AArch64 ones) and `AI_IOC_TRIGGER` (blocking only: the
  list runs as a `kdrv_ai_run()` job with the caller's timeout, at most
  60 s from when the engine starts it, after any jobs queued before it,
  and its status is returned). CNN2 is the CNN. The set-up is each open
  file's own, per network id (up to `ai_net_supported_num`) and engine.
  These commands need `CAP_SYS_RAWIO`: the engine fetches and writes
  whatever memory the list names. Other `'M'` commands
  return `-EIO` (logged once). libvendor_ai does not use these; it runs
  its networks through `/dev/kflow_ai_net`.
- `/proc/kdrv_ai/info`: per engine its window, interrupt, clock, lists
  run, errors, timeouts, resets, busy time, queue, state; the ioctl calls;
  the user link lists run and failed.

The vendor's in-kernel interface (`kdrv_ai_open/set/trigger/waitdone` with
its parameter structures) is not reproduced: the open modules use
`kdrv_ai.h`, so the vendor's `kflow_ai.ko` does not run on this module.

## Tests

`tests/kflow_ai_test.c` (host: the ioctl numbers and structure sizes,
the list format, the register table); `tools/kflow_ai` and `tools/ai_run`
(on target / qemu-bench, through `open_kflow_ai`); `tools/nvtm_run` and
`tools/nue2_run` (on target, through the user link-list commands: see
[docs/ai.md](../docs/ai.md#nvtnpu-models-networks-on-silicon) and
[NUE2 on silicon](../docs/ai.md#nue2-on-silicon)).
