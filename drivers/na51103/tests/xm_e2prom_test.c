// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_XmE2prom's addressing (XmE2prom/e2prom_layout.c):
 * block-select bus addresses, page splitting of writes and the device-end
 * checks, replayed against a simulated AT24C08/16 that wraps writes inside
 * a page like the real parts do.
 */
#include <errno.h>
#include "host.h"
#include "../XmE2prom/e2prom_layout.c"

/* simulated part: 2 KiB array, 16-byte pages */
static u8 mem[2048];

static void sim_page_write(u8 bus, u8 word, const u8 *d, u32 n, u32 page)
{
	u32 base = (((bus >> 1) & 7) << 8) | word;
	u32 start = base & ~(page - 1), off = base & (page - 1), i;

	for (i = 0; i < n; i++)
		mem[start + ((off + i) & (page - 1))] = d[i];
}

/* the driver's write loop, with the bus replaced by the simulator */
static int write_split(u32 size, u32 page, u32 addr, const u8 *d, u32 len,
		       int *chunks)
{
	u32 done = 0;
	int ret = e2_write_check(size, addr, len);

	if (ret)
		return ret;
	*chunks = 0;
	while (done < len) {
		u32 n = e2_chunk_len(addr, len - done, page);

		CHECK(n > 0 && n <= page);
		/* a chunk never crosses a page (so never a 256-byte block) */
		CHECK((addr & ~(page - 1)) == ((addr + n - 1) & ~(page - 1)));
		sim_page_write(e2_bus_addr(0xa0, addr), e2_word_addr(addr),
			       d + done, n, page);
		addr += n;
		done += n;
		(*chunks)++;
	}
	return 0;
}

int main(void)
{
	u8 buf[2048];
	u32 len, i;
	int chunks;

	/* geometry */
	CHECK_EQ(e2_geometry_check(1024, 16), 0);
	CHECK_EQ(e2_geometry_check(2048, 16), 0);
	CHECK_EQ(e2_geometry_check(512, 256), 0);
	CHECK_EQ(e2_geometry_check(0, 16), -EINVAL);
	CHECK_EQ(e2_geometry_check(4096, 16), -EINVAL);
	CHECK_EQ(e2_geometry_check(1024, 0), -EINVAL);
	CHECK_EQ(e2_geometry_check(1024, 24), -EINVAL);
	CHECK_EQ(e2_geometry_check(1024, 512), -EINVAL);

	/* bus address: A10..A8 in bits 3..1 */
	CHECK_EQ(e2_bus_addr(0xa0, 0x000), 0xa0);
	CHECK_EQ(e2_bus_addr(0xa0, 0x0ff), 0xa0);
	CHECK_EQ(e2_bus_addr(0xa0, 0x100), 0xa2);
	CHECK_EQ(e2_bus_addr(0xa0, 0x2ff), 0xa4);
	CHECK_EQ(e2_bus_addr(0xa0, 0x3ff), 0xa6);
	CHECK_EQ(e2_bus_addr(0xa0, 0x7ff), 0xae);
	CHECK_EQ(e2_bus_addr(0xa0, 0x800), 0xa0);	/* masked to 11 bits */
	CHECK_EQ(e2_word_addr(0x3ab), 0xab);

	/* chunks */
	CHECK_EQ(e2_chunk_len(0, 1024, 16), 16);
	CHECK_EQ(e2_chunk_len(5, 1024, 16), 11);
	CHECK_EQ(e2_chunk_len(5, 3, 16), 3);
	CHECK_EQ(e2_chunk_len(15, 100, 16), 1);
	CHECK_EQ(e2_chunk_len(0x1f0, 100, 256), 16);

	/* read length cut at the end */
	CHECK_EQ(e2_read_len(1024, 0, 1024, &len), 0);
	CHECK_EQ(len, 1024);
	CHECK_EQ(e2_read_len(1024, 1000, 100, &len), 0);
	CHECK_EQ(len, 24);
	CHECK_EQ(e2_read_len(1024, 1024, 1, &len), -EINVAL);
	CHECK_EQ(e2_write_check(1024, 1000, 24), 0);
	CHECK_EQ(e2_write_check(1024, 1000, 25), -EINVAL);
	CHECK_EQ(e2_write_check(1024, 1024, 0), -EINVAL);

	/* full-device write as libXMcrypto's burner does it, but in pages */
	for (i = 0; i < 1024; i++)
		buf[i] = (u8)(i * 7 + 3);
	memset(mem, 0xff, sizeof(mem));
	CHECK_EQ(write_split(1024, 16, 0, buf, 1024, &chunks), 0);
	CHECK_EQ(chunks, 64);
	CHECK(!memcmp(mem, buf, 1024));

	/* unaligned write across a block boundary (0xf9..0x10c) */
	memset(mem, 0, sizeof(mem));
	CHECK_EQ(write_split(1024, 16, 0xf9, buf, 20, &chunks), 0);
	CHECK_EQ(chunks, 2);	/* 7 up to the block end, then 13 */
	CHECK(!memcmp(mem + 0xf9, buf, 20));
	CHECK_EQ(mem[0xf8], 0);
	CHECK_EQ(mem[0x10d], 0);

	/* single bytes (old-type ioctl 7) at both ends of a 24C16 */
	memset(mem, 0, sizeof(mem));
	CHECK_EQ(write_split(2048, 16, 0x7ff, buf, 1, &chunks), 0);
	CHECK_EQ(mem[0x7ff], buf[0]);
	CHECK_EQ(write_split(2048, 16, 0x7ff, buf, 2, &chunks), -EINVAL);

	TEST_DONE();
}
