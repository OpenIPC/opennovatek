/* SPDX-License-Identifier: GPL-2.0 */
/*
 * H.265 bitstream side of open_h26xdec: VPS/SPS/PPS and the first slice
 * segment header of a picture (ITU-T H.265 7.3), as far as software needs
 * them for the picture registers, the picture order count, the reference
 * picture set and the reference lists. Hardware independent; built on the
 * host by tests/h26xdec_test.c. Uses the NAL scanner and bit reader of
 * h264_ps.c.
 */
#ifndef _H26XDEC_H265_PS_H_
#define _H26XDEC_H265_PS_H_

#include "h264_ps.h"

#define H265_MAX_SPS		16
#define H265_MAX_PPS		64
#define H265_MAX_ST_RPS		65	/* 64 in the SPS, one in the slice */
#define H265_MAX_LT_SPS		32
#define H265_MAX_DPB		16
#define H265_MAX_TILES_COL	20
#define H265_MAX_TILES_ROW	22

enum {
	H265_NAL_TRAIL_N = 0, H265_NAL_TRAIL_R = 1,
	H265_NAL_RASL_N = 8, H265_NAL_RASL_R = 9,
	H265_NAL_BLA_W_LP = 16, H265_NAL_BLA_W_RADL = 17, H265_NAL_BLA_N_LP = 18,
	H265_NAL_IDR_W_RADL = 19, H265_NAL_IDR_N_LP = 20, H265_NAL_CRA = 21,
	H265_NAL_VPS = 32, H265_NAL_SPS = 33, H265_NAL_PPS = 34, H265_NAL_AUD = 35,
	H265_NAL_EOS = 36, H265_NAL_EOB = 37,
};

enum { H265_SLICE_B = 0, H265_SLICE_P = 1, H265_SLICE_I = 2 };

/* nal_unit_type and TemporalId of the unit whose header starts at p */
static inline int h265_nal_type(const u8 *p) { return (p[0] >> 1) & 0x3f; }
static inline int h265_nal_tid(const u8 *p) { return (p[1] & 7) - 1; }

struct h265_st_rps {
	u8 num_negative, num_positive;
	u8 inter_rps_pred;		/* coded with inter_ref_pic_set_prediction */
	u8 ref_num_delta_pocs;		/* then: NumDeltaPocs[RefRpsIdx] */
	s32 delta_poc_s0[16], delta_poc_s1[16];
	u8 used_s0[16], used_s1[16];
};

struct h265_sps {
	u8 valid;
	u8 id;
	u8 vps_id;
	u8 max_sub_layers;		/* minus 1 */
	u8 profile_idc;
	u8 level_idc;
	u8 chroma_format_idc;
	u8 separate_colour_plane;
	u32 width, height;		/* pic_*_in_luma_samples */
	u32 conf_left, conf_right, conf_top, conf_bottom;	/* in chroma units */
	u8 bit_depth_luma, bit_depth_chroma;	/* minus 8 */
	u8 log2_max_poc_lsb;		/* minus 4 */
	u8 max_dec_pic_buffering;	/* minus 1, of the highest sub-layer */
	u8 max_num_reorder;
	u32 max_latency_increase;	/* plus 1 */
	u8 log2_min_cb;			/* minus 3 */
	u8 log2_diff_max_min_cb;
	u8 log2_min_tb;			/* minus 2 */
	u8 log2_diff_max_min_tb;
	u8 max_th_depth_inter, max_th_depth_intra;
	u8 scaling_list_enabled;
	u8 scaling_list_data_present;
	u8 amp, sao;
	u8 pcm;
	u8 pcm_bit_depth_luma, pcm_bit_depth_chroma;	/* minus 1 */
	u8 log2_min_pcm_cb, log2_diff_max_min_pcm_cb;	/* min minus 3 */
	u8 pcm_loop_filter_disabled;
	u8 num_st_rps;
	struct h265_st_rps st_rps[H265_MAX_ST_RPS - 1];
	u8 long_term_refs_present;
	u8 num_lt_sps;
	u32 lt_poc_lsb_sps[H265_MAX_LT_SPS];
	u8 lt_used_sps[H265_MAX_LT_SPS];
	u8 temporal_mvp;
	u8 strong_intra_smoothing;
	u8 full_range;
	/* derived */
	u8 log2_ctb;			/* CtbLog2SizeY */
	u32 ctb_w, ctb_h;		/* PicWidthInCtbsY, PicHeightInCtbsY */
	/* scaling lists, coded order (sizeId 0..3; 32x32 only matrixId 0 and 3) */
	u8 sl[4][6][64];
	u8 sl_dc[4][6];
};

struct h265_pps {
	u8 valid;
	u8 id;
	u8 sps_id;
	u8 dependent_slice_segments;
	u8 output_flag_present;
	u8 num_extra_slice_header_bits;
	u8 sign_data_hiding;
	u8 cabac_init_present;
	u8 num_ref_idx_l0_default, num_ref_idx_l1_default;	/* minus 1 */
	s8 init_qp;			/* minus 26 */
	u8 constrained_intra_pred;
	u8 transform_skip;
	u8 cu_qp_delta_enabled;
	u8 diff_cu_qp_delta_depth;
	s8 cb_qp_offset, cr_qp_offset;
	u8 slice_chroma_qp_offsets_present;
	u8 weighted_pred, weighted_bipred;
	u8 transquant_bypass;
	u8 tiles_enabled;
	u8 entropy_coding_sync;
	u8 num_tile_columns, num_tile_rows;	/* minus 1 */
	u8 uniform_spacing;
	u16 col_width[H265_MAX_TILES_COL];	/* in CTBs, derived (6-3) */
	u16 row_height[H265_MAX_TILES_ROW];
	u8 loop_filter_across_tiles;
	u8 loop_filter_across_slices;
	u8 deblocking_control_present;
	u8 deblocking_override_enabled;
	u8 pps_deblocking_disabled;
	s8 beta_offset_div2, tc_offset_div2;
	u8 scaling_list_data_present;
	u8 lists_modification_present;
	u8 log2_parallel_merge_level;	/* minus 2 */
	u8 slice_header_extension_present;
	u8 sl[4][6][64];
	u8 sl_dc[4][6];
};

/* the first slice segment header of a picture */
struct h265_slice {
	u8 nal_type;
	s8 tid;
	u8 first_slice;
	u8 no_output_of_prior_pics;
	u8 pps_id;
	u8 slice_type;
	u8 pic_output;
	u32 poc_lsb;
	u8 st_rps_sps;			/* short_term_ref_pic_set_sps_flag */
	u8 st_rps_idx;
	u32 st_rps_bits;		/* bits of the st_ref_pic_set() in the slice header */
	struct h265_st_rps st_rps;	/* the one in use */
	u8 num_lt;			/* num_long_term_sps + num_long_term_pics */
	u8 num_lt_sps;			/* num_long_term_sps */
	u32 lt_poc_lsb[32];
	u8 lt_used[32];
	u8 lt_msb_present[32];
	u32 lt_msb_cycle[32];		/* DeltaPocMsbCycleLt, accumulated */
	u8 temporal_mvp;
	u8 sao_luma, sao_chroma;
	u8 num_ref_idx_l0, num_ref_idx_l1;	/* minus 1, active */
	u8 rpl_mod[2];
	u8 list_entry[2][16];
	u8 num_pic_total_curr;
	u32 slice_offset;		/* set by the caller: the slice NAL's offset in the AU */
};

int h265_parse_sps(struct h265_sps *sps, const u8 *p, u32 len);
int h265_parse_pps(struct h265_pps *pps, const struct h265_sps *sps_table, const u8 *p, u32 len);
/* p: the slice NAL payload after its 2-byte header */
int h265_parse_slice(struct h265_slice *sh, int nal_type, int tid,
		     const struct h265_sps *sps_table, const struct h265_pps *pps_table,
		     const u8 *p, u32 len);

/* cropped picture size */
void h265_sps_size(const struct h265_sps *sps, u32 *w, u32 *h);

static inline int h265_is_irap(int t) { return t >= 16 && t <= 23; }
static inline int h265_is_idr(int t) { return t == H265_NAL_IDR_W_RADL || t == H265_NAL_IDR_N_LP; }

#endif
