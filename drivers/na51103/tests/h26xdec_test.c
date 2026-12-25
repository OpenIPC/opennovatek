// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests of open_h26xdec's hardware-independent parts: NAL scanning,
 * H.264 SPS/PPS/slice parsing against libx264 streams (h26xdec_data.h,
 * expected values from ffmpeg's trace_headers), POC, reference lists and
 * marking, and the register image / link-list encoding.
 */
#include "host.h"
#include "../h26xdec/h264_ps.c"
#include "../h26xdec/h264_dpb.c"
#include "../h26xdec/h26xd_hw.c"
#include "../h26xdec/h265_ps.c"
#include "../h26xdec/h265_dpb.c"
#include "../h26xdec/h265_hw.c"
#include "h26xdec_data.h"

static struct h264_sps sps_t[H264_MAX_SPS];
static struct h264_pps pps_t[H264_MAX_PPS];

/* parse one access unit: parameter sets into the tables, first slice into *sh */
static int parse_au(const u8 *au, u32 len, struct h264_slice *sh, int *n_slices, int *b_slices)
{
	struct h264_nal nal;
	u32 pos = 0;
	int have = 0;

	*n_slices = *b_slices = 0;
	while (h26x_next_nal(au, len, &pos, &nal)) {
		const u8 *p = au + nal.start + 1;
		u32 l = nal.end - nal.start - 1;
		struct h264_slice t;

		if (nal.type == H264_NAL_SPS) {
			struct h264_sps s;

			CHECK(h264_parse_sps(&s, p, l) == 0);
			sps_t[s.id] = s;
		} else if (nal.type == H264_NAL_PPS) {
			struct h264_pps q;

			CHECK(h264_parse_pps(&q, sps_t, p, l) == 0);
			pps_t[q.id] = q;
		} else if (nal.type == H264_NAL_SLICE || nal.type == H264_NAL_IDR) {
			CHECK(h264_parse_slice(&t, &nal, sps_t, pps_t, p, l) == 0);
			if (t.slice_type == H264_SLICE_B)
				(*b_slices)++;
			if (!have)
				*sh = t;
			have = 1;
			(*n_slices)++;
		}
	}
	return have;
}

static void test_bits(void)
{
	/* 1 | 010 | 011 | 00100 | 00101 : ue 0,1,2,3,4 ; with an 00 00 03 escape */
	static const u8 b1[] = { 0xa6, 0x42, 0x80 };
	static const u8 esc[] = { 0x00, 0x00, 0x03, 0x01, 0xff };
	struct h26x_bits b;

	h26x_bits_init(&b, b1, sizeof(b1));
	CHECK(h26x_ue(&b) == 0);
	CHECK(h26x_ue(&b) == 1);
	CHECK(h26x_ue(&b) == 2);
	CHECK(h26x_ue(&b) == 3);
	CHECK(h26x_se(&b) == -2);
	CHECK(!b.error);
	h26x_bits_init(&b, esc, sizeof(esc));
	CHECK(h26x_u(&b, 16) == 0);
	CHECK(h26x_u(&b, 8) == 0x01);	/* the 03 is skipped */
	CHECK(h26x_u(&b, 8) == 0xff);
	h26x_u(&b, 1);
	CHECK(b.error);
}

static void test_baseline(void)
{
	struct h264_slice sh;
	struct h264_dpb dpb;
	int ns, nb, i, rel[H264_DPB_SIZE], list[32];
	u32 w, h, cw, ch;

	memset(sps_t, 0, sizeof(sps_t));
	memset(pps_t, 0, sizeof(pps_t));
	h264_dpb_init(&dpb);
	for (i = 0; i < BP_N; i++) {
		s32 top, bot;
		int cur, n;

		CHECK(parse_au(bp_aus[i], bp_lens[i], &sh, &ns, &nb));
		CHECK(nb == 0);
		CHECK(sh.first_mb_zero);
		CHECK(sh.frame_num == (u32)i);
		CHECK(sh.nal_type == (i ? H264_NAL_SLICE : H264_NAL_IDR));
		CHECK(sh.slice_type == (i ? H264_SLICE_P : H264_SLICE_I));
		h264_dpb_poc(&dpb, &sps_t[pps_t[sh.pps_id].sps_id], &sh, &top, &bot);
		CHECK(top == 2 * i && bot == 2 * i);	/* poc type 2 */
		if (i) {
			n = h264_dpb_list0(&dpb, &sh, list);
			CHECK(n == 1);
			CHECK(dpb.pic[list[0]].frame_num == (u32)i - 1);
		}
		cur = h264_dpb_free_slot(&dpb);
		CHECK(cur >= 0);
		dpb.pic[cur].top_poc = top;
		n = h264_dpb_mark(&dpb, &sps_t[0], &sh, cur, rel);
		CHECK(n == (i ? 1 : 0));		/* one reference: sliding window */
	}
	h264_sps_size(&sps_t[0], &w, &h, &cw, &ch);
	CHECK(w == 176 && h == 144 && cw == 176 && ch == 144);
	CHECK(sps_t[0].profile_idc == 66 && pps_t[0].entropy_coding_mode == 0);
	CHECK(h264d_pic_size(&sps_t[0]) == (10u << 4 | 8u << 20));
}

static void test_high(void)
{
	struct h264_slice sh;
	struct h264_dpb dpb;
	int ns, nb, i, rel[H264_DPB_SIZE], list[32], l0[32], l1[32];
	u32 w, h, cw, ch, v;
	const struct h264_sps *s;
	const struct h264_pps *p;
	u8 qmat[224];

	memset(sps_t, 0, sizeof(sps_t));
	memset(pps_t, 0, sizeof(pps_t));
	h264_dpb_init(&dpb);
	for (i = 0; i < HP_N; i++) {
		s32 top, bot;
		int cur, n, k;

		CHECK(parse_au(hp_aus[i], hp_lens[i], &sh, &ns, &nb));
		CHECK(sh.frame_num == (u32)i);
		h264_dpb_poc(&dpb, &sps_t[0], &sh, &top, &bot);
		if (i) {
			n = h264_dpb_list0(&dpb, &sh, list);
			CHECK(n == sh.num_ref_idx_l0 + 1);
			/*
			 * x264's weighted prediction duplicates the newest
			 * reference with modifications (0 0, 0 15 -- a wrap
			 * back to the same picture -- then 0 0 ...): the
			 * newest twice, then descending frame_num
			 */
			CHECK(dpb.pic[list[0]].frame_num == (u32)i - 1);
			if (i > 1)
				CHECK(dpb.pic[list[1]].frame_num == (u32)i - 1);
			for (k = 2; k < n; k++)
				CHECK(dpb.pic[list[k]].frame_num == (u32)(i - k));
			/* the hardware gets them unmodified: every reference once */
			n = h264_dpb_init_lists(&dpb, &sh, top, l0, l1, list);
			CHECK(n == (i < 3 ? i : 3));
			for (k = 0; k < n; k++)
				CHECK(dpb.pic[list[k]].frame_num == (u32)(i - 1 - k));
		}
		cur = h264_dpb_free_slot(&dpb);
		dpb.pic[cur].top_poc = top;
		n = h264_dpb_mark(&dpb, &sps_t[0], &sh, cur, rel);
		CHECK(n == (i > 2 ? 1 : 0));		/* 3 references */
	}
	s = &sps_t[0];
	p = &pps_t[0];
	CHECK(s->profile_idc == 100 && s->log2_max_frame_num == 0 && s->poc_type == 2);
	CHECK(s->max_num_ref_frames == 3 && s->direct_8x8_inference == 1);
	CHECK(s->pic_width_in_mbs == 3 && s->pic_height_in_map_units == 4 && s->crop_bottom == 4);
	h264_sps_size(s, &w, &h, &cw, &ch);
	CHECK(w == 64 && h == 72 && cw == 64 && ch == 80);
	CHECK(p->entropy_coding_mode && p->transform_8x8_mode && p->num_ref_idx_l0_default == 2);
	CHECK(p->pic_init_qp == -3 && p->chroma_qp_index_offset == -2 &&
	      p->second_chroma_qp_index_offset == -2);
	/* the register fields of the SDK's H264Dec_Reg.h */
	v = h264d_seq_cfg(s);
	CHECK((v & 3) == 1 && ((v >> 2) & 3) == 2 && ((v >> 4) & 15) == 0);
	CHECK((v >> 13 & 1) == 1 && (v >> 15 & 1) == 1);
	v = h264d_pic_cfg_i(p);
	CHECK((v & 1) == 1 && ((v >> 8) & 0x1f) == 2 && (v >> 18 & 1) == 1);
	v = h264d_pic_cfg_ii(p);
	CHECK((v & 0x3f) == ((u32)-3 & 0x3f) && ((v >> 8) & 0x1f) == ((u32)-2 & 0x1f));
	h264_build_qmat(s, p, qmat);
	for (i = 0; i < 224; i++)
		CHECK(qmat[i] == 16);		/* no scaling lists: flat */
	{
		/*
		 * the default lists (Tables 7-3, 7-4) as the vendor's module
		 * holds them: raster order, each word's bytes reversed
		 */
		static const u8 intra4[16] = { 6, 13, 13, 20, 20, 20, 28, 28,
					       28, 28, 32, 32, 32, 37, 37, 42 };
		static const u8 vendor4[16] = { 28, 20, 13, 6, 32, 28, 20, 13,
						37, 32, 28, 20, 42, 37, 32, 28 };
		/* and its scan table: where the n-th coded value goes */
		static const u8 scan8[64] = {
			3, 2, 11, 19, 10, 1, 0, 9, 18, 27, 35, 26, 17, 8, 7, 6,
			15, 16, 25, 34, 43, 51, 42, 33, 24, 23, 14, 5, 4, 13, 22, 31,
			32, 41, 50, 59, 58, 49, 40, 39, 30, 21, 12, 20, 29, 38, 47, 48,
			57, 56, 55, 46, 37, 28, 36, 45, 54, 63, 62, 53, 44, 52, 61, 60 };
		struct h264_pps q = *p;

		memcpy(q.scaling4x4[2], intra4, 16);
		for (i = 0; i < 64; i++)
			q.scaling8x8[1][i] = (u8)(i + 1);
		h264_build_qmat(s, &q, qmat);
		CHECK(!memcmp(qmat + 32, vendor4, 16));
		CHECK(qmat[31] == 16 && qmat[48] == 16 && qmat[159] == 16);
		for (i = 0; i < 64; i++)
			CHECK(qmat[160 + scan8[i]] == i + 1);
	}
}

/*
 * The B stream (IPBBPB in decode order, POC lsb 0 6 2 4 10 8): lists of
 * each B picture straddle its POC, and bumping with the SPS's
 * max_num_reorder_frames outputs in POC order.
 */
static void test_b_frames(void)
{
	struct h264_slice sh;
	struct h264_dpb dpb;
	int ns, nb, i, k, rel[H264_DPB_SIZE], out[H264_DPB_SIZE], l0[32], l1[32], lp[32], n0, n1;
	int total_b = 0, n_out = 0, n;
	s32 order[16];

	memset(sps_t, 0, sizeof(sps_t));
	memset(pps_t, 0, sizeof(pps_t));
	h264_dpb_init(&dpb);
	for (i = 0; i < B_N; i++) {
		s32 top, bot;
		int cur;

		CHECK(parse_au(b_aus[i], b_lens[i], &sh, &ns, &nb));
		total_b += nb;
		h264_dpb_poc(&dpb, &sps_t[0], &sh, &top, &bot);
		if (sh.slice_type != H264_SLICE_I) {
			CHECK(h264_dpb_lists(&dpb, &sh, top, l0, &n0, l1, &n1) == 0);
			if (sh.slice_type == H264_SLICE_B) {
				CHECK(n1 >= 1);
				CHECK(dpb.pic[l0[0]].poc < top);
				CHECK(dpb.pic[l1[0]].poc > top);
			} else {
				CHECK(n1 == 0 && dpb.pic[l0[0]].poc < top);
			}
			/*
			 * the initial ones, whatever the slice: by POC for B
			 * slices, by number for P slices
			 */
			n = h264_dpb_init_lists(&dpb, &sh, top, l0, l1, lp);
			CHECK(n >= 1);
			CHECK(dpb.pic[l0[0]].poc < top);
			for (k = 1; k < n; k++)
				CHECK(dpb.pic[lp[k]].frame_num < dpb.pic[lp[k - 1]].frame_num);
			if (sh.slice_type == H264_SLICE_B)
				CHECK(dpb.pic[l1[0]].poc > top);
			else if (n > 1)		/* nothing later: list 1 starts with list 0's second */
				CHECK(l1[0] == l0[1] && l1[1] == l0[0]);
		}
		cur = h264_dpb_free_slot(&dpb);
		CHECK(cur >= 0);
		dpb.pic[cur].top_poc = top;
		dpb.pic[cur].bottom_poc = bot;
		dpb.pic[cur].poc = top < bot ? top : bot;
		dpb.pic[cur].output_pending = 1;
		h264_dpb_mark(&dpb, &sps_t[0], &sh, cur, rel);
		n = h264_dpb_bump(&dpb, sps_t[0].max_num_reorder_frames, out);
		for (k = 0; k < n; k++)
			order[n_out++] = dpb.pic[out[k]].poc;
	}
	n = h264_dpb_bump(&dpb, 0, out);
	for (k = 0; k < n; k++)
		order[n_out++] = dpb.pic[out[k]].poc;
	CHECK(total_b > 0);
	CHECK(sps_t[0].poc_type == 0 && sps_t[0].bitstream_restriction);
	CHECK(sps_t[0].max_num_reorder_frames >= 1);
	CHECK(n_out == B_N);
	for (k = 1; k < n_out; k++)
		CHECK(order[k] > order[k - 1]);
	/* nothing left once everything is output and unreferenced */
	h264_dpb_flush(&dpb, rel);
	CHECK(h264_dpb_bump(&dpb, 0, out) == 0);
}

static void test_mmco(void)
{
	struct h264_sps s = { 0 };
	struct h264_slice sh = { 0 };
	struct h264_dpb dpb;
	int rel[H264_DPB_SIZE], list[32], l1[32], lp[32], i, cur, n;
	s32 t, b;

	s.valid = 1;
	s.log2_max_frame_num = 0;	/* MaxFrameNum 16 */
	s.poc_type = 2;
	s.max_num_ref_frames = 4;
	h264_dpb_init(&dpb);
	for (i = 0; i < 4; i++) {
		memset(&sh, 0, sizeof(sh));
		sh.nal_type = i ? H264_NAL_SLICE : H264_NAL_IDR;
		sh.nal_ref_idc = 1;
		sh.frame_num = i;
		sh.slice_type = i ? H264_SLICE_P : H264_SLICE_I;
		h264_dpb_poc(&dpb, &s, &sh, &t, &b);
		CHECK(t == 2 * i);
		cur = h264_dpb_free_slot(&dpb);
		h264_dpb_mark(&dpb, &s, &sh, cur, rel);
	}
	/* frame 4: mark frame 1 (picNum 4 - 3) long-term idx 0, unmark frame 2 */
	memset(&sh, 0, sizeof(sh));
	sh.nal_type = H264_NAL_SLICE;
	sh.nal_ref_idc = 1;
	sh.frame_num = 4;
	sh.slice_type = H264_SLICE_P;
	sh.adaptive_marking = 1;
	sh.n_mmco = 3;
	sh.mmco[0].op = 4;
	sh.mmco[0].max_long_term_frame_idx = 1;
	sh.mmco[1].op = 3;
	sh.mmco[1].diff_pic_nums = 2;
	sh.mmco[1].long_term_frame_idx = 0;
	sh.mmco[2].op = 1;
	sh.mmco[2].diff_pic_nums = 1;
	cur = h264_dpb_free_slot(&dpb);
	n = h264_dpb_mark(&dpb, &s, &sh, cur, rel);
	CHECK(n == 1 && dpb.pic[rel[0]].frame_num == 2);
	/* frame 5's list: short 4, 3, 0 then long 1 */
	memset(&sh, 0, sizeof(sh));
	sh.nal_type = H264_NAL_SLICE;
	sh.frame_num = 5;
	sh.slice_type = H264_SLICE_P;
	sh.num_ref_idx_l0 = 3;
	n = h264_dpb_list0(&dpb, &sh, list);
	CHECK(n == 4);
	CHECK(dpb.pic[list[0]].frame_num == 4 && dpb.pic[list[1]].frame_num == 3);
	CHECK(dpb.pic[list[2]].frame_num == 0);
	CHECK(dpb.pic[list[3]].ref == H264_REF_LONG && dpb.pic[list[3]].frame_num == 1);
	/* modification: long-term 0 first */
	sh.n_rplm[0] = 1;
	sh.rplm[0][0].idc = 2;
	sh.rplm[0][0].val = 0;
	n = h264_dpb_list0(&dpb, &sh, list);
	CHECK(dpb.pic[list[0]].ref == H264_REF_LONG && dpb.pic[list[1]].frame_num == 4);
	CHECK(dpb.pic[list[3]].frame_num == 0);
	/* which the hardware applies itself */
	n = h264_dpb_init_lists(&dpb, &sh, 100, list, l1, lp);
	CHECK(n == 4);
	CHECK(dpb.pic[lp[0]].frame_num == 4 && dpb.pic[lp[1]].frame_num == 3);
	CHECK(dpb.pic[lp[2]].frame_num == 0 && dpb.pic[lp[3]].ref == H264_REF_LONG);
	CHECK(dpb.pic[list[3]].ref == H264_REF_LONG && dpb.pic[l1[3]].ref == H264_REF_LONG);
	/* wrap: frame_num 1 after 15 makes 15 the newest (picNum -1) */
	CHECK(h264_dpb_flush(&dpb, rel) == 4);
}

static void test_poc0(void)
{
	struct h264_sps s = { 0 };
	struct h264_slice sh = { 0 };
	struct h264_dpb dpb;
	int rel[H264_DPB_SIZE];
	s32 t, b;

	s.poc_type = 0;
	s.log2_max_poc_lsb = 0;		/* MaxPicOrderCntLsb 16 */
	h264_dpb_init(&dpb);
	sh.nal_type = H264_NAL_IDR;
	sh.nal_ref_idc = 1;
	sh.poc_lsb = 0;
	h264_dpb_poc(&dpb, &s, &sh, &t, &b);
	CHECK(t == 0);
	dpb.pic[0].top_poc = t;
	h264_dpb_mark(&dpb, &s, &sh, 0, rel);
	sh.nal_type = H264_NAL_SLICE;
	sh.poc_lsb = 14;
	sh.frame_num = 1;
	h264_dpb_poc(&dpb, &s, &sh, &t, &b);
	CHECK(t == -2);			/* 14 after 0: below */
	sh.poc_lsb = 6;
	h264_dpb_poc(&dpb, &s, &sh, &t, &b);
	CHECK(t == 6);
	dpb.pic[1].top_poc = t;
	h264_dpb_mark(&dpb, &s, &sh, 1, rel);
	sh.poc_lsb = 2;			/* 2 after 6: below, no wrap */
	sh.frame_num = 2;
	h264_dpb_poc(&dpb, &s, &sh, &t, &b);
	CHECK(t == 2);
	sh.poc_lsb = 14;
	h264_dpb_poc(&dpb, &s, &sh, &t, &b);
	CHECK(t == 14);
	dpb.pic[2].top_poc = t;
	h264_dpb_mark(&dpb, &s, &sh, 2, rel);
	sh.poc_lsb = 2;			/* 2 after 14: wrapped past 16 */
	sh.frame_num = 3;
	h264_dpb_poc(&dpb, &s, &sh, &t, &b);
	CHECK(t == 18);
	sh.poc_lsb = 15;		/* 15 after 14 */
	h264_dpb_poc(&dpb, &s, &sh, &t, &b);
	CHECK(t == 15);
	sh.delta_poc_bottom = 1;
	h264_dpb_poc(&dpb, &s, &sh, &t, &b);
	CHECK(b == 16);
}


static struct h265_sps hsps[H265_MAX_SPS];
static struct h265_pps hpps[H265_MAX_PPS];

/* parse one H.265 access unit; first slice segment header into *sh */
static int parse_hevc_au(const u8 *au, u32 len, struct h265_slice *sh)
{
	struct h264_nal nal;
	u32 pos = 0;
	int have = 0;

	while (h26x_next_nal(au, len, &pos, &nal)) {
		const u8 *h = au + nal.start;
		const u8 *p = h + 2;
		u32 l = nal.end - nal.start - 2;
		int t = h265_nal_type(h);

		if (t == H265_NAL_SPS) {
			struct h265_sps s;

			CHECK(h265_parse_sps(&s, p, l) == 0);
			hsps[s.id] = s;
		} else if (t == H265_NAL_PPS) {
			struct h265_pps q;

			CHECK(h265_parse_pps(&q, hsps, p, l) == 0);
			hpps[q.id] = q;
		} else if (t < 32 && !have) {
			CHECK(h265_parse_slice(sh, t, h265_nal_tid(h), hsps, hpps, p, l) == 0);
			have = 1;
		}
	}
	return have;
}

/* decode order through POC, RPS, lists and output; returns the output POCs */
static int run_hevc(const unsigned char *const *aus, const unsigned int *lens, int n,
		    const s32 *want_poc, s32 *order)
{
	struct h264_dpb dpb;
	struct h265_state st;
	struct h265_slice sh;
	struct h265_rps rps;
	int i, k, m, rel[H264_DPB_SIZE], out[H264_DPB_SIZE], nrel, n_out = 0, l0[16], l1[16], n0, n1;

	memset(hsps, 0, sizeof(hsps));
	memset(hpps, 0, sizeof(hpps));
	h264_dpb_init(&dpb);
	h265_state_init(&st);
	for (i = 0; i < n; i++) {
		const struct h265_sps *s;
		s32 poc;
		int cur;

		CHECK(parse_hevc_au(aus[i], lens[i], &sh));
		CHECK(sh.first_slice);
		s = &hsps[hpps[sh.pps_id].sps_id];
		poc = h265_poc(&st, s, &sh);
		CHECK_EQ(poc, want_poc[i]);
		CHECK(h265_apply_rps(&dpb, s, &sh, poc, &rps, rel, &nrel) == 0);
		CHECK(h265_lists(&sh, &rps, l0, &n0, l1, &n1) == 0);
		if (sh.slice_type != H265_SLICE_I) {
			CHECK(n0 == sh.num_ref_idx_l0 + 1);
			CHECK(dpb.pic[l0[0]].poc < poc);	/* x265: nearest past first */
		}
		if (sh.slice_type == H265_SLICE_B)
			CHECK(n1 >= 1 && dpb.pic[l1[0]].poc > poc);
		cur = h264_dpb_free_slot(&dpb);
		CHECK(cur >= 0);
		dpb.pic[cur].used = 1;
		dpb.pic[cur].ref = H264_REF_SHORT;
		dpb.pic[cur].poc = poc;
		dpb.pic[cur].output_pending = 1;
		m = h264_dpb_bump(&dpb, s->max_num_reorder, out);
		for (k = 0; k < m; k++)
			order[n_out++] = dpb.pic[out[k]].poc;
	}
	m = h264_dpb_bump(&dpb, 0, out);
	for (k = 0; k < m; k++)
		order[n_out++] = dpb.pic[out[k]].poc;
	return n_out;
}

static void test_hevc(void)
{
	static const s32 poc_p[] = { 0, 1, 2, 3, 4, 5 }, poc_b[] = { 0, 3, 2, 1, 5, 4 };
	s32 order[16];
	u32 w, h;
	int n, k;
	const struct h265_sps *s;
	const struct h265_pps *q;

	n = run_hevc(hevc_aus, hevc_lens, HEVC_N, poc_p, order);
	CHECK_EQ(n, HEVC_N);
	for (k = 0; k < n; k++)
		CHECK_EQ(order[k], k);
	s = &hsps[0];
	q = &hpps[0];
	h265_sps_size(s, &w, &h);
	CHECK(w == 176 && h == 144 && s->width == 176 && s->height == 144);
	CHECK(s->log2_max_poc_lsb == 4 && s->log2_min_cb == 0 && s->log2_diff_max_min_cb == 3);
	CHECK(s->log2_ctb == 6 && s->ctb_w == 3 && s->ctb_h == 3);
	CHECK(s->sao && !s->amp && !s->pcm && s->temporal_mvp && !s->num_st_rps);
	CHECK(!q->tiles_enabled && !q->entropy_coding_sync && !q->lists_modification_present);

	n = run_hevc(hevcb_aus, hevcb_lens, HEVCB_N, poc_b, order);
	CHECK_EQ(n, HEVCB_N);
	for (k = 0; k < n; k++)
		CHECK_EQ(order[k], k);
	CHECK(hsps[0].max_num_reorder >= 1);
}

static void test_st_rps_inter(void)
{
	/* inter RPS prediction (7-61/7-62): {-1, -3 | +2} predicted with deltaRps -1 */
	struct h265_st_rps sets[2] = { 0 }, r;
	/* bits: inter=1, delta_rps_sign=1, abs_delta_rps_minus1=0 (ue '1'),
	 * then for j = 0..3: used=1 (no use_delta): 1111 1110 */
	static const u8 bits[] = { 0xfe, 0x80 };
	struct h26x_bits b;

	sets[0].num_negative = 2;
	sets[0].delta_poc_s0[0] = -1;
	sets[0].delta_poc_s0[1] = -3;
	sets[0].used_s0[0] = sets[0].used_s0[1] = 1;
	sets[0].num_positive = 1;
	sets[0].delta_poc_s1[0] = 2;
	sets[0].used_s1[0] = 1;
	h26x_bits_init(&b, bits, sizeof(bits));
	CHECK(parse_st_rps(&b, &r, 1, 2, sets) == 0);
	/* deltas -1: s0 = -1 (the ref itself, dRps), -2, -4 ; s1 = +1 */
	CHECK_EQ(r.num_negative, 3);
	CHECK_EQ(r.delta_poc_s0[0], -1);
	CHECK_EQ(r.delta_poc_s0[1], -2);
	CHECK_EQ(r.delta_poc_s0[2], -4);
	CHECK_EQ(r.num_positive, 1);
	CHECK_EQ(r.delta_poc_s1[0], 1);
}


static void test_hevc_hw(void)
{
	struct h265_slice sh;
	struct h265_pic_cfg c = { 0 };
	struct h265_ref refs[2] = {
		{ 0, 0x30000000, 0x31000000, 0x31100000, 512, 0 },
		{ 1, 0x32000000, 0x33000000, 0x33100000, 512, 1 },
	};
	int t0[2] = { 1, 0 };
	u32 img[H265_IMG_WORDS], tbl[H265_BS_TABLE_SIZE / 4], rl[6], ll_buf[2048], i, n_sp = 0;
	u8 rpic[H265_RPIC_SIZE], mc[H265_MCINFO_SIZE];
	struct h26xd_ll ll;

	memset(hsps, 0, sizeof(hsps));
	memset(hpps, 0, sizeof(hpps));
	CHECK(parse_hevc_au(hevc_aus[0], hevc_lens[0], &sh));	/* the IDR access unit */
	c.sps = &hsps[0];
	c.pps = &hpps[0];
	c.sh = &sh;
	c.poc = 2;
	c.y = 0x34000000;
	c.uv = 0x34000000 + 192 * 192;
	c.stride = 384;
	c.refs = refs;
	c.n_refs = 2;
	c.temp0 = t0;
	c.n_temp = 2;
	c.best = 1;
	h265_build_image(img, &c, 0);
	CHECK_EQ(img[0x004 / 4], 176 | 144 << 16);
	CHECK_EQ((img[0x00c / 4] >> 4) & 7, 3);		/* 64x64 CTBs */
	CHECK_EQ(img[0x010 / 4] >> 30 & 1, 1);
	CHECK_EQ(img[0x010 / 4] >> 1 & 1, 1);		/* SAO */
	CHECK_EQ(img[0x0f4 / 4], 3 * 3 - 1);
	CHECK_EQ(img[0x0f8 / 4], 0x77f);
	CHECK_EQ(img[0x01c / 4] & 0x1ff, 3 * 64 / 16);	/* one tile: width in 16s */
	CHECK_EQ(img[0x048 / 4] & 0xff, 3 * 64 / 16);
	CHECK_EQ(img[0x0d0 / 4] & 0x1f, 4);		/* Ceil(Log2(9)) */
	h265_build_image(img, &c, 1);
	CHECK_EQ(img[0x08c / 4], 2);
	CHECK_EQ(img[0x0b8 / 4], 0x34000000);
	CHECK_EQ(img[0x0c0 / 4], 384 | 384 << 16);
	CHECK_EQ(img[0x0cc / 4], 0x31531);
	CHECK_EQ(img[0x104 / 4], 0x33000000);
	CHECK_EQ(img[0x10c / 4], 1 | 1 << 16);
	{
		u32 word, fmt, stride, shh;
		struct h26xd_sub sub;

		/* a 1280x720 stream's half copy (64-sample CTBs: 384 lines), packed and plain: the image's 0x1d0..0x1dc */
		CHECK(h265d_sub_layout(2, 1280, 720, 64, &word, &fmt, &stride, &shh));
		CHECK(stride == 640 && shh == 384 && word);
		CHECK(h26xd_sub_cfg(word, stride, shh, 1, 0x36000000, 640 * 384 * 3 / 2, &sub));
		c.sub_word = sub.ctrl;
		c.sub_y = sub.y;
		c.sub_uv = sub.uv;
		c.sub_stride = sub.stride;
		h265_build_image(img, &c, 1);
		CHECK_EQ(img[0x1d0 / 4], word | H26XD_CHIP_SUB_SCE);
		CHECK(img[0x1d0 / 4] & 1u << 12);
		CHECK_EQ(img[0x1d4 / 4], 0x36000000);
		CHECK_EQ(img[0x1d8 / 4], 0x36000000 + 480 * 384);
		CHECK_EQ(img[0x1dc / 4], 480 | 480 << 16);
		CHECK(h26xd_sub_cfg(word, stride, shh, 0, 0x36000000, 640 * 384 * 3 / 2, &sub));
		c.sub_word = sub.ctrl;
		c.sub_uv = sub.uv;
		c.sub_stride = sub.stride;
		h265_build_image(img, &c, 1);
		CHECK_EQ(img[0x1d0 / 4], word);
		CHECK_EQ(img[0x1d8 / 4], 0x36000000 + 640 * 384);
		CHECK_EQ(img[0x1dc / 4], 640 | 640 << 16);
		c.sub_word = c.sub_y = c.sub_uv = c.sub_stride = 0;
	}
	CHECK_EQ(h265_build_rpic(rpic, mc, rl, &c) & 0xf, 1);
	CHECK_EQ(((u32 *)rpic)[2], 0x31000000);
	CHECK_EQ(((u32 *)rpic)[4 * 5 + 2], 0x34000000);	/* unused entries: the current picture */
	CHECK_EQ(rl[0], 0x01010101);			/* 1,0 repeated */
	CHECK_EQ(rl[4] & 0xffff, 0x5555);		/* L0 entries of ref 1 are long-term */
	CHECK_EQ(rl[5] & 0xffff, 0xffff);		/* both before the current */
	h265_build_bs_table(tbl, 0x20000004, 0x90000, 0, 0);
	CHECK(tbl[0] == 2 && tbl[1] == 0x20000004 && tbl[2] == 0x80000 && tbl[3] == 0x20080004);
	h26xd_ll_init(&ll, ll_buf, 0x1000000, 2048, 3);
	h265_build_ll(&ll, &c, 0, 1);
	CHECK(!ll.overflow && ll_buf[ll.n - 1] == H26XD_LL_END);
	CHECK(ll_buf[0] == (3u << 20) && ll_buf[1] == 0x300000);
	for (i = 0; i < ll.n; i += 2)
		if (ll_buf[i] >> 28 == 0x6 || ll_buf[i] >> 28 == 0x2)
			n_sp++;
	CHECK_EQ(n_sp, 2);
	CHECK_EQ(ll_buf[ll.n - 4] & 0x7ffff, 0x2800);
	CHECK_EQ(ll_buf[ll.n - 3], 6);
}

/* the value a register write in a list gives reg (the last), 0xdeadbeef if none */
static u32 ll_reg(const u32 *buf, u32 n, u32 reg)
{
	u32 i, v = 0xdeadbeef;

	for (i = 0; i + 1 < n; i += 2)
		if ((buf[i] & 0x7ffff) == reg && !(buf[i] >> 28))
			v = buf[i + 1];
	return v;
}

static void test_hw(void)
{
	u32 buf[256], desc[1 + 2 * H264D_BSDMA_MAX], tbl[80], blk[27];
	struct h264d_ref refs[2] = {
		{ 0, 1, 0x10000000, 0x10100000, 0x10200000, 0, 3 },
		{ 2, -2, 0x11000000, 0x11100000, 0x11200000, 1, 1 },
	};
	struct h264d_pic_cfg cfg = { 0 };
	struct h26xd_ll ll;
	int l0[2] = { 1, 0 }, l1[2] = { 0, 1 };
	u32 code, stride, height, i, x;

	h26xd_ll_init(&ll, buf, 0x01000000, 256, 5);
	h26xd_ll_link_next(&ll);
	h26xd_ll_write(&ll, 0x1814, 1);
	h26xd_ll_poll_clear(&ll, 0x1814, 1);
	h26xd_ll_poll_clear(&ll, 0x1000, 0x10000);
	h26xd_ll_end(&ll);
	CHECK(buf[0] == (0xcu << 28 | 5 << 20) && buf[1] == 0x01000008);
	CHECK(buf[2] == (5 << 20 | 0x1814) && buf[3] == 1);
	CHECK(buf[4] == (0x80000000u | 5 << 20 | 0x1814) && buf[5] == 0x10000);
	CHECK(buf[6] == (0xa0000000u | 5 << 20 | 0x1000) && buf[7] == 0x10000);
	CHECK(buf[9] == H26XD_LL_END && !ll.overflow);

	CHECK(h264d_build_bsdma(desc, 0x2000000, 0x50000) == 0x50000);
	CHECK(desc[0] == 2 && desc[1] == 0x2000000 && desc[2] == 0x40000);
	CHECK(desc[3] == 0x2040000 && desc[4] == 0x10000);
	/* a wrapped ring buffer: the tail of the buffer, then its start */
	CHECK(h264d_build_bsdma2(desc, 0x2fc0000, 0x40000 + 0x100, 0x2000000, 0x2000) == 0x42100);
	CHECK(desc[0] == 3 && desc[1] == 0x2fc0000 && desc[2] == 0x40000);
	CHECK(desc[3] == 0x2fc0000 + 0x40000 && desc[4] == 0x100);
	CHECK(desc[5] == 0x2000000 && desc[6] == 0x2000);

	h264d_build_rpic_dpb(tbl, refs, 2);
	CHECK_EQ(tbl[2], 0x10000000 >> 3);
	CHECK_EQ(tbl[7], 0x11000000 >> 3);	/* bit 31 is for field pictures, not long-term */
	CHECK(tbl[5 * 15 + 2] == tbl[7]);	/* padded with the last */
	/* word 0 the number and, bit 16, top field first; word 1 top POC in 15:0, bottom in 31:16 */
	CHECK_EQ(tbl[0], 0x10003);
	CHECK_EQ(tbl[1], 1u << 16);
	CHECK(tbl[5] == 1 && tbl[6] == (2 | 0xfffeu << 16));

	/*
	 * the three lists, B slices' 0 and 1 and P slices' 0: index, bit 5
	 * top field first, bit 6 long-term; and that every entry exists
	 * (without it the hardware conceals every predicted picture)
	 */
	x = h264d_build_rpic_list(blk, refs, l0, l1, l1, 2);
	CHECK_EQ(blk[0], 0x2041);
	CHECK_EQ(blk[8], 0x4120);
	CHECK_EQ(blk[16], 0x4120);
	CHECK(blk[1] == 0 && blk[7] == 0 && blk[23] == 0);
	CHECK(blk[24] == ~0u && blk[25] == ~0u && blk[26] == ~0u);
	CHECK_EQ(x, 0x1001);
	x = h264d_build_rpic_list(blk, refs, l0, l1, l1, 0);	/* an IDR picture */
	CHECK(x == 0 && blk[0] == 0 && blk[24] == 0);

	CHECK(h264d_sub_layout(2, 0, 120, 68, &code, &stride, &height));
	CHECK(code == 1 && stride == 960 && height == 544);
	CHECK(!h264d_sub_layout(8, 0, 120, 68, &code, &stride, &height));
	{
		u32 sub_w, sce;

		/*
		 * the NBD80N36RA-KL-V3's 1280x720 cameras: a half copy, 640x360;
		 * compressed (the stock App's) as the vendor programs it: width
		 * 640, line offset 480, UV at Y + 480 * 360, 0x1894 = 0x1101
		 */
		CHECK(h264d_sub_layout(2, 0, 80, 45, &code, &stride, &height));
		CHECK(stride == 640 && height == 360);
		h26xd_sub_sce(stride, &sub_w, &sce);
		CHECK_EQ(sub_w, 640);
		CHECK_EQ(sce, 480);
		CHECK_EQ(H264D_SUB_CTRL_WORD(code) | H26XD_CHIP_SUB_SCE, 0x1101);
		CHECK_EQ(H264D_SUB_CTRL_WORD(code), 0x101);
		/* HDAL's SCE line offsets: 240 for 320, 272 for 352 (not 32-aligned) */
		h26xd_sub_sce(320, &sub_w, &sce);
		CHECK(sub_w == 320 && sce == 240);
		h26xd_sub_sce(352, &sub_w, &sce);
		CHECK(sub_w == 352 && sce == 272);
		h26xd_sub_sce(336, &sub_w, &sce);
		CHECK(sub_w == 352 && sce == 272);
	}
	{
		struct h264d_pic_cfg sc = { 0 };
		struct h26xd_sub sub;

		/*
		 * the words the list writes for the 1280x720 cameras' half copy:
		 * packed, as the stock App asks (and the vendor programs it), and
		 * plain; one that does not fit is refused
		 */
		CHECK(h264d_sub_layout(2, 0, 80, 45, &code, &stride, &height));
		CHECK(!h26xd_sub_cfg(H264D_SUB_CTRL_WORD(code), stride, height, 1, 0x20000000,
				     480 * 360 * 3 / 2 - 1, &sub));
		CHECK(h26xd_sub_cfg(H264D_SUB_CTRL_WORD(code), stride, height, 1, 0x20000000,
				    480 * 360 * 3 / 2, &sub));
		CHECK(sub.bg_w == 640 && sub.bg_h == 360);
		sc.sub_ctrl = sub.ctrl;
		sc.sub_y = sub.y;
		sc.sub_uv = sub.uv;
		sc.sub_stride = sub.stride;
		h26xd_ll_init(&ll, buf, 0x01000000, 256, 0);
		h264d_build_ll(&ll, &sc);
		CHECK(!ll.overflow);
		CHECK_EQ(ll_reg(buf, ll.n, H264D_SUB_CTRL), 0x1101);
		CHECK_EQ(ll_reg(buf, ll.n, H264D_SUB_Y), 0x20000000);
		CHECK_EQ(ll_reg(buf, ll.n, H264D_SUB_UV), 0x20000000 + 0x2a300);
		CHECK_EQ(ll_reg(buf, ll.n, H264D_SUB_STRIDE), 0x01e001e0);
		CHECK(h26xd_sub_cfg(H264D_SUB_CTRL_WORD(code), stride, height, 0, 0x20000000,
				    640 * 360 * 3 / 2, &sub));
		CHECK(sub.bg_w == 640 && sub.bg_h == 360);
		sc.sub_ctrl = sub.ctrl;
		sc.sub_y = sub.y;
		sc.sub_uv = sub.uv;
		sc.sub_stride = sub.stride;
		h26xd_ll_init(&ll, buf, 0x01000000, 256, 0);
		h264d_build_ll(&ll, &sc);
		CHECK_EQ(ll_reg(buf, ll.n, H264D_SUB_CTRL), 0x101);
		CHECK_EQ(ll_reg(buf, ll.n, H264D_SUB_UV), 0x20000000 + 640 * 360);
		CHECK_EQ(ll_reg(buf, ll.n, H264D_SUB_STRIDE), 640 | 640 << 16);
	}

	h26xd_ll_init(&ll, buf, 0x01000000, 256, 0);
	cfg.y = 0x12345678;
	h264d_build_ll(&ll, &cfg);
	CHECK(!ll.overflow);
	CHECK(buf[ll.n - 1] == H26XD_LL_END);
	CHECK(buf[ll.n - 4] == 0x1000 && buf[ll.n - 3] == 2);	/* start last */
	for (x = 0, i = 0; i < ll.n; i += 2)
		if ((buf[i] & 0x7ffff) == 0x1040 && !(buf[i] >> 28))
			x = buf[i + 1];
	CHECK(x == 0x12345678);

	/*
	 * Co-located write-out (the vendor's disable_mv_wo): none by default,
	 * REC_COL 0 and EOS_ERR_MODE 0xb; with it on, 3 and the address
	 */
	for (int col = 0; col < 2; col++) {
		u32 eos = ~0u, rc = ~0u;

		h26xd_ll_init(&ll, buf, 0x01000000, 256, 0);
		cfg.col = col ? 0x13000000 : 0;
		h264d_build_ll(&ll, &cfg);
		for (i = 0; i < ll.n; i += 2) {
			if ((buf[i] & 0x7ffff) == 0x10d8 && !(buf[i] >> 28))
				eos = buf[i + 1];
			if ((buf[i] & 0x7ffff) == 0x1048 && !(buf[i] >> 28))
				rc = buf[i + 1];
		}
		CHECK_EQ(eos, col ? 3u : 0xbu);
		CHECK_EQ(rc, col ? 0x13000000u : 0u);
	}
}

/*
 * The REC_COL address of an H.264 picture: 80 bytes a macroblock, written
 * only with write-out on and that much room at the flow's MB info address
 */
static void test_col_addr(void)
{
	struct h264_sps sps;

	memset(&sps, 0, sizeof(sps));
	sps.pic_width_in_mbs = 45 - 1;			/* 720 x 576: 1620 MBs */
	sps.pic_height_in_map_units = 36 - 1;
	sps.frame_mbs_only = 1;
	/* the NBD80N32RA-KL's Sofia: 691200-byte buffers, 69120 after the frame */
	CHECK_EQ(h264d_col_addr(&sps, 0, 0x20097e00, 720 * 576 * 5 / 16), 0);
	CHECK_EQ(h264d_col_addr(&sps, 1, 0x20097e00, 69120), 0);
	CHECK_EQ(h264d_col_addr(&sps, 1, 0x20097e00, 1620 * 80 - 1), 0);
	CHECK_EQ(h264d_col_addr(&sps, 1, 0x20097e00, 1620 * 80), 0x20097e00);
	CHECK_EQ(h264d_col_addr(&sps, 1, 0, 1620 * 80), 0);
	CHECK_EQ(h264d_col_size(&sps), 1620 * 80);
	sps.frame_mbs_only = 0;				/* map units of field pairs */
	CHECK_EQ(h264d_col_size(&sps), 2 * 1620 * 80);
	CHECK_EQ(h264d_col_addr(&sps, 1, 0x20097e00, 1620 * 80), 0);
	CHECK_EQ(h264d_col_addr(&sps, 1, 0x20097e00, 2 * 1620 * 80), 0x20097e00);
	/* the largest SPS: no 32-bit wrap */
	sps.pic_width_in_mbs = 0xffffffffu;
	sps.pic_height_in_map_units = 0;
	CHECK_EQ(h264d_col_addr(&sps, 1, 0x20000000, 0xffffffffu), 0);
}

int main(void)
{
	test_bits();
	test_baseline();
	test_high();
	test_b_frames();
	test_mmco();
	test_poc0();
	test_hw();
	test_col_addr();
	test_hevc();
	test_st_rps_inter();
	test_hevc_hw();
	TEST_DONE();
}
