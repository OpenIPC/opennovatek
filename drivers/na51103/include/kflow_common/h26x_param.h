/* SPDX-License-Identifier: GPL-2.0 */
/*
 * H.26x encoder parameter set that usr_trigger_video_adv_h26x_encode()
 * hands to the encoder through em (struct video_user_work_t extra data).
 *
 * Layout of the Xiongmai NA51103 build (468 / 480 bytes, version 0x20200120),
 * checked against the offsets usr_proc.ko writes. It follows the NA51068
 * HDAL SDK h26x_param_set except for the rate control block, which is
 * 80 bytes here (64 in the SDK); its extra 16 bytes are kept opaque.
 * The user QP map's address is pointer-sized: the aarch64 build of the
 * same release (kflow_videoenc.ko 0x01001900) compares 476 bytes of the
 * set and reads param_ver at 476, the QP map enable at 176 and its
 * address as 8 bytes at 184, so the set is 480 bytes in AArch64.
 * Plain C types so the header also builds on the host.
 */
#ifndef _KFLOW_COMMON_H26X_PARAM_H_
#define _KFLOW_COMMON_H26X_PARAM_H_

#define VIDEOENC_PARAM_H_VER	0x20200120

typedef enum {
	VG_CODEC_TYPE_JPEG = 0,
	VG_CODEC_TYPE_H264,
	VG_CODEC_TYPE_H265,
} VG_CODEC_TYPE;

typedef struct {				/* 12 bytes */
	unsigned int source_y_line_offset;
	unsigned int source_c_line_offset;
	unsigned int source_chroma_offset;
} VG_ENC_BUF_PARAM;

typedef struct {				/* 44 bytes */
	unsigned int gop_num;
	signed char chrm_qp_idx;
	signed char sec_chrm_qp_idx;
	unsigned int ltr_interval;
	unsigned int ltr_pre_ref;
	unsigned int gray_en;
	unsigned char rotate;
	unsigned int source_output;
	unsigned int profile;
	unsigned int level_idc;
	unsigned int svc_layer;
	unsigned int entropy_mode;
} VG_H26XENC_FEATURE;

typedef struct {				/* 20 bytes */
	unsigned char vui_en;
	unsigned int sar_width;
	unsigned int sar_height;
	unsigned char matrix_coef;
	unsigned char transfer_characteristics;
	unsigned char colour_primaries;
	unsigned char video_format;
	unsigned char color_range;
	unsigned char timing_present_flag;
} VG_H26XENC_VUI;

typedef struct {				/* 3 bytes */
	unsigned char dis_ilf_idc;
	signed char db_alpha;
	signed char db_beta;
} VG_H26XENC_DEBLOCK;

typedef struct {				/* 80 bytes on this build */
	unsigned int rc_mode;			/* 1 CBR, 2 VBR, 3 fixed QP, 4 EVBR */
	union {
		struct {
			unsigned int bitrate;
			unsigned int frame_rate_base;
			unsigned int frame_rate_incr;
			unsigned char init_i_qp, max_i_qp, min_i_qp;
			unsigned char init_p_qp, max_p_qp, min_p_qp;
			unsigned int static_time;
			int ip_weight;
		} cbr;
		struct {
			unsigned int frame_rate_base;
			unsigned int frame_rate_incr;
			unsigned char fix_i_qp, fix_p_qp;
		} fixqp;
		unsigned int raw[19];		/* VBR, EVBR and the unknown tail */
	} rc_param;
} VG_H26XENC_RATE_CONTROL;

typedef struct {				/* 8 / 16 bytes */
	unsigned int enable;
	unsigned long qp_map_addr;		/* a long: aligned to 8 in AArch64 */
} VG_H26XENC_USR_QP;

typedef struct {				/* 8 bytes */
	unsigned int enable;
	unsigned int slice_row_num;
} VG_H26XENC_SLICE_SPLIT;

typedef struct {				/* 12 bytes */
	unsigned int enable;
	unsigned int period;
	unsigned int number;
} VG_H26XENC_GDR;

typedef struct {				/* 16 bytes */
	unsigned int enable;
	unsigned short coord_x, coord_y, width, height;
	unsigned char mode;
	signed char qp;
} VG_H26XENC_ROI_WIN;

#define VG_H26XENC_ROI_WIN_COUNT	10
typedef struct {				/* 160 bytes */
	VG_H26XENC_ROI_WIN st_roi[VG_H26XENC_ROI_WIN_COUNT];
} VG_H26XENC_ROI;

typedef struct {				/* 12 bytes */
	unsigned int enable;
	unsigned char i_qp_range, i_qp_step, p_qp_range, p_qp_step;
	unsigned char min_i_qp, max_i_qp, min_p_qp, max_p_qp;
} VG_H26XENC_ROW_RC;

#define VG_H26XENC_AQ_MAP_TABLE_COUNT	30
typedef struct {				/* 72 bytes */
	unsigned int enable;
	unsigned char i_str, p_str, max_delta_qp, min_delta_qp, depth;
	short thd_table[VG_H26XENC_AQ_MAP_TABLE_COUNT];
} VG_H26XENC_AQ;

typedef struct {				/* 1 byte */
	unsigned char enable;
} VG_H26XENC_LPM;

typedef struct {				/* 8 bytes */
	unsigned int enable;
	unsigned char range;
} VG_H26XENC_RND;

typedef struct {				/* 8 bytes */
	unsigned char mode;
	unsigned char delta_qp_roi_th;
	signed char delta_qp[6];
} VG_H26XENC_MOTION_AQ;

/* Not copied into the parameter set by usr_proc; opaque here. */
typedef struct VG_H26XENC_MASK_WIN VG_H26XENC_MASK_WIN;
typedef struct VG_H26XENC_MASK_INIT VG_H26XENC_MASK_INIT;
typedef struct VG_H26XENC_OSG_WIN VG_H26XENC_OSG_WIN;
typedef struct VG_H26XENC_OSG_INIT VG_H26XENC_OSG_INIT;
typedef struct VG_H26XENC_TMNR VG_H26XENC_TMNR;

/* h26x_param_set.update_mask bits: which blocks are valid */
#define H26X_UPD_ENC_BUF_PARAM	(1u << 0)
#define H26X_UPD_FEATURE	(1u << 1)
#define H26X_UPD_VUI		(1u << 2)
#define H26X_UPD_DEBLOCK	(1u << 3)
#define H26X_UPD_RATE_CONTROL	(1u << 4)
#define H26X_UPD_USR_QP		(1u << 5)
#define H26X_UPD_SLICE_SPLIT	(1u << 6)
#define H26X_UPD_MASK_WIN	(1u << 7)
#define H26X_UPD_MASK_INIT	(1u << 8)
#define H26X_UPD_GDR		(1u << 9)
#define H26X_UPD_ROI		(1u << 10)
#define H26X_UPD_ROW_RC		(1u << 11)
#define H26X_UPD_AQ		(1u << 12)
#define H26X_UPD_LPM		(1u << 13)
#define H26X_UPD_RND		(1u << 14)
#define H26X_UPD_OSG_WIN	(1u << 15)
#define H26X_UPD_OSG_INIT	(1u << 16)
#define H26X_UPD_MOTION_AQ	(1u << 17)
#define H26X_UPD_TMNR		(1u << 18)

/*
 * 468 bytes in AArch32, 480 in AArch64 (usr_qp's address is a long, so
 * usr_qp moves to 176 and everything after it 12 bytes on), as the
 * aarch64 vpd v2.136 and usr_proc v2.17 lay it out.
 */
typedef struct {
	unsigned int ver;			/* VIDEOENC_PARAM_H_VER */
	unsigned int update_mask;		/* H26X_UPD_* */
	unsigned int codec_type;		/* VG_CODEC_TYPE */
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
	unsigned int param_ver;
} h26x_param_set;

/*
 * sizes and offsets pinned (both widths) in usr_proc/usr_main.c,
 * vpd/vpd_abi.c and kflow_videoenc (kflow_videoenc_h26x.h on group E's branch)
 */

#endif /* _KFLOW_COMMON_H26X_PARAM_H_ */
