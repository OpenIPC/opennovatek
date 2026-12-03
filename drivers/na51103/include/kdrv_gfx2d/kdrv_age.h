/* SPDX-License-Identifier: GPL-2.0 */
/*
 * AGE (the 2D graphics engine at 0xF03A0000, "nvt,age"): open_kdrv_age's
 * exports and the job configuration open_kflow_gfx queues with them.
 *
 * Layouts are the vendor kdrv_age.ko / kflow_gfx.ko ones (kflow_gfx's
 * "AGE_flow_job_cfg" cache holds 0xfc-byte configurations: source 1,
 * source 2, destination, blending, status, list). Field names follow
 * kflow_gfx's own debug print (dump_age_param) where it names them; the
 * bytes it does not name keep their offsets. See docs/gfx2d.md.
 */
#ifndef _KDRV_GFX2D_KDRV_AGE_H_
#define _KDRV_GFX2D_KDRV_AGE_H_

#include "kdrv_gfx2d.h"

/*
 * Pixel formats: [31:24] index in the engine's format table, [23:16]
 * flags (bit 22 RGB order swapped, bit 20 VU order, [19:18] 1 for RGB),
 * [7:0] the engine's format code. kdrv_age's format table, by name.
 */
#define AGE_FMT_ARGB8888	0x05040005u
#define AGE_FMT_ARGB1555	0x09040009u
#define AGE_FMT_RGBA5551	0x0b04000bu
#define AGE_FMT_RGB888		0x0d44000du
#define AGE_FMT_BGR888		0x0d04000du
#define AGE_FMT_R_G_B		0x10440010u	/* planar */
#define AGE_FMT_YUV444		0x14000014u	/* packed */
#define AGE_FMT_Y_UV_420	0x15000015u	/* NV12 */
#define AGE_FMT_Y_VU_420	0x1d100015u	/* NV21 */
#define AGE_FMT_Y8		0x2500001du
#define AGE_FMT_UYVY		0x28000020u
#define AGE_FMT_YUV_A		0x2c000024u

#define AGE_FMT_IDX(f)		((f) >> 24)
#define AGE_FMT_CODE(f)		((f) & 0xff)
#define AGE_FMT_IS_RGB(f)	((((f) >> 18) & 3) == 1)

/* src1 operation, src1.op */
enum age_src1_op {
	AGE_OP_PASS = 0,	/* copy */
	AGE_OP_FLIP_ROT = 1,	/* rotate / flip, src1.mode */
};

/* src1.mode for AGE_OP_FLIP_ROT: rotation, +4 with a horizontal flip first */
enum age_rot {
	AGE_ROT_0 = 0, AGE_ROT_90, AGE_ROT_180, AGE_ROT_270,
	AGE_ROT_H_0, AGE_ROT_H_90, AGE_ROT_H_180, AGE_ROT_H_270,
	AGE_ROT_MAX
};

/* source 1, 0x30 bytes */
struct age_src1 {
	uint8_t en;		/* 0x00 */
	uint8_t rsv0[3];
	uint32_t addr[3];	/* 0x04 one per plane */
	uint8_t ddr_id;		/* 0x10 */
	uint8_t rsv1;
	uint16_t width;		/* 0x12 */
	uint16_t height;	/* 0x14 */
	uint16_t lofs[3];	/* 0x16 line offsets in bytes, one per plane */
	uint32_t fmt;		/* 0x1c AGE_FMT_* */
	uint32_t type;		/* 0x20 YUV range / matrix (0 full, 1 BT601, 2 BT709) */
	uint32_t op;		/* 0x24 enum age_src1_op */
	uint32_t mode;		/* 0x28 enum age_rot */
	uint8_t alpha[2];	/* 0x2c constant alpha (formats without alpha) */
	uint8_t rsv2[2];
};

/* source 2: a picture, or the pattern generator (pat_en), 0x6c bytes */
struct age_src2 {
	uint8_t en;		/* 0x00 */
	uint8_t pat_en;		/* 0x01 1: no picture, a colour (mode 0) or gradient (mode 1) */
	uint8_t rsv0[2];
	uint32_t addr[3];	/* 0x04 */
	uint8_t ddr_id;		/* 0x10 */
	uint8_t rsv1;
	uint16_t width;		/* 0x12 */
	uint16_t height;	/* 0x14 */
	uint16_t lofs[3];	/* 0x16 */
	uint32_t fmt;		/* 0x1c */
	uint32_t type;		/* 0x20 */
	uint32_t mode;		/* 0x24 pattern: 0 colour, 1 gradient */
	uint8_t data[0x40];	/* 0x28 mode 0: colour bytes 0..3; mode 1: 3 x 16-byte steps */
	uint8_t ext[2];		/* 0x68 */
	uint8_t rsv2[2];
};

/* destination, 0x28 bytes */
struct age_dst {
	uint32_t addr[3];	/* 0x00 */
	uint8_t ddr_id;		/* 0x0c */
	uint8_t rsv0[3];
	uint32_t fmt;		/* 0x10 */
	uint16_t lofs[3];	/* 0x14 */
	uint16_t rsv1;
	uint32_t type;		/* 0x1c */
	uint8_t dith_en;	/* 0x20 */
	uint8_t key[6];		/* 0x21 output colour key (en, value, ...) */
	uint8_t rsv2;
};

/* blending of source 1 over source 2, 0x2c bytes (kept, see README) */
struct age_blend {
	uint8_t en;		/* 0x00 */
	uint8_t src1_alpha[2];	/* 0x01 */
	uint8_t rsv0;
	uint8_t src1_key[4];	/* 0x04 */
	uint8_t b08[2];		/* 0x08 */
	uint8_t rsv1;
	uint8_t b0b[4];		/* 0x0b */
	uint8_t rsv2;
	uint32_t mode;		/* 0x10 0..3 */
	uint8_t b14;		/* 0x14 */
	uint8_t rsv3[3];
	uint8_t b18[6];		/* 0x18 */
	uint8_t rsv4[2];
	uint32_t type;		/* 0x20 blend type 0..13: none, clear, src, src_over, ... xor, dst */
	uint8_t b24[7];		/* 0x24 */
	uint8_t rsv5;
};

/* one job configuration, 0xfc bytes, on gfx2d_job_head.cfg_list */
struct age_job_cfg {
	struct age_src1 src1;	/* 0x00 */
	struct age_src2 src2;	/* 0x30 */
	struct age_dst dst;	/* 0x9c */
	struct age_blend blend;	/* 0xc4 */
	int32_t status;		/* 0xf0 enum gfx2d_job_sts */
	struct list_head list;	/* 0xf4 */
};

#ifdef __KERNEL__
int age_drv_eng_get_chip_num(void);
int age_drv_eng_get_eng_num(void);
/* queue a job: GFX2D_PUT_JOB_OK, or GFX2D_PUT_JOB_ERR (callback already called) */
int age_drv_ctl_put_job(struct gfx2d_job_head *head);
#endif

#endif /* _KDRV_GFX2D_KDRV_AGE_H_ */
