// SPDX-License-Identifier: GPL-2.0
/*
 * H.264 NAL scanning and header parsing for open_h26xdec, written from
 * ITU-T H.264 (06/2019) clause 7.3. Hardware independent: also built on the
 * host (tests/h26xdec_test.c).
 */
#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <string.h>
#endif
#include "h264_ps.h"

int h26x_next_nal(const u8 *buf, u32 len, u32 *pos, struct h264_nal *nal)
{
	u32 i = *pos, s;

	/* find 00 00 01 */
	for (; i + 3 <= len; i++)
		if (!buf[i] && !buf[i + 1] && buf[i + 2] == 1)
			break;
	if (i + 3 > len)
		return 0;
	s = i + 3;
	if (s >= len)
		return 0;
	for (i = s; i + 3 <= len; i++)
		if (!buf[i] && !buf[i + 1] && (buf[i + 2] == 1 || (buf[i + 2] == 0 && i + 3 < len && buf[i + 3] == 1)))
			break;
	if (i + 3 > len)
		i = len;
	nal->start = s;
	nal->end = i;
	nal->type = buf[s] & 0x1f;
	nal->ref_idc = (buf[s] >> 5) & 3;
	*pos = i;
	return 1;
}

void h26x_bits_init(struct h26x_bits *b, const u8 *p, u32 len)
{
	b->p = p;
	b->len = len;
	b->byte = 0;
	b->bit = 0;
	b->zeros = 0;
	b->nbits = 0;
	b->error = 0;
}

/* move to the next byte, skipping an emulation prevention 0x03 */
static void bits_next_byte(struct h26x_bits *b)
{
	b->zeros = b->p[b->byte] ? 0 : b->zeros + 1;
	b->byte++;
	b->bit = 0;
	if (b->byte < b->len && b->zeros >= 2 && b->p[b->byte] == 3) {
		b->byte++;
		b->zeros = 0;
	}
}

static u32 bits_get1(struct h26x_bits *b)
{
	u32 v;

	if (b->byte >= b->len) {
		b->error = 1;
		return 0;
	}
	v = (b->p[b->byte] >> (7 - b->bit)) & 1;
	b->nbits++;
	if (++b->bit == 8)
		bits_next_byte(b);
	return v;
}

u32 h26x_u(struct h26x_bits *b, int n)
{
	u32 v = 0;

	while (n-- > 0)
		v = (v << 1) | bits_get1(b);
	return v;
}

u32 h26x_ue(struct h26x_bits *b)
{
	int lz = 0;

	while (!bits_get1(b)) {
		if (b->error || ++lz > 31) {
			b->error = 1;
			return 0;
		}
	}
	return lz ? ((1u << lz) - 1 + h26x_u(b, lz)) : 0;
}

s32 h26x_se(struct h26x_bits *b)
{
	u32 k = h26x_ue(b);

	return (k & 1) ? (s32)((k + 1) >> 1) : -(s32)(k >> 1);
}

/* more_rbsp_data(): anything before the stop bit */
int h26x_more_rbsp(struct h26x_bits *b)
{
	u32 last, i;

	if (b->byte >= b->len)
		return 0;
	for (last = b->len; last > b->byte && !b->p[last - 1]; last--)
		;
	if (last <= b->byte)
		return 0;
	if (last - 1 > b->byte)
		return 1;
	/* in the last byte: any bit after the current one before the stop bit */
	for (i = 0; i < 8; i++)
		if (b->p[last - 1] & (1 << i))
			break;
	return 7 - (int)i > (int)b->bit;
}

/* Table 7-3, 7-4 defaults and zig-zag order */
static const u8 default_4x4_intra[16] = {
	6, 13, 13, 20, 20, 20, 28, 28, 28, 28, 32, 32, 32, 37, 37, 42 };
static const u8 default_4x4_inter[16] = {
	10, 14, 14, 20, 20, 20, 24, 24, 24, 24, 27, 27, 27, 30, 30, 34 };
static const u8 default_8x8_intra[64] = {
	6, 10, 10, 13, 11, 13, 16, 16, 16, 16, 18, 18, 18, 18, 18, 23,
	23, 23, 23, 23, 23, 25, 25, 25, 25, 25, 25, 25, 27, 27, 27, 27,
	27, 27, 27, 27, 29, 29, 29, 29, 29, 29, 29, 31, 31, 31, 31, 31,
	31, 33, 33, 33, 33, 33, 36, 36, 36, 36, 38, 38, 38, 40, 40, 42 };
static const u8 default_8x8_inter[64] = {
	9, 13, 13, 15, 13, 15, 17, 17, 17, 17, 19, 19, 19, 19, 19, 21,
	21, 21, 21, 21, 21, 22, 22, 22, 22, 22, 22, 22, 24, 24, 24, 24,
	24, 24, 24, 24, 25, 25, 25, 25, 25, 25, 25, 27, 27, 27, 27, 27,
	27, 28, 28, 28, 28, 28, 30, 30, 30, 30, 32, 32, 32, 33, 33, 35 };

/* scaling_list(): returns 1 when useDefaultScalingMatrixFlag */
static int parse_scaling_list(struct h26x_bits *b, u8 *list, int size)
{
	int last = 8, next = 8, j;

	for (j = 0; j < size; j++) {
		if (next) {
			s32 delta = h26x_se(b);

			next = (last + delta + 256) % 256;
			if (j == 0 && next == 0)
				return 1;
		}
		list[j] = next ? next : last;
		last = list[j];
	}
	return 0;
}

/*
 * Scaling lists of an SPS (fall-back rule A) or a PPS (rule B, with the
 * SPS's lists as fall-back). n is 8 or 12 (only the first 8 kept: 4:2:0).
 */
static void parse_scaling_matrix(struct h26x_bits *b, int n, u8 present[12],
				 u8 l4[6][16], u8 l8[2][64],
				 u8 (*fb4)[16], u8 (*fb8)[64])
{
	u8 dummy[64];
	int i;

	for (i = 0; i < n; i++) {
		present[i] = h26x_u(b, 1);
		if (i < 6) {
			if (!present[i]) {
				if (i == 0 || i == 3)
					memcpy(l4[i], fb4 ? fb4[i] : (i ? default_4x4_inter : default_4x4_intra), 16);
				else
					memcpy(l4[i], l4[i - 1], 16);
			} else if (parse_scaling_list(b, l4[i], 16)) {
				memcpy(l4[i], i < 3 ? default_4x4_intra : default_4x4_inter, 16);
			}
		} else if (i < 8) {
			if (!present[i])
				memcpy(l8[i - 6], fb8 ? fb8[i - 6] : (i == 6 ? default_8x8_intra : default_8x8_inter), 64);
			else if (parse_scaling_list(b, l8[i - 6], 64))
				memcpy(l8[i - 6], i == 6 ? default_8x8_intra : default_8x8_inter, 64);
		} else if (present[i]) {
			parse_scaling_list(b, dummy, 64);	/* 4:4:4 Cb/Cr 8x8: not used */
		}
	}
	for (; i < 8; i++) {	/* 8x8 lists not coded (no transform_8x8_mode) */
		if (i >= 6)
			memcpy(l8[i - 6], fb8 ? fb8[i - 6] : (i == 6 ? default_8x8_intra : default_8x8_inter), 64);
	}
}

static void flat_matrix(u8 l4[6][16], u8 l8[2][64])
{
	memset(l4, 16, 6 * 16);
	memset(l8, 16, 2 * 64);
}

static void skip_hrd(struct h26x_bits *b)
{
	u32 i, n = h26x_ue(b) + 1;

	h26x_u(b, 8);		/* bit_rate_scale, cpb_size_scale */
	for (i = 0; i < n && !b->error; i++) {
		h26x_ue(b);
		h26x_ue(b);
		h26x_u(b, 1);
	}
	h26x_u(b, 20);		/* the four 5-bit lengths */
}

static void parse_vui(struct h26x_bits *b, struct h264_sps *sps)
{
	int nal_hrd, vcl_hrd;

	if (h26x_u(b, 1) && h26x_u(b, 8) == 255)	/* aspect_ratio_idc Extended_SAR */
		h26x_u(b, 32);
	if (h26x_u(b, 1))			/* overscan_info_present */
		h26x_u(b, 1);
	if (h26x_u(b, 1)) {			/* video_signal_type_present */
		h26x_u(b, 3);
		sps->full_range = h26x_u(b, 1);
		if (h26x_u(b, 1))
			h26x_u(b, 24);
	}
	if (h26x_u(b, 1)) {			/* chroma_loc_info_present */
		h26x_ue(b);
		h26x_ue(b);
	}
	if (h26x_u(b, 1)) {			/* timing_info_present */
		h26x_u(b, 32);
		h26x_u(b, 32);
		h26x_u(b, 1);
	}
	nal_hrd = h26x_u(b, 1);
	if (nal_hrd)
		skip_hrd(b);
	vcl_hrd = h26x_u(b, 1);
	if (vcl_hrd)
		skip_hrd(b);
	if (nal_hrd || vcl_hrd)
		h26x_u(b, 1);			/* low_delay_hrd_flag */
	h26x_u(b, 1);				/* pic_struct_present_flag */
	if (h26x_u(b, 1) && !b->error) {	/* bitstream_restriction_flag */
		u32 reorder, dpb;

		h26x_u(b, 1);
		h26x_ue(b);
		h26x_ue(b);
		h26x_ue(b);
		h26x_ue(b);
		reorder = h26x_ue(b);
		dpb = h26x_ue(b);
		if (!b->error && reorder <= 16 && dpb <= 16) {
			sps->bitstream_restriction = 1;
			sps->max_num_reorder_frames = reorder;
			sps->max_dec_frame_buffering = dpb;
		}
	}
	b->error = 0;	/* a damaged VUI tail does not make the SPS unusable */
}

static int high_profile(u8 p)
{
	return p == 100 || p == 110 || p == 122 || p == 244 || p == 44 || p == 83 ||
	       p == 86 || p == 118 || p == 128 || p == 138 || p == 139 || p == 134 || p == 135;
}

int h264_parse_sps(struct h264_sps *sps, const u8 *p, u32 len)
{
	struct h26x_bits b;
	u32 v, i;

	memset(sps, 0, sizeof(*sps));
	h26x_bits_init(&b, p, len);
	sps->profile_idc = h26x_u(&b, 8);
	h26x_u(&b, 8);				/* constraint flags */
	sps->level_idc = h26x_u(&b, 8);
	v = h26x_ue(&b);
	if (v >= H264_MAX_SPS)
		return -1;
	sps->id = v;
	sps->chroma_format_idc = 1;
	flat_matrix(sps->scaling4x4, sps->scaling8x8);
	if (high_profile(sps->profile_idc)) {
		sps->chroma_format_idc = h26x_ue(&b);
		if (sps->chroma_format_idc > 3)
			return -1;
		if (sps->chroma_format_idc == 3)
			h26x_u(&b, 1);
		sps->bit_depth_luma = h26x_ue(&b);
		sps->bit_depth_chroma = h26x_ue(&b);
		h26x_u(&b, 1);			/* qpprime_y_zero_transform_bypass */
		sps->seq_scaling_matrix_present = h26x_u(&b, 1);
		if (sps->seq_scaling_matrix_present)
			parse_scaling_matrix(&b, sps->chroma_format_idc != 3 ? 8 : 12,
					     sps->scaling_list_present, sps->scaling4x4,
					     sps->scaling8x8, NULL, NULL);
	}
	v = h26x_ue(&b);
	if (v > 12)
		return -1;
	sps->log2_max_frame_num = v;
	sps->poc_type = h26x_ue(&b);
	if (sps->poc_type == 0) {
		v = h26x_ue(&b);
		if (v > 12)
			return -1;
		sps->log2_max_poc_lsb = v;
	} else if (sps->poc_type == 1) {
		sps->delta_pic_order_always_zero = h26x_u(&b, 1);
		sps->offset_for_non_ref_pic = h26x_se(&b);
		sps->offset_for_top_to_bottom_field = h26x_se(&b);
		v = h26x_ue(&b);
		if (v > 255)
			return -1;
		sps->num_ref_frames_in_poc_cycle = v;
		for (i = 0; i < v; i++)
			sps->offset_for_ref_frame[i] = h26x_se(&b);
	} else if (sps->poc_type != 2) {
		return -1;
	}
	v = h26x_ue(&b);
	if (v > 16)
		return -1;
	sps->max_num_ref_frames = v;
	sps->gaps_in_frame_num_allowed = h26x_u(&b, 1);
	sps->pic_width_in_mbs = h26x_ue(&b);
	sps->pic_height_in_map_units = h26x_ue(&b);
	sps->frame_mbs_only = h26x_u(&b, 1);
	if (!sps->frame_mbs_only)
		sps->mb_adaptive_frame_field = h26x_u(&b, 1);
	sps->direct_8x8_inference = h26x_u(&b, 1);
	sps->frame_cropping = h26x_u(&b, 1);
	if (sps->frame_cropping) {
		sps->crop_left = h26x_ue(&b);
		sps->crop_right = h26x_ue(&b);
		sps->crop_top = h26x_ue(&b);
		sps->crop_bottom = h26x_ue(&b);
	}
	sps->vui_present = h26x_u(&b, 1);
	if (sps->vui_present)
		parse_vui(&b, sps);
	if (b.error || sps->pic_width_in_mbs > 511 || sps->pic_height_in_map_units > 511)
		return -1;
	sps->valid = 1;
	return 0;
}

int h264_parse_pps(struct h264_pps *pps, const struct h264_sps *sps_table, const u8 *p, u32 len)
{
	const struct h264_sps *sps;
	struct h26x_bits b;
	u32 v;

	memset(pps, 0, sizeof(*pps));
	h26x_bits_init(&b, p, len);
	v = h26x_ue(&b);
	if (v >= H264_MAX_PPS)
		return -1;
	pps->id = v;
	v = h26x_ue(&b);
	if (v >= H264_MAX_SPS || !sps_table[v].valid)
		return -1;
	pps->sps_id = v;
	sps = &sps_table[v];
	pps->entropy_coding_mode = h26x_u(&b, 1);
	pps->bottom_field_pic_order_in_frame_present = h26x_u(&b, 1);
	pps->num_slice_groups = h26x_ue(&b);
	if (pps->num_slice_groups)	/* FMO: Baseline only, not supported by the hardware */
		return -1;
	v = h26x_ue(&b);
	if (v > 31)
		return -1;
	pps->num_ref_idx_l0_default = v;
	v = h26x_ue(&b);
	if (v > 31)
		return -1;
	pps->num_ref_idx_l1_default = v;
	pps->weighted_pred = h26x_u(&b, 1);
	pps->weighted_bipred_idc = h26x_u(&b, 2);
	pps->pic_init_qp = h26x_se(&b);
	pps->pic_init_qs = h26x_se(&b);
	pps->chroma_qp_index_offset = h26x_se(&b);
	pps->deblocking_filter_control_present = h26x_u(&b, 1);
	pps->constrained_intra_pred = h26x_u(&b, 1);
	pps->redundant_pic_cnt_present = h26x_u(&b, 1);
	pps->second_chroma_qp_index_offset = pps->chroma_qp_index_offset;
	memcpy(pps->scaling4x4, sps->scaling4x4, sizeof(pps->scaling4x4));
	memcpy(pps->scaling8x8, sps->scaling8x8, sizeof(pps->scaling8x8));
	if (h26x_more_rbsp(&b)) {
		pps->transform_8x8_mode = h26x_u(&b, 1);
		pps->pic_scaling_matrix_present = h26x_u(&b, 1);
		if (pps->pic_scaling_matrix_present) {
			int n = 6 + ((sps->chroma_format_idc != 3) ? 2 : 6) * pps->transform_8x8_mode;
			u8 (*fb4)[16] = NULL;
			u8 (*fb8)[64] = NULL;
			u8 s4[6][16], s8[2][64];

			if (sps->seq_scaling_matrix_present) {
				memcpy(s4, sps->scaling4x4, sizeof(s4));
				memcpy(s8, sps->scaling8x8, sizeof(s8));
				fb4 = s4;
				fb8 = s8;
			}
			parse_scaling_matrix(&b, n, pps->scaling_list_present, pps->scaling4x4,
					     pps->scaling8x8, fb4, fb8);
		}
		pps->second_chroma_qp_index_offset = h26x_se(&b);
	}
	if (b.error)
		return -1;
	pps->valid = 1;
	return 0;
}

static void skip_pred_weight_table(struct h26x_bits *b, const struct h264_sps *sps,
				   const struct h264_slice *sh)
{
	int l, i, lists = (sh->slice_type == H264_SLICE_B) ? 2 : 1;

	h26x_ue(b);					/* luma_log2_weight_denom */
	if (sps->chroma_format_idc)
		h26x_ue(b);
	for (l = 0; l < lists; l++) {
		int n = (l ? sh->num_ref_idx_l1 : sh->num_ref_idx_l0) + 1;

		for (i = 0; i < n && !b->error; i++) {
			if (h26x_u(b, 1)) {
				h26x_se(b);
				h26x_se(b);
			}
			if (sps->chroma_format_idc && h26x_u(b, 1)) {
				h26x_se(b);
				h26x_se(b);
				h26x_se(b);
				h26x_se(b);
			}
		}
	}
}

static int parse_rplm(struct h26x_bits *b, struct h264_slice *sh, int l)
{
	int n = 0;

	if (!h26x_u(b, 1))
		return 0;
	for (;;) {
		u32 idc = h26x_ue(b);

		if (idc == 3 || b->error)
			break;
		if (idc > 5 || n >= H264_MAX_RPLM - 1)
			return -1;
		sh->rplm[l][n].idc = idc;
		sh->rplm[l][n].val = h26x_ue(b);
		n++;
	}
	sh->n_rplm[l] = n;
	return 0;
}

int h264_parse_slice(struct h264_slice *sh, const struct h264_nal *nal,
		     const struct h264_sps *sps_table, const struct h264_pps *pps_table,
		     const u8 *p, u32 len)
{
	const struct h264_pps *pps;
	const struct h264_sps *sps;
	struct h26x_bits b;
	u32 v;

	memset(sh, 0, sizeof(*sh));
	sh->nal_type = nal->type;
	sh->nal_ref_idc = nal->ref_idc;
	h26x_bits_init(&b, p, len);
	sh->first_mb_zero = h26x_ue(&b) == 0;
	v = h26x_ue(&b);
	if (v > 9)
		return -1;
	sh->slice_type = v % 5;
	v = h26x_ue(&b);
	if (v >= H264_MAX_PPS || !pps_table[v].valid)
		return -1;
	sh->pps_id = v;
	pps = &pps_table[v];
	sps = &sps_table[pps->sps_id];
	if (!sps->valid)
		return -1;
	sh->frame_num = h26x_u(&b, sps->log2_max_frame_num + 4);
	if (!sps->frame_mbs_only) {
		sh->field_pic = h26x_u(&b, 1);
		if (sh->field_pic)
			sh->bottom_field = h26x_u(&b, 1);
	}
	if (nal->type == H264_NAL_IDR)
		sh->idr_pic_id = h26x_ue(&b);
	if (sps->poc_type == 0) {
		sh->poc_lsb = h26x_u(&b, sps->log2_max_poc_lsb + 4);
		if (pps->bottom_field_pic_order_in_frame_present && !sh->field_pic)
			sh->delta_poc_bottom = h26x_se(&b);
	} else if (sps->poc_type == 1 && !sps->delta_pic_order_always_zero) {
		sh->delta_poc[0] = h26x_se(&b);
		if (pps->bottom_field_pic_order_in_frame_present && !sh->field_pic)
			sh->delta_poc[1] = h26x_se(&b);
	}
	if (pps->redundant_pic_cnt_present)
		h26x_ue(&b);
	if (sh->slice_type == H264_SLICE_B)
		h26x_u(&b, 1);			/* direct_spatial_mv_pred */
	sh->num_ref_idx_l0 = pps->num_ref_idx_l0_default;
	sh->num_ref_idx_l1 = pps->num_ref_idx_l1_default;
	if (sh->slice_type == H264_SLICE_P || sh->slice_type == H264_SLICE_SP ||
	    sh->slice_type == H264_SLICE_B) {
		sh->num_ref_idx_override = h26x_u(&b, 1);
		if (sh->num_ref_idx_override) {
			sh->num_ref_idx_l0 = h26x_ue(&b);
			if (sh->slice_type == H264_SLICE_B)
				sh->num_ref_idx_l1 = h26x_ue(&b);
		}
		if (sh->num_ref_idx_l0 > 31 || sh->num_ref_idx_l1 > 31)
			return -1;
	}
	if (sh->slice_type != H264_SLICE_I && sh->slice_type != H264_SLICE_SI) {
		if (parse_rplm(&b, sh, 0))
			return -1;
		if (sh->slice_type == H264_SLICE_B && parse_rplm(&b, sh, 1))
			return -1;
	}
	if ((pps->weighted_pred && (sh->slice_type == H264_SLICE_P || sh->slice_type == H264_SLICE_SP)) ||
	    (pps->weighted_bipred_idc == 1 && sh->slice_type == H264_SLICE_B))
		skip_pred_weight_table(&b, sps, sh);
	if (nal->ref_idc) {
		if (nal->type == H264_NAL_IDR) {
			sh->no_output_of_prior_pics = h26x_u(&b, 1);
			sh->long_term_reference = h26x_u(&b, 1);
		} else {
			sh->adaptive_marking = h26x_u(&b, 1);
			while (sh->adaptive_marking) {
				struct h264_mmco *m;
				u32 op = h26x_ue(&b);

				if (op == 0 || b.error)
					break;
				if (op > 6 || sh->n_mmco >= H264_MAX_MMCO)
					return -1;
				m = &sh->mmco[sh->n_mmco++];
				m->op = op;
				if (op == 1 || op == 3)
					m->diff_pic_nums = h26x_ue(&b);
				if (op == 2)
					m->long_term_pic_num = h26x_ue(&b);
				if (op == 3 || op == 6)
					m->long_term_frame_idx = h26x_ue(&b);
				if (op == 4)
					m->max_long_term_frame_idx = h26x_ue(&b);
			}
		}
	}
	return b.error ? -1 : 0;
}

void h264_sps_size(const struct h264_sps *sps, u32 *w, u32 *h, u32 *coded_w, u32 *coded_h)
{
	u32 cw = (sps->pic_width_in_mbs + 1) * 16;
	u32 ch = (sps->pic_height_in_map_units + 1) * 16 * (2 - sps->frame_mbs_only);
	u32 ux = sps->chroma_format_idc == 1 || sps->chroma_format_idc == 2 ? 2 : 1;
	u32 uy = (sps->chroma_format_idc == 1 ? 2 : 1) * (2 - sps->frame_mbs_only);
	u32 cx = ux * (sps->crop_left + sps->crop_right);
	u32 cy = uy * (sps->crop_top + sps->crop_bottom);

	*coded_w = cw;
	*coded_h = ch;
	*w = cx < cw ? cw - cx : cw;
	*h = cy < ch ? ch - cy : ch;
}

/* raster positions of an n x n list's coefficients in the order they are coded (frame scan) */
static void put_matrix(u8 *out, const u8 *list, int n)
{
	int d, i, k = 0;

	for (d = 0; d < 2 * n - 1; d++) {
		for (i = 0; i <= d; i++) {
			int row = d & 1 ? i : d - i, col = d - row;

			/* each word's first byte is its rightmost column */
			if (row < n && col < n)
				out[(row * n + col) ^ 3] = list[k++];
		}
	}
}

void h264_build_qmat(const struct h264_sps *sps, const struct h264_pps *pps, u8 qmat[224])
{
	int i;

	(void)sps;
	for (i = 0; i < 6; i++)
		put_matrix(qmat + 16 * i, pps->scaling4x4[i], 4);
	for (i = 0; i < 2; i++)
		put_matrix(qmat + 96 + 64 * i, pps->scaling8x8[i], 8);
}
