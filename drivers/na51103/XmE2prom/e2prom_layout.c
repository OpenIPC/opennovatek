// SPDX-License-Identifier: GPL-2.0
/* AT24C04/08/16 addressing arithmetic for open_XmE2prom (see the header). */
#ifndef HOST_TEST
#include <linux/errno.h>
#endif

#include "e2prom_layout.h"

int e2_geometry_check(u32 size, u32 page_size)
{
	if (!size || size > E2_MAX_SIZE)
		return -EINVAL;
	if (!page_size || page_size > E2_MAX_PAGE ||
	    (page_size & (page_size - 1)))
		return -EINVAL;
	return 0;
}

u32 e2_chunk_len(u32 addr, u32 len, u32 page_size)
{
	u32 room = page_size - (addr & (page_size - 1));

	return len < room ? len : room;
}

int e2_read_len(u32 size, u32 addr, u32 len, u32 *out)
{
	if (addr >= size)
		return -EINVAL;
	*out = len > size - addr ? size - addr : len;
	return 0;
}

int e2_write_check(u32 size, u32 addr, u32 len)
{
	if (addr >= size || len > size - addr)
		return -EINVAL;
	return 0;
}
