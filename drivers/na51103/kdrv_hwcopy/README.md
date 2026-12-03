# open_kdrv_hwcopy (vendor `kdrv_hwcopy.ko`)

Driver for the HWCOPY DMA engine (`hwcp@f0330000`, `"nvt,nvt_hwcopy"`):
linear and 2D (block) copy and fill on physical memory. Its only user on
these boards is `open_nvt_dmasys` (`nvtmem_dma_memcpy/memset`), and
through it `open_log` (`vg_memcpy`, `vg_memset`). Registers and sequences:
[docs/hdal-core.md](../docs/hdal-core.md#hwcopy-engine-hwcpf0330000-nvtnvt_hwcopy).
API: [`include/comm/hwcopy.h`](../include/comm/hwcopy.h).

Load after `open_kwrap.ko` (as the vendor's load script does); no
parameters needed.

## Exported symbols

All 3 of the vendor module:

| Symbol | |
|---|---|
| `kdrv_hwcopy_open(id)` | first open clears and enables the done interrupt and turns the clock on; 0 or -1 |
| `kdrv_hwcopy_close(id)` | last close turns the clock off; 0 or -1 |
| `kdrv_hwcopy_trigger(id, request, cb)` | queue one operation (16 per engine); see below |

`id` is 0 (this chip) or 1 (a PCIe endpoint's engine, `device-id` 1).

A request is `{ cmd, mem, data }`: `cmd` the mode (0 linear set, 1 block
set, 2 linear copy, 3 block copy), `mem` a list of at most two buffers
(`{ type, addr, lineoffset, width, height, next }`, type 0 source, 1
destination, physical addresses), `data` `{ pattern, length }`. These are
the layouts `nvt_dmasys.ko` uses with the vendor driver.

`cb` is a `KDRV_CALLBACK_FUNC`. Without one (NULL or no `callback`) the
call waits for the engine and returns `E_OK`, or `E_TMOUT` after 2 s.
With one it returns at once and `callback(info, NULL)` runs in the IRQ
thread when the operation is done; `info` is a `struct hwcopy_cb_info`
(id, status, the caller's request). Errors: `E_NOSPT` (bad id, engine not
probed), `E_NOEXS` (no request), `E_PAR` (bad request), `E_SYS` (queue
full).

Differences from the vendor driver:

- Requests are checked and copied when queued (the vendor kept a pointer
  to the caller's `data` and checked the request only when it reached
  the engine, where a bad one stalled the queue). The open driver also
  rejects a linear copy without source, zero lengths and block sizes the
  14-bit fields cannot hold.
- Synchronous callers each wait for their own operation instead of
  sharing one event flag behind a semaphore, and give up after 2 s (the
  vendor waited forever).
- Completion runs in a threaded IRQ instead of a tasklet.

## Device node

None. The vendor module carries file operations that only print debug
messages, but never registers a character device.

## /proc/kdrv_hwcopy (`kdrv_hwcopy_ep0` for engine 1)

| File | |
|---|---|
| `cmd` | write `r reg <off>` (value to the kernel log) or `w reg <off> <val>` |
| `help` | usage |

Not implemented: `w auto` (the vendor's built-in self test on a 1 MiB
buffer) and `w pattern <file>` (opens the file and does nothing). Use
`tools/dma_util test` instead.

## Module parameters

| Name | Default | |
|---|---|---|
| `hwcopy_debug_level` | 2 | 0 silent, 1 errors, 5 every register write |

## Notes

- Clock: `devm_clk_get()` from the device tree, else the clock named after
  the device (`f0330000.hwcp`, what the vendor asks for), re-parented to
  `pll2` like the vendor does; without a clock the engine is assumed on.
- Interrupt: the board device tree's `GIC_SPI 70`, named `HWCOPY_INT`
  (`HWCOPY_EP_INT` for engine 1) as in the vendor driver.
