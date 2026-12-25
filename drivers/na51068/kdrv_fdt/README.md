# open_kdrv_fdt (vendor `hdal/comm/fdt/kdrv_fdt.ko`)

libfdt as a module: the vendor exports 49 libfdt calls (the read-only and
in-place-write ones, `fdt_check_full` included, so a dtc 1.5-era libfdt)
for drivers that parse a flattened tree blob themselves; it declares no
licence. No board loads it and no shipped module imports from it.

This module exports the same 49 names. `libfdt/` is libfdt (dual
`GPL-2.0-or-later OR BSD-2-Clause`, David Gibson / IBM and contributors),
copied from U-Boot's `scripts/dtc/libfdt` (OpenIPC/u-boot) with its
headers unchanged: `fdt.c`, `fdt_ro.c`, `fdt_wip.c`, `fdt_strerror.c`,
`fdt.h`, `libfdt.h`, `libfdt_internal.h`; `libfdt/libfdt_env.h` is ours
(the kernel's types and byte order). `fdt_export.c` exports them, turns the
four inline calls of `libfdt.h` (`fdt_get_max_phandle`,
`fdt_setprop_inplace_u32/_u64/_cell`) into functions, and implements
`fdt_address_cells` / `fdt_size_cells` (libfdt's `fdt_addresses.c` would
pull in the read-write half).
