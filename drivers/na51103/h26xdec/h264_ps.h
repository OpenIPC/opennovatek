/* SPDX-License-Identifier: GPL-2.0 */
/*
 * H.264 bitstream side of open_h26xdec: Annex-B NAL scanning, RBSP reading,
 * sequence / picture parameter sets and slice headers (ITU-T H.264 7.3).
 * The decoder hardware parses the slice data and the slice headers itself;
 * software needs the parameter sets for the sequence / picture registers
 * and the first slice header of a picture for the picture order count, the
 * reference marking and the reference lists. Hardware independent; built
 * on the host by tests/h26xdec_test.c.
 */
#ifndef _H26XDEC_H264_PS_H_
#define _H26XDEC_H264_PS_H_

#ifdef __KERNEL__
#include <linux/types.h>
#else
#include <stdint.h>
#include <stddef.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;
typedef int8_t s8;
#endif

#define H264_MAX_SPS		32
#define H264_MAX_PPS		256
#define H264_MAX_REFS		16
#define H264_MAX_MMCO		32
#define H264_MAX_RPLM		33

enum {
	H264_NAL_SLICE = 1,
	H264_NAL_IDR = 5,
	H264_NAL_SEI = 6,
	H264_NAL_SPS = 7,
	H264_NAL_PPS = 8,
	H264_NAL_AUD = 9,
};

enum { H264_SLICE_P = 0, H264_SLICE_B = 1, H264_SLICE_I = 2, H264_SLICE_SP = 3, H264_SLICE_SI = 4 };

/* a NAL unit found in an Annex-B buffer: offsets of its header byte and end */
struct h264_nal {
	u32 start;		/* offset of the NAL header byte */
	u32 end;		/* offset of the next start code (or buffer end) */
	u8 type;
	u8 ref_idc;
};

/* returns 1 and fills *nal with the first NAL at or after *pos, 0 when none */
int h26x_next_nal(const u8 *buf, u32 len, u32 *pos, struct h264_nal *nal);

/* Exp-Golomb reader over an escaped (emulation-prevented) payload */
struct h26x_bits {
	const u8 *p;
	u32 len;		/* bytes */
	u32 byte;		/* current byte (escaped offset) */
	u32 bit;		/* bits consumed of the current byte */
	u32 zeros;		/* zero bytes seen before the current one */
	u32 nbits;		/* RBSP bits read */
	int error;		/* read past the end */
};

void h26x_bits_init(struct h26x_bits *b, const u8 *p, u32 len);
u32 h26x_u(struct h26x_bits *b, int n);
u32 h26x_ue(struct h26x_bits *b);
s32 h26x_se(struct h26x_bits *b);
int h26x_more_rbsp(struct h26x_bits *b);

struct h264_sps {
	u8 valid;
	u8 profile_idc;
	u8 level_idc;
	u8 id;
	u8 chroma_format_idc;
	u8 bit_depth_luma;	/* minus 8 */
	u8 bit_depth_chroma;
	u8 seq_scaling_matrix_present;
	u8 scaling_list_present[12];
	u8 log2_max_frame_num;	/* minus 4 */
	u8 poc_type;
	u8 log2_max_poc_lsb;	/* minus 4 */
	u8 delta_pic_order_always_zero;
	u8 num_ref_frames_in_poc_cycle;
	u8 max_num_ref_frames;
	u8 gaps_in_frame_num_allowed;
	u8 frame_mbs_only;
	u8 mb_adaptive_frame_field;
	u8 direct_8x8_inference;
	u8 frame_cropping;
	u8 vui_present;
	u8 full_range;		/* VUI video_full_range_flag */
	u8 bitstream_restriction;	/* VUI: the two below are valid */
	u8 max_num_reorder_frames;
	u8 max_dec_frame_buffering;
	s32 offset_for_non_ref_pic;
	s32 offset_for_top_to_bottom_field;
	s32 offset_for_ref_frame[256];
	u32 pic_width_in_mbs;	/* minus 1 */
	u32 pic_height_in_map_units;	/* minus 1 */
	u32 crop_left, crop_right, crop_top, crop_bottom;	/* in crop units */
	u8 scaling4x4[6][16];	/* zig-zag order, as coded */
	u8 scaling8x8[2][64];
};

struct h264_pps {
	u8 valid;
	u8 id;
	u8 sps_id;
	u8 entropy_coding_mode;
	u8 bottom_field_pic_order_in_frame_present;
	u8 num_slice_groups;	/* minus 1 */
	u8 num_ref_idx_l0_default;	/* minus 1 */
	u8 num_ref_idx_l1_default;
	u8 weighted_pred;
	u8 weighted_bipred_idc;
	s8 pic_init_qp;		/* minus 26 */
	s8 pic_init_qs;
	s8 chroma_qp_index_offset;
	s8 second_chroma_qp_index_offset;
	u8 deblocking_filter_control_present;
	u8 constrained_intra_pred;
	u8 redundant_pic_cnt_present;
	u8 transform_8x8_mode;
	u8 pic_scaling_matrix_present;
	u8 scaling_list_present[12];
	u8 scaling4x4[6][16];
	u8 scaling8x8[2][64];
};

struct h264_mmco {
	u8 op;
	u32 diff_pic_nums;	/* minus 1 */
	u32 long_term_pic_num;
	u32 long_term_frame_idx;
	u32 max_long_term_frame_idx;	/* plus 1 */
};

struct h264_rplm {
	u8 idc;			/* modification_of_pic_nums_idc, 3 ends */
	u32 val;		/* abs_diff_pic_num_minus1 or long_term_pic_num */
};

/* the first slice header of a picture (what software needs of it) */
struct h264_slice {
	u8 nal_type;
	u8 nal_ref_idc;
	u8 first_mb_zero;	/* first_mb_in_slice == 0 */
	u8 slice_type;		/* 0..4 (mod 5) */
	u8 pps_id;
	u8 field_pic;
	u8 bottom_field;
	u32 frame_num;
	u32 idr_pic_id;
	u32 poc_lsb;
	s32 delta_poc_bottom;
	s32 delta_poc[2];
	u8 num_ref_idx_override;
	u8 num_ref_idx_l0;	/* minus 1, active */
	u8 num_ref_idx_l1;
	u8 n_rplm[2];
	struct h264_rplm rplm[2][H264_MAX_RPLM];
	/* dec_ref_pic_marking */
	u8 no_output_of_prior_pics;
	u8 long_term_reference;
	u8 adaptive_marking;
	u8 n_mmco;
	struct h264_mmco mmco[H264_MAX_MMCO];
};

/* NAL payload (after the header byte), escaped. 0 on success. */
int h264_parse_sps(struct h264_sps *sps, const u8 *p, u32 len);
int h264_parse_pps(struct h264_pps *pps, const struct h264_sps *sps_table, const u8 *p, u32 len);
int h264_parse_slice(struct h264_slice *sh, const struct h264_nal *nal,
		     const struct h264_sps *sps_table, const struct h264_pps *pps_table,
		     const u8 *p, u32 len);

/* picture size in pixels, after cropping */
void h264_sps_size(const struct h264_sps *sps, u32 *w, u32 *h, u32 *coded_w, u32 *coded_h);

/* the 224-byte scaling matrix the hardware reads (H264DEC_QMATSIZE) */
void h264_build_qmat(const struct h264_sps *sps, const struct h264_pps *pps, u8 qmat[224]);

#endif
