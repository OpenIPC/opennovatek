/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51068 (NT9832x) 2D graphics: the GM2D engine and the SSCA scaler as
 * the user library (libgm2d, statically linked in Xiongmai's Sofia) drives
 * them through /dev/gm2d.
 *
 * The ioctl numbers, register offsets, the shared command buffer and
 * struct gm2d_hw_info are restated from the NT9832x SDK v1.02.024's GPL
 * headers (k_driver/include/kdrv_gfx2d/gm2d_if.h, kdrv_gfx2d_lmt.h,
 * u_driver/source/2d_lib/ft2driver_gm2d.h; Novatek). The command list
 * encoding is what libgm2d writes (docs/gm2d.md).
 *
 * Used by the kernel module, the host tests and tools/gm2d.c.
 */
#ifndef _NA51068_GM2D68_H
#define _NA51068_GM2D68_H

#ifdef __KERNEL__
#include <linux/ioctl.h>
#else
#include <sys/ioctl.h>
#endif

#define GM2D_DEV_NODE		"/dev/gm2d"
#define GM2D_MAGIC		0x20190903u	/* the engine's ID register */

/* ---- /dev/gm2d ---- */

/* every number is _IOW('T', nr, unsigned int); the argument is the value */
#define GM2D_CHECK_IDLE			_IOW('T', 1, unsigned int)	/* chip */
#define GM2D_START_BLOCK		_IOW('T', 3, unsigned int)	/* chip */
#define GM2D_RESET			_IOW('T', 5, unsigned int)	/* chip */
#define GM2D_PRINT_PHY			_IOW('T', 7, unsigned int)
#define GM2D_ARGB1555_BILINEAR_SCALE_DOWN _IOW('T', 9, unsigned int)
#define GM2D_SET_BILINEAR_BUFFER	_IOW('T', 10, unsigned int)
#define GM2D_ARGB1555_TO_YUV422		_IOW('T', 11, unsigned int)
#define GM2D_YUV422_TO_ARGB1555		_IOW('T', 12, unsigned int)
#define GM2D_GET_HW_INFO		_IOW('T', 15, unsigned int)	/* struct gm2d_hw_info * */
#define SSCA_GET_HW_INFO		_IOW('T', 16, unsigned int)	/* struct gm2d_hw_info * */
#define SSCA_SET_HW_CLK			_IOW('T', 17, unsigned int)
#define GM2D_GET_2D_LIB_LOCK		_IOW('T', 18, unsigned int)	/* GM2D_LOCK_* */
#define GM2D_REL_2D_LIB_LOCK		_IOW('T', 19, unsigned int)
#define SSCA_DIS_HW_CLK			_IOW('T', 20, unsigned int)
#define SSCA_GET_CLK_GATING		_IOW('T', 21, unsigned int)

#define GM2D_LOCK_LL_CMD		1
#define GM2D_LOCK_FIRE_CMD		2

/*
 * mmap(): exactly GM2D_MAP_SIZE bytes at offset chip * GM2D_MAP_SIZE (only
 * chip 0 exists): the shared command buffer (GM2D_SHARED_SIZE), then the
 * engine's first register page.
 */
#define GM2D_SHARED_SIZE	0x5000
#define GM2D_IO_SIZE		0x1000
#define GM2D_MAP_SIZE		(GM2D_SHARED_SIZE + GM2D_IO_SIZE)
#define GM2D_MAX_CHIP		4

#define GM2D_CWORDS		2048		/* words per command buffer */

/* At the start of the mapping; the user prepares, START_BLOCK runs. */
struct gm2d_shared {
	unsigned int cbuffer[2][GM2D_CWORDS];	/* 0x0000, 0x2000 */
	unsigned int hw_running;		/* 0x4000 */
	unsigned int sw_buffer;			/* 0x4004 buffer being prepared */
	unsigned int sw_ready;			/* 0x4008 its words */
	unsigned int sw_preparing;		/* 0x400C */
	unsigned int num_starts;		/* 0x4010 */
	unsigned int num_interrupts;		/* 0x4014 */
	unsigned int num_waits;			/* 0x4018 */
	unsigned int sw_now;			/* 0x401C a user pointer */
	unsigned int chip;			/* 0x4020 */
};

/* GM2D_GET_HW_INFO fills the first 13 bytes, SSCA_GET_HW_INFO 16..66 */
struct gm2d_hw_info {
	unsigned char image_width_align;		/* 0 */
	unsigned char image_line_offset;
	unsigned char image_addr_align;
	unsigned char image_rotate_90;
	unsigned char image_rotate_180;
	unsigned char image_rotate_270;
	unsigned char image_rotate_flip_x;
	unsigned char image_rotate_flip_y;
	unsigned char image_src_argb1555_support;
	unsigned char image_src_argb8888_support;
	unsigned char image_src_yuv422_support;
	unsigned char image_dst_argb1555_support;
	unsigned char image_dst_argb8888_support;	/* 12 */
	unsigned int  ssca_input_min_width;		/* 16 */
	unsigned int  ssca_input_min_height;
	unsigned int  ssca_input_max_width;
	unsigned int  ssca_input_max_height;
	unsigned int  ssca_output_min_width;
	unsigned int  ssca_output_min_height;
	unsigned int  ssca_output_max_width;
	unsigned int  ssca_output_max_height;		/* 44 */
	unsigned char ssca_image_width_yuv422_align;	/* 48 */
	unsigned char ssca_image_width_yuv420_align;
	unsigned char ssca_image_height_yuv420_align;
	unsigned char ssca_image_line_offset_yuv422;
	unsigned char ssca_image_line_offset_yuv420;
	unsigned char ssca_image_line_offset_y8;
	unsigned char ssca_image_line_offset_argb8888;
	unsigned char ssca_image_line_offset_argb1555;
	unsigned char ssca_image_addr_align;		/* 56 */
	unsigned char ssca_image_src_yuv422_support;
	unsigned char ssca_image_src_yuv420_support;
	unsigned char ssca_image_src_y8_support;
	unsigned char ssca_image_src_argb8888_support;
	unsigned char ssca_image_src_argb1555_support;
	unsigned char ssca_image_dst_yuv422_support;
	unsigned char ssca_image_dst_yuv420_support;
	unsigned char ssca_image_dst_y8_support;
	unsigned char ssca_image_dst_argb8888_support;
	unsigned char ssca_image_dst_argb1555_support;	/* 66 */
};

/* ---- GM2D registers (window 0xFAA00000) ---- */

#define GM2D_TARGET_MODE	0x00	/* [31] set, [3:0] GM2D_FMT_* */
#define GM2D_TARGET_BLEND	0x04	/* [31:16] dst factor, [15:0] src factor */
#define GM2D_TARGET_BAR		0x08	/* target address */
#define GM2D_TARGET_STRIDE	0x0C	/* bytes */
#define GM2D_TARGET_RESOLXY	0x10	/* [31:16] height, [15:0] width */
#define GM2D_DST_COLORKEY	0x14
#define GM2D_CLIPMIN		0x18	/* [31:16] y, [15:0] x */
#define GM2D_CLIPMAX		0x1C	/* exclusive */
#define GM2D_DRAW_CMD		0x20	/* GM2D_DRAW_* */
#define GM2D_DRAW_STARTXY	0x24	/* [31:16] y, [15:0] x */
#define GM2D_DRAW_ENDXY		0x28	/* inclusive */
#define GM2D_DRAW_COLOR		0x2C	/* ARGB8888 */
#define GM2D_BLIT_CMD		0x30	/* GM2D_BLIT_* */
#define GM2D_BLIT_SRCADDR	0x34
#define GM2D_BLIT_SRCRESOL	0x38	/* [31:16] height, [15:0] width */
#define GM2D_BLIT_SRCSTRIDE	0x3C
#define GM2D_BLIT_SRCCOLORKEY	0x40
#define GM2D_BLIT_FG_COLOR	0x44
#define GM2D_BLIT_DSTADDR	0x48	/* [31:16] y, [15:0] x of source pixel (0,0) */
#define GM2D_BLIT_DSTYXSIZE	0x4C	/* scaled: [31:16] height, [15:0] width */
#define GM2D_BLIT_SCALE_YFN	0x50	/* source / destination << 14 */
#define GM2D_BLIT_SCALE_XFN	0x54
#define GM2D_SHADERBASE		0x58
#define GM2D_SHADERCTRL		0x5C
#define GM2D_IDREG		0xEC
#define GM2D_CMDADDR		0xF0	/* list address; then */
#define GM2D_CMDSIZE		0xF4	/* its words: writing it starts the list */
#define GM2D_INTERRUPT		0xF8	/* the driver writes 2: acknowledge */
#define GM2D_STATUS		0xFC	/* [13:0] busy, [14] command filter error */
#define GM2D_SWAP_YUV		0x144
#define GM2D_REG_SIZE		0x150

#define GM2D_INT_ACK		2u
#define GM2D_STS_BUSY_ALL	0x3FFFu
#define GM2D_STS_CMD_FILTER_ERR	0x4000u

/* target and source formats (GM2D_MODE_T) */
#define GM2D_FMT_RGBX8888	0x0
#define GM2D_FMT_RGBA8888	0x1
#define GM2D_FMT_XRGB8888	0x2
#define GM2D_FMT_ARGB8888	0x3
#define GM2D_FMT_RGB565		0x4
#define GM2D_FMT_ARGB1555	0x5
#define GM2D_FMT_RGBA4444	0x6
#define GM2D_FMT_UYVY		0xD

#define GM2D_DRAW_LINE		1
#define GM2D_DRAW_FILL		2
#define GM2D_DRAW_PIXEL		3

/* BLIT_CMD: [3:0] source format, [22:20] rotation, [24:23] / [26:25] x / y scaling */
#define GM2D_BLIT_ROT_SHIFT	20
#define GM2D_BLIT_XSCALE_SHIFT	23
#define GM2D_BLIT_YSCALE_SHIFT	25
#define GM2D_ROT_NONE		0
#define GM2D_ROT_90		1	/* source (0,0) at the bottom left */
#define GM2D_ROT_180		2
#define GM2D_ROT_270		3	/* at the top right */
#define GM2D_ROT_MIRROR_X	4	/* left-right mirror, (0,0) at the top right */
#define GM2D_ROT_MIRROR_Y	5	/* upside down, (0,0) at the bottom left */
#define GM2D_SCALE_UP		1
#define GM2D_SCALE_DOWN		2
#define GM2D_SCALE_SHIFT	14

/* TARGET_BLEND factors (DirectFB's DSBF_*) */
#define GM2D_BF_ZERO		1
#define GM2D_BF_ONE		2
#define GM2D_BF_SRCCOLOR	3
#define GM2D_BF_INVSRCCOLOR	4
#define GM2D_BF_SRCALPHA	5
#define GM2D_BF_INVSRCALPHA	6
#define GM2D_BF_DESTALPHA	7
#define GM2D_BF_INVDESTALPHA	8
#define GM2D_BF_DESTCOLOR	9
#define GM2D_BF_INVDESTCOLOR	10
#define GM2D_BLEND_SRCCOPY	((GM2D_BF_ZERO << 16) | GM2D_BF_ONE)

/*
 * The command list: pairs of words (register, value). The register word:
 *   [12:0]  an offset: < 0x1000 a GM2D register, 0x1000 + n the SSCA's
 *           register n (its window 0xFD500000)
 *   [31]    wait for the GM2D to be idle first; on DRAW_CMD / BLIT_CMD the
 *           operation the registers describe runs
 *   [30]    wait for the SSCA to be idle first
 * libgm2d brackets an operation with (0x80000080, 0) ... (0xC0000080, 0)
 * and an SSCA job with (0x40000080, 0) ... SSCA CTRL = 2 ... (0x40000080, 0).
 */
#define GM2D_LL_WAIT_GM2D	0x80000000u
#define GM2D_LL_WAIT_SSCA	0x40000000u
#define GM2D_LL_NOP		0x80u
#define GM2D_LL_SSCA		0x1000u
#define GM2D_LL_OFF_MASK	0x1FFFu

/* ---- SSCA registers (window 0xFD500000; ssca_reg.h of the SDK) ---- */

#define SSCA_CTRL		0x00	/* [0] soft reset, [1] start */
#define SSCA_CFG		0x04	/* [3:0] in, [7:4] out format, [12] scale */
#define SSCA_INTEN		0x08	/* [31] frame end */
#define SSCA_INTSTS		0x0C	/* [31] frame end, write 1 to clear */
#define SSCA_IN_SIZE		0x20	/* [10:0] width, [28:16] height */
#define SSCA_STRIPE		0x24	/* [10:0] stripe size, [26:16] overlap */
#define SSCA_IN_LOFS		0x28
#define SSCA_IN_ADDR		0x2C
#define SSCA_OUT_SIZE		0x64
#define SSCA_OUT_LOFS		0x70
#define SSCA_OUT_ADDR		0x74
#define SSCA_RESET		0x9C	/* [0] the driver's reset pulse */
#define SSCA_REG_SIZE		0x100

#define SSCA_FMT_Y8		0
#define SSCA_FMT_UYVY		2
#define SSCA_FMT_420UV		5
#define SSCA_FMT_420VU		6
#define SSCA_FMT_ARGB8888	7
#define SSCA_FMT_ARGB1555	8

#endif
