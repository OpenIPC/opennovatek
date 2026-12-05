# open_nvt_dmasys (vendor `nvt_dmasys.ko`)

`memcpy` and `memset` on physical memory with the HWCOPY engine
(`open_kdrv_hwcopy`, engine 0), for kernel modules and, through
`/dev/dma_util`, for user space. API and ioctl ABI:
[`include/comm/nvt_dmasys.h`](../include/comm/nvt_dmasys.h) (the SDK's
`<comm/nvtdma.h>` and `<comm/dma_util.h>`).

Load after `open_kdrv_hwcopy.ko`; no parameters.

## Exported symbols

All 2 of the vendor module:

| Symbol | |
|---|---|
| `nvtmem_dma_memcpy(dst_ddr, dst_pa, src_ddr, src_pa, size)` | 0, -1 (unknown ddr id, size not a multiple of 4), -6 (engine failure) |
| `nvtmem_dma_memset(ddr, pa, size, pattern)` | same |

Both sleep until done. A call is cut into linear HWCOPY operations of at
most 32 MiB run one after the other; calls are serialised. A ddr id is
valid if `nvtmem_get_ddrinfo()` lists it (only DDR 0 on these boards).
Addresses are used as they are: no cache maintenance.

## /dev/dma_util

Misc device (dynamic minor), mode 0600. `Sofia`/`App` opens it.

| Command | Value | Argument | |
|---|---|---|---|
| `DMA_UTIL_DO_DMA_MEMCPY` | 0x40186801 / 0x40286801 | `dma_util_t` (24 / 40 bytes) | `dst_ddr_id`, `dst_addr`, `src_ddr_id`, `src_addr`, `size` |
| `DMA_UTIL_DO_DMA_MEMSET` | 0x40186802 / 0x40286802 | `dma_util_t` | `dst_ddr_id`, `dst_addr`, `size`, `pattern` |

`dma_util_t` = `{ u32 dst_ddr_id; unsigned long dst_addr; u32 src_ddr_id;
unsigned long src_addr; s32 size; u32 pattern; }`: AArch32 / AArch64
values (the vendor's aarch64 build copies 40 bytes and reads the addresses
at 8 and 24, `size` at 32, `pattern` at 36). `size` must be a positive
multiple of 32, and the range must lie below 4 GiB (the engine's
addresses are 32 bits).

Returns 0; `-EFAULT`; `-EINVAL` for a bad size or ddr id, or (open
driver only) a range outside the DDR bank `nvtmem` reports for that id
(not checked when nvtmem does not know the bank's size); `-EIO` if the
copy failed; `-ENOTTY` for other commands. The vendor returned `-EFAULT`
for every failure and 0 for unknown commands, and did not check ranges.

`tools/dma_util.c` fills and copies a given physical range and checks the
result through `/dev/mem`.

## /proc, parameters

None.
