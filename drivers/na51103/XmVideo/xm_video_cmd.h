/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_XmVideo: the hardware-independent part (also built on the host by
 * tests/xm_video_test.c): what each /dev/fvideodev command does, and the
 * I2C transfer it turns into.
 */
#ifndef XM_VIDEO_CMD_H
#define XM_VIDEO_CMD_H

#include <xm/xm_video.h>

enum xmv_op {
	XMV_OP_NONE,		/* unknown command */
	XMV_OP_READ,		/* one-byte register read */
	XMV_OP_WRITE,		/* one-byte register write */
	XMV_OP_IGNORE,		/* argument copied in, nothing done */
	XMV_OP_ZERO,		/* argument copied in, .data = 0 copied back */
};

enum xmv_bus {
	XMV_BUS_MAIN = 0,	/* g_I2C */
	XMV_BUS_SECOND = 1,	/* g_I2C1 */
};

struct xmv_cmd {
	enum xmv_op op;
	enum xmv_bus bus;
	unsigned int arg_size;	/* bytes copied from user space */
};

static inline struct xmv_cmd xmv_decode(unsigned int cmd)
{
	struct xmv_cmd c = { XMV_OP_NONE, XMV_BUS_MAIN, 0 };

	switch (cmd) {
	case FVIDEO_READ_REG:
	case FVIDEO_READ_REG1:
		c.op = XMV_OP_READ;
		break;
	case FVIDEO_WRITE_REG:
	case FVIDEO_WRITE_REG1:
		c.op = XMV_OP_WRITE;
		break;
	case FVIDEO_WRITE_TABLE:
		c.op = XMV_OP_IGNORE;
		c.arg_size = sizeof(struct fvideo_table);
		return c;
	case FVIDEO_SPREAD_REG:
		c.op = XMV_OP_ZERO;
		break;
	case FVIDEO_SPWRITE_REG:
		c.op = XMV_OP_IGNORE;
		break;
	default:
		return c;
	}
	c.arg_size = sizeof(struct fvideo_reg);
	if (cmd == FVIDEO_READ_REG1 || cmd == FVIDEO_WRITE_REG1)
		c.bus = XMV_BUS_SECOND;
	return c;
}

/* the 7-bit I2C address of a request: chip_addr is the 8-bit one */
static inline unsigned short xmv_addr7(const struct fvideo_reg *r)
{
	return (r->chip_addr & 0xff) >> 1;
}

/* write: the two bytes on the wire after the address */
static inline void xmv_write_buf(const struct fvideo_reg *r, unsigned char buf[2])
{
	buf[0] = r->reg & 0xff;
	buf[1] = r->data & 0xff;
}

/*
 * A read's result: the byte the chip returned, or FVIDEO_READ_FAILED when
 * the transfer did not complete (ok == 0). The vendor reports a failed
 * read this way, with the ioctl itself succeeding.
 */
static inline unsigned int xmv_read_result(int ok, unsigned char byte)
{
	return ok ? byte : FVIDEO_READ_FAILED;
}

/*
 * The video chips' reference clocks: the vendor sets, for host chip 0,
 * these four (clock, pad) pairs in this order, each clock parented to
 * pll9 at XMV_EXTCLK_RATE and its pad's drive to level 1 (the pad ids are
 * PAD_DS values: 0x368 + 4n).
 */
#define XMV_EXTCLK_RATE		27000000
#define XMV_EXTCLK_PARENT	"pll9"
#define XMV_EXTCLK_STEPS	4
#define XMV_PAD_DS_BASE		0x368
#define XMV_PAD_DRIVE		1

static inline const char *xmv_extclk_name(unsigned int step)
{
	return (step & 1) ? "extclk2" : "extclk";
}

static inline unsigned int xmv_extclk_pad(unsigned int step)
{
	return XMV_PAD_DS_BASE + 4 * step;
}

#endif
