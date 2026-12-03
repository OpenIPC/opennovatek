// SPDX-License-Identifier: GPL-2.0
/*
 * H.264 / H.265 parameter sets and slice headers.
 *
 * Ported from the Novatek NS02501 (NT98533) HDAL SDK, GPL:
 * nvt_vdocdc/h264/src/h264enc_header.c (encode_sps, encode_sps_vui,
 * encode_pps, h264Enc_encSliceHeader) and h265/src/h265enc_header.c
 * (writeH265VPS, writeH265SPS, writeVUI, writeH265PPS, profile_tier_level,
 * h265Enc_encSliceHeader, ref_pic_list_modification, dec_ref_pic_marking),
 * reduced to slices of whole rows and IDR / I / P pictures; temporal layers
 * and the long-term reference as NA51103's driver writes them.  Where
 * NA51103's driver differs from the NT98533 source (the HEVC VUI's colour
 * description, the PPS flags it sets, the long-term syntax of the H.265
 * slice header, the temporal ids), it follows NA51103's, see
 * docs/h26x-enc.md.
 */
#include "venc_hdr.h"

/* ref_idc: H.264 nal_ref_idc; H.265 nuh_temporal_id_plus1 (0 taken as 1) */
static u32 nal_start(u8 *p, u32 codec, u32 type, u32 ref_idc)
{
	p[0] = 0;
	p[1] = 0;
	p[2] = 0;
	p[3] = 1;
	if (codec == VENC_CODEC_H264) {
		p[4] = ((ref_idc & 3) << 5) | (type & 0x1f);
		return 5;
	}
	p[4] = (type & 0x3f) << 1;	/* forbidden 0, type, layer id 0 */
	p[5] = ref_idc ? ref_idc & 7 : 1;	/* temporal id + 1 */
	return 6;
}

/* the RBSP in tmp to a NAL unit at out; returns its length, 0 if no room */
static u32 nal_put(u8 *out, u32 cap, u32 codec, u32 type, u32 ref_idc,
		   const struct venc_bs *bs)
{
	u32 len = venc_bs_bytes(bs);

	if (bs->err || 6 + len * 3 / 2 + 1 > cap)
		return 0;
	len = nal_start(out, codec, type, ref_idc);
	return len + venc_rbsp_to_ebsp(out + len, bs->buf, venc_bs_bytes(bs));
}

/* ---- H.264 ---- */

static void h264_vui(struct venc_bs *bs, const struct venc_seq *s)
{
	u32 fr = s->frame_rate, tick, scale;

	if (s->sar_w && s->sar_h) {
		venc_bs_put(bs, 1, 1);		/* aspect_ratio_info_present */
		venc_bs_put(bs, 255, 8);	/* Extended_SAR */
		venc_bs_put(bs, s->sar_w, 16);
		venc_bs_put(bs, s->sar_h, 16);
	} else {
		venc_bs_put(bs, 0, 1);
	}
	venc_bs_put(bs, 0, 1);			/* overscan_info_present */
	venc_bs_put(bs, 1, 1);			/* video_signal_type_present */
	venc_bs_put(bs, s->video_format, 3);
	venc_bs_put(bs, s->full_range, 1);
	if (s->colour_primaries == 2 && s->transfer == 2 && s->matrix == 2) {
		venc_bs_put(bs, 0, 1);		/* colour_description_present */
	} else {
		venc_bs_put(bs, 1, 1);
		venc_bs_put(bs, s->colour_primaries, 8);
		venc_bs_put(bs, s->transfer, 8);
		venc_bs_put(bs, s->matrix, 8);
	}
	venc_bs_put(bs, 0, 1);			/* chroma_loc_info_present */
	if (!fr || !s->timing_en) {
		venc_bs_put(bs, 0, 1);		/* timing_info_present */
	} else {
		venc_bs_put(bs, 1, 1);
		if (fr % 1000) {
			u32 ceil = (fr / 1000 + 1) * 1000;
			s32 d1 = (s32)(1001 * fr / 1000) - (s32)ceil;
			s32 d2 = (s32)fr - (s32)ceil;

			if (d1 < 0)
				d1 = -d1;
			if (d2 < 0)
				d2 = -d2;
			if (d1 < d2) {
				tick = 1001;
				scale = ceil * 2;
			} else {
				tick = 1000;
				scale = fr * 2;
			}
		} else {
			tick = 1000;
			scale = fr * 2;		/* two ticks a frame */
		}
		venc_bs_put(bs, tick, 32);
		venc_bs_put(bs, scale, 32);
		venc_bs_put(bs, 0, 1);		/* fixed_frame_rate */
	}
	venc_bs_put(bs, 0, 1);			/* nal_hrd_parameters_present */
	venc_bs_put(bs, 0, 1);			/* vcl_hrd_parameters_present */
	venc_bs_put(bs, 0, 1);			/* pic_struct_present */
	venc_bs_put(bs, 0, 1);			/* bitstream_restriction */
}

static void h264_sps(struct venc_bs *bs, const struct venc_seq *s)
{
	u32 mbw = (s->width + 15) / 16, mbh = (s->height + 15) / 16;
	u32 crop_r = (mbw * 16 - s->disp_width) / 2;
	u32 crop_b = (mbh * 16 - s->height) / 2;

	venc_bs_put(bs, s->profile_idc, 8);
	venc_bs_put(bs, 0, 8);			/* constraint flags, reserved */
	venc_bs_put(bs, s->level_idc, 8);
	venc_bs_ue(bs, 0);			/* seq_parameter_set_id */
	if (s->profile_idc >= 100) {
		venc_bs_ue(bs, 1);		/* chroma_format_idc 4:2:0 */
		venc_bs_ue(bs, 0);		/* bit_depth_luma_minus8 */
		venc_bs_ue(bs, 0);		/* bit_depth_chroma_minus8 */
		venc_bs_put(bs, 0, 1);		/* qpprime_y_zero_transform_bypass */
		venc_bs_put(bs, 0, 1);		/* seq_scaling_matrix_present */
	}
	venc_bs_ue(bs, s->log2_max_frm - 4);
	venc_bs_ue(bs, 0);			/* pic_order_cnt_type */
	venc_bs_ue(bs, s->log2_max_poc - 4);
	venc_bs_ue(bs, s->num_ref_frames);
	venc_bs_put(bs, 1, 1);			/* gaps_in_frame_num_allowed */
	venc_bs_ue(bs, mbw - 1);
	venc_bs_ue(bs, mbh - 1);
	venc_bs_put(bs, 1, 1);			/* frame_mbs_only */
	venc_bs_put(bs, s->direct8x8, 1);
	if (crop_r || crop_b) {
		venc_bs_put(bs, 1, 1);		/* frame_cropping */
		venc_bs_ue(bs, 0);
		venc_bs_ue(bs, crop_r);
		venc_bs_ue(bs, 0);
		venc_bs_ue(bs, crop_b);
	} else {
		venc_bs_put(bs, 0, 1);
	}
	venc_bs_put(bs, s->vui_en, 1);
	if (s->vui_en)
		h264_vui(bs, s);
	venc_bs_trailing(bs);
}

static void h264_pps(struct venc_bs *bs, const struct venc_seq *s)
{
	venc_bs_ue(bs, 0);			/* pic_parameter_set_id */
	venc_bs_ue(bs, 0);			/* seq_parameter_set_id */
	venc_bs_put(bs, s->cabac, 1);
	venc_bs_put(bs, 0, 1);			/* bottom_field_pic_order_in_frame_present */
	venc_bs_ue(bs, 0);			/* num_slice_groups_minus1 */
	venc_bs_ue(bs, 0);			/* num_ref_idx_l0_default_active_minus1 */
	venc_bs_ue(bs, 0);			/* num_ref_idx_l1_default_active_minus1 */
	venc_bs_put(bs, 0, 1);			/* weighted_pred */
	venc_bs_put(bs, 0, 2);			/* weighted_bipred_idc */
	venc_bs_se(bs, 0);			/* pic_init_qp_minus26 */
	venc_bs_se(bs, 0);			/* pic_init_qs_minus26 */
	venc_bs_se(bs, s->cb_qp_ofs);		/* chroma_qp_index_offset */
	venc_bs_put(bs, 1, 1);			/* deblocking_filter_control_present */
	venc_bs_put(bs, 0, 1);			/* constrained_intra_pred */
	venc_bs_put(bs, 0, 1);			/* redundant_pic_cnt_present */
	if (s->profile_idc >= 100) {
		venc_bs_put(bs, s->trans8x8, 1);
		venc_bs_put(bs, 0, 1);		/* pic_scaling_matrix_present */
		venc_bs_se(bs, s->cr_qp_ofs);	/* second_chroma_qp_index_offset */
	}
	venc_bs_trailing(bs);
}

static u32 h264_slice(const struct venc_seq *s, const struct venc_pic *p,
		      u8 *out, u32 cap, u32 *last_bits)
{
	u8 tmp[VENC_SLICE_HDR_MAX];
	struct venc_bs bs;
	u32 idr = p->type == VENC_IDR_SLICE;
	u32 intra = p->type != VENC_P_SLICE;
	u32 res, len;

	venc_bs_init(&bs, tmp, sizeof(tmp));
	venc_bs_ue(&bs, p->first);		/* first_mb_in_slice */
	venc_bs_ue(&bs, intra ? 7 : 5);		/* slice_type: I / P, all alike */
	venc_bs_ue(&bs, 0);			/* pic_parameter_set_id */
	venc_bs_put(&bs, p->frame_num & ((1u << s->log2_max_frm) - 1),
		    s->log2_max_frm);
	if (idr)
		venc_bs_ue(&bs, p->idr_pic_id & 1);
	venc_bs_put(&bs, (p->poc << 1) & ((1u << s->log2_max_poc) - 1),
		    s->log2_max_poc);		/* pic_order_cnt_lsb */
	if (!intra) {
		venc_bs_put(&bs, 0, 1);		/* num_ref_idx_active_override */
		/* ref_pic_list_modification (h264enc_header.c) */
		venc_bs_put(&bs, p->reorder != VENC_REORDER_NONE, 1);
		if (p->reorder == VENC_REORDER_LT0) {
			venc_bs_ue(&bs, 2);	/* long_term_pic_num */
			venc_bs_ue(&bs, 0);
		} else if (p->reorder == VENC_REORDER_ST2) {
			venc_bs_ue(&bs, 0);	/* abs_diff_pic_num_minus1, subtract */
			venc_bs_ue(&bs, 1);
		}
		if (p->reorder != VENC_REORDER_NONE)
			venc_bs_ue(&bs, 3);	/* end of the list */
	}
	/* dec_ref_pic_marking, reference pictures only */
	if (p->nal_ref_idc) {
		if (idr) {
			venc_bs_put(&bs, 0, 1);	/* no_output_of_prior_pics */
			venc_bs_put(&bs, !!p->idr_lt, 1); /* long_term_reference */
		} else if (p->mmco3) {
			venc_bs_put(&bs, 1, 1);	/* adaptive_ref_pic_marking_mode */
			venc_bs_ue(&bs, 3);	/* short-term to long-term */
			venc_bs_ue(&bs, p->mmco3_diff);
			venc_bs_ue(&bs, 0);	/* long_term_frame_idx */
			venc_bs_ue(&bs, 0);	/* end */
		} else {
			venc_bs_put(&bs, 0, 1);	/* sliding window */
		}
	}
	if (s->cabac && !intra)
		venc_bs_ue(&bs, 0);		/* cabac_init_idc */
	venc_bs_se(&bs, (s32)p->qp - 26);	/* slice_qp_delta */
	/* disable_deblocking_filter_idc from the HDAL value (h264enc_header.c) */
	if ((s->disable_db & 3) == 1) {
		venc_bs_ue(&bs, 1);
	} else {
		venc_bs_ue(&bs, (s->disable_db & 2) ? 0 : 2);
		venc_bs_se(&bs, s->db_alpha);
		venc_bs_se(&bs, s->db_beta);
	}
	res = bs.bits & 7;
	if (!res)
		res = 8;
	if (s->cabac) {				/* cabac_alignment_one_bit */
		while (bs.bits & 7)
			venc_bs_put(&bs, 1, 1);
		res = 8;
	}
	if (bs.err)
		return 0;
	len = nal_put(out, cap, VENC_CODEC_H264,
		      idr ? H264_NAL_IDR : H264_NAL_SLICE, p->nal_ref_idc, &bs);
	*last_bits = res;
	return len;
}

/* ---- H.265 ---- */

static void h265_ptl(struct venc_bs *bs, u32 level, u32 max_sub)
{
	u32 j;

	venc_bs_put(bs, 0, 2);			/* general_profile_space */
	venc_bs_put(bs, 0, 1);			/* general_tier_flag: Main */
	venc_bs_put(bs, 1, 5);			/* general_profile_idc: Main */
	for (j = 0; j < 32; j++)		/* compatible: Main, Main 10 */
		venc_bs_put(bs, j == 1 || j == 2, 1);
	venc_bs_put(bs, 0, 4);			/* progressive, interlaced, non_packed, frame_only */
	venc_bs_put(bs, 0, 32);			/* general_reserved_zero_43bits */
	venc_bs_put(bs, 0, 11);
	venc_bs_put(bs, 0, 1);			/* general_inbld_flag */
	venc_bs_put(bs, level, 8);
	for (j = 0; j < max_sub; j++) {
		venc_bs_put(bs, 0, 1);		/* sub_layer_profile_present */
		venc_bs_put(bs, 0, 1);		/* sub_layer_level_present */
	}
	if (max_sub)
		for (j = max_sub; j < 8; j++)
			venc_bs_put(bs, 0, 2);	/* reserved_zero_2bits */
}

/* sub_layer_ordering_info for every sub-layer (present flag 1) */
static void h265_sub_layer_ordering(struct venc_bs *bs, const struct venc_seq *s)
{
	u32 i;

	venc_bs_put(bs, 1, 1);			/* sub_layer_ordering_info_present */
	for (i = 0; i <= s->max_sub_layers_minus1; i++) {
		venc_bs_ue(bs, s->num_ref_frames - 1);	/* max_dec_pic_buffering_minus1 */
		venc_bs_ue(bs, 0);		/* max_num_reorder_pics */
		venc_bs_ue(bs, 0);		/* max_latency_increase_plus1 */
	}
}

static void h265_vps(struct venc_bs *bs, const struct venc_seq *s)
{
	venc_bs_put(bs, 0, 4);			/* vps_video_parameter_set_id */
	venc_bs_put(bs, 1, 1);			/* vps_base_layer_internal */
	venc_bs_put(bs, 1, 1);			/* vps_base_layer_available */
	venc_bs_put(bs, 0, 6);			/* vps_max_layers_minus1 */
	venc_bs_put(bs, s->max_sub_layers_minus1, 3);
	venc_bs_put(bs, s->tid_nesting, 1);	/* vps_temporal_id_nesting */
	venc_bs_put(bs, 0xffff, 16);
	h265_ptl(bs, s->level_idc, s->max_sub_layers_minus1);
	h265_sub_layer_ordering(bs, s);
	venc_bs_put(bs, 0, 6);			/* vps_max_layer_id */
	venc_bs_ue(bs, 0);			/* vps_num_layer_sets_minus1 */
	venc_bs_put(bs, 0, 1);			/* vps_timing_info_present */
	venc_bs_put(bs, 0, 1);			/* vps_extension */
	venc_bs_trailing(bs);
}

static void h265_vui(struct venc_bs *bs, const struct venc_seq *s)
{
	u32 fr = s->frame_rate, tick, scale;

	if (s->sar_w && s->sar_h) {
		venc_bs_put(bs, 1, 1);
		venc_bs_put(bs, 255, 8);
		venc_bs_put(bs, s->sar_w, 16);
		venc_bs_put(bs, s->sar_h, 16);
	} else {
		venc_bs_put(bs, 0, 1);
	}
	venc_bs_put(bs, 0, 1);			/* overscan_info_present */
	venc_bs_put(bs, 1, 1);			/* video_signal_type_present */
	venc_bs_put(bs, s->video_format, 3);
	venc_bs_put(bs, s->full_range, 1);
	venc_bs_put(bs, 1, 1);			/* colour_description_present (NA51103: always) */
	venc_bs_put(bs, s->colour_primaries, 8);
	venc_bs_put(bs, s->transfer, 8);
	venc_bs_put(bs, s->matrix, 8);
	venc_bs_put(bs, 0, 1);			/* chroma_loc_info_present */
	venc_bs_put(bs, 0, 1);			/* neutral_chroma_indication */
	venc_bs_put(bs, 0, 1);			/* field_seq */
	venc_bs_put(bs, 0, 1);			/* frame_field_info_present */
	venc_bs_put(bs, 0, 1);			/* default_display_window */
	if (!fr || !s->timing_en) {
		venc_bs_put(bs, 0, 1);		/* vui_timing_info_present */
	} else {
		venc_bs_put(bs, 1, 1);
		if (fr % 1000) {
			u32 fl = fr / 1000 * 1000;
			s32 d1 = (s32)(1001 * fr / 1000) - (s32)(fl + 1000);
			s32 d2 = (s32)fr - (s32)(fl + 1000);

			if (d1 < 0)
				d1 = -d1;
			if (d2 < 0)
				d2 = -d2;
			if (d1 < d2) {
				tick = 1001;
				scale = fl + 1000;
			} else {
				tick = 1000;
				scale = fl;
			}
		} else {
			scale = 27000000;
			tick = scale / (fr / 1000);
		}
		venc_bs_put(bs, tick, 32);
		venc_bs_put(bs, scale, 32);
		venc_bs_put(bs, 0, 1);		/* vui_poc_proportional_to_timing */
		venc_bs_put(bs, 0, 1);		/* vui_hrd_parameters_present */
	}
	venc_bs_put(bs, 0, 1);			/* bitstream_restriction */
}

static void h265_sps(struct venc_bs *bs, const struct venc_seq *s)
{
	u32 w16 = (s->width + 15) & ~15u, h16 = (s->height + 15) & ~15u;
	u32 i, k;
	s32 prev;

	venc_bs_put(bs, 0, 4);			/* sps_video_parameter_set_id */
	venc_bs_put(bs, s->max_sub_layers_minus1, 3);
	venc_bs_put(bs, s->tid_nesting, 1);	/* sps_temporal_id_nesting */
	h265_ptl(bs, s->level_idc, s->max_sub_layers_minus1);
	venc_bs_ue(bs, 0);			/* sps_seq_parameter_set_id */
	venc_bs_ue(bs, 1);			/* chroma_format_idc 4:2:0 */
	venc_bs_ue(bs, w16);			/* pic_width_in_luma_samples */
	venc_bs_ue(bs, h16);			/* pic_height_in_luma_samples */
	venc_bs_put(bs, 1, 1);			/* conformance_window_flag */
	venc_bs_ue(bs, 0);
	venc_bs_ue(bs, (w16 - s->disp_width) / 2);
	venc_bs_ue(bs, 0);
	venc_bs_ue(bs, (h16 - s->height) / 2);
	venc_bs_ue(bs, 0);			/* bit_depth_luma_minus8 */
	venc_bs_ue(bs, 0);			/* bit_depth_chroma_minus8 */
	venc_bs_ue(bs, s->log2_max_poc - 4);
	h265_sub_layer_ordering(bs, s);
	venc_bs_ue(bs, 1);			/* log2_min_luma_coding_block_size_minus3: 16 */
	venc_bs_ue(bs, 2);			/* log2_diff_max_min: CTB 64 */
	venc_bs_ue(bs, 0);			/* log2_min_luma_transform_block_size_minus2: 4 */
	venc_bs_ue(bs, 2);			/* log2_diff_max_min_transform: 32 */
	venc_bs_ue(bs, 0);			/* max_transform_hierarchy_depth_inter */
	venc_bs_ue(bs, 1);			/* max_transform_hierarchy_depth_intra */
	venc_bs_put(bs, 0, 1);			/* scaling_list_enabled */
	venc_bs_put(bs, 0, 1);			/* amp_enabled */
	venc_bs_put(bs, s->sao_en, 1);
	venc_bs_put(bs, 0, 1);			/* pcm_enabled */
	venc_bs_ue(bs, s->num_st_rps);		/* num_short_term_ref_pic_sets */
	for (i = 0; i < s->num_st_rps; i++) {
		if (i)
			venc_bs_put(bs, 0, 1);	/* inter_ref_pic_set_prediction */
		venc_bs_ue(bs, s->rps_neg[i]);	/* num_negative_pics */
		venc_bs_ue(bs, 0);		/* num_positive_pics */
		for (k = 0, prev = 0; k < s->rps_neg[i]; k++) {
			venc_bs_ue(bs, prev - s->rps_delta[i][k] - 1);	/* delta_poc_s0_minus1 */
			venc_bs_put(bs, 1, 1);	/* used_by_curr_pic_s0 */
			prev = s->rps_delta[i][k];
		}
	}
	venc_bs_put(bs, s->lt_present, 1);	/* long_term_ref_pics_present */
	if (s->lt_present)
		venc_bs_ue(bs, 0);		/* num_long_term_ref_pics_sps */
	venc_bs_put(bs, s->tmvp_en, 1);		/* sps_temporal_mvp_enabled */
	venc_bs_put(bs, s->sis_en, 1);		/* strong_intra_smoothing_enabled */
	venc_bs_put(bs, s->vui_en, 1);
	if (s->vui_en)
		h265_vui(bs, s);
	venc_bs_put(bs, 0, 1);			/* sps_extension_present */
	venc_bs_trailing(bs);
}

static u32 h265_db_disabled(const struct venc_seq *s)
{
	return s->disable_db & 1;
}

static void h265_pps(struct venc_bs *bs, const struct venc_seq *s)
{
	venc_bs_ue(bs, 0);			/* pps_pic_parameter_set_id */
	venc_bs_ue(bs, 0);			/* pps_seq_parameter_set_id */
	venc_bs_put(bs, 0, 1);			/* dependent_slice_segments_enabled */
	venc_bs_put(bs, 0, 1);			/* output_flag_present */
	venc_bs_put(bs, 0, 3);			/* num_extra_slice_header_bits */
	venc_bs_put(bs, 0, 1);			/* sign_data_hiding_enabled */
	venc_bs_put(bs, 0, 1);			/* cabac_init_present */
	venc_bs_ue(bs, 0);			/* num_ref_idx_l0_default_active_minus1 */
	venc_bs_ue(bs, 0);			/* num_ref_idx_l1_default_active_minus1 */
	venc_bs_se(bs, 0);			/* init_qp_minus26 */
	venc_bs_put(bs, 0, 1);			/* constrained_intra_pred */
	venc_bs_put(bs, 0, 1);			/* transform_skip_enabled */
	venc_bs_put(bs, 1, 1);			/* cu_qp_delta_enabled (NA51103: on) */
	venc_bs_ue(bs, 2);			/* diff_cu_qp_delta_depth: 16x16 */
	venc_bs_se(bs, s->cb_qp_ofs);
	venc_bs_se(bs, s->cr_qp_ofs);
	venc_bs_put(bs, 0, 1);			/* pps_slice_chroma_qp_offsets_present */
	venc_bs_put(bs, 0, 1);			/* weighted_pred */
	venc_bs_put(bs, 0, 1);			/* weighted_bipred */
	venc_bs_put(bs, 0, 1);			/* transquant_bypass_enabled */
	venc_bs_put(bs, 0, 1);			/* tiles_enabled */
	venc_bs_put(bs, 0, 1);			/* entropy_coding_sync_enabled */
	venc_bs_put(bs, (s->disable_db >> 1) & 1, 1); /* loop_filter_across_slices */
	venc_bs_put(bs, 1, 1);			/* deblocking_filter_control_present */
	venc_bs_put(bs, 1, 1);			/* deblocking_filter_override_enabled */
	venc_bs_put(bs, h265_db_disabled(s), 1); /* pps_deblocking_filter_disabled */
	if (!h265_db_disabled(s)) {
		venc_bs_se(bs, s->db_beta);	/* pps_beta_offset_div2 */
		venc_bs_se(bs, s->db_alpha);	/* pps_tc_offset_div2 */
	}
	venc_bs_put(bs, 0, 1);			/* pps_scaling_list_data_present */
	venc_bs_put(bs, 0, 1);			/* lists_modification_present */
	venc_bs_ue(bs, 0);			/* log2_parallel_merge_level_minus2 */
	venc_bs_put(bs, 0, 1);			/* slice_segment_header_extension_present */
	venc_bs_put(bs, 0, 1);			/* pps_extension_present */
	venc_bs_trailing(bs);
}

static u32 h265_slice(const struct venc_seq *s, const struct venc_pic *p,
		      u8 *out, u32 cap, u32 *last_bits)
{
	u8 tmp[VENC_SLICE_HDR_MAX];
	struct venc_bs bs;
	u32 idr = p->type == VENC_IDR_SLICE;
	u32 intra = p->type != VENC_P_SLICE;
	u32 dis = h265_db_disabled(s);

	venc_bs_init(&bs, tmp, sizeof(tmp));
	venc_bs_put(&bs, !p->first, 1);		/* first_slice_segment_in_pic */
	if (idr)
		venc_bs_put(&bs, 0, 1);		/* no_output_of_prior_pics */
	venc_bs_ue(&bs, 0);			/* slice_pic_parameter_set_id */
	if (p->first) {				/* slice_segment_address */
		u32 ctbs = ((s->width + 63) / 64) * ((s->height + 63) / 64), n = 0;

		while ((1u << n) < ctbs)
			n++;
		venc_bs_put(&bs, p->first, n);
	}
	venc_bs_ue(&bs, intra ? 2 : 1);		/* slice_type */
	if (!idr) {
		venc_bs_put(&bs, p->poc & ((1u << s->log2_max_poc) - 1),
			    s->log2_max_poc);	/* slice_pic_order_cnt_lsb */
		venc_bs_put(&bs, 1, 1);		/* short_term_ref_pic_set_sps_flag */
		if (s->num_st_rps > 1) {
			u32 n = 0;

			while ((1u << n) < s->num_st_rps)
				n++;
			venc_bs_put(&bs, p->rps_idx, n);	/* short_term_ref_pic_set_idx */
		}
		if (s->lt_present) {
			/* NA51103 lists its long-term picture in every P slice */
			venc_bs_ue(&bs, p->num_lt);	/* num_long_term_pics */
			if (p->num_lt) {
				venc_bs_put(&bs, p->lt_poc & ((1u << s->log2_max_poc) - 1),
					    s->log2_max_poc);	/* poc_lsb_lt */
				venc_bs_put(&bs, !!p->lt_used, 1);
				venc_bs_put(&bs, 0, 1);	/* delta_poc_msb_present */
			}
		}
		if (s->tmvp_en)
			venc_bs_put(&bs, 1, 1);	/* slice_temporal_mvp_enabled */
	}
	if (s->sao_en) {
		venc_bs_put(&bs, s->sao_luma, 1);
		venc_bs_put(&bs, s->sao_chroma, 1);
	}
	if (!intra) {
		venc_bs_put(&bs, 0, 1);		/* num_ref_idx_active_override */
		venc_bs_ue(&bs, 3);		/* five_minus_max_num_merge_cand: 2 */
	}
	venc_bs_se(&bs, (s32)p->qp - 26);	/* slice_qp_delta */
	venc_bs_put(&bs, 1, 1);			/* deblocking_filter_override */
	venc_bs_put(&bs, dis, 1);		/* slice_deblocking_filter_disabled */
	if (!dis) {
		venc_bs_se(&bs, s->db_beta);
		venc_bs_se(&bs, s->db_alpha);
	}
	if (((s->disable_db >> 1) & 1) &&
	    (s->sao_luma || s->sao_chroma || !dis))
		venc_bs_put(&bs, 1, 1);		/* slice_loop_filter_across_slices */
	venc_bs_trailing(&bs);			/* byte_alignment() */
	if (bs.err)
		return 0;
	*last_bits = 8;
	return nal_put(out, cap, VENC_CODEC_H265,
		       idr ? H265_NAL_IDR_W_RADL : H265_NAL_TRAIL_R, p->tid_plus1, &bs);
}

/* ---- entry points ---- */

u32 venc_seq_header(const struct venc_seq *s, u8 *out, u32 cap,
		    u32 *vps_len, u32 *sps_len, u32 *pps_len)
{
	u8 tmp[VENC_SEQ_HDR_MAX];
	struct venc_bs bs;
	u32 pos = 0, n;

	*vps_len = 0;
	if (s->codec == VENC_CODEC_H265) {
		venc_bs_init(&bs, tmp, sizeof(tmp));
		h265_vps(&bs, s);
		n = nal_put(out, cap, s->codec, H265_NAL_VPS, 0, &bs);
		if (!n)
			return 0;
		*vps_len = n;
		pos += n;
	}
	venc_bs_init(&bs, tmp, sizeof(tmp));
	if (s->codec == VENC_CODEC_H264)
		h264_sps(&bs, s);
	else
		h265_sps(&bs, s);
	n = nal_put(out + pos, cap - pos, s->codec,
		    s->codec == VENC_CODEC_H264 ? H264_NAL_SPS : H265_NAL_SPS,
		    s->codec == VENC_CODEC_H264 ? 3 : 1, &bs);
	if (!n)
		return 0;
	*sps_len = n;
	pos += n;
	venc_bs_init(&bs, tmp, sizeof(tmp));
	if (s->codec == VENC_CODEC_H264)
		h264_pps(&bs, s);
	else
		h265_pps(&bs, s);
	n = nal_put(out + pos, cap - pos, s->codec,
		    s->codec == VENC_CODEC_H264 ? H264_NAL_PPS : H265_NAL_PPS,
		    s->codec == VENC_CODEC_H264 ? 3 : 1, &bs);
	if (!n)
		return 0;
	*pps_len = n;
	return pos + n;
}

u32 venc_slice_header(const struct venc_seq *s, const struct venc_pic *p,
		      u8 *out, u32 cap, u32 *last_bits)
{
	if (s->codec == VENC_CODEC_H264)
		return h264_slice(s, p, out, cap, last_bits);
	return h265_slice(s, p, out, cap, last_bits);
}

u32 venc_default_level(u32 codec, u32 width, u32 height, u32 frame_rate)
{
	/* the smallest level whose picture size and luma rate fit, in MBs */
	static const struct { u32 h264, h265, frame, rate; } lv[] = {
		{ 30, 90, 1620, 40500 },	/* 3.0 / 3.0 */
		{ 31, 93, 3600, 108000 },	/* 3.1 / 3.1 */
		{ 40, 120, 8192, 245760 },	/* 4.0 / 4.0 */
		{ 42, 123, 8704, 522240 },	/* 4.2 / 4.1 */
		{ 50, 150, 22080, 589824 },	/* 5.0 / 5.0 */
		{ 51, 153, 36864, 983040 },	/* 5.1 / 5.1 */
	};
	u32 mbs = ((width + 15) / 16) * ((height + 15) / 16);
	u32 rate = mbs * (((frame_rate ? frame_rate : 30000) + 999) / 1000);
	u32 i;

	for (i = 0; i < sizeof(lv) / sizeof(lv[0]) - 1; i++)
		if (mbs <= lv[i].frame && rate <= lv[i].rate)
			break;
	return codec == VENC_CODEC_H264 ? lv[i].h264 : lv[i].h265;
}
