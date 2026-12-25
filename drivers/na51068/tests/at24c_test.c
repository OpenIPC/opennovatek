// SPDX-License-Identifier: GPL-2.0
/* Host tests for open_at24c: bus addressing of a 1 KiB part at 0x50, argument checks. */
#include "host.h"
#include <errno.h>
#include "../../na51103/XmE2prom/e2prom_layout.c"
#include "../at24c/at24c_cmd.h"

int main(void)
{
	u32 n;

	/* the vendor module: client address | ((reg >> 8) & 7), one word byte */
	CHECK_EQ(e2_bus_addr(0x50 << 1, 0x000) >> 1, 0x50);
	CHECK_EQ(e2_bus_addr(0x50 << 1, 0x1ff) >> 1, 0x51);
	CHECK_EQ(e2_bus_addr(0x50 << 1, 0x3ff) >> 1, 0x53);
	CHECK_EQ(e2_word_addr(0x2a5), 0xa5);
	/* 16-byte pages, writes split at their ends */
	CHECK_EQ(e2_chunk_len(0x0f, 4, 16), 1);
	CHECK_EQ(e2_chunk_len(0x10, 40, 16), 16);
	/* reads cut at 1 KiB, writes past it refused */
	CHECK_EQ(e2_read_len(1024, 1020, 16, &n), 0);
	CHECK_EQ(n, 4);
	CHECK_EQ(e2_read_len(1024, 1024, 1, &n), -EINVAL);
	CHECK_EQ(e2_write_check(1024, 1020, 5), -EINVAL);
	CHECK_EQ(e2_geometry_check(1024, 16), 0);
	CHECK(!at24c_len_ok(0, 1024));
	CHECK(at24c_len_ok(1024, 1024));
	CHECK(!at24c_len_ok(1025, 1024));
	TEST_DONE();
}
