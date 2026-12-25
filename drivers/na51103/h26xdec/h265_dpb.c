// SPDX-License-Identifier: GPL-2.0
/*
 * H.265 POC, reference picture set and reference lists for open_h26xdec,
 * written from ITU-T H.265 clause 8.3. Hardware independent: also built
 * on the host (tests/h26xdec_test.c).
 */
#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <string.h>
#endif
#include "h265_dpb.h"

void h265_state_init(struct h265_state *st)
{
	memset(st, 0, sizeof(*st));
	st->first_pic = 1;
}

static int no_rasl_output(const struct h265_state *st, int t)
{
	return h265_is_idr(t) || (t >= H265_NAL_BLA_W_LP && t <= H265_NAL_BLA_N_LP) ||
	       (t == H265_NAL_CRA && st->first_pic);
}

s32 h265_poc(struct h265_state *st, const struct h265_sps *sps, const struct h265_slice *sh)
{
	s32 max_lsb = 1 << (sps->log2_max_poc_lsb + 4);
	s32 lsb = (s32)sh->poc_lsb, msb, poc;
	int t = sh->nal_type;

	if (h265_is_irap(t)) {
		st->skip_rasl = no_rasl_output(st, t);
		if (no_rasl_output(st, t)) {
			msb = 0;
			goto done;
		}
	}
	{
		s32 prev_lsb = st->prev_tid0_poc & (max_lsb - 1);
		s32 prev_msb = st->prev_tid0_poc - prev_lsb;

		if (lsb < prev_lsb && prev_lsb - lsb >= max_lsb / 2)
			msb = prev_msb + max_lsb;
		else if (lsb > prev_lsb && lsb - prev_lsb > max_lsb / 2)
			msb = prev_msb - max_lsb;
		else
			msb = prev_msb;
	}
done:
	if (t == H265_NAL_BLA_W_LP || t == H265_NAL_BLA_W_RADL || t == H265_NAL_BLA_N_LP)
		msb = 0;
	poc = msb + lsb;
	if (sh->tid == 0 && !h265_is_rasl(t) && t != 6 && t != 7 && !h265_is_slnr(t))
		st->prev_tid0_poc = poc;
	st->first_pic = 0;
	return poc;
}

static int find_poc(const struct h264_dpb *dpb, s32 poc, s32 mask, int kind)
{
	int i;

	for (i = 0; i < H264_DPB_SIZE; i++) {
		const struct h264_pic *p = &dpb->pic[i];

		if (!p->used || p->ref == H264_REF_NONE)
			continue;
		if (kind && p->ref != kind)
			continue;
		if ((p->poc & mask) == (poc & mask))
			return i;
	}
	return -1;
}

int h265_apply_rps(struct h264_dpb *dpb, const struct h265_sps *sps,
		   const struct h265_slice *sh, s32 poc, struct h265_rps *rps,
		   int released[H264_DPB_SIZE], int *n_rel)
{
	s32 max_lsb = 1 << (sps->log2_max_poc_lsb + 4);
	u8 keep[H264_DPB_SIZE] = { 0 }, lt[H264_DPB_SIZE] = { 0 };
	const struct h265_st_rps *st = &sh->st_rps;
	int i, k, missing = 0;

	memset(rps, 0, sizeof(*rps));
	*n_rel = 0;
	if (!h265_is_idr(sh->nal_type)) {
		/* long-term first: they may also match a short-term POC */
		for (i = 0; i < sh->num_lt; i++) {
			s32 p = (s32)sh->lt_poc_lsb[i], mask = max_lsb - 1;

			if (sh->lt_msb_present[i]) {
				p += poc - (s32)sh->lt_msb_cycle[i] * max_lsb - (poc & (max_lsb - 1));
				mask = -1;
			}
			k = find_poc(dpb, p, mask, 0);
			if (k >= 0) {
				keep[k] = lt[k] = 1;
				if (sh->lt_used[i] && rps->n_lt < 16)
					rps->lt_curr[rps->n_lt++] = k;
			} else if (sh->lt_used[i]) {
				missing = 1;
			}
		}
		for (i = 0; i < st->num_negative; i++) {
			k = find_poc(dpb, poc + st->delta_poc_s0[i], -1, H264_REF_SHORT);
			if (k >= 0 && !lt[k]) {
				keep[k] = 1;
				if (st->used_s0[i])
					rps->st_before[rps->n_before++] = k;
			} else if (st->used_s0[i]) {
				missing = 1;
			}
		}
		for (i = 0; i < st->num_positive; i++) {
			k = find_poc(dpb, poc + st->delta_poc_s1[i], -1, H264_REF_SHORT);
			if (k >= 0 && !lt[k]) {
				keep[k] = 1;
				if (st->used_s1[i])
					rps->st_after[rps->n_after++] = k;
			} else if (st->used_s1[i]) {
				missing = 1;
			}
		}
	}
	for (i = 0; i < H264_DPB_SIZE; i++) {
		struct h264_pic *p = &dpb->pic[i];

		if (!p->used || p->ref == H264_REF_NONE)
			continue;
		if (!keep[i]) {
			p->ref = H264_REF_NONE;
			if (!p->output_pending)
				p->used = 0;
			released[(*n_rel)++] = i;
		} else if (lt[i]) {
			p->ref = H264_REF_LONG;
		}
	}
	return missing ? -1 : 0;
}

int h265_lists(const struct h265_slice *sh, const struct h265_rps *rps,
	       int l0[16], int *n0, int l1[16], int *n1)
{
	int temp[32], total = rps->n_before + rps->n_after + rps->n_lt;
	int n, r, i, len;

	*n0 = *n1 = 0;
	if (sh->slice_type == H265_SLICE_I)
		return 0;
	if (!total)
		return -1;
	/* list 0: before, after, long-term, repeated (8-8) */
	len = sh->num_ref_idx_l0 + 1;
	n = len > total ? len : total;
	for (r = 0; r < n;) {
		for (i = 0; i < rps->n_before && r < n; i++)
			temp[r++] = rps->st_before[i];
		for (i = 0; i < rps->n_after && r < n; i++)
			temp[r++] = rps->st_after[i];
		for (i = 0; i < rps->n_lt && r < n; i++)
			temp[r++] = rps->lt_curr[i];
	}
	for (i = 0; i < len; i++) {
		int e = sh->rpl_mod[0] ? sh->list_entry[0][i] : i;

		if (e >= n)
			return -1;
		l0[i] = temp[e];
	}
	*n0 = len;
	if (sh->slice_type != H265_SLICE_B)
		return 0;
	/* list 1: after, before, long-term (8-10) */
	len = sh->num_ref_idx_l1 + 1;
	n = len > total ? len : total;
	for (r = 0; r < n;) {
		for (i = 0; i < rps->n_after && r < n; i++)
			temp[r++] = rps->st_after[i];
		for (i = 0; i < rps->n_before && r < n; i++)
			temp[r++] = rps->st_before[i];
		for (i = 0; i < rps->n_lt && r < n; i++)
			temp[r++] = rps->lt_curr[i];
	}
	for (i = 0; i < len; i++) {
		int e = sh->rpl_mod[1] ? sh->list_entry[1][i] : i;

		if (e >= n)
			return -1;
		l1[i] = temp[e];
	}
	*n1 = len;
	return 0;
}
