// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_dei_motion on NA51068: a 640x384 luma plane's job
 * as the DEI321 list writes it (the interleaved 4:2:2 source at half
 * width and the frame's height, the reference in place, TMNR's
 * thresholds), the map's shape, the request's checks and the ABI's size.
 */
#include <stddef.h>
#include "host.h"
#include "../dei321_drv/dei321_logic.h"
#include "../dei_motion/dei_motion68_logic.h"

static u32 reg_of(const u32 *cmd, unsigned int n, u32 reg)
{
	unsigned int i;

	for (i = 0; i + 1 < n; i += 2)
		if (cmd[i + 1] == DEI321_CMD_WRITE(reg))
			return cmd[i];
	fprintf(stderr, "register 0x%03x not written\n", reg);
	test_failures++;
	return 0;
}

static void test_job(void)
{
	struct dei_motion_req q = { .slot = 3, .luma_pa = 0x1a000000, .w = 640, .h = 384,
				    .stride = 640 };
	struct dm68_bufs b = { .ref = 0x02000000, .var = 0x02100000, .mot = 0x02101000,
			       .dst = 0x02200000 };
	struct dei321_config_s c;
	u32 cmd[DEI321_JOB_CMDS * 2];
	unsigned int n;

	/* the first picture: its own reference, the result written to the slot's */
	dm68_build(&c, &q, &b);
	dei321_set_formats(&c);
	n = dei321_job_cmds(&c, cmd);
	CHECK_EQ(reg_of(cmd, n, 0x004), 0x2b);		/* TMNR, SPDI, ch0, learning */
	CHECK_EQ(reg_of(cmd, n, 0x008), 0x15);		/* result written; src, ref interleaved; dst 4:2:2 */
	CHECK_EQ(reg_of(cmd, n, 0x110), 320 | 384 << 16);	/* half the width, the frame's height */
	CHECK_EQ(reg_of(cmd, n, 0x114), 320 | 384 << 16);
	CHECK_EQ(reg_of(cmd, n, 0x11c), 320 | 384 << 16);
	CHECK_EQ(reg_of(cmd, n, 0x128), 320 | 384 << 16);
	CHECK_EQ(reg_of(cmd, n, 0x134), 320 | 384 << 16);
	CHECK_EQ(reg_of(cmd, n, 0x138), 320 | 384 << 16);
	CHECK_EQ(reg_of(cmd, n, 0x150), 0x1a000000);
	CHECK_EQ(reg_of(cmd, n, 0x154), 0x1a000000 + 640);	/* the bottom field: the next line */
	CHECK_EQ(reg_of(cmd, n, 0x158), 0x1a000000);
	CHECK_EQ(reg_of(cmd, n, 0x15c), 0x1a000000 + 640);
	CHECK_EQ(reg_of(cmd, n, 0x160), 0x02000000);
	CHECK_EQ(reg_of(cmd, n, 0x164), 0x02000000 + 640);
	CHECK_EQ(reg_of(cmd, n, 0x168), 0x02100000);
	CHECK_EQ(reg_of(cmd, n, 0x16c), 0x02101000);
	CHECK_EQ(reg_of(cmd, n, 0x170), 0);			/* no PMMB, no GMM */
	CHECK_EQ(reg_of(cmd, n, 0x174), 0);
	CHECK_EQ(reg_of(cmd, n, 0x178), 0x02200000);
	CHECK_EQ(reg_of(cmd, n, 0x17c), 0);
	/* y_var 8 (the default), cb/cr 12, k 3, auto and rapid recover */
	CHECK_EQ(reg_of(cmd, n, 0x070), 8 | 12 << 8 | 12 << 16 | 3 << 24 | 1u << 30 | 1u << 31);
	/* the thresholds at mult 1: 1 % of each block (100x32, 128x32, the
	 * last column 92 wide) */
	CHECK_EQ(reg_of(cmd, n, 0x07c), 32 | 40 << 16);
	CHECK_EQ(reg_of(cmd, n, 0x080), 29 | 32 << 16);
	CHECK_EQ(reg_of(cmd, n, 0x084), 40 | 29 << 16);
	CHECK_EQ(reg_of(cmd, n, 0x088), 32 | 40 << 16);
	CHECK_EQ(reg_of(cmd, n, 0x08c) & 0xfff, 29);

	/* primed: the slot's reference read and written in place */
	b.primed = 1;
	q.y_var = 20;
	q.mult = 3;
	dm68_build(&c, &q, &b);
	dei321_set_formats(&c);
	n = dei321_job_cmds(&c, cmd);
	CHECK_EQ(reg_of(cmd, n, 0x158), 0x02000000);
	CHECK_EQ(reg_of(cmd, n, 0x15c), 0x02000000 + 640);
	CHECK_EQ(reg_of(cmd, n, 0x070) & 0xff, 20);
	CHECK_EQ(reg_of(cmd, n, 0x07c), 96 | 122 << 16);

	/* a wider stride: the buffers' width is the stride's, the window the picture's */
	q.stride = 768;
	dm68_build(&c, &q, &b);
	dei321_set_formats(&c);
	n = dei321_job_cmds(&c, cmd);
	CHECK_EQ(reg_of(cmd, n, 0x110), 384 | 384 << 16);
	CHECK_EQ(reg_of(cmd, n, 0x114), 320 | 384 << 16);
	CHECK_EQ(reg_of(cmd, n, 0x154), 0x1a000000 + 768);
	CHECK_EQ(reg_of(cmd, n, 0x164), 0x02000000 + 768);
	/* the last column's threshold is the window's (92 wide), not the buffer's */
	CHECK_EQ(reg_of(cmd, n, 0x080) & 0xfff, 92 * 3 * 32 / 100);

	/* a factor past the 12-bit fields: they stay at their top, not wrapped */
	q.stride = 640;
	q.mult = 100;
	dm68_build(&c, &q, &b);
	dei321_set_formats(&c);
	n = dei321_job_cmds(&c, cmd);
	CHECK_EQ(reg_of(cmd, n, 0x07c), 3200 | 4096 << 16);	/* 16-bit fields */
	CHECK_EQ(reg_of(cmd, n, 0x080), 2944 | 3200 << 16);
	CHECK_EQ(reg_of(cmd, n, 0x084), 0xfff | 2944 << 16);
	CHECK_EQ(reg_of(cmd, n, 0x088), 3200 | 0xfff << 16);
	CHECK_EQ(reg_of(cmd, n, 0x08c) & 0xfff, 2944);
}

static void test_shape_and_checks(void)
{
	struct dei_motion_req q = { .luma_pa = 0x1a000000, .w = 640, .h = 384, .stride = 640 };
	unsigned int rows, cols;

	dm68_map_shape(&q, &rows, &cols);
	CHECK_EQ(rows, 12);
	CHECK_EQ(cols, 3);
	q.w = 1280;
	q.h = 736;
	dm68_map_shape(&q, &rows, &cols);
	CHECK_EQ(rows, 23);
	CHECK_EQ(cols, 6);
	q.w = 1920;
	q.h = 1088;
	q.stride = 1920;
	dm68_map_shape(&q, &rows, &cols);
	CHECK(rows <= DEI_MOTION_ROWS && cols <= 32);
	CHECK_EQ(dm68_check(&q), 0);

	q = (struct dei_motion_req){ .luma_pa = 0x1a000000, .w = 640, .h = 384, .stride = 640 };
	CHECK_EQ(dm68_check(&q), 0);
	q.slot = DEI_MOTION_SLOTS;
	CHECK(dm68_check(&q));
	q.slot = 0;
	q.w = 650;
	CHECK(dm68_check(&q));
	q.w = 640;
	q.stride = 600;
	CHECK(dm68_check(&q));
	q.stride = 640;
	q.luma_pa = 0xfffff000;
	CHECK(dm68_check(&q));
	q.luma_pa = 0x1a000004;
	CHECK(dm68_check(&q));
	/* the caller's reference and destination: aligned, whole below 4 GiB */
	q.luma_pa = 0x1a000000;
	q.ref_pa = 0x1b000000;
	q.dst_pa = 0x1c000000;
	CHECK_EQ(dm68_check(&q), 0);
	q.ref_pa = 0x1b000004;
	CHECK(dm68_check(&q));
	q.ref_pa = 0xfffd0000;
	CHECK(dm68_check(&q));
	q.ref_pa = 0x1b000000;
	q.dst_pa = 0xfffff000;
	CHECK(dm68_check(&q));
	/* an address whose end wraps past 2^64 is still past 4 GiB */
	q.dst_pa = 0x1c000000;
	q.luma_pa = 0xfffffffffffff000ull;
	CHECK(dm68_check(&q));
	q.luma_pa = 0x1a000000;
	q.ref_pa = 0xfffffffffffc0000ull;
	CHECK(dm68_check(&q));
	q.ref_pa = 0x1b000000;
	q.dst_pa = 0xfffffffffffc0000ull;
	CHECK(dm68_check(&q));
	q.dst_pa = 0x1c000000;
	/* the buffer width (stride / 2) is 13 bits: 16376 bytes at most */
	q.stride = 16376;
	CHECK_EQ(dm68_check(&q), 0);
	q.stride = 16384;
	CHECK(dm68_check(&q));
}

int main(void)
{
	/* the user-space side (vigil) has the same layout on ARM and AArch64 */
	CHECK_EQ(sizeof(struct dei_motion_req), 192);
	CHECK_EQ(offsetof(struct dei_motion_req, luma_pa), 8);
	CHECK_EQ(offsetof(struct dei_motion_req, ref_pa), 16);
	CHECK_EQ(offsetof(struct dei_motion_req, dst_pa), 24);
	CHECK_EQ(offsetof(struct dei_motion_req, w), 32);
	CHECK_EQ(offsetof(struct dei_motion_req, status), 40);
	CHECK_EQ(offsetof(struct dei_motion_req, map), 56);
	test_job();
	test_shape_and_checks();
	TEST_DONE();
}
