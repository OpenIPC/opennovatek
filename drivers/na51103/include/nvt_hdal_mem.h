/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The HDAL media memory: the device tree's /hdal-memory/<name> regions
 * (reg = <ddr addr size>, the last cell of each the 32-bit value), which
 * the pools are carved from. A physical address user space hands in for an
 * engine to read or write (vpd's mmap, the encoder's OSD picture) has to
 * lie in one of them: anything else would let it reach the kernel's memory.
 */
#ifndef _NVT_HDAL_MEM_H_
#define _NVT_HDAL_MEM_H_

/* [pa, pa + len) inside [start, start + size): len > 0, no wrap-around */
static inline int nvt_hdal_range_in(unsigned long long start, unsigned long long size,
				    unsigned long long pa, unsigned long long len)
{
	return len && pa >= start && pa - start < size && len <= size - (pa - start);
}

#ifndef HOST_TEST
#include <linux/of.h>

/* [pa, pa + len) inside one of the tree's HDAL media regions */
static inline bool nvt_hdal_mem_ok(u64 pa, u64 len)
{
	struct device_node *np = of_find_node_by_path("/hdal-memory"), *c;
	u32 ac = 2, sc = 1, reg[2];
	bool ok = false;
	int n, i;

	if (!np)
		return false;
	of_property_read_u32(np, "#address-cells", &ac);
	of_property_read_u32(np, "#size-cells", &sc);
	for_each_child_of_node(np, c) {
		n = of_property_count_u32_elems(c, "reg");
		if (ac < 1 || sc < 1 || ac + sc > 8 || n <= 0)
			continue;
		for (i = 0; !ok && i + (int)(ac + sc) <= n; i += ac + sc) {
			if (of_property_read_u32_index(c, "reg", i + ac - 1, &reg[0]) ||
			    of_property_read_u32_index(c, "reg", i + ac + sc - 1, &reg[1]))
				break;
			ok = nvt_hdal_range_in(reg[0], reg[1], pa, len);
		}
		if (ok) {
			of_node_put(c);
			break;
		}
	}
	of_node_put(np);
	return ok;
}
#endif

#endif
