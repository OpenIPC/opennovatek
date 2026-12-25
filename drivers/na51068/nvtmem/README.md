# open_nvtmem (vendor `hdal/comm/nvtmem/nvtmem.ko`)

NA51068's HDAL memory library. On NA51103 it is part of the kernel
(`linux/soc/nvt/nvtmem.h`); on NA51068 `vg_boot.sh` loads it after
`kwrap` and `nvt_dmasys`, and `log`, `vpd` and `nvt_tse` use it. The
calls are declared in `include/linux/soc/nvt/nvtmem.h` (same names and, on
32-bit ARM, the same layouts as NA51103's header, so shared sources build
unchanged).

## Exports

| Call | |
|---|---|
| `nvtmem_alloc_buffer`, `nvtmem_release_buffer` | `fmem_alloc_from_cma` / `fmem_release_from_cma`, CMA area 0 |
| `nvtmem_alloc_dsp_buffer`, `nvtmem_release_dsp_buffer` | the same on CMA area 1 |
| `nvtmem_va_to_pa` | `fmem_lookup_pa` |
| `nvtmem_get_ddrinfo` | the DDR map below |
| `nvtmem_version_register`, `_unregister` | per-device `a.b.c.d` versions, shown in `/proc/nvtmem/version` |

## The tree

- `hdal-memory/media` `reg = <base size>`: the HDAL area (on the boards
  `0x065C9000`, 0x09A37000 on 256 MiB AHB80N04R-MH, 0x19A37000 on the
  512 MiB NT98323 boards).
- `ddr_chip_mapping/mapping`: `<ddr id, chip id, start, size>` per DDR. No
  node: one DDR 0 of size 0 (as the vendor).

## /dev/nvtmem0

Misc device, magic `'M'` (`include/comm/nvtmem_if.h`):

| Number | Name | |
|---|---|---|
| `0x40044D04` | `NVTMEM_ALLOC_TYPE` | `u32` 1 cached, 2 uncached, 3 write-combined: the next `mmap` |
| `0xC0044D05` | `NVTMEM_ADDR_V2P` | `u32` address in, physical out (`fmem_lookup_pa`) |
| `0xC00C4D06` | `NVTMEM_MEMORY_SYNC` | `{vaddr, length, dir}`: `vos_cpu_dcache_sync` |
| `0xC0644D07` | `NVTMEM_GET_DDR_MAP_ALL` | `{nr_banks, {start, size, ddrid}[8]}` |
| `0x80404D08` | `NVTMEM_GET_DTS_HDAL_BASE` | `{base[8], size[8]}`: entry 0 is the HDAL area |

`mmap` needs `NVTMEM_ALLOC_TYPE` first. An offset (physical address)
inside the HDAL area maps that memory; one below it (usually 0) allocates a
new CMA buffer of the mapping's size, freed when the file is closed; one
past the area's end is `EINVAL`. The App calls `NVTMEM_GET_DTS_HDAL_BASE`.

## /proc/nvtmem

`dram_map` (the DDR map and the HDAL area, the vendor's text) and `version`.

## Differences

- `NVTMEM_GET_DDR_MAP_ALL` fills the caller's structure (the vendor's
  computed it and copied nothing back).
- `NVTMEM_GIVE_FREEPAGES` / `FORCE_FREEPAGES` are `ENOTTY`, as unhandled
  in the vendor's.
- Allocation tracking is per open file rather than in per-minor tables.
