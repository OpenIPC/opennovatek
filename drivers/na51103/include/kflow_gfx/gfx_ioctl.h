/* SPDX-License-Identifier: GPL-2.0 */
/*
 * /dev/kflow_gfx (open_kflow_gfx, vendor kflow_gfx.ko): the ioctls the
 * HDAL's hd_gfx_* functions use for the SSCA scaler and the AGE engine.
 *
 * No SDK has this header; numbers and layouts are the vendor module's
 * (gfx_flow_ioctl's command values, copy sizes and field copies) and the
 * ABI the stock App's statically linked HDAL (IOCTL_GFX_SCA,
 * IOCTL_GFX_AGE_COPY, ...) keeps. Builds in user space too
 * (tools/gfx_test.c). See docs/gfx2d.md.
 *
 * Both widths: the vendor's AArch64 kflow_gfx (v1.13, NBD80N36RA-KL-V3)
 * is the same source compiled LP64, its user pointers and the pictures'
 * physical addresses pointer-wide (uintptr_t here). Sizes in the comments
 * are AArch32 / AArch64, as its gfx_flow_ioctl and gfx_transfer_* copy
 * them (pinned in kflow_gfx.c).
 */
#ifndef _KFLOW_GFX_GFX_IOCTL_H_
#define _KFLOW_GFX_GFX_IOCTL_H_

#ifdef __KERNEL__
#include <linux/ioctl.h>
#include <linux/types.h>
#else
#include <stdint.h>
#include <sys/ioctl.h>
#endif

#define GFX_DEV_NAME		"kflow_gfx"
#define GFX_IOC_MAGIC		'G'
#define GFX_MAX_JOB_NUM		256	/* entries per ioctl */

/* SSCA: job_num scaling jobs, in[i] -> out[i] */
struct gfx_ssca_ioc {		/* 12 / 24 bytes */
	uint32_t job_num;
	uintptr_t p_in;		/* struct gfx_ssca_img[job_num] */
	uintptr_t p_out;	/* struct gfx_ssca_img[job_num] */
};

/*
 * an SSCA picture as user space passes it, 0x1c / 0x28 bytes: struct
 * ssca_img's fields (kdrv_ssca.h), the addresses pointer-wide
 */
struct gfx_ssca_img {
	uintptr_t addr[2];	/* physical: Y (or packed), UV for 420SP */
	uint8_t ddr_id;
	uint8_t rsv0;
	uint16_t width;
	uint16_t height;
	uint16_t lofs;
	uint32_t fmt;		/* enum ssca_fmt */
	uint32_t data_type;	/* enum ssca_data_type */
	uint8_t alpha;
	uint8_t rsv1[3];
};

/* AGE: job_num jobs; an array may be 0 when the operation does not use it */
struct gfx_age_ioc {		/* 20 / 40 bytes */
	uint32_t job_num;
	uintptr_t p_src1;	/* struct gfx_age_src1[]: copy, rotate */
	uintptr_t p_src2;	/* struct gfx_age_src2[]: copy, rect, line */
	uintptr_t p_blend;	/* struct gfx_age_blend[]: copy */
	uintptr_t p_dst;	/* struct gfx_age_dst[]: all */
};

/* what IOCTL_GFX_GET_SYSCAPS returns (the vendor's constant table; names are ours) */
struct gfx_syscaps {
	uint32_t max_scale_ratio;	/* 16 */
	uint32_t min_width;		/* 4 */
	uint32_t min_height;		/* 4 */
	uint32_t max_width;		/* 4096 */
	uint32_t max_height;		/* 4096 */
	uint32_t width_align;		/* 2 */
	uint32_t height_align;		/* 2 */
};

/* AArch32 / AArch64 numbers */
#define IOCTL_GFX_SCA			_IOWR(GFX_IOC_MAGIC, 1, struct gfx_ssca_ioc)	/* 0xC00C4701 / 0xC0184701 */
#define IOCTL_GFX_AGE_COPY		_IOWR(GFX_IOC_MAGIC, 2, struct gfx_age_ioc)	/* 0xC0144702 / 0xC0284702 */
#define IOCTL_GFX_AGE_DRAW_RECT		_IOWR(GFX_IOC_MAGIC, 3, struct gfx_age_ioc)	/* 0xC0144703 / 0xC0284703 */
#define IOCTL_GFX_AGE_DRAW_LINE		_IOWR(GFX_IOC_MAGIC, 4, struct gfx_age_ioc)	/* 0xC0144704 / 0xC0284704 */
#define IOCTL_GFX_AGE_ROTATE		_IOWR(GFX_IOC_MAGIC, 5, struct gfx_age_ioc)	/* 0xC0144705 / 0xC0284705 */
#define IOCTL_GFX_GET_SYSCAPS		_IOWR(GFX_IOC_MAGIC, 6, struct gfx_syscaps)	/* 0xC01C4706 */

/*
 * AGE pixel formats as user space passes them; kflow_gfx maps each to
 * the engine's code (AGE_FMT_* in kdrv_age.h), anything else is refused.
 */
#define GFX_AGE_UFMT_ARGB8888	0x03040003u
#define GFX_AGE_UFMT_ARGB1555	0x05040005u
#define GFX_AGE_UFMT_RGBA5551	0x07040007u
#define GFX_AGE_UFMT_BGR888	0x09040009u
#define GFX_AGE_UFMT_RGB888	0x09440009u
#define GFX_AGE_UFMT_R_G_B	0x0c44000cu
#define GFX_AGE_UFMT_YUV444	0x10000010u
#define GFX_AGE_UFMT_YUV_A	0x10040010u
#define GFX_AGE_UFMT_Y_UV_420	0x11000011u
#define GFX_AGE_UFMT_Y_VU_420	0x19100011u
#define GFX_AGE_UFMT_Y8		0x21000019u
#define GFX_AGE_UFMT_UYVY	0x2400001cu

/* source 1 as user space passes it, 0x34 / 0x48 bytes (offsets: AArch32) */
struct gfx_age_src1 {
	uint8_t en;		/* 0x00 */
	uint8_t rsv0[3];
	uintptr_t addr[3];	/* 0x04 (addr[2] not passed on) */
	uint8_t ddr_id;		/* 0x10 */
	uint8_t rsv1;
	uint16_t width;		/* 0x12 */
	uint16_t height;	/* 0x14 */
	uint16_t lofs[3];	/* 0x16 (lofs[2] not passed on) */
	uint32_t fmt;		/* 0x1c GFX_AGE_UFMT_* */
	uint32_t type;		/* 0x20 0..2 */
	uint32_t op;		/* 0x24 */
	uint32_t mode;		/* 0x28 */
	uint32_t rsv2;		/* 0x2c */
	uint8_t alpha[2];	/* 0x30 */
	uint8_t rsv3[2];
};

/* source 2, 0x6c / 0x80 bytes: struct age_src2's fields, fmt GFX_AGE_UFMT_* */
struct gfx_age_src2 {
	uint8_t en;
	uint8_t pat_en;
	uint8_t rsv0[2];
	uintptr_t addr[3];
	uint8_t ddr_id;
	uint8_t rsv1;
	uint16_t width;
	uint16_t height;
	uint16_t lofs[3];
	uint32_t fmt;
	uint32_t type;
	uint32_t mode;		/* 0 colour (data[0..3]), 1 gradient (3 x 16 bytes at data[0]) */
	uint8_t data[0x40];
	uint8_t ext[2];
	uint8_t rsv2[2];
};

/* blending, 0x2c bytes (rearranged into struct age_blend) */
struct gfx_age_blend {
	uint8_t en;		/* 0x00 */
	uint8_t src1_alpha;	/* 0x01 (both bytes of age_blend.src1_alpha) */
	uint8_t rsv0;
	uint8_t src1_key[4];	/* 0x03 */
	uint8_t b07[2];		/* 0x07 */
	uint8_t b09[4];		/* 0x09 */
	uint8_t rsv1[3];
	uint32_t mode;		/* 0x10 0..3 */
	uint8_t b14;		/* 0x14 */
	uint8_t rsv2[3];
	uint8_t b18[6];		/* 0x18 */
	uint8_t rsv3[2];
	uint32_t type;		/* 0x20 0..13 */
	uint8_t b24[7];		/* 0x24 */
	uint8_t rsv4;
};

/* destination, 0x28 / 0x38 bytes: struct age_dst's fields, fmt GFX_AGE_UFMT_* */
struct gfx_age_dst {
	uintptr_t addr[3];
	uint8_t ddr_id;
	uint8_t rsv0[3];
	uint32_t fmt;
	uint16_t lofs[3];
	uint16_t rsv1;
	uint32_t type;
	uint8_t dith_en;
	uint8_t key[6];
	uint8_t rsv2;
};

/*
 * The AArch32 layouts, for 32-bit callers of the AArch64 kernel
 * (compat_ioctl; nvt_compat.h): the same fields, user pointers and
 * physical addresses 32 bits. The blending block is laid out alike.
 */
struct gfx_ssca_ioc32 {		/* 12 bytes */
	uint32_t job_num;
	uint32_t p_in;
	uint32_t p_out;
};

struct gfx_age_ioc32 {		/* 20 bytes */
	uint32_t job_num;
	uint32_t p_src1, p_src2, p_blend, p_dst;
};

struct gfx_ssca_img32 {		/* 0x1c bytes */
	uint32_t addr[2];
	uint8_t ddr_id;
	uint8_t rsv0;
	uint16_t width;
	uint16_t height;
	uint16_t lofs;
	uint32_t fmt;
	uint32_t data_type;
	uint8_t alpha;
	uint8_t rsv1[3];
};

struct gfx_age_src1_32 {	/* 0x34 bytes */
	uint8_t en;
	uint8_t rsv0[3];
	uint32_t addr[3];
	uint8_t ddr_id;
	uint8_t rsv1;
	uint16_t width;
	uint16_t height;
	uint16_t lofs[3];
	uint32_t fmt;
	uint32_t type;
	uint32_t op;
	uint32_t mode;
	uint32_t rsv2;
	uint8_t alpha[2];
	uint8_t rsv3[2];
};

struct gfx_age_src2_32 {	/* 0x6c bytes */
	uint8_t en;
	uint8_t pat_en;
	uint8_t rsv0[2];
	uint32_t addr[3];
	uint8_t ddr_id;
	uint8_t rsv1;
	uint16_t width;
	uint16_t height;
	uint16_t lofs[3];
	uint32_t fmt;
	uint32_t type;
	uint32_t mode;
	uint8_t data[0x40];
	uint8_t ext[2];
	uint8_t rsv2[2];
};

struct gfx_age_dst32 {		/* 0x28 bytes */
	uint32_t addr[3];
	uint8_t ddr_id;
	uint8_t rsv0[3];
	uint32_t fmt;
	uint16_t lofs[3];
	uint16_t rsv1;
	uint32_t type;
	uint8_t dith_en;
	uint8_t key[6];
	uint8_t rsv2;
};

#define IOCTL_GFX_SCA32			_IOWR(GFX_IOC_MAGIC, 1, struct gfx_ssca_ioc32)	/* 0xC00C4701 */
#define IOCTL_GFX_AGE_COPY32		_IOWR(GFX_IOC_MAGIC, 2, struct gfx_age_ioc32)	/* 0xC0144702 */
#define IOCTL_GFX_AGE_DRAW_RECT32	_IOWR(GFX_IOC_MAGIC, 3, struct gfx_age_ioc32)
#define IOCTL_GFX_AGE_DRAW_LINE32	_IOWR(GFX_IOC_MAGIC, 4, struct gfx_age_ioc32)
#define IOCTL_GFX_AGE_ROTATE32		_IOWR(GFX_IOC_MAGIC, 5, struct gfx_age_ioc32)

#endif /* _KFLOW_GFX_GFX_IOCTL_H_ */
