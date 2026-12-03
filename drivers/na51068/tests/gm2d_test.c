// SPDX-License-Identifier: GPL-2.0
/* Host tests for open_gm2d: the ABI layouts, hw info, mmap checks, START_BLOCK, /proc parsers. */
#include "host.h"
#include <stddef.h>
#include <string.h>
#include "../gm2d/gm2d_logic.h"

static void test_layout(void)
{
	CHECK_EQ(sizeof(struct gm2d_hw_info), 68);
	CHECK_EQ(offsetof(struct gm2d_hw_info, ssca_input_min_width), 16);
	CHECK_EQ(offsetof(struct gm2d_hw_info, ssca_image_width_yuv422_align), 48);
	CHECK_EQ(offsetof(struct gm2d_hw_info, ssca_image_addr_align), 56);
	CHECK_EQ(offsetof(struct gm2d_hw_info, ssca_image_dst_argb1555_support), 66);
	CHECK_EQ(offsetof(struct gm2d_shared, hw_running), 0x4000);
	CHECK_EQ(offsetof(struct gm2d_shared, sw_ready), 0x4008);
	CHECK_EQ(offsetof(struct gm2d_shared, chip), 0x4020);
	CHECK(sizeof(struct gm2d_shared) <= GM2D_SHARED_SIZE);
	/* the numbers libgm2d uses */
	CHECK_EQ(GM2D_START_BLOCK, 0x40045403u);
	CHECK_EQ(GM2D_GET_2D_LIB_LOCK, 0x40045412u);
	CHECK_EQ(SSCA_GET_CLK_GATING, 0x40045415u);
}

static void test_hw_info(void)
{
	struct gm2d_hw_info h;
	const unsigned char *b = (const unsigned char *)&h;
	int i;

	memset(&h, 0, sizeof(h));
	gm2d68_gm2d_hw_info(&h);
	CHECK_EQ(b[0], 2);
	CHECK_EQ(b[1], 4);
	CHECK_EQ(b[2], 4);
	for (i = 3; i <= 12; i++)
		CHECK_EQ(b[i], 1);
	for (i = 13; i < 68; i++)
		CHECK_EQ(b[i], 0);
	memset(&h, 0, sizeof(h));
	gm2d68_ssca_hw_info(&h);
	for (i = 0; i < 16; i++)
		CHECK_EQ(b[i], 0);
	CHECK_EQ(h.ssca_input_min_width, 4);
	CHECK_EQ(h.ssca_output_max_height, 4096);
	CHECK_EQ(b[48], 2);
	CHECK_EQ(b[52], 1);
	CHECK_EQ(b[54], 4);
	CHECK_EQ(b[55], 2);
	CHECK_EQ(b[56], 1);
	for (i = 57; i <= 66; i++)
		CHECK_EQ(b[i], 1);
	CHECK_EQ(b[67], 0);
}

static void test_mmap(void)
{
	CHECK_EQ(gm2d68_mmap_check(0, GM2D_MAP_SIZE, 1), 0);
	CHECK_EQ(gm2d68_mmap_check(0, 0x5000, 1), -EINVAL);
	CHECK_EQ(gm2d68_mmap_check(0, 0x7000, 1), -EINVAL);
	CHECK_EQ(gm2d68_mmap_check(6, GM2D_MAP_SIZE, 1), -EINVAL);	/* chip 1 */
	CHECK_EQ(gm2d68_mmap_check(5, GM2D_MAP_SIZE, 1), 0);		/* still chip 0 */
	CHECK_EQ(gm2d68_mmap_check(24, GM2D_MAP_SIZE, 4), -EINVAL);	/* chip 4 */
}

static struct gm2d_shared sh;

static void test_start(void)
{
	unsigned int addr = 0, words = 0;

	memset(&sh, 0, sizeof(sh));
	CHECK_EQ(gm2d68_start_prepare(&sh, 0x1000000, &addr, &words), -EINVAL);
	CHECK_EQ(sh.sw_buffer, 0);
	sh.sw_ready = 26;
	CHECK_EQ(gm2d68_start_prepare(&sh, 0x1000000, &addr, &words), 0);
	CHECK_EQ(addr, 0x1000000);
	CHECK_EQ(words, 26);
	CHECK_EQ(sh.sw_buffer, 1);
	CHECK_EQ(sh.sw_ready, 0);
	CHECK_EQ(sh.hw_running, 1);
	CHECK_EQ(sh.num_starts, 1);
	gm2d68_list_done(&sh);
	CHECK_EQ(sh.hw_running, 0);
	CHECK_EQ(sh.num_interrupts, 1);
	sh.sw_ready = 68;
	CHECK_EQ(gm2d68_start_prepare(&sh, 0x1000000, &addr, &words), 0);
	CHECK_EQ(addr, 0x1002000);
	CHECK_EQ(sh.sw_buffer, 0);
	sh.sw_ready = 7;		/* odd: refused, buffers switched */
	CHECK_EQ(gm2d68_start_prepare(&sh, 0x1000000, &addr, &words), -1);
	CHECK_EQ(sh.sw_buffer, 1);
	CHECK_EQ(sh.num_starts, 2);
	sh.sw_ready = GM2D_CWORDS + 2;	/* beyond the buffer */
	CHECK_EQ(gm2d68_start_prepare(&sh, 0x1000000, &addr, &words), -EINVAL);
	CHECK_EQ(sh.sw_buffer, 1);
}

static void test_misc(void)
{
	CHECK_EQ(gm2d68_idle(0), 0);
	CHECK_EQ(gm2d68_idle(0x80), -1);
	CHECK_EQ(gm2d68_idle(0x4000), 0);	/* the filter error alone */
	CHECK_EQ(gm2d68_lock_index(1), 0);
	CHECK_EQ(gm2d68_lock_index(2), 1);
	CHECK_EQ(gm2d68_lock_index(0), -1);
	CHECK_EQ(gm2d68_lock_index(3), -1);
	CHECK_EQ(gm2d68_parse_uint("0\n", 2), 0);
	CHECK_EQ(gm2d68_parse_uint(" 12\n", 4), 12);
	CHECK_EQ(gm2d68_parse_uint("x", 1), -1);
	CHECK_EQ(gm2d68_parse_uint("", 0), -1);
	CHECK_EQ(gm2d68_parse_uint("99999999999", 11), 0x7FFFFFFF);
	CHECK_EQ(gm2d68_debug_level(3), 3);
	CHECK_EQ(gm2d68_debug_level(9), 7);
	CHECK_EQ(gm2d68_gating(0), 0);
	CHECK_EQ(gm2d68_gating(1), 1);
	CHECK_EQ(gm2d68_gating(5), 1);
}

int main(void)
{
	test_layout();
	test_hw_info();
	test_mmap();
	test_start();
	test_misc();
	TEST_DONE();
}
