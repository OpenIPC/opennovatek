// SPDX-License-Identifier: GPL-2.0
/*
 * open_kdrv_fdt: the vendor kdrv_fdt.ko is libfdt built as a module with
 * its read-only and in-place-write calls exported (49 symbols), for drivers
 * that parse a flattened tree blob themselves. This exports the same names
 * from libfdt (libfdt/, dual GPL-2.0-or-later / BSD-2-Clause, taken from
 * U-Boot's scripts/dtc/libfdt). Four of them are inline in libfdt.h; they
 * are exported here as real functions. fdt_address_cells() and
 * fdt_size_cells() are written here rather than taken from libfdt's
 * fdt_addresses.c, which would pull in the read-write half of libfdt.
 */
#include <linux/module.h>

#define fdt_get_max_phandle		inline_fdt_get_max_phandle
#define fdt_setprop_inplace_u32		inline_fdt_setprop_inplace_u32
#define fdt_setprop_inplace_u64		inline_fdt_setprop_inplace_u64
#define fdt_setprop_inplace_cell	inline_fdt_setprop_inplace_cell
#include "libfdt.h"
#undef fdt_get_max_phandle
#undef fdt_setprop_inplace_u32
#undef fdt_setprop_inplace_u64
#undef fdt_setprop_inplace_cell

uint32_t fdt_get_max_phandle(const void *fdt);
int fdt_setprop_inplace_u32(void *fdt, int nodeoffset, const char *name, uint32_t val);
int fdt_setprop_inplace_u64(void *fdt, int nodeoffset, const char *name, uint64_t val);
int fdt_setprop_inplace_cell(void *fdt, int nodeoffset, const char *name, uint32_t val);

uint32_t fdt_get_max_phandle(const void *fdt)
{
	return inline_fdt_get_max_phandle(fdt);
}

int fdt_setprop_inplace_u32(void *fdt, int nodeoffset, const char *name, uint32_t val)
{
	return inline_fdt_setprop_inplace_u32(fdt, nodeoffset, name, val);
}

int fdt_setprop_inplace_u64(void *fdt, int nodeoffset, const char *name, uint64_t val)
{
	return inline_fdt_setprop_inplace_u64(fdt, nodeoffset, name, val);
}

int fdt_setprop_inplace_cell(void *fdt, int nodeoffset, const char *name, uint32_t val)
{
	return inline_fdt_setprop_inplace_cell(fdt, nodeoffset, name, val);
}

/* "#address-cells" / "#size-cells" of a node, with the defaults 2 and 1 */
static int cells_of(const void *fdt, int node, const char *name, int dflt, int min)
{
	const fdt32_t *p;
	int len;
	u32 v;

	p = fdt_getprop(fdt, node, name, &len);
	if (!p)
		return len == -FDT_ERR_NOTFOUND ? dflt : len;
	if (len != sizeof(*p))
		return -FDT_ERR_BADNCELLS;
	v = fdt32_to_cpu(*p);
	if (v < min || v > FDT_MAX_NCELLS)
		return -FDT_ERR_BADNCELLS;
	return v;
}

int fdt_address_cells(const void *fdt, int nodeoffset)
{
	return cells_of(fdt, nodeoffset, "#address-cells", 2, 1);
}

int fdt_size_cells(const void *fdt, int nodeoffset)
{
	return cells_of(fdt, nodeoffset, "#size-cells", 1, 0);
}

EXPORT_SYMBOL(fdt_address_cells);
EXPORT_SYMBOL(fdt_check_full);
EXPORT_SYMBOL(fdt_check_header);
EXPORT_SYMBOL(fdt_first_property_offset);
EXPORT_SYMBOL(fdt_first_subnode);
EXPORT_SYMBOL(fdt_get_alias);
EXPORT_SYMBOL(fdt_get_alias_namelen);
EXPORT_SYMBOL(fdt_get_max_phandle);
EXPORT_SYMBOL(fdt_get_mem_rsv);
EXPORT_SYMBOL(fdt_get_name);
EXPORT_SYMBOL(fdt_get_path);
EXPORT_SYMBOL(fdt_get_phandle);
EXPORT_SYMBOL(fdt_get_property);
EXPORT_SYMBOL(fdt_get_property_by_offset);
EXPORT_SYMBOL(fdt_get_property_namelen);
EXPORT_SYMBOL(fdt_get_string);
EXPORT_SYMBOL(fdt_getprop);
EXPORT_SYMBOL(fdt_getprop_by_offset);
EXPORT_SYMBOL(fdt_getprop_namelen);
EXPORT_SYMBOL(fdt_move);
EXPORT_SYMBOL(fdt_next_node);
EXPORT_SYMBOL(fdt_next_property_offset);
EXPORT_SYMBOL(fdt_next_subnode);
EXPORT_SYMBOL(fdt_node_check_compatible);
EXPORT_SYMBOL(fdt_node_depth);
EXPORT_SYMBOL(fdt_node_offset_by_compatible);
EXPORT_SYMBOL(fdt_node_offset_by_phandle);
EXPORT_SYMBOL(fdt_node_offset_by_prop_value);
EXPORT_SYMBOL(fdt_nop_node);
EXPORT_SYMBOL(fdt_nop_property);
EXPORT_SYMBOL(fdt_num_mem_rsv);
EXPORT_SYMBOL(fdt_parent_offset);
EXPORT_SYMBOL(fdt_path_offset);
EXPORT_SYMBOL(fdt_path_offset_namelen);
EXPORT_SYMBOL(fdt_setprop_inplace);
EXPORT_SYMBOL(fdt_setprop_inplace_cell);
EXPORT_SYMBOL(fdt_setprop_inplace_namelen_partial);
EXPORT_SYMBOL(fdt_setprop_inplace_u32);
EXPORT_SYMBOL(fdt_setprop_inplace_u64);
EXPORT_SYMBOL(fdt_size_cells);
EXPORT_SYMBOL(fdt_strerror);
EXPORT_SYMBOL(fdt_string);
EXPORT_SYMBOL(fdt_stringlist_contains);
EXPORT_SYMBOL(fdt_stringlist_count);
EXPORT_SYMBOL(fdt_stringlist_get);
EXPORT_SYMBOL(fdt_stringlist_search);
EXPORT_SYMBOL(fdt_subnode_offset);
EXPORT_SYMBOL(fdt_subnode_offset_namelen);
EXPORT_SYMBOL(fdt_supernode_atdepth_offset);

MODULE_DESCRIPTION("libfdt for HDAL drivers (open kdrv_fdt)");
MODULE_LICENSE("GPL");
MODULE_VERSION("1.00.000");
