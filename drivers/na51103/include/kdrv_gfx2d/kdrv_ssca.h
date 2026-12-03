/* SPDX-License-Identifier: GPL-2.0 */
/*
 * SSCA (the 2D scaler at 0xF0310000, "nvt,ssca"): open_kdrv_ssca's exports
 * and the job configuration open_kflow_gfx queues with them.
 *
 * Layouts are the vendor kdrv_ssca.ko / kflow_gfx.ko ones (kflow_gfx's
 * "SSCA_flow_job_cfg" cache holds 0x4c-byte configurations); the image
 * description is also what user space passes in IOCTL_GFX_SCA
 * (include/kflow_gfx/gfx_ioctl.h). See docs/gfx2d.md.
 */
#ifndef _KDRV_GFX2D_KDRV_SSCA_H_
#define _KDRV_GFX2D_KDRV_SSCA_H_

#include "kdrv_gfx2d.h"

/* pixel formats (the SSCA's own IN_FMT / OUT_FMT codes, kflow passes them through) */
enum ssca_fmt {
	SSCA_FMT_Y8 = 0,
	SSCA_FMT_422VYUY = 1,
	SSCA_FMT_422UYVY = 2,
	SSCA_FMT_422YUYV = 3,
	SSCA_FMT_422YVYU = 4,
	SSCA_FMT_420SP_UV = 5,		/* Y plane + interleaved UV plane */
	SSCA_FMT_420SP_VU = 6,
	SSCA_FMT_ARGB8888 = 7,
	SSCA_FMT_ARGB1555 = 8,
	SSCA_FMT_MAX
};

/* YUV range / matrix (YUV_IN_TYPE / YUV_OUT_TYPE) */
enum ssca_data_type {
	SSCA_TYPE_FRANGE = 0,		/* full range */
	SSCA_TYPE_BT601 = 1,
	SSCA_TYPE_BT709 = 2,
	SSCA_TYPE_MAX
};

/* operation of a configuration */
enum ssca_op {
	SSCA_OP_SCALE = 0,		/* the only one kflow_gfx uses */
	SSCA_OP_INTEGRAL = 1,		/* integral image of a Y8 picture */
};

/* one picture, 28 bytes (in_info / out_info) */
struct ssca_img {
	uint32_t addr[2];	/* 0x00 physical: Y (or packed), UV for 420SP */
	uint8_t ddr_id;		/* 0x08 */
	uint8_t rsv0;
	uint16_t width;		/* 0x0a pixels */
	uint16_t height;	/* 0x0c lines */
	uint16_t lofs;		/* 0x0e line offset in bytes (Y plane; UV uses the same) */
	uint32_t fmt;		/* 0x10 enum ssca_fmt */
	uint32_t data_type;	/* 0x14 enum ssca_data_type */
	uint8_t alpha;		/* 0x18 in: alpha value for YUV->ARGB; out: alpha_trans_th */
	uint8_t rsv1[3];
};

/* one job configuration, 0x4c bytes, on gfx2d_job_head.cfg_list */
struct ssca_job_cfg {
	uint32_t op;		/* 0x00 enum ssca_op */
	struct ssca_img in;	/* 0x04 */
	struct ssca_img out;	/* 0x20 */
	uint8_t wet_en;		/* 0x3c 1: wet replaces the 0xFF scaler weights (kflow leaves 0) */
	uint8_t wet;		/* 0x3d */
	uint8_t rsv[2];
	int32_t status;		/* 0x40 enum gfx2d_job_sts, set by the driver */
	struct list_head list;	/* 0x44 on the head's cfg_list */
};

#ifdef __KERNEL__
/* chips / engines served (1 / 1) */
int ssca_drv_eng_get_chip_num(void);
int ssca_drv_eng_get_eng_num(void);
/* queue a job: GFX2D_PUT_JOB_OK, or GFX2D_PUT_JOB_ERR (callback already called) */
int ssca_drv_ctl_put_job(struct gfx2d_job_head *head);
#endif

#endif /* _KDRV_GFX2D_KDRV_SSCA_H_ */
