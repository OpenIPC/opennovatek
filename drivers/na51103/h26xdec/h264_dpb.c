// SPDX-License-Identifier: GPL-2.0
/*
 * H.264 picture order count, reference lists and reference marking for
 * open_h26xdec (frame pictures), written from ITU-T H.264 clause 8.2.
 * Hardware independent: also built on the host (tests/h26xdec_test.c).
 */
#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <string.h>
#endif
#include "h264_dpb.h"

void h264_dpb_init(struct h264_dpb *dpb)
{
	memset(dpb, 0, sizeof(*dpb));
	dpb->max_long_term_frame_idx = -1;
}

static s32 frame_num_offset(const struct h264_dpb *dpb, const struct h264_slice *sh)
{
	s32 prev = dpb->prev_has_mmco5 ? 0 : dpb->prev_frame_num_offset;

	if (sh->nal_type == H264_NAL_IDR)
		return 0;
	if (dpb->prev_frame_num > sh->frame_num)
		return prev + (s32)dpb->max_frame_num;
	return prev;
}

void h264_dpb_poc(struct h264_dpb *dpb, const struct h264_sps *sps,
		  const struct h264_slice *sh, s32 *top, s32 *bottom)
{
	dpb->max_frame_num = 1u << (sps->log2_max_frame_num + 4);
	dpb->max_refs = sps->max_num_ref_frames;

	if (sps->poc_type == 0) {
		s32 max_lsb = 1 << (sps->log2_max_poc_lsb + 4);
		s32 prev_msb = 0, prev_lsb = 0, msb;
		s32 lsb = (s32)sh->poc_lsb;

		if (sh->nal_type != H264_NAL_IDR) {
			prev_msb = dpb->prev_poc_msb;
			prev_lsb = (s32)dpb->prev_poc_lsb;
		}
		if (lsb < prev_lsb && prev_lsb - lsb >= max_lsb / 2)
			msb = prev_msb + max_lsb;
		else if (lsb > prev_lsb && lsb - prev_lsb > max_lsb / 2)
			msb = prev_msb - max_lsb;
		else
			msb = prev_msb;
		*top = msb + lsb;
		*bottom = *top + sh->delta_poc_bottom;
	} else if (sps->poc_type == 1) {
		s32 off = frame_num_offset(dpb, sh);
		s32 abs_fn = 0, expected = 0, delta_cycle = 0, i;
		u32 n = sps->num_ref_frames_in_poc_cycle;

		if (n)
			abs_fn = off + (s32)sh->frame_num;
		if (!sh->nal_ref_idc && abs_fn > 0)
			abs_fn--;
		for (i = 0; i < (s32)n; i++)
			delta_cycle += sps->offset_for_ref_frame[i];
		if (abs_fn > 0) {
			s32 cycle = (abs_fn - 1) / (s32)n;
			s32 in_cycle = (abs_fn - 1) % (s32)n;

			expected = cycle * delta_cycle;
			for (i = 0; i <= in_cycle; i++)
				expected += sps->offset_for_ref_frame[i];
		}
		if (!sh->nal_ref_idc)
			expected += sps->offset_for_non_ref_pic;
		*top = expected + sh->delta_poc[0];
		*bottom = *top + sps->offset_for_top_to_bottom_field + sh->delta_poc[1];
	} else {
		s32 off = frame_num_offset(dpb, sh);
		s32 t;

		if (sh->nal_type == H264_NAL_IDR)
			t = 0;
		else if (!sh->nal_ref_idc)
			t = 2 * (off + (s32)sh->frame_num) - 1;
		else
			t = 2 * (off + (s32)sh->frame_num);
		*top = *bottom = t;
	}
}

static s32 pic_num(const struct h264_dpb *dpb, const struct h264_pic *p, u32 cur_frame_num)
{
	return p->frame_num > cur_frame_num ? (s32)p->frame_num - (s32)dpb->max_frame_num
					    : (s32)p->frame_num;
}

static int is_ref(const struct h264_pic *p, int kind)
{
	return p->used && p->ref == kind;
}

/* 8.2.4.3: modify list l (len entries) of sh in place */
static int apply_rplm(const struct h264_dpb *dpb, const struct h264_slice *sh, int l,
		      int list[33], int len)
{
	s32 cur = (s32)sh->frame_num, pred = cur, max_pic = (s32)dpb->max_frame_num;
	int idx, i, j;

	for (idx = 0; idx < sh->n_rplm[l] && idx < len; idx++) {
		const struct h264_rplm *m = &sh->rplm[l][idx];
		int found = -1;

		if (m->idc < 2) {
			s32 no_wrap, num, d = (s32)m->val + 1;

			if (m->idc == 0)
				no_wrap = pred - d < 0 ? pred - d + max_pic : pred - d;
			else
				no_wrap = pred + d >= max_pic ? pred + d - max_pic : pred + d;
			pred = no_wrap;
			num = no_wrap > cur ? no_wrap - max_pic : no_wrap;
			for (i = 0; i < H264_DPB_SIZE; i++)
				if (is_ref(&dpb->pic[i], H264_REF_SHORT) &&
				    pic_num(dpb, &dpb->pic[i], sh->frame_num) == num)
					found = i;
		} else if (m->idc == 2) {
			for (i = 0; i < H264_DPB_SIZE; i++)
				if (is_ref(&dpb->pic[i], H264_REF_LONG) &&
				    dpb->pic[i].long_term_frame_idx == m->val)
					found = i;
		} else {
			return -1;		/* MVC view modifications */
		}
		if (found < 0)
			return -1;
		/* insert at idx, drop the later copy of the same picture */
		for (i = 32; i > idx; i--)
			list[i] = list[i - 1];
		list[idx] = found;
		for (i = j = idx + 1; i <= 32; i++)
			if (list[i] != found)
				list[j++] = list[i];
		for (; j <= 32; j++)
			list[j] = -1;
	}
	return 0;
}

/* sort slots[0..n) by key: ascending, or descending */
static void sort_slots(int *slots, int n, const s32 *key, int desc)
{
	int i, j;

	for (i = 1; i < n; i++) {
		int v = slots[i];

		for (j = i; j > 0 && (desc ? key[slots[j - 1]] < key[v] : key[slots[j - 1]] > key[v]); j--)
			slots[j] = slots[j - 1];
		slots[j] = v;
	}
}

int h264_dpb_lists(const struct h264_dpb *dpb, const struct h264_slice *sh, s32 cur_poc,
		   int l0[32], int *n0, int l1[32], int *n1)
{
	s32 key[H264_DPB_SIZE];
	int before[H264_DPB_SIZE], after[H264_DPB_SIZE], lt[H264_DPB_SIZE];
	int nb = 0, na = 0, nl = 0, i, k, same;
	int t0[33], t1[33];
	int len0 = sh->num_ref_idx_l0 + 1, len1 = sh->num_ref_idx_l1 + 1;
	int b = sh->slice_type == H264_SLICE_B;

	for (i = 0; i < H264_DPB_SIZE; i++) {
		const struct h264_pic *p = &dpb->pic[i];

		if (is_ref(p, H264_REF_LONG)) {
			key[i] = (s32)p->long_term_frame_idx;
			lt[nl++] = i;
		} else if (is_ref(p, H264_REF_SHORT)) {
			if (!b) {
				key[i] = pic_num(dpb, p, sh->frame_num);
				before[nb++] = i;
			} else {
				key[i] = p->poc;
				if (p->poc < cur_poc)
					before[nb++] = i;
				else
					after[na++] = i;
			}
		}
	}
	if (!nb && !na && !nl)
		return -1;
	sort_slots(lt, nl, key, 0);
	for (i = 0; i < 33; i++)
		t0[i] = t1[i] = -1;
	if (!b) {
		/* P: short-term by descending PicNum, then long-term */
		sort_slots(before, nb, key, 1);
		k = 0;
		for (i = 0; i < nb; i++)
			t0[k++] = before[i];
		for (i = 0; i < nl; i++)
			t0[k++] = lt[i];
	} else {
		/* B: POC below the current descending, above ascending, long-term */
		sort_slots(before, nb, key, 1);
		sort_slots(after, na, key, 0);
		k = 0;
		for (i = 0; i < nb; i++)
			t0[k++] = before[i];
		for (i = 0; i < na; i++)
			t0[k++] = after[i];
		for (i = 0; i < nl; i++)
			t0[k++] = lt[i];
		k = 0;
		for (i = 0; i < na; i++)
			t1[k++] = after[i];
		for (i = 0; i < nb; i++)
			t1[k++] = before[i];
		for (i = 0; i < nl; i++)
			t1[k++] = lt[i];
		if (k > 1) {
			for (same = 1, i = 0; i < k; i++)
				if (t0[i] != t1[i])
					same = 0;
			if (same) {
				int t = t1[0];

				t1[0] = t1[1];
				t1[1] = t;
			}
		}
	}
	/* entries past the initial list are "no reference picture" */
	for (i = len0; i < 33; i++)
		t0[i] = -1;
	for (i = len1; i < 33; i++)
		t1[i] = -1;
	if (apply_rplm(dpb, sh, 0, t0, len0))
		return -1;
	if (b && apply_rplm(dpb, sh, 1, t1, len1))
		return -1;
	for (i = 0; i < len0; i++)
		l0[i] = t0[i] >= 0 ? t0[i] : t0[0];
	*n0 = len0;
	*n1 = 0;
	if (b) {
		if (t1[0] < 0)
			return -1;
		for (i = 0; i < len1; i++)
			l1[i] = t1[i] >= 0 ? t1[i] : t1[0];
		*n1 = len1;
	}
	return t0[0] < 0 ? -1 : 0;
}

int h264_dpb_list0(const struct h264_dpb *dpb, const struct h264_slice *sh, int list[32])
{
	int n0, n1, l1[32];

	if (h264_dpb_lists(dpb, sh, 0, list, &n0, l1, &n1))
		return -1;
	return n0;
}

int h264_dpb_bump(struct h264_dpb *dpb, u32 max_pending, int out[H264_DPB_SIZE])
{
	int n = 0;

	for (;;) {
		u32 pending = 0;
		int i, best = -1;

		for (i = 0; i < H264_DPB_SIZE; i++) {
			if (!dpb->pic[i].used || !dpb->pic[i].output_pending)
				continue;
			pending++;
			if (best < 0 || dpb->pic[i].poc < dpb->pic[best].poc)
				best = i;
		}
		if (pending <= max_pending || best < 0)
			return n;
		dpb->pic[best].output_pending = 0;
		if (dpb->pic[best].ref == H264_REF_NONE)
			dpb->pic[best].used = 0;
		out[n++] = best;
	}
}

int h264_dpb_free_slot(const struct h264_dpb *dpb)
{
	int i;

	for (i = 0; i < H264_DPB_SIZE; i++)
		if (!dpb->pic[i].used)
			return i;
	return -1;
}

static void unref(struct h264_dpb *dpb, int i, int released[], int *n)
{
	if (dpb->pic[i].used && dpb->pic[i].ref != H264_REF_NONE) {
		dpb->pic[i].ref = H264_REF_NONE;
		if (!dpb->pic[i].output_pending)
			dpb->pic[i].used = 0;
		released[(*n)++] = i;
	}
}

int h264_dpb_flush(struct h264_dpb *dpb, int released[H264_DPB_SIZE])
{
	int i, n = 0;

	for (i = 0; i < H264_DPB_SIZE; i++)
		unref(dpb, i, released, &n);
	dpb->max_long_term_frame_idx = -1;
	return n;
}

int h264_dpb_mark(struct h264_dpb *dpb, const struct h264_sps *sps,
		  const struct h264_slice *sh, int cur, int released[H264_DPB_SIZE])
{
	struct h264_pic *c = &dpb->pic[cur];
	int i, k, n = 0, mmco5 = 0;
	s32 cur_num = (s32)sh->frame_num;

	c->used = 1;
	c->frame_num = sh->frame_num;
	c->dec_num = dpb->dec_count++;

	if (sh->nal_type == H264_NAL_IDR) {
		for (i = 0; i < H264_DPB_SIZE; i++)
			if (i != cur)
				unref(dpb, i, released, &n);
		if (sh->long_term_reference) {
			c->ref = H264_REF_LONG;
			c->long_term_frame_idx = 0;
			dpb->max_long_term_frame_idx = 0;
		} else {
			c->ref = H264_REF_SHORT;
			dpb->max_long_term_frame_idx = -1;
		}
	} else if (sh->nal_ref_idc && sh->adaptive_marking) {
		c->ref = H264_REF_SHORT;
		for (k = 0; k < sh->n_mmco; k++) {
			const struct h264_mmco *m = &sh->mmco[k];
			s32 x = cur_num - (s32)(m->diff_pic_nums + 1);

			switch (m->op) {
			case 1:
				for (i = 0; i < H264_DPB_SIZE; i++)
					if (i != cur && dpb->pic[i].used && dpb->pic[i].ref == H264_REF_SHORT &&
					    pic_num(dpb, &dpb->pic[i], sh->frame_num) == x)
						unref(dpb, i, released, &n);
				break;
			case 2:
				for (i = 0; i < H264_DPB_SIZE; i++)
					if (i != cur && dpb->pic[i].used && dpb->pic[i].ref == H264_REF_LONG &&
					    dpb->pic[i].long_term_frame_idx == m->long_term_pic_num)
						unref(dpb, i, released, &n);
				break;
			case 3:
				for (i = 0; i < H264_DPB_SIZE; i++)
					if (i != cur && dpb->pic[i].used && dpb->pic[i].ref == H264_REF_LONG &&
					    dpb->pic[i].long_term_frame_idx == m->long_term_frame_idx)
						unref(dpb, i, released, &n);
				for (i = 0; i < H264_DPB_SIZE; i++)
					if (i != cur && dpb->pic[i].used && dpb->pic[i].ref == H264_REF_SHORT &&
					    pic_num(dpb, &dpb->pic[i], sh->frame_num) == x) {
						dpb->pic[i].ref = H264_REF_LONG;
						dpb->pic[i].long_term_frame_idx = m->long_term_frame_idx;
					}
				break;
			case 4:
				dpb->max_long_term_frame_idx = (s32)m->max_long_term_frame_idx - 1;
				for (i = 0; i < H264_DPB_SIZE; i++)
					if (i != cur && dpb->pic[i].used && dpb->pic[i].ref == H264_REF_LONG &&
					    (s32)dpb->pic[i].long_term_frame_idx > dpb->max_long_term_frame_idx)
						unref(dpb, i, released, &n);
				break;
			case 5:
				for (i = 0; i < H264_DPB_SIZE; i++)
					if (i != cur)
						unref(dpb, i, released, &n);
				dpb->max_long_term_frame_idx = -1;
				mmco5 = 1;
				break;
			case 6:
				for (i = 0; i < H264_DPB_SIZE; i++)
					if (i != cur && dpb->pic[i].used && dpb->pic[i].ref == H264_REF_LONG &&
					    dpb->pic[i].long_term_frame_idx == m->long_term_frame_idx)
						unref(dpb, i, released, &n);
				c->ref = H264_REF_LONG;
				c->long_term_frame_idx = m->long_term_frame_idx;
				break;
			}
		}
	} else if (sh->nal_ref_idc) {
		/* sliding window (8.2.5.3) */
		u32 refs = 0, max = dpb->max_refs ? dpb->max_refs : 1;
		int oldest = -1;

		for (i = 0; i < H264_DPB_SIZE; i++) {
			if (i == cur || !dpb->pic[i].used || dpb->pic[i].ref == H264_REF_NONE)
				continue;
			refs++;
			if (dpb->pic[i].ref == H264_REF_SHORT &&
			    (oldest < 0 || pic_num(dpb, &dpb->pic[i], sh->frame_num) <
					   pic_num(dpb, &dpb->pic[oldest], sh->frame_num)))
				oldest = i;
		}
		if (refs >= max && oldest >= 0)
			unref(dpb, oldest, released, &n);
		c->ref = H264_REF_SHORT;
	} else {
		c->ref = H264_REF_NONE;
	}

	/* POC / frame_num state for the next picture */
	if (mmco5) {
		s32 t = c->top_poc < c->bottom_poc ? c->top_poc : c->bottom_poc;

		c->top_poc -= t;
		c->bottom_poc -= t;
		c->poc = 0;
		c->frame_num = 0;
	}
	if (sh->nal_ref_idc) {
		if (sps->poc_type == 0) {
			dpb->prev_poc_msb = mmco5 ? 0 : c->top_poc - (s32)sh->poc_lsb;
			dpb->prev_poc_lsb = mmco5 ? (u32)c->top_poc : sh->poc_lsb;
		}
	}
	dpb->prev_frame_num_offset = mmco5 ? 0 : frame_num_offset(dpb, sh);
	dpb->prev_frame_num = mmco5 ? 0 : sh->frame_num;
	dpb->prev_has_mmco5 = 0;
	dpb->started = 1;
	if (c->ref == H264_REF_NONE && !c->output_pending)
		c->used = 0;	/* output, never a reference */
	return n;
}
