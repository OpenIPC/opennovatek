/* SPDX-License-Identifier: GPL-2.0 */
/*
 * /dev/videoenc (open_kflow_videoenc): the ioctls HDAL uses on the encode
 * flow -- opening and closing an encoder fd's hardware channel, the
 * engines' limits, the parameter set in use, TMNR, mask, OSG and the
 * reference buffers it hands the encoder.
 *
 * Layouts follow the NA51068 HDAL SDK's kflow_videoenc_h26x.h; the sizes
 * the NA51103 build's ioctl numbers encode were checked where the vendor
 * module shows them (FD_OPEN 8, MASK_PAL 28, OSG_RGB2YUV 16, OSG_WIN 48).
 * The physical addresses of the OSG graphic, the reference buffers and the
 * info buffer pool are unsigned long in the vendor build: the aarch64
 * kflow_videoenc.ko (0x01001900) copies 0x48-byte OSG windows (pa_addr an
 * 8-byte load at 32), 0x18-byte reference and info buffer requests
 * (addr_pa at 8, size at 16), so these structures grow in AArch64.
 * The driver matches commands by number and direction and copies at most
 * its own structure size, so a caller with a larger structure (the
 * NA51103 HW_SPEC_INFO is 0x104 bytes, 0x120 in the AArch64 release) gets
 * the leading part.
 */
#ifndef _KFLOW_VIDEOENC_H26X_H_
#define _KFLOW_VIDEOENC_H26X_H_

#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/ioctl.h>
#else
#include <stdint.h>
#include <sys/ioctl.h>
#endif
#include <kflow_common/h26x_param.h>
#include <nvt_abi.h>

typedef struct {
	uint32_t fd;
	uint32_t enable;
} FD_H26XENC_EN_INFO;

typedef struct {
	uint8_t luma_dn_en;
	uint8_t chroma_dn_en;
	uint8_t tmnr_fcs_en;
	uint8_t nr_str_y_3d;
	uint8_t nr_str_y_2d;
	uint8_t nr_str_c_3d;
	uint8_t nr_str_c_2d;
	uint8_t blur_str_y;
	uint8_t center_wzero_y_2d_en;
	uint8_t center_wzero_y_3d_en;
	uint8_t small_vibrat_supp_y_en;
	uint8_t avoid_residue_th_y;
	uint8_t avoid_residue_th_c;
	uint32_t y_base[8];
	uint8_t motion_level_th_y_k1;
	uint8_t motion_level_th_y_k2;
	uint8_t motion_level_th2_y_k1;
	uint8_t motion_level_th2_y_k2;
	uint8_t motion_level_th_c_k1;
	uint8_t motion_level_th_c_k2;
	uint32_t y_coefa[8];
	uint32_t y_coefb[8];
	uint32_t y_std[8];
	uint32_t cb_mean[8];
	uint32_t cb_std[8];
	uint32_t cr_mean[8];
	uint32_t cr_std[8];
	uint8_t lut_y_3d_1_th[4];
	uint8_t lut_y_3d_2_th[4];
	uint8_t lut_y_2d_th[4];
	uint8_t lut_c_3d_th[4];
	uint8_t lut_c_2d_th[4];
	uint8_t tmnr_fcs_str;
	uint8_t tmnr_fcs_th;
	uint8_t ref_cmpr_en;
	uint8_t err_compensate;
	uint8_t dithering_enable;
	uint8_t dithering_bit_y;
	uint8_t dithering_bit_cb;
	uint8_t dithering_bit_cr;
} H26XENC_TMNR_PARAM;

typedef struct {
	uint32_t fd;
	H26XENC_TMNR_PARAM st_tmnr_param;
} FD_H26XENC_TMNR_PARAM;

typedef struct {
	uint32_t pos_x;
	uint32_t pos_y;
} H26XENC_MASK_POS;

typedef struct {
	uint8_t mask_idx;		/* 0..7 */
	uint8_t enable;
	uint8_t mosaic_en;
	uint8_t line_hit_opt;		/* 0 inside, 1 outside, 2 border */
	uint32_t alpha;			/* 0..256 */
	H26XENC_MASK_POS st_pos[4];
	uint8_t pal_sel;
} H26XENC_MASK_WIN;

typedef struct {
	uint32_t fd;
	H26XENC_MASK_WIN st_mask_win;
} FD_H26XENC_MASK_WIN;

typedef struct {
	uint8_t pal_y[8];
	uint8_t pal_cb[8];
	uint8_t pal_cr[8];
} H26XENC_MASK_PALETTE_TABLE;

typedef struct {
	uint32_t fd;
	H26XENC_MASK_PALETTE_TABLE st_mask_pal;
} FD_H26XENC_MASK_PALETTE_TABLE;

typedef struct {
	uint8_t mosaic_blk_w;
	uint8_t mosaic_blk_h;
} H26XENC_MASK_MOSAIC_BLOCK;

typedef struct {
	uint32_t fd;
	H26XENC_MASK_MOSAIC_BLOCK st_mask_mosaic_block;
} FD_H26XENC_MASK_MOSAIC_BLOCK;

typedef struct {
	uint8_t type;			/* 0 argb1555, 1 argb8888, ... */
	uint32_t width;
	uint32_t height;
	unsigned long pa_addr;		/* physical; unsigned long in the vendor build */
	uint16_t line_offset;
} H26XENC_OSG_GRAP;

typedef struct {
	uint8_t mode;			/* 0 OSG, 1 mask */
	uint32_t pos_x;
	uint32_t pos_y;
	uint8_t bg_alpha;		/* 0..7 */
	uint8_t fg_alpha;		/* 0..7 */
} H26XENC_OSG_DISP;

typedef struct {
	uint8_t enable;
	uint8_t gcac_blk_width;
	uint8_t gcac_blk_height;
} H26XENC_OSG_GCAC;

typedef struct {
	uint8_t osg_idx;
	uint8_t enable;
	H26XENC_OSG_GRAP st_grap;
	H26XENC_OSG_DISP st_disp;
	H26XENC_OSG_GCAC st_gcac;
} H26XENC_OSG_WIN;

typedef struct {
	uint32_t fd;
	H26XENC_OSG_WIN st_osg_win;
} FD_H26XENC_OSG_WIN;

typedef struct {
	uint8_t rgb_to_yuv[3][3];
} H26XENC_OSG_RGB2YUV;

typedef struct {
	uint32_t fd;
	H26XENC_OSG_RGB2YUV st_osg_rgb2yuv;
} FD_H26XENC_OSG_RGB2YUV;

typedef struct {
	unsigned int buf_id;
	unsigned int chip_id;
	unsigned long addr_pa;
	unsigned int size;
	unsigned int ddr_no;
} H26XENC_REF_BUFFER_INFO;

/* the encoder's info buffer pool (h26x_enc_set_info_pool), ioctl 150 */
typedef struct {
	unsigned int chip_id;
	unsigned long addr_pa;
	unsigned int size;
} H26XENC_INFO_BUFFER_INFO;

typedef struct {
	unsigned int h26x_fd;		/* 0: none */
	unsigned int jpeg_fd;		/* 0: none */
} KFLOW_VIDEOENC_FD_INFO;

typedef struct {
	unsigned int w, h;
} venc_dim_t;

#define VENC_BUFTYPE_WORDS	5	/* (MAX_VPD_BUFTYPE_COUNT 0x99 + 31) / 32 */

typedef struct {
	struct {
		venc_dim_t min_dim, max_dim, align, align_compress;
	} h264, h265;
	struct {
		unsigned int type_support_bit_array[VENC_BUFTYPE_WORDS];
		unsigned int in_buf_addr_align_level;
		unsigned int out_bs_addr_align_level;
		unsigned int qp_map_unit;
		unsigned int roi_win_max_num;
		unsigned int osg_win_max_num;
		unsigned int osg_pal_max_num;
		unsigned int mot_buf_max_num;
	} h26x;
	struct {
		unsigned int type_support_bit_array[VENC_BUFTYPE_WORDS];
		venc_dim_t min_dim, max_dim, align;
		unsigned int in_buf_addr_align_level;
		unsigned int out_bs_addr_align_level;
	} jpeg;
	struct {
		unsigned int frame_type_support_bit_array[VENC_BUFTYPE_WORDS];
		unsigned int pattern_type_support_bit_array[VENC_BUFTYPE_WORDS];
	} osg;
} KFLOW_VIDEOENC_HW_SPEC_INFO;

typedef enum {
	VDOENC_ENC_PARAM,
	VDOENC_H26X_FEATURE,
	VDOENC_VUI_PARAM,
	VDOENC_DEBLOCK_PARAM,
	VDOENC_RATE_CONTROL,
	VDOENC_USR_QP_CONFIG,
	VDOENC_SLICE_SPLIT_CONFIG,
	VDOENC_MASK_WIN_CONFIG,
	VDOENC_MASK_INIT_CONFIG,
	VDOENC_ENC_GDR_CONFIG,
	VDOENC_ROI_CONFIG,
	VDOENC_ROW_RC_CONFIG,
	VDOENC_AQ_CONFIG,
	VDOENC_LPM_CONFIG,
	VDOENC_RND_CONFIG,
	VDOENC_OSG_WIN_CONFIG,
	VDOENC_OSG_INIT_CONFIG,
	VDOENC_MOTION_AQ_CONFIG,
	VDOENC_TMNR_CONFIG,
	MAX_VDOENC_PARAM_COUNT
} VG_VDOENC_PARAM_ID;

typedef struct {
	uint32_t fd;
	VG_VDOENC_PARAM_ID param_id;	/* in */
	union {				/* out: that block of the parameter set in use */
		char param_union;
		VG_ENC_BUF_PARAM enc_buf_param;
		VG_H26XENC_FEATURE enc_feature;
		VG_H26XENC_VUI vui;
		VG_H26XENC_DEBLOCK deblock;
		VG_H26XENC_RATE_CONTROL rate_control;
		VG_H26XENC_USR_QP usr_qp;
		VG_H26XENC_SLICE_SPLIT slice_split;
		VG_H26XENC_GDR gdr;
		VG_H26XENC_ROI roi;
		VG_H26XENC_ROW_RC row_rc;
		VG_H26XENC_AQ aq;
		VG_H26XENC_LPM lpm;
		VG_H26XENC_RND rnd;
		VG_H26XENC_MOTION_AQ motion_aq;
	};
} KFLOW_VIDEOENC_H26X_PARAM;

#define H26X_ENC_MAGIC		'e'

#define KFLOW_VIDEOENC_IOC_FD_OPEN		_IOWR(H26X_ENC_MAGIC, 100, KFLOW_VIDEOENC_FD_INFO)
#define KFLOW_VIDEOENC_IOC_FD_CLOSE		_IOWR(H26X_ENC_MAGIC, 101, KFLOW_VIDEOENC_FD_INFO)
#define KFLOW_VIDEOENC_IOC_GET_HW_SPEC_INFO	_IOWR(H26X_ENC_MAGIC, 102, KFLOW_VIDEOENC_HW_SPEC_INFO)
#define KFLOW_VIDEOENC_IOC_GET_H26X_PARAM	_IOWR(H26X_ENC_MAGIC, 104, KFLOW_VIDEOENC_H26X_PARAM)

#define H26X_ENC_IOC_SET_TMNR_ENABLE		_IOW(H26X_ENC_MAGIC, 110, FD_H26XENC_EN_INFO)
#define H26X_ENC_IOC_GET_TMNR_ENABLE		_IOWR(H26X_ENC_MAGIC, 110, FD_H26XENC_EN_INFO)
#define H26X_ENC_IOC_SET_TMNR_PARAM		_IOW(H26X_ENC_MAGIC, 111, FD_H26XENC_TMNR_PARAM)
#define H26X_ENC_IOC_GET_TMNR_PARAM		_IOWR(H26X_ENC_MAGIC, 111, FD_H26XENC_TMNR_PARAM)
#define H26X_ENC_IOC_SET_MASK_WIN		_IOW(H26X_ENC_MAGIC, 120, FD_H26XENC_MASK_WIN)
#define H26X_ENC_IOC_GET_MASK_WIN		_IOWR(H26X_ENC_MAGIC, 120, FD_H26XENC_MASK_WIN)
#define H26X_ENC_IOC_SET_MASK_PAL		_IOW(H26X_ENC_MAGIC, 121, FD_H26XENC_MASK_PALETTE_TABLE)
#define H26X_ENC_IOC_GET_MASK_PAL		_IOWR(H26X_ENC_MAGIC, 121, FD_H26XENC_MASK_PALETTE_TABLE)
#define H26X_ENC_IOC_SET_MASK_MOSAIC_SIZE	_IOW(H26X_ENC_MAGIC, 122, FD_H26XENC_MASK_MOSAIC_BLOCK)
#define H26X_ENC_IOC_GET_MASK_MOSAIC_SIZE	_IOWR(H26X_ENC_MAGIC, 122, FD_H26XENC_MASK_MOSAIC_BLOCK)
#define H26X_ENC_IOC_SET_OSG_RGB2YUV		_IOW(H26X_ENC_MAGIC, 130, FD_H26XENC_OSG_RGB2YUV)
#define H26X_ENC_IOC_GET_OSG_RGB2YUV		_IOWR(H26X_ENC_MAGIC, 130, FD_H26XENC_OSG_RGB2YUV)
#define H26X_ENC_IOC_SET_OSG_WIN		_IOW(H26X_ENC_MAGIC, 131, FD_H26XENC_OSG_WIN)
#define H26X_ENC_IOC_GET_OSG_WIN		_IOWR(H26X_ENC_MAGIC, 131, FD_H26XENC_OSG_WIN)

#define H26X_ENC_IOC_SET_BUFFER_INFO		_IOW(H26X_ENC_MAGIC, 140, H26XENC_REF_BUFFER_INFO)
#define H26X_ENC_IOC_GET_BUFFER_INFO		_IOWR(H26X_ENC_MAGIC, 140, H26XENC_REF_BUFFER_INFO)
#define H26X_ENC_IOC_RELEASE_BUFFER		_IOW(H26X_ENC_MAGIC, 141, H26XENC_REF_BUFFER_INFO)
#define H26X_ENC_IOC_SET_INFO_BUFFER_INFO	_IOW(H26X_ENC_MAGIC, 150, H26XENC_INFO_BUFFER_INFO)

/* JPEG OSG windows: the NA51103 vendor module refuses them ("jpeg osg not support") */
#define JPEG_ENC_IOC_SET_OSG_WIN		_IOW(H26X_ENC_MAGIC, 150, FD_H26XENC_OSG_WIN)
#define JPEG_ENC_IOC_GET_OSG_WIN		_IOWR(H26X_ENC_MAGIC, 151, FD_H26XENC_OSG_WIN)

/* the vendor's numbers: AArch32 (NBD80N32RA-KL-V3), AArch64 (NBD80N36RA-KL-V3) */
NVT_ABI_SIZE(h26x_param_set, 468, 480);
NVT_ABI_OFFSET(h26x_param_set, usr_qp, 172, 176);
NVT_ABI_OFFSET(h26x_param_set, usr_qp.qp_map_addr, 176, 184);
NVT_ABI_OFFSET(h26x_param_set, slice_split, 180, 192);
NVT_ABI_OFFSET(h26x_param_set, row_rc, 360, 372);
NVT_ABI_OFFSET(h26x_param_set, aq, 372, 384);
NVT_ABI_OFFSET(h26x_param_set, param_ver, 464, 476);
NVT_ABI_SIZE(FD_H26XENC_OSG_WIN, 0x30, 0x48);
NVT_ABI_OFFSET(FD_H26XENC_OSG_WIN, st_osg_win.st_grap.pa_addr, 0x14, 0x20);
NVT_ABI_OFFSET(FD_H26XENC_OSG_WIN, st_osg_win.st_disp, 0x1c, 0x30);
NVT_ABI_SIZE(H26XENC_REF_BUFFER_INFO, 0x14, 0x18);
NVT_ABI_OFFSET(H26XENC_REF_BUFFER_INFO, size, 0x0c, 0x10);
NVT_ABI_SIZE(H26XENC_INFO_BUFFER_INFO, 0x0c, 0x18);
NVT_ABI_SIZE(FD_H26XENC_TMNR_PARAM, 0x138, 0x138);
NVT_ABI_SIZE(FD_H26XENC_MASK_WIN, 0x30, 0x30);
NVT_ABI_SIZE(KFLOW_VIDEOENC_H26X_PARAM, 0xa8, 0xa8);
NVT_ABI_VALUE(H26X_ENC_IOC_SET_OSG_WIN, 0x40306583, 0x40486583);
NVT_ABI_VALUE(H26X_ENC_IOC_SET_BUFFER_INFO, 0x4014658c, 0x4018658c);
NVT_ABI_VALUE(H26X_ENC_IOC_SET_INFO_BUFFER_INFO, 0x400c6596, 0x40186596);
NVT_ABI_VALUE(JPEG_ENC_IOC_GET_OSG_WIN, 0xc0306597, 0xc0486597);
NVT_ABI_VALUE(H26X_ENC_IOC_GET_TMNR_PARAM, 0xc138656f, 0xc138656f);

#endif
