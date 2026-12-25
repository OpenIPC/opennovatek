/* SPDX-License-Identifier: GPL-2.0 */
/*
 * H.264 / H.265 parameter sets and slice headers.  The engine codes only
 * slice data: the driver writes every NAL header, parameter set and slice
 * header and hands them to the engine through the BSDMA list, which streams
 * them out ahead of the slice data (docs/h26x-enc.md).
 *
 * Ported from the Novatek NS02501 (NT98533) HDAL SDK, GPL:
 * nvt_vdocdc/h264/src/h264enc_header.c and h265/src/h265enc_header.c,
 * reduced to what this driver codes: IDR / I / P pictures, slices of whole
 * rows, temporal layers (SVC) and a long-term reference picture, no tiles.
 * The picture order decisions (nal_ref_idc, reference list modification,
 * long-term marking, RPS) are made in venc_codec.c and handed in through
 * struct venc_pic.
 * Plain C, built on the host for the tests.
 */
#ifndef _VENC_HDR_H_
#define _VENC_HDR_H_

#include "venc_bs.h"

#define VENC_CODEC_H264		1	/* the hardware's FUNC_CFG[0] bit 0 */
#define VENC_CODEC_H265		0

/* picture types, the vendor's numbering (P 0, I 2, IDR 3) */
#define VENC_P_SLICE		0
#define VENC_I_SLICE		2
#define VENC_IDR_SLICE		3

/* H.264 NAL types / H.265 NAL types */
#define H264_NAL_SLICE		1
#define H264_NAL_IDR		5
#define H264_NAL_SPS		7
#define H264_NAL_PPS		8
#define H265_NAL_TRAIL_R	1
#define H265_NAL_IDR_W_RADL	19
#define H265_NAL_VPS		32
#define H265_NAL_SPS		33
#define H265_NAL_PPS		34

#define VENC_SEQ_HDR_MAX	320	/* (VPS) SPS PPS */
#define VENC_MAX_ST_RPS		5	/* H.265 short-term RPS in the SPS */
#define VENC_SLICE_HDR_MAX	64
#define VENC_MAX_SLICES		120

struct venc_seq {
	u32 codec;		/* VENC_CODEC_* */
	u32 width;		/* coded width: a multiple of 16 */
	u32 height;		/* source height */
	u32 disp_width;		/* <= width, the rest is cropped */
	u32 profile_idc;	/* H.264: 66, 77, 100 */
	u32 level_idc;		/* H.264: 10 * level, H.265: 30 * level */
	u32 cabac;		/* H.264 entropy, 1 CABAC */
	u32 trans8x8;
	u32 direct8x8;
	s32 cb_qp_ofs;		/* chroma_qp_index_offset / pps_cb_qp_offset */
	s32 cr_qp_ofs;		/* second_chroma_qp_index_offset / pps_cr_qp_offset */
	/* deblocking: the HDAL disable_db value: 1 no filter, else filter,
	 * bit 1 across slices, bit 2 across tiles (H.265) */
	u32 disable_db;
	s32 db_alpha;		/* alpha / tc offset div 2 */
	s32 db_beta;		/* beta offset div 2 */
	u32 log2_max_frm;	/* H.264 log2_max_frame_num */
	u32 log2_max_poc;	/* log2_max_pic_order_cnt_lsb */
	u32 num_ref_frames;	/* H.264 max_num_ref_frames, H.265 dpb size */
	/* H.265 */
	u32 max_sub_layers_minus1, tid_nesting;
	u32 num_st_rps;		/* short-term RPS in the SPS */
	u8 rps_neg[VENC_MAX_ST_RPS];	/* num_negative_pics */
	s8 rps_delta[VENC_MAX_ST_RPS][2];	/* delta POC, each used by the picture */
	u32 lt_present;		/* long_term_ref_pics_present_flag */
	u32 sao_en, sao_luma, sao_chroma;
	u32 tmvp_en;
	u32 sis_en;		/* strong_intra_smoothing */
	/* VUI */
	u32 vui_en;
	u32 sar_w, sar_h;
	u32 video_format, full_range;
	u32 colour_primaries, transfer, matrix;
	u32 timing_en;
	u32 frame_rate;		/* frames per 1000 seconds */
};

/* H.264 reference list modification of a P slice */
#define VENC_REORDER_NONE	0
#define VENC_REORDER_LT0	1	/* modification_of_pic_nums_idc 2, long_term_pic_num 0 */
#define VENC_REORDER_ST2	2	/* modification_of_pic_nums_idc 0, abs_diff_pic_num_minus1 1 */

struct venc_pic {
	u32 type;		/* VENC_*_SLICE */
	u32 frame_num;		/* H.264 */
	u32 poc;		/* H.264 sPoc (lsb = 2 * poc), H.265 POC */
	u32 idr_pic_id;		/* H.264 */
	u32 qp;
	u32 first;		/* first MB (H.264) / CTB (H.265) of the slice */
	/* H.264 */
	u32 nal_ref_idc;
	u32 reorder;		/* VENC_REORDER_* */
	u32 idr_lt;		/* long_term_reference_flag of an IDR */
	u32 mmco3;		/* mark a short-term picture long-term (index 0) */
	u32 mmco3_diff;		/* its difference_of_pic_nums_minus1 */
	/* H.265 */
	u32 tid_plus1;		/* nuh_temporal_id_plus1 */
	u32 rps_idx;		/* short_term_ref_pic_set_idx */
	u32 num_lt;		/* num_long_term_pics (0 or 1) */
	u32 lt_poc;		/* poc_lsb_lt */
	u32 lt_used;		/* used_by_curr_pic_lt_flag */
};

/* the parameter sets, Annex B; returns the total length, 0 if too long */
u32 venc_seq_header(const struct venc_seq *seq, u8 *out, u32 cap,
		    u32 *vps_len, u32 *sps_len, u32 *pps_len);
/*
 * The slice header NAL, Annex B, with emulation prevention.  *last_bits
 * gets the bits used in its last byte (1..8): H.264 CAVLC slice data
 * starts in that byte, the engine goes on after them.  Returns the
 * length, 0 on overflow.
 */
u32 venc_slice_header(const struct venc_seq *seq, const struct venc_pic *pic,
		      u8 *out, u32 cap, u32 *last_bits);

/* level_idc for a size and frame rate (frames / 1000 s) if none is given */
u32 venc_default_level(u32 codec, u32 width, u32 height, u32 frame_rate);

#endif
