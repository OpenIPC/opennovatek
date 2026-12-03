// SPDX-License-Identifier: GPL-2.0
/*
 * H.265 parameter set and slice header parsing for open_h26xdec, written
 * from ITU-T H.265 (08/2021) clause 7.3 / 7.4. Hardware independent: also
 * built on the host (tests/h26xdec_test.c).
 */
#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <string.h>
#endif
#include "h265_ps.h"

/* Table 7-6, up-right diagonal order */
static const u8 default_intra[64] = {
	16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 17, 16, 17, 16, 17, 18,
	17, 18, 18, 17, 18, 21, 19, 20, 21, 20, 19, 21, 24, 22, 22, 24,
	24, 22, 22, 24, 25, 25, 27, 30, 27, 25, 25, 29, 31, 35, 35, 31,
	29, 36, 41, 44, 41, 36, 47, 54, 54, 47, 65, 70, 65, 88, 88, 115 };
static const u8 default_inter[64] = {
	16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 17, 17, 17, 17, 17, 18,
	18, 18, 18, 18, 18, 20, 20, 20, 20, 20, 20, 20, 24, 24, 24, 24,
	24, 24, 24, 24, 25, 25, 25, 25, 25, 25, 25, 28, 28, 28, 28, 28,
	28, 33, 33, 33, 33, 33, 41, 41, 41, 41, 54, 54, 54, 71, 71, 91 };

static u32 ceil_log2(u32 v)
{
	u32 n = 0;

	while ((1u << n) < v)
		n++;
	return n;
}

static void default_scaling(u8 sl[4][6][64], u8 dc[4][6])
{
	int s, m;

	for (s = 0; s < 4; s++) {
		for (m = 0; m < 6; m++) {
			if (s == 0)
				memset(sl[s][m], 16, 16);
			else
				memcpy(sl[s][m], m < 3 ? default_intra : default_inter, 64);
			dc[s][m] = 16;
		}
	}
}

/* scaling_list_data() (7.3.4) */
static int parse_scaling_list_data(struct h26x_bits *b, u8 sl[4][6][64], u8 dc[4][6])
{
	int s, m, i;

	for (s = 0; s < 4; s++) {
		for (m = 0; m < 6; m += (s == 3) ? 3 : 1) {
			int n = s ? 64 : 16;

			if (!h26x_u(b, 1)) {	/* scaling_list_pred_mode_flag */
				u32 delta = h26x_ue(b) * (s == 3 ? 3 : 1);

				if (delta > (u32)m)
					return -1;
				if (!delta) {
					if (s == 0)
						memset(sl[s][m], 16, 16);
					else
						memcpy(sl[s][m], m < 3 ? default_intra : default_inter, 64);
					dc[s][m] = 16;
				} else {
					memcpy(sl[s][m], sl[s][m - delta], n);
					dc[s][m] = dc[s][m - delta];
				}
			} else {
				int next = 8;

				if (s > 1) {
					s32 d = h26x_se(b);

					if (d < -7 || d > 247)
						return -1;
					next = d + 8;
					dc[s][m] = next;
				}
				for (i = 0; i < n; i++) {
					s32 d = h26x_se(b);

					if (d < -128 || d > 127)
						return -1;
					next = (next + d + 256) % 256;
					sl[s][m][i] = next;
				}
				if (s <= 1)
					dc[s][m] = sl[s][m][0];
			}
		}
	}
	/* 32x32 chroma (4:4:4 only) copy the 16x16 ones */
	for (m = 1; m < 6; m++)
		if (m != 3) {
			memcpy(sl[3][m], sl[2][m], 64);
			dc[3][m] = dc[2][m];
		}
	return b->error ? -1 : 0;
}

static void skip_ptl(struct h26x_bits *b, int max_sub, u8 *profile, u8 *level)
{
	u8 prof_present[8], lvl_present[8];
	int i;

	h26x_u(b, 3);			/* profile_space, tier */
	*profile = h26x_u(b, 5);
	h26x_u(b, 32);			/* compatibility flags */
	h26x_u(b, 32);			/* 4 flags + 43 bits + 1 bit = 48 */
	h26x_u(b, 16);
	*level = h26x_u(b, 8);
	for (i = 0; i < max_sub; i++) {
		prof_present[i] = h26x_u(b, 1);
		lvl_present[i] = h26x_u(b, 1);
	}
	if (max_sub > 0)
		for (i = max_sub; i < 8; i++)
			h26x_u(b, 2);
	for (i = 0; i < max_sub; i++) {
		if (prof_present[i]) {
			h26x_u(b, 32);
			h26x_u(b, 32);
			h26x_u(b, 24);
		}
		if (lvl_present[i])
			h26x_u(b, 8);
	}
}

/*
 * st_ref_pic_set(idx) (7.3.7, 7.4.8). sets: the SPS's sets so far (for
 * prediction); num: num_short_term_ref_pic_sets (idx == num in a slice).
 */
static int parse_st_rps(struct h26x_bits *b, struct h265_st_rps *rps, int idx, int num,
			const struct h265_st_rps *sets)
{
	int i, j;

	memset(rps, 0, sizeof(*rps));
	if (idx && h26x_u(b, 1)) {
		const struct h265_st_rps *ref;
		u32 delta_idx = 1, abs_delta;
		s32 delta_rps, dpoc;
		u8 used[33], use_delta[33];
		int n_ref, k;

		rps->inter_rps_pred = 1;
		if (idx == num)
			delta_idx = h26x_ue(b) + 1;
		if (delta_idx > (u32)idx)
			return -1;
		ref = &sets[idx - delta_idx];
		rps->ref_num_delta_pocs = ref->num_negative + ref->num_positive;
		i = h26x_u(b, 1);		/* delta_rps_sign */
		abs_delta = h26x_ue(b) + 1;
		if (abs_delta > 32768)
			return -1;
		delta_rps = (1 - 2 * i) * (s32)abs_delta;
		n_ref = ref->num_negative + ref->num_positive;
		for (j = 0; j <= n_ref; j++) {
			used[j] = h26x_u(b, 1);
			use_delta[j] = used[j] ? 1 : h26x_u(b, 1);
		}
		/* (7-61) */
		k = 0;
		for (j = ref->num_positive - 1; j >= 0; j--) {
			dpoc = ref->delta_poc_s1[j] + delta_rps;
			if (dpoc < 0 && use_delta[ref->num_negative + j]) {
				if (k >= 16)
					return -1;
				rps->delta_poc_s0[k] = dpoc;
				rps->used_s0[k++] = used[ref->num_negative + j];
			}
		}
		if (delta_rps < 0 && use_delta[n_ref]) {
			if (k >= 16)
				return -1;
			rps->delta_poc_s0[k] = delta_rps;
			rps->used_s0[k++] = used[n_ref];
		}
		for (j = 0; j < ref->num_negative; j++) {
			dpoc = ref->delta_poc_s0[j] + delta_rps;
			if (dpoc < 0 && use_delta[j]) {
				if (k >= 16)
					return -1;
				rps->delta_poc_s0[k] = dpoc;
				rps->used_s0[k++] = used[j];
			}
		}
		rps->num_negative = k;
		/* (7-62) */
		k = 0;
		for (j = ref->num_negative - 1; j >= 0; j--) {
			dpoc = ref->delta_poc_s0[j] + delta_rps;
			if (dpoc > 0 && use_delta[j]) {
				if (k >= 16)
					return -1;
				rps->delta_poc_s1[k] = dpoc;
				rps->used_s1[k++] = used[j];
			}
		}
		if (delta_rps > 0 && use_delta[n_ref]) {
			if (k >= 16)
				return -1;
			rps->delta_poc_s1[k] = delta_rps;
			rps->used_s1[k++] = used[n_ref];
		}
		for (j = 0; j < ref->num_positive; j++) {
			dpoc = ref->delta_poc_s1[j] + delta_rps;
			if (dpoc > 0 && use_delta[ref->num_negative + j]) {
				if (k >= 16)
					return -1;
				rps->delta_poc_s1[k] = dpoc;
				rps->used_s1[k++] = used[ref->num_negative + j];
			}
		}
		rps->num_positive = k;
	} else {
		u32 nn = h26x_ue(b), np = h26x_ue(b);
		s32 poc = 0;

		if (nn > 16 || np > 16 || nn + np > 16)
			return -1;
		rps->num_negative = nn;
		rps->num_positive = np;
		for (i = 0; i < (int)nn; i++) {
			poc -= (s32)h26x_ue(b) + 1;
			rps->delta_poc_s0[i] = poc;
			rps->used_s0[i] = h26x_u(b, 1);
		}
		poc = 0;
		for (i = 0; i < (int)np; i++) {
			poc += (s32)h26x_ue(b) + 1;
			rps->delta_poc_s1[i] = poc;
			rps->used_s1[i] = h26x_u(b, 1);
		}
	}
	return b->error ? -1 : 0;
}

static void h265_parse_vui(struct h26x_bits *b, struct h265_sps *sps)
{
	if (h26x_u(b, 1) && h26x_u(b, 8) == 255)	/* aspect_ratio_info */
		h26x_u(b, 32);
	if (h26x_u(b, 1))				/* overscan_info_present */
		h26x_u(b, 1);
	if (h26x_u(b, 1)) {				/* video_signal_type_present */
		h26x_u(b, 3);
		sps->full_range = h26x_u(b, 1);
		if (h26x_u(b, 1))
			h26x_u(b, 24);
	}
	/* the rest (timing, HRD, restrictions) is not needed */
}

int h265_parse_sps(struct h265_sps *sps, const u8 *p, u32 len)
{
	struct h26x_bits b;
	u32 v, i, first;
	u32 min_cb, ctb;

	memset(sps, 0, sizeof(*sps));
	h26x_bits_init(&b, p, len);
	sps->vps_id = h26x_u(&b, 4);
	sps->max_sub_layers = h26x_u(&b, 3);
	if (sps->max_sub_layers > 6)
		return -1;
	h26x_u(&b, 1);
	skip_ptl(&b, sps->max_sub_layers, &sps->profile_idc, &sps->level_idc);
	v = h26x_ue(&b);
	if (v >= H265_MAX_SPS)
		return -1;
	sps->id = v;
	sps->chroma_format_idc = h26x_ue(&b);
	if (sps->chroma_format_idc > 3)
		return -1;
	if (sps->chroma_format_idc == 3)
		sps->separate_colour_plane = h26x_u(&b, 1);
	sps->width = h26x_ue(&b);
	sps->height = h26x_ue(&b);
	if (h26x_u(&b, 1)) {
		sps->conf_left = h26x_ue(&b);
		sps->conf_right = h26x_ue(&b);
		sps->conf_top = h26x_ue(&b);
		sps->conf_bottom = h26x_ue(&b);
	}
	sps->bit_depth_luma = h26x_ue(&b);
	sps->bit_depth_chroma = h26x_ue(&b);
	v = h26x_ue(&b);
	if (v > 12)
		return -1;
	sps->log2_max_poc_lsb = v;
	first = h26x_u(&b, 1) ? 0 : sps->max_sub_layers;
	for (i = first; i <= sps->max_sub_layers; i++) {
		u32 dpb = h26x_ue(&b), reorder = h26x_ue(&b);

		sps->max_latency_increase = h26x_ue(&b);
		if (dpb >= H265_MAX_DPB || reorder > dpb)
			return -1;
		sps->max_dec_pic_buffering = dpb;
		sps->max_num_reorder = reorder;
	}
	sps->log2_min_cb = h26x_ue(&b);
	sps->log2_diff_max_min_cb = h26x_ue(&b);
	sps->log2_min_tb = h26x_ue(&b);
	sps->log2_diff_max_min_tb = h26x_ue(&b);
	sps->max_th_depth_inter = h26x_ue(&b);
	sps->max_th_depth_intra = h26x_ue(&b);
	if (sps->log2_min_cb > 3 || sps->log2_min_cb + sps->log2_diff_max_min_cb > 3)
		return -1;
	default_scaling(sps->sl, sps->sl_dc);
	sps->scaling_list_enabled = h26x_u(&b, 1);
	if (sps->scaling_list_enabled) {
		sps->scaling_list_data_present = h26x_u(&b, 1);
		if (sps->scaling_list_data_present &&
		    parse_scaling_list_data(&b, sps->sl, sps->sl_dc))
			return -1;
	}
	sps->amp = h26x_u(&b, 1);
	sps->sao = h26x_u(&b, 1);
	sps->pcm = h26x_u(&b, 1);
	if (sps->pcm) {
		sps->pcm_bit_depth_luma = h26x_u(&b, 4);
		sps->pcm_bit_depth_chroma = h26x_u(&b, 4);
		sps->log2_min_pcm_cb = h26x_ue(&b);
		sps->log2_diff_max_min_pcm_cb = h26x_ue(&b);
		sps->pcm_loop_filter_disabled = h26x_u(&b, 1);
	}
	v = h26x_ue(&b);
	if (v > 64)
		return -1;
	sps->num_st_rps = v;
	for (i = 0; i < v; i++)
		if (parse_st_rps(&b, &sps->st_rps[i], i, v, sps->st_rps))
			return -1;
	sps->long_term_refs_present = h26x_u(&b, 1);
	if (sps->long_term_refs_present) {
		v = h26x_ue(&b);
		if (v > H265_MAX_LT_SPS)
			return -1;
		sps->num_lt_sps = v;
		for (i = 0; i < v; i++) {
			sps->lt_poc_lsb_sps[i] = h26x_u(&b, sps->log2_max_poc_lsb + 4);
			sps->lt_used_sps[i] = h26x_u(&b, 1);
		}
	}
	sps->temporal_mvp = h26x_u(&b, 1);
	sps->strong_intra_smoothing = h26x_u(&b, 1);
	if (b.error)
		return -1;
	if (h26x_u(&b, 1))
		h265_parse_vui(&b, sps);
	/* derived sizes */
	min_cb = 1u << (sps->log2_min_cb + 3);
	sps->log2_ctb = sps->log2_min_cb + 3 + sps->log2_diff_max_min_cb;
	ctb = 1u << sps->log2_ctb;
	if (!sps->width || !sps->height || sps->width % min_cb || sps->height % min_cb ||
	    sps->width > 8192 || sps->height > 8192)
		return -1;
	sps->ctb_w = (sps->width + ctb - 1) / ctb;
	sps->ctb_h = (sps->height + ctb - 1) / ctb;
	sps->valid = 1;
	return 0;
}

int h265_parse_pps(struct h265_pps *pps, const struct h265_sps *sps_table, const u8 *p, u32 len)
{
	const struct h265_sps *sps;
	struct h26x_bits b;
	u32 v, i;

	memset(pps, 0, sizeof(*pps));
	h26x_bits_init(&b, p, len);
	v = h26x_ue(&b);
	if (v >= H265_MAX_PPS)
		return -1;
	pps->id = v;
	v = h26x_ue(&b);
	if (v >= H265_MAX_SPS || !sps_table[v].valid)
		return -1;
	pps->sps_id = v;
	sps = &sps_table[v];
	pps->dependent_slice_segments = h26x_u(&b, 1);
	pps->output_flag_present = h26x_u(&b, 1);
	pps->num_extra_slice_header_bits = h26x_u(&b, 3);
	pps->sign_data_hiding = h26x_u(&b, 1);
	pps->cabac_init_present = h26x_u(&b, 1);
	pps->num_ref_idx_l0_default = h26x_ue(&b);
	pps->num_ref_idx_l1_default = h26x_ue(&b);
	if (pps->num_ref_idx_l0_default > 14 || pps->num_ref_idx_l1_default > 14)
		return -1;
	pps->init_qp = h26x_se(&b);
	pps->constrained_intra_pred = h26x_u(&b, 1);
	pps->transform_skip = h26x_u(&b, 1);
	pps->cu_qp_delta_enabled = h26x_u(&b, 1);
	if (pps->cu_qp_delta_enabled)
		pps->diff_cu_qp_delta_depth = h26x_ue(&b);
	pps->cb_qp_offset = h26x_se(&b);
	pps->cr_qp_offset = h26x_se(&b);
	pps->slice_chroma_qp_offsets_present = h26x_u(&b, 1);
	pps->weighted_pred = h26x_u(&b, 1);
	pps->weighted_bipred = h26x_u(&b, 1);
	pps->transquant_bypass = h26x_u(&b, 1);
	pps->tiles_enabled = h26x_u(&b, 1);
	pps->entropy_coding_sync = h26x_u(&b, 1);
	if (pps->tiles_enabled) {
		u32 cols = h26x_ue(&b) + 1, rows = h26x_ue(&b) + 1, sum;

		if (cols > H265_MAX_TILES_COL || rows > H265_MAX_TILES_ROW ||
		    cols > sps->ctb_w || rows > sps->ctb_h)
			return -1;
		pps->num_tile_columns = cols - 1;
		pps->num_tile_rows = rows - 1;
		pps->uniform_spacing = h26x_u(&b, 1);
		if (pps->uniform_spacing) {
			for (i = 0; i < cols; i++)
				pps->col_width[i] = ((i + 1) * sps->ctb_w) / cols - (i * sps->ctb_w) / cols;
			for (i = 0; i < rows; i++)
				pps->row_height[i] = ((i + 1) * sps->ctb_h) / rows - (i * sps->ctb_h) / rows;
		} else {
			for (sum = 0, i = 0; i + 1 < cols; i++)
				sum += pps->col_width[i] = h26x_ue(&b) + 1;
			if (sum >= sps->ctb_w)
				return -1;
			pps->col_width[cols - 1] = sps->ctb_w - sum;
			for (sum = 0, i = 0; i + 1 < rows; i++)
				sum += pps->row_height[i] = h26x_ue(&b) + 1;
			if (sum >= sps->ctb_h)
				return -1;
			pps->row_height[rows - 1] = sps->ctb_h - sum;
		}
		pps->loop_filter_across_tiles = h26x_u(&b, 1);
	} else {
		pps->col_width[0] = sps->ctb_w;
		pps->row_height[0] = sps->ctb_h;
	}
	pps->loop_filter_across_slices = h26x_u(&b, 1);
	pps->deblocking_control_present = h26x_u(&b, 1);
	if (pps->deblocking_control_present) {
		pps->deblocking_override_enabled = h26x_u(&b, 1);
		pps->pps_deblocking_disabled = h26x_u(&b, 1);
		if (!pps->pps_deblocking_disabled) {
			pps->beta_offset_div2 = h26x_se(&b);
			pps->tc_offset_div2 = h26x_se(&b);
		}
	}
	memcpy(pps->sl, sps->sl, sizeof(pps->sl));
	memcpy(pps->sl_dc, sps->sl_dc, sizeof(pps->sl_dc));
	pps->scaling_list_data_present = h26x_u(&b, 1);
	if (pps->scaling_list_data_present && parse_scaling_list_data(&b, pps->sl, pps->sl_dc))
		return -1;
	pps->lists_modification_present = h26x_u(&b, 1);
	pps->log2_parallel_merge_level = h26x_ue(&b);
	pps->slice_header_extension_present = h26x_u(&b, 1);
	if (b.error)
		return -1;
	pps->valid = 1;
	return 0;
}

int h265_parse_slice(struct h265_slice *sh, int nal_type, int tid,
		     const struct h265_sps *sps_table, const struct h265_pps *pps_table,
		     const u8 *p, u32 len)
{
	const struct h265_pps *pps;
	const struct h265_sps *sps;
	struct h26x_bits b;
	u32 v, i;

	memset(sh, 0, sizeof(*sh));
	sh->nal_type = nal_type;
	sh->tid = tid;
	sh->pic_output = 1;
	h26x_bits_init(&b, p, len);
	sh->first_slice = h26x_u(&b, 1);
	if (h265_is_irap(nal_type))
		sh->no_output_of_prior_pics = h26x_u(&b, 1);
	v = h26x_ue(&b);
	if (v >= H265_MAX_PPS || !pps_table[v].valid)
		return -1;
	sh->pps_id = v;
	pps = &pps_table[v];
	sps = &sps_table[pps->sps_id];
	if (!sps->valid)
		return -1;
	if (!sh->first_slice)
		return 0;	/* only the first slice segment is parsed */
	h26x_u(&b, pps->num_extra_slice_header_bits);
	v = h26x_ue(&b);
	if (v > 2)
		return -1;
	sh->slice_type = v;
	if (pps->output_flag_present)
		sh->pic_output = h26x_u(&b, 1);
	if (sps->separate_colour_plane)
		h26x_u(&b, 2);
	if (!h265_is_idr(nal_type)) {
		const struct h265_st_rps *rps = NULL;

		sh->poc_lsb = h26x_u(&b, sps->log2_max_poc_lsb + 4);
		sh->st_rps_sps = h26x_u(&b, 1);
		if (!sh->st_rps_sps) {
			u32 start = b.nbits;

			if (parse_st_rps(&b, &sh->st_rps, sps->num_st_rps, sps->num_st_rps, sps->st_rps))
				return -1;
			sh->st_rps_bits = b.nbits - start;
		} else {
			if (!sps->num_st_rps)
				return -1;
			if (sps->num_st_rps > 1)
				sh->st_rps_idx = h26x_u(&b, ceil_log2(sps->num_st_rps));
			if (sh->st_rps_idx >= sps->num_st_rps)
				return -1;
			rps = &sps->st_rps[sh->st_rps_idx];
			sh->st_rps = *rps;
		}
		if (sps->long_term_refs_present) {
			u32 n_sps = 0, n_pics, msb = 0;

			if (sps->num_lt_sps)
				n_sps = h26x_ue(&b);
			n_pics = h26x_ue(&b);
			if (n_sps > sps->num_lt_sps || n_sps + n_pics > 32)
				return -1;
			sh->num_lt = n_sps + n_pics;
			sh->num_lt_sps = n_sps;
			for (i = 0; i < sh->num_lt; i++) {
				if (i < n_sps) {
					u32 idx = sps->num_lt_sps > 1 ?
						  h26x_u(&b, ceil_log2(sps->num_lt_sps)) : 0;

					if (idx >= sps->num_lt_sps)
						return -1;
					sh->lt_poc_lsb[i] = sps->lt_poc_lsb_sps[idx];
					sh->lt_used[i] = sps->lt_used_sps[idx];
				} else {
					sh->lt_poc_lsb[i] = h26x_u(&b, sps->log2_max_poc_lsb + 4);
					sh->lt_used[i] = h26x_u(&b, 1);
				}
				sh->lt_msb_present[i] = h26x_u(&b, 1);
				if (sh->lt_msb_present[i]) {
					u32 d = h26x_ue(&b);

					/* (7-52): accumulated, restarting at the first of the slice's own */
					msb = (i == 0 || i == n_sps) ? d : msb + d;
					sh->lt_msb_cycle[i] = msb;
				}
			}
		}
		if (sps->temporal_mvp)
			sh->temporal_mvp = h26x_u(&b, 1);
	}
	if (sps->sao) {
		sh->sao_luma = h26x_u(&b, 1);
		if (sps->chroma_format_idc)
			sh->sao_chroma = h26x_u(&b, 1);
	}
	/* NumPicTotalCurr (7-55) */
	for (i = 0; i < sh->st_rps.num_negative; i++)
		sh->num_pic_total_curr += sh->st_rps.used_s0[i];
	for (i = 0; i < sh->st_rps.num_positive; i++)
		sh->num_pic_total_curr += sh->st_rps.used_s1[i];
	for (i = 0; i < sh->num_lt; i++)
		sh->num_pic_total_curr += sh->lt_used[i];
	if (sh->slice_type != H265_SLICE_I) {
		sh->num_ref_idx_l0 = pps->num_ref_idx_l0_default;
		sh->num_ref_idx_l1 = pps->num_ref_idx_l1_default;
		if (h26x_u(&b, 1)) {
			sh->num_ref_idx_l0 = h26x_ue(&b);
			if (sh->slice_type == H265_SLICE_B)
				sh->num_ref_idx_l1 = h26x_ue(&b);
		}
		if (sh->num_ref_idx_l0 > 14 || sh->num_ref_idx_l1 > 14)
			return -1;
		if (pps->lists_modification_present && sh->num_pic_total_curr > 1) {
			u32 nb = ceil_log2(sh->num_pic_total_curr);

			sh->rpl_mod[0] = h26x_u(&b, 1);
			if (sh->rpl_mod[0])
				for (i = 0; i <= sh->num_ref_idx_l0; i++)
					sh->list_entry[0][i] = h26x_u(&b, nb);
			if (sh->slice_type == H265_SLICE_B) {
				sh->rpl_mod[1] = h26x_u(&b, 1);
				if (sh->rpl_mod[1])
					for (i = 0; i <= sh->num_ref_idx_l1; i++)
						sh->list_entry[1][i] = h26x_u(&b, nb);
			}
		}
	}
	return b.error ? -1 : 0;
}

void h265_sps_size(const struct h265_sps *sps, u32 *w, u32 *h)
{
	u32 ux = (sps->chroma_format_idc == 1 || sps->chroma_format_idc == 2) ? 2 : 1;
	u32 uy = sps->chroma_format_idc == 1 ? 2 : 1;
	u32 cx = ux * (sps->conf_left + sps->conf_right), cy = uy * (sps->conf_top + sps->conf_bottom);

	*w = cx < sps->width ? sps->width - cx : sps->width;
	*h = cy < sps->height ? sps->height - cy : sps->height;
}
