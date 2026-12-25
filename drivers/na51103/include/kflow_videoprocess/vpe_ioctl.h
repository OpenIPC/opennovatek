/* SPDX-License-Identifier: GPL-2.0 */
/*
 * /dev/kflow_vpe: the scaler's IQ and setting interface (vendor
 * kflow_vpe.ko 1.0.11, open_kflow_vpe.ko here), used by the HDAL in the
 * stock App (vendor_videoproc_*: VPE_IOC_*).
 *
 * Ported from the NA51068 SDK's GPL header of the same module
 * (k_flow/include/kflow_videoprocess/vpe_ioctl.h, Novatek), checked
 * against the NA51103 build's handlers: command numbers and the sizes
 * each handler copies. NA51103 differences, marked "NA51103":
 *  - no motion detection (MD_*), edge smooth or mask bitmap commands;
 *  - new: MRNR_EDGE_MAP (113), SCA_UV_SWAP (182);
 *  - fd_tmnr_buf_info_t is one buffer, read and written (16 bytes, 24 in
 *    the AArch64 build);
 *  - mask_param_t has no bitmap field (20 bytes);
 *  - vpe_hw_info_t is 48 bytes: two "valid" bytes added;
 *  - TMNR_STA_INFO/TMNR_STA_DATA are defined (App uses the names) but the
 *    driver has no handler for them.
 * Like the SDK's, the numbers encode a pointer argument (4 bytes in the
 * AArch32 build, 8 in the AArch64 one: 0x4004766f / 0x4008766f), except
 * HW_SPEC_INFO, which encodes its 48-byte structure; the handlers copy
 * the structure the comment names.
 *
 * AArch64 (NBD80N36RA-KL-V3's kflow_vpe.ko 1.0.13 and its App): the
 * buffer addresses (TMNR_MTN_BUF and SCA_WK_BUF pbuf_addr, PATTERN_IMAGE
 * buf_addr) are 8 bytes, so those three structures grow (16 -> 24,
 * 16 -> 24, 24 -> 32 bytes); the others keep their AArch32 layout.
 *
 * Every fd here is an em fd of TYPE_VPE (0x40 << 24 | chip << 20 |
 * engine << 12 | minor).
 */
#ifndef _KFLOW_VIDEOPROCESS_VPE_IOCTL_H_
#define _KFLOW_VIDEOPROCESS_VPE_IOCTL_H_

#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdint.h>
#endif
#include <kwrap/ioctl.h>

/* ---- global control ---- */

typedef struct fd_en_info {		/* 8 */
	int32_t fd;
	int32_t enable;
} fd_en_info_t;

/* ---- pipe ---- */

typedef struct fd_pipe_mode {		/* 8 */
	int32_t fd;
	int8_t mode;	/* 0 MRNR-TMNR-SHP, 1 MRNR-SHP-TMNR, 2 SHP-MRNR-TMNR,
			 * 3 SHP-TMNR-MRNR, 4 TMNR-MRNR-SHP, 5 TMNR-SHP-MRNR */
} fd_pipe_mode_t;

/* ---- sharpen ---- */

typedef struct sharpen_param {		/* 28 */
	uint8_t edge_weight_src_sel;	/* 0..1 */
	uint8_t edge_weight_th;
	uint8_t edge_weight_gain;
	uint8_t noise_level;
	uint8_t noise_curve[17];
	uint8_t blend_inv_gamma;	/* 0..128 */
	uint8_t edge_sharp_str1;
	uint8_t edge_sharp_str2;
	uint8_t flat_sharp_str;
	uint8_t coring_th;
	uint8_t bright_halo_clip;
	uint8_t dark_halo_clip;
} sharpen_param_t;

typedef struct fd_sharpen_param {	/* 32 */
	int32_t fd;
	sharpen_param_t param;
} fd_sharpen_param_t;

/* ---- MRNR ---- */

typedef struct mrnr_param {		/* 96 */
	uint32_t t_y_edge_detection[2][8];	/* 0..1023 */
	uint32_t t_cb_edge_detection;
	uint32_t t_cr_edge_detection;
	uint8_t t_y_edge_smoothing[2][8];
	uint8_t t_cb_edge_smoothing;
	uint8_t t_cr_edge_smoothing;
	uint8_t nr_strength_y[2];		/* 0..15 */
	uint8_t nr_strength_c;
} mrnr_param_t;

typedef struct fd_mrnr_param {		/* 100 */
	int32_t fd;
	mrnr_param_t param;
} fd_mrnr_param_t;

/* NA51103: four bytes the handler stores; their meaning is not known */
typedef struct fd_mrnr_edge_map {	/* 8 */
	int32_t fd;
	uint8_t edge_map[4];
} fd_mrnr_edge_map_t;

/* ---- TMNR ---- */

typedef struct tmnr_param {		/* 316 */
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
	uint32_t motion_level_th_y_k1;
	uint32_t motion_level_th_y_k2;
	uint32_t motion_level_th_c_k1;
	uint32_t motion_level_th_c_k2;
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
	uint8_t dithering_en;
	uint8_t dithering_bit_y;
	uint8_t dithering_bit_u;
	uint8_t dithering_bit_v;
	uint8_t err_compensate;
} tmnr_param_t;

typedef struct fd_tmnr_param {		/* 320 */
	int32_t fd;
	tmnr_param_t param;
} fd_tmnr_param_t;

typedef struct fd_tmnr_map_idx {	/* 12 */
	int32_t fd;
	int32_t map_en;
	int32_t map_idx;		/* 0 Y, 1 Cb, 2 Cr */
} fd_tmnr_map_idx_t;

typedef struct fd_tmnr_sta_info {
	int32_t fd;
	int32_t blk_no;
} fd_tmnr_sta_info_t;

typedef struct fd_tmnr_sta_data {
	int32_t fd;
	int32_t timeout_int;
	uint32_t *p_stabuf;
} fd_tmnr_sta_data_t;

/* NA51103: one motion buffer for reading and writing; size 0 clears */
typedef struct fd_tmnr_buf_info {	/* 16, AArch64 24 */
	int32_t fd;
	uint32_t ddr_id;
	uintptr_t pbuf_addr;		/* physical */
	uint32_t pbuf_size;
} fd_tmnr_buf_info_t;

/* ---- scaler ---- */

typedef struct sca_param {		/* 8 */
	int8_t sca_ceffH[4];		/* low-pass coefficients */
	int8_t sca_ceffV[4];
} sca_param_t;

#define VPE_SCA_RATIO_NUM	17

/* global (no fd in effect: the vendor keeps one table) */
typedef struct sca_info_set {		/* 148 */
	int32_t fd;
	uint8_t sca_y_luma_algo_en;
	uint8_t sca_x_luma_algo_en;
	uint8_t sca_y_chroma_algo_en;
	uint8_t sca_x_chroma_algo_en;
	uint8_t sca_map_sel;
	sca_param_t sca_param[VPE_SCA_RATIO_NUM];	/* 1.00x 1.25x ... 4.00x 5x 6x 7x 8x */
} sca_info_set_t;

typedef struct fd_sca_buf_info {	/* 16, AArch64 24 */
	int32_t fd;
	uint32_t ddr_id;
	uintptr_t pbuf_addr;		/* physical: working buffer for scaling beyond 8x */
	uint32_t pbuf_size;
} fd_sca_buf_info_t;

typedef enum {
	VPE_RANGE_BYPASS = 0,		/* 1 is the same */
	VPE_RANGE_PC2TV = 2,
	VPE_RANGE_TV2PC = 3,
	VPE_RANGE_DISABLE = 4,		/* no per-fd setting: the job's yuv_range decides */
	VPE_RANGE_MAXTYPE = 5
} sca_range_t;

typedef struct fd_sca_yuv_range {	/* 8 */
	int32_t fd;
	sca_range_t yuv_range;
} fd_sca_yuv_range_t;

/* NA51103 */
typedef struct fd_sca_uv_swap {		/* 8 */
	int32_t fd;
	int32_t uv_swap;
} fd_sca_uv_swap_t;

/* ---- palette ---- */

typedef struct palette_config {		/* 4 */
	uint8_t idx;			/* 0..7 */
	uint8_t pal_config_y;
	uint8_t pal_config_cb;
	uint8_t pal_config_cr;
} palette_config_t;

/* ---- privacy mask ---- */

typedef struct mask_point {
	int32_t x;
	int32_t y;
} mask_point_t;

typedef enum {
	VPE_MASK_INSIDE = 0,
	VPE_MASK_OUTSIDE = 1,
	VPE_MASK_LINE = 2,
	VPE_MASK_MAXTYPE = 3
} mask_area_t;

typedef struct mask_win {		/* 48 */
	int32_t fd;
	int32_t mask_idx;		/* 0..7, priority 0 > 7 */
	int32_t enable;
	mask_area_t mask_area;
	mask_point_t point[4];
} mask_win_t;

/* NA51103: no bitmap field */
typedef struct mask_param {		/* 20 */
	int32_t fd;
	int32_t mask_idx;		/* 0..7 */
	int32_t mosaic_en;
	int32_t alpha;			/* 0..256 */
	int32_t pal_sel;		/* 0..7 */
} mask_param_t;

typedef struct mask_mosaic_block {	/* 12 */
	int32_t fd;
	int32_t mosaic_blkw;
	int32_t mosaic_blkh;
} mask_mosaic_block_t;

/* ---- pattern image ---- */

#define MAX_VPE_PATTERN_COUNT	5
typedef struct pat_img_info {		/* 24, AArch64 32 */
	uint32_t index;			/* 0 .. MAX_VPE_PATTERN_COUNT - 1 */
	uint32_t type;
	uint32_t ddr_id;
	uintptr_t buf_addr;		/* physical */
	uint32_t buf_size;
	uint16_t width;
	uint16_t height;
} pat_img_info_t;

#define VPE_PATTERN_CROP_ENABLE	0xefef0001
#define VPE_PATTERN_SEL_DISABLE	0xffffffff
typedef struct pat_img_sel_info {	/* 28 */
	int32_t fd;
	uint32_t index;			/* or VPE_PATTERN_SEL_DISABLE */
	uint8_t x;			/* % of the destination */
	uint8_t y;
	uint8_t w;
	uint8_t h;
	uint16_t bg_color_sel;
	uint32_t crop_en;		/* VPE_PATTERN_CROP_ENABLE */
	uint16_t crop_x;
	uint16_t crop_y;
	uint16_t crop_w;
	uint16_t crop_h;
} pat_img_sel_info_t;

/* ---- hardware information ---- */

typedef struct vpe_pty_src_info {	/* 14 */
	uint16_t min_w;
	uint16_t min_h;
	uint16_t max_w;
	uint16_t max_h;
	uint8_t bg_w;			/* alignments */
	uint8_t bg_h;
	uint8_t x;
	uint8_t y;
	uint8_t w;
	uint8_t h;
} vpe_pty_src_info_t;

typedef struct vpe_pty_dst_info {	/* 18 */
	uint16_t min_w;
	uint16_t min_h;
	uint16_t max_w;
	uint16_t max_h;
	uint8_t bg_w;
	uint8_t bg_h;
	uint8_t hole_x;
	uint8_t hole_y;
	uint8_t hole_w;
	uint8_t hole_h;
	uint8_t x;
	uint8_t y;
	uint8_t w;
	uint8_t h;
} vpe_pty_dst_info_t;

#define VPE_FEATURE_NONE	0x00000000
#define VPE_FEATURE_ROT		0x00000001	/* source limits for 90/270 rotation */
typedef struct vpe_hw_info {		/* 48 */
	uint32_t feature;		/* in */
	uint32_t src_fmt;		/* in: vpd buffer type (0x10 YUV420 ...) */
	uint32_t dst_fmt;		/* in */
	vpe_pty_src_info_t src;		/* out */
	vpe_pty_dst_info_t dst;		/* out */
	uint8_t src_valid;		/* NA51103: out, src_fmt is an input format */
	uint8_t dst_valid;		/* NA51103: out, dst_fmt is an output format */
	uint8_t reserved[2];
} vpe_hw_info_t;

/* ---- module initialisation ---- */

typedef struct init_info {		/* 24 */
	uint32_t st_size;
	uint32_t chip_num;
	uint32_t eng_num;
	uint32_t minor_num;
	uint32_t md_lv_buf_num;
	uint32_t act_ch_num;
} init_info_t;

#define VPE_IOC_MAGIC			'v'
/*
 * The SDK writes the argument as a pointer to the structure: 4 bytes in
 * the AArch32 build, 8 in the AArch64 one (and in a 64-bit host build).
 * The comment names the structure the handler copies.
 */
#define VPE_IOC_ARG			uintptr_t
#define VPE_IOC_GET_PIPE_MODE		_VOS_IOWR(VPE_IOC_MAGIC, 100, VPE_IOC_ARG)	/* fd_pipe_mode_t */
#define VPE_IOC_SET_PIPE_MODE		_VOS_IOW(VPE_IOC_MAGIC, 100, VPE_IOC_ARG)	/* fd_pipe_mode_t */
#define VPE_IOC_GET_MRNR_ENABLE		_VOS_IOWR(VPE_IOC_MAGIC, 111, VPE_IOC_ARG)	/* fd_en_info_t */
#define VPE_IOC_SET_MRNR_ENABLE		_VOS_IOW(VPE_IOC_MAGIC, 111, VPE_IOC_ARG)	/* fd_en_info_t */
#define VPE_IOC_GET_MRNR_INFO		_VOS_IOWR(VPE_IOC_MAGIC, 112, VPE_IOC_ARG)	/* fd_mrnr_param_t */
#define VPE_IOC_SET_MRNR_INFO		_VOS_IOW(VPE_IOC_MAGIC, 112, VPE_IOC_ARG)	/* fd_mrnr_param_t */
#define VPE_IOC_GET_MRNR_EDGE_MAP	_VOS_IOWR(VPE_IOC_MAGIC, 113, VPE_IOC_ARG)	/* fd_mrnr_edge_map_t */
#define VPE_IOC_SET_MRNR_EDGE_MAP	_VOS_IOW(VPE_IOC_MAGIC, 113, VPE_IOC_ARG)	/* fd_mrnr_edge_map_t */
#define VPE_IOC_GET_TMNR_ENABLE		_VOS_IOWR(VPE_IOC_MAGIC, 121, VPE_IOC_ARG)	/* fd_en_info_t */
#define VPE_IOC_SET_TMNR_ENABLE		_VOS_IOW(VPE_IOC_MAGIC, 121, VPE_IOC_ARG)	/* fd_en_info_t */
#define VPE_IOC_GET_TMNR_INFO		_VOS_IOWR(VPE_IOC_MAGIC, 122, VPE_IOC_ARG)	/* fd_tmnr_param_t */
#define VPE_IOC_SET_TMNR_INFO		_VOS_IOW(VPE_IOC_MAGIC, 122, VPE_IOC_ARG)	/* fd_tmnr_param_t */
#define VPE_IOC_GET_TMNR_MAP_INDEX	_VOS_IOWR(VPE_IOC_MAGIC, 123, VPE_IOC_ARG)	/* fd_tmnr_map_idx_t */
#define VPE_IOC_SET_TMNR_MAP_INDEX	_VOS_IOW(VPE_IOC_MAGIC, 123, VPE_IOC_ARG)	/* fd_tmnr_map_idx_t */
#define VPE_IOC_GET_TMNR_STA_INFO	_VOS_IOWR(VPE_IOC_MAGIC, 124, VPE_IOC_ARG)	/* fd_tmnr_sta_info_t */
#define VPE_IOC_GET_TMNR_STA_DATA	_VOS_IOWR(VPE_IOC_MAGIC, 125, VPE_IOC_ARG)	/* fd_tmnr_sta_data_t */
#define VPE_IOC_GET_TMNR_MTN_BUF	_VOS_IOWR(VPE_IOC_MAGIC, 126, VPE_IOC_ARG)	/* fd_tmnr_buf_info_t */
#define VPE_IOC_SET_TMNR_MTN_BUF	_VOS_IOW(VPE_IOC_MAGIC, 126, VPE_IOC_ARG)	/* fd_tmnr_buf_info_t */
#define VPE_IOC_GET_SHARPEN_ENABLE	_VOS_IOWR(VPE_IOC_MAGIC, 130, VPE_IOC_ARG)	/* fd_en_info_t */
#define VPE_IOC_SET_SHARPEN_ENABLE	_VOS_IOW(VPE_IOC_MAGIC, 130, VPE_IOC_ARG)	/* fd_en_info_t */
#define VPE_IOC_GET_SHARPEN_INFO	_VOS_IOWR(VPE_IOC_MAGIC, 131, VPE_IOC_ARG)	/* fd_sharpen_param_t */
#define VPE_IOC_SET_SHARPEN_INFO	_VOS_IOW(VPE_IOC_MAGIC, 131, VPE_IOC_ARG)	/* fd_sharpen_param_t */
#define VPE_IOC_GET_SHARPEN_TUNE_OUT	_VOS_IOWR(VPE_IOC_MAGIC, 132, VPE_IOC_ARG)	/* fd_en_info_t */
#define VPE_IOC_SET_SHARPEN_TUNE_OUT	_VOS_IOW(VPE_IOC_MAGIC, 132, VPE_IOC_ARG)	/* fd_en_info_t */
#define VPE_IOC_GET_SCA_INFO		_VOS_IOWR(VPE_IOC_MAGIC, 140, VPE_IOC_ARG)	/* sca_info_set_t */
#define VPE_IOC_SET_SCA_INFO		_VOS_IOW(VPE_IOC_MAGIC, 140, VPE_IOC_ARG)	/* sca_info_set_t */
#define VPE_IOC_GET_SCA_WK_BUF		_VOS_IOWR(VPE_IOC_MAGIC, 180, VPE_IOC_ARG)	/* fd_sca_buf_info_t */
#define VPE_IOC_SET_SCA_WK_BUF		_VOS_IOW(VPE_IOC_MAGIC, 180, VPE_IOC_ARG)	/* fd_sca_buf_info_t */
#define VPE_IOC_GET_SCA_YUV_RANGE	_VOS_IOWR(VPE_IOC_MAGIC, 181, VPE_IOC_ARG)	/* fd_sca_yuv_range_t */
#define VPE_IOC_SET_SCA_YUV_RANGE	_VOS_IOW(VPE_IOC_MAGIC, 181, VPE_IOC_ARG)	/* fd_sca_yuv_range_t */
#define VPE_IOC_GET_SCA_UV_SWAP		_VOS_IOWR(VPE_IOC_MAGIC, 182, VPE_IOC_ARG)	/* fd_sca_uv_swap_t */
#define VPE_IOC_SET_SCA_UV_SWAP		_VOS_IOW(VPE_IOC_MAGIC, 182, VPE_IOC_ARG)	/* fd_sca_uv_swap_t */
#define VPE_IOC_GET_PALETTE_INFO	_VOS_IOWR(VPE_IOC_MAGIC, 200, VPE_IOC_ARG)	/* palette_config_t */
#define VPE_IOC_SET_PALETTE_INFO	_VOS_IOW(VPE_IOC_MAGIC, 200, VPE_IOC_ARG)	/* palette_config_t */
#define VPE_IOC_GET_MASK_WIN_INFO	_VOS_IOWR(VPE_IOC_MAGIC, 201, VPE_IOC_ARG)	/* mask_win_t */
#define VPE_IOC_SET_MASK_WIN_INFO	_VOS_IOW(VPE_IOC_MAGIC, 201, VPE_IOC_ARG)	/* mask_win_t */
#define VPE_IOC_GET_MASK_PARAM_INFO	_VOS_IOWR(VPE_IOC_MAGIC, 202, VPE_IOC_ARG)	/* mask_param_t */
#define VPE_IOC_SET_MASK_PARAM_INFO	_VOS_IOW(VPE_IOC_MAGIC, 202, VPE_IOC_ARG)	/* mask_param_t */
#define VPE_IOC_GET_MASK_MOSAIC_SIZE	_VOS_IOWR(VPE_IOC_MAGIC, 204, VPE_IOC_ARG)	/* mask_mosaic_block_t */
#define VPE_IOC_SET_MASK_MOSAIC_SIZE	_VOS_IOW(VPE_IOC_MAGIC, 204, VPE_IOC_ARG)	/* mask_mosaic_block_t */
#define VPE_IOC_GET_PATTERN_IMAGE	_VOS_IOWR(VPE_IOC_MAGIC, 207, VPE_IOC_ARG)	/* pat_img_info_t */
#define VPE_IOC_SET_PATTERN_IMAGE	_VOS_IOW(VPE_IOC_MAGIC, 207, VPE_IOC_ARG)	/* pat_img_info_t */
#define VPE_IOC_GET_PATTERN_SEL		_VOS_IOWR(VPE_IOC_MAGIC, 208, VPE_IOC_ARG)	/* pat_img_sel_info_t */
#define VPE_IOC_SET_PATTERN_SEL		_VOS_IOW(VPE_IOC_MAGIC, 208, VPE_IOC_ARG)	/* pat_img_sel_info_t */
#define VPE_IOC_SET_INIT_PARAM		_VOS_IOW(VPE_IOC_MAGIC, 217, VPE_IOC_ARG)	/* init_info_t */
#define VPE_IOC_SET_UNINIT		_VOS_IO(VPE_IOC_MAGIC, 218)
#define VPE_IOC_GET_HW_SPEC_INFO	_VOS_IOWR(VPE_IOC_MAGIC, 219, vpe_hw_info_t)
#define VPE_IOC_SET_MRNR_REL_FD		_VOS_IOW(VPE_IOC_MAGIC, 220, VPE_IOC_ARG)	/* int32_t */
#define VPE_IOC_SET_TMNR_REL_FD		_VOS_IOW(VPE_IOC_MAGIC, 221, VPE_IOC_ARG)	/* int32_t */
#define VPE_IOC_SET_SHARPEN_REL_FD	_VOS_IOW(VPE_IOC_MAGIC, 222, VPE_IOC_ARG)	/* int32_t */
#define VPE_IOC_SET_MASK_REL_FD		_VOS_IOW(VPE_IOC_MAGIC, 225, VPE_IOC_ARG)	/* int32_t */

#ifdef __KERNEL__
/* exported by open_kflow_vpe (the vendor's names; no module of the boards imports them) */
int vpe_module_get(unsigned int cmd, unsigned long arg);
int vpe_module_set(unsigned int cmd, unsigned long arg);
int vpe_module_init(struct init_info *info);
int vpe_module_uninit(void);
#endif

#endif /* _KFLOW_VIDEOPROCESS_VPE_IOCTL_H_ */
