// SPDX-License-Identifier: GPL-2.0
/* Host tests for open_kdrv_hwcopy: request checks and register programming. */
#include "host.h"
#include "../kdrv_hwcopy/hwcopy_logic.h"

/* a fake register file the programmed writes land in */
static u32 regs[0x100 / 4];

static int run(const struct hwcopy_request *req)
{
	struct hwcp_write w[HWCP_MAX_WRITES];
	struct hwcp_job job;
	int i, n, r;

	memset(regs, 0, sizeof(regs));
	regs[HWCP_CTRL / 4] = 0xc0;	/* other CTRL bits survive the mode update */
	r = hwcp_job_from_request(&job, req);
	if (r)
		return r;
	n = hwcp_program(&job, regs[HWCP_CTRL / 4], w);
	CHECK(n <= HWCP_MAX_WRITES);
	for (i = 0; i < n; i++)
		regs[w[i].off / 4] = w[i].val;
	/* start is the last write */
	CHECK_EQ(w[n - 1].off, HWCP_START);
	CHECK_EQ(w[n - 1].val, 1);
	return 0;
}

#define R(off) regs[(off) / 4]

static void test_linear_copy(void)
{
	struct hwcopy_mem dst = { HWCOPY_MEM_DST, 0x10200000, 0, 0, 0, NULL };
	struct hwcopy_mem src = { HWCOPY_MEM_SRC, 0x10100000, 0, 0, 0, &dst };
	struct hwcopy_data d = { 0, 0x123460 };
	struct hwcopy_request req = { HWCOPY_LINEAR_COPY, &src, &d };

	CHECK_EQ(run(&req), E_OK);
	CHECK_EQ(R(HWCP_SRC_ADDR_L), 0x10100000);
	CHECK_EQ(R(HWCP_SRC_ADDR_H), 0);
	CHECK_EQ(R(HWCP_DST_ADDR_L), 0x10200000);
	CHECK_EQ(R(HWCP_LENGTH), 0x123460);
	CHECK_EQ(R(HWCP_CTRL), 0xc2);
	CHECK_EQ(R(HWCP_SRC_LOFF), 0);	/* only for block copy */
	CHECK_EQ(R(HWCP_DST_LOFF), 0);

	/* order of the list does not matter */
	src.next = NULL;
	dst.next = &src;
	req.mem = &dst;
	CHECK_EQ(run(&req), E_OK);
	CHECK_EQ(R(HWCP_SRC_ADDR_L), 0x10100000);

	d.length = 0;
	CHECK_EQ(run(&req), E_PAR);
	d.length = HWCP_LENGTH_MAX + 1;
	CHECK_EQ(run(&req), E_PAR);
	d.length = 64;
	req.mem = &src;		/* no destination */
	CHECK_EQ(run(&req), E_PAR);
}

static void test_linear_set(void)
{
	struct hwcopy_mem dst = { HWCOPY_MEM_DST, 0x2000000, 0, 0, 0, NULL };
	struct hwcopy_data d = { 0xdeadbeef, 4096 };
	struct hwcopy_request req = { HWCOPY_LINEAR_SET, &dst, &d };

	CHECK_EQ(run(&req), E_OK);
	CHECK_EQ(R(HWCP_DST_ADDR_L), 0x2000000);
	CHECK_EQ(R(HWCP_LENGTH), 4096);
	CHECK_EQ(R(HWCP_PATTERN), 0xdeadbeef);
	CHECK_EQ(R(HWCP_CTRL), 0xc0);
	CHECK_EQ(R(HWCP_SRC_ADDR_L), 0);
	req.data = NULL;
	CHECK_EQ(run(&req), E_PAR);
}

static void test_block(void)
{
	struct hwcopy_mem dst = { HWCOPY_MEM_DST, 0x3000000, 1920, 640, 360, NULL };
	struct hwcopy_mem src = { HWCOPY_MEM_SRC, 0x4000000, 1280, 640, 360, &dst };
	struct hwcopy_data d = { 0x10801080, 0 };
	struct hwcopy_request req = { HWCOPY_BLOCK_COPY, &src, &d };

	CHECK_EQ(run(&req), E_OK);
	CHECK_EQ(R(HWCP_SRC_LOFF), 1280);
	CHECK_EQ(R(HWCP_DST_LOFF), 1920);
	CHECK_EQ(R(HWCP_LINES), 360);
	CHECK_EQ(R(HWCP_WIDTH), 640);
	CHECK_EQ(R(HWCP_CTRL), 0xc3);

	/* block size comes from the source */
	dst.width = 10;
	dst.height = 10;
	CHECK_EQ(run(&req), E_OK);
	CHECK_EQ(R(HWCP_LINES), 360);

	src.lineoffset = 1282;	/* not a multiple of 4 */
	CHECK_EQ(run(&req), E_PAR);
	src.lineoffset = 1280;
	src.height = 0x4000;	/* 14 bits */
	CHECK_EQ(run(&req), E_PAR);
	src.height = 360;

	req.cmd = HWCOPY_BLOCK_SET;
	req.mem = &dst;
	dst.width = 640;
	dst.height = 360;
	CHECK_EQ(run(&req), E_OK);
	CHECK_EQ(R(HWCP_DST_LOFF), 1920);
	CHECK_EQ(R(HWCP_LINES), 360);
	CHECK_EQ(R(HWCP_WIDTH), 640);
	CHECK_EQ(R(HWCP_PATTERN), 0x10801080);
	CHECK_EQ(R(HWCP_SRC_LOFF), 0);
	CHECK_EQ(R(HWCP_CTRL), 0xc1);
	dst.width = 0;
	CHECK_EQ(run(&req), E_PAR);
}

static void test_bad(void)
{
	struct hwcopy_mem a = { HWCOPY_MEM_DST, 0x1000, 0, 0, 0, NULL };
	struct hwcopy_mem b = { HWCOPY_MEM_DST, 0x2000, 0, 0, 0, NULL };
	struct hwcopy_mem c = { HWCOPY_MEM_SRC, 0x3000, 0, 0, 0, NULL };
	struct hwcopy_data d = { 0, 64 };
	struct hwcopy_request req = { HWCOPY_LINEAR_COPY, &a, &d };

	CHECK_EQ(run(NULL), E_NOEXS);
	a.next = &b;		/* two destinations */
	CHECK_EQ(run(&req), E_PAR);
	a.next = &c;
	c.next = &b;		/* three buffers */
	CHECK_EQ(run(&req), E_PAR);
	c.next = NULL;
	CHECK_EQ(run(&req), E_OK);
	c.type = 7;
	CHECK_EQ(run(&req), E_PAR);
	c.type = HWCOPY_MEM_SRC;
	req.cmd = 4;
	CHECK_EQ(run(&req), E_PAR);
}

int main(void)
{
	test_linear_copy();
	test_linear_set();
	test_block();
	test_bad();
	TEST_DONE();
}
