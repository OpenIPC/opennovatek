// SPDX-License-Identifier: GPL-2.0
/* open_XmVideo: command decoding and I2C framing of /dev/fvideodev */
#include "host.h"
#include "../XmVideo/xm_video_cmd.h"

static void test_decode(void)
{
	struct xmv_cmd c;

	c = xmv_decode(FVIDEO_READ_REG);
	CHECK_EQ(c.op, XMV_OP_READ);
	CHECK_EQ(c.bus, XMV_BUS_MAIN);
	CHECK_EQ(c.arg_size, 12);
	c = xmv_decode(FVIDEO_READ_REG1);
	CHECK_EQ(c.op, XMV_OP_READ);
	CHECK_EQ(c.bus, XMV_BUS_SECOND);
	c = xmv_decode(FVIDEO_WRITE_REG);
	CHECK_EQ(c.op, XMV_OP_WRITE);
	CHECK_EQ(c.bus, XMV_BUS_MAIN);
	c = xmv_decode(FVIDEO_WRITE_REG1);
	CHECK_EQ(c.op, XMV_OP_WRITE);
	CHECK_EQ(c.bus, XMV_BUS_SECOND);
	c = xmv_decode(FVIDEO_WRITE_TABLE);
	CHECK_EQ(c.op, XMV_OP_IGNORE);
	CHECK_EQ(c.arg_size, 268);
	c = xmv_decode(FVIDEO_SPREAD_REG);
	CHECK_EQ(c.op, XMV_OP_ZERO);
	CHECK_EQ(c.arg_size, 12);
	c = xmv_decode(FVIDEO_SPWRITE_REG);
	CHECK_EQ(c.op, XMV_OP_IGNORE);
	CHECK_EQ(c.arg_size, 12);
	CHECK_EQ(xmv_decode(7).op, XMV_OP_NONE);
	CHECK_EQ(xmv_decode(0xc00c4800).op, XMV_OP_NONE);
	CHECK_EQ(sizeof(struct fvideo_reg), 12);
	CHECK_EQ(sizeof(struct fvideo_table), 268);
}

static void test_framing(void)
{
	/* only the low byte of each field counts, as in the vendor's ldrb */
	struct fvideo_reg r = { .chip_addr = 0x188, .reg = 0x1fe, .data = 0x2a5 };
	unsigned char buf[2];

	CHECK_EQ(xmv_addr7(&r), 0x44);	/* tp28xx at 0x88 */
	xmv_write_buf(&r, buf);
	CHECK_EQ(buf[0], 0xfe);
	CHECK_EQ(buf[1], 0xa5);
	CHECK_EQ(xmv_read_result(1, 0x12), 0x12);
	CHECK_EQ(xmv_read_result(0, 0x12), FVIDEO_READ_FAILED);
}

static void test_clock_plan(void)
{
	CHECK(!strcmp(xmv_extclk_name(0), "extclk"));
	CHECK(!strcmp(xmv_extclk_name(1), "extclk2"));
	CHECK(!strcmp(xmv_extclk_name(2), "extclk"));
	CHECK(!strcmp(xmv_extclk_name(3), "extclk2"));
	CHECK_EQ(xmv_extclk_pad(0), 0x368);
	CHECK_EQ(xmv_extclk_pad(3), 0x374);
	CHECK_EQ(XMV_EXTCLK_RATE, 0x019bfcc0);
}

int main(void)
{
	test_decode();
	test_framing();
	test_clock_plan();
	TEST_DONE();
}
