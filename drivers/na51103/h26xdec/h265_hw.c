// SPDX-License-Identifier: GPL-2.0
/*
 * The H.265 picture register image, tables and link list of open_h26xdec,
 * written from the description in docs/h26xdec.md. Hardware independent:
 * also built on the host (tests/h26xdec_test.c).
 */
#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <string.h>
#endif
#include "h265_hw.h"

#define W(off)	img[(off) / 4]

static u32 log2_ceil(u32 v)
{
	u32 n = 0;

	while ((1u << n) < v)
		n++;
	return n;
}

u32 h265_dma_conf_bin(const struct h265_sps *sps, const struct h265_pps *pps)
{
	u32 v = 0x31501 | 0x30;
	int i;

	(void)sps;
	if (pps->tiles_enabled)
		for (i = 0; i <= pps->num_tile_columns; i++)
			if (pps->col_width[i] < 6)
				v |= 0x0c;
	return v;
}

/* tile boundaries in 16-sample units: x[32], y[64] */
static void tile_bounds(const struct h265_sps *sps, const struct h265_pps *pps, u32 *x, u32 *y)
{
	u32 col_bd[24], row_bd[24], ctb = 1u << sps->log2_ctb;
	int i, nc = pps->tiles_enabled ? pps->num_tile_columns + 1 : 1;
	int nr = pps->tiles_enabled ? pps->num_tile_rows + 1 : 1;

	col_bd[0] = row_bd[0] = 0;
	for (i = 0; i < 23; i++) {
		col_bd[i + 1] = i < nc ? col_bd[i] + pps->col_width[i] : sps->ctb_w;
		row_bd[i + 1] = i < nr ? row_bd[i] + pps->row_height[i] : sps->ctb_h;
	}
	if (!pps->tiles_enabled) {
		col_bd[1] = sps->ctb_w;
		row_bd[1] = sps->ctb_h;
	}
	for (i = 0; i < 32; i++)
		x[i] = (col_bd[i + 1 < 20 ? i + 1 : 20] * ctb) >> 4;
	for (i = 0; i < 64; i++)
		y[i] = (row_bd[i + 1 < 22 ? i + 1 : 22] * ctb) >> 4;
}

void h265_build_image(u32 img[H265_IMG_WORDS], const struct h265_pic_cfg *c, int bin)
{
	const struct h265_sps *s = c->sps;
	const struct h265_pps *p = c->pps;
	const struct h265_slice *sh = c->sh;
	const struct h265_st_rps *rps = &sh->st_rps;
	u32 x[32], y[64], pic_ctbs = s->ctb_w * s->ctb_h;
	int i;

	memset(img, 0, H265_IMG_WORDS * 4);
	W(0x004) = (s->width & 0xffff) | (s->height & 0xffff) << 16;
	W(0x008) = 1 | (u32)s->pcm << 3 | (u32)(s->log2_max_poc_lsb & 0xf) << 4 |
		   (u32)p->lists_modification_present << 8 |
		   (u32)(s->pcm_bit_depth_luma & 0xf) << 12 | (u32)(s->pcm_bit_depth_chroma & 0xf) << 16;
	W(0x00c) = (s->log2_min_cb & 7) | (u32)((s->log2_ctb - 3) & 7) << 4 |
		   (u32)(s->log2_min_tb & 7) << 8 |
		   (u32)((s->log2_min_tb + s->log2_diff_max_min_tb) & 7) << 12 |
		   (u32)(s->log2_min_pcm_cb & 7) << 16 |
		   (u32)((s->log2_min_pcm_cb + s->log2_diff_max_min_pcm_cb) & 7) << 20 |
		   (u32)(s->max_th_depth_inter & 7) << 24 | (u32)(s->max_th_depth_intra & 7) << 28 |
		   (u32)s->scaling_list_enabled << 31;
	W(0x010) = s->amp | (u32)s->sao << 1 | (u32)s->pcm_loop_filter_disabled << 2 |
		   (u32)s->long_term_refs_present << 3 | (u32)s->temporal_mvp << 4 |
		   (u32)p->sign_data_hiding << 5 | (u32)p->cabac_init_present << 6 |
		   (u32)p->constrained_intra_pred << 7 | (u32)(p->num_ref_idx_l0_default & 0xf) << 8 |
		   (u32)(p->num_ref_idx_l1_default & 0xf) << 12 | (u32)(s->num_st_rps & 0x7f) << 16 |
		   (u32)(s->num_lt_sps & 0x3f) << 24 | 1u << 30;
	W(0x014) = ((u32)p->init_qp & 0x3f) | (u32)p->transform_skip << 6 |
		   (u32)p->cu_qp_delta_enabled << 7 | (u32)(p->diff_cu_qp_delta_depth & 7) << 8 |
		   (u32)p->slice_chroma_qp_offsets_present << 11 |
		   ((u32)p->cb_qp_offset & 0x1f) << 12 | ((u32)p->cr_qp_offset & 0x1f) << 20 |
		   (((u32)p->init_qp >> 6) & 1) << 25;
	W(0x018) = p->weighted_pred | (u32)p->weighted_bipred << 1 |
		   (u32)p->output_flag_present << 2 | (u32)p->transquant_bypass << 3 |
		   (u32)p->dependent_slice_segments << 4 | (u32)p->entropy_coding_sync << 5 |
		   (u32)p->slice_header_extension_present << 6 | (u32)p->tiles_enabled << 7 |
		   (u32)(p->num_tile_columns & 0x1f) << 8 | (u32)(p->num_tile_rows & 0x3f) << 16;
	tile_bounds(s, p, x, y);
	for (i = 0; i < 32; i++) {
		W(0x01c + 4 * (i / 3)) |= (x[i] & 0x1ff) << (9 * (i % 3));
		if (!bin)
			W(0x01c + 4 * (i / 3)) |= ((x[i] >> 9) & 1) << (27 + i % 3);
		else
			W(0x208) |= ((x[i] >> 9) & 1) << i;
	}
	for (i = 0; i < 64; i++) {
		W(0x048 + 4 * (i / 4)) |= (y[i] & 0xff) << (8 * (i % 4));
		if (!bin) {
			W(0x128 + 4 * (i / 32)) |= ((y[i] >> 8) & 1) << (i % 32);
			W(0x140 + 4 * (i / 32)) |= ((y[i] >> 9) & 1) << (i % 32);
		} else {
			W(0x1fc + 4 * (i / 32)) |= ((y[i] >> 8) & 1) << (i % 32);
			W(0x20c + 4 * (i / 32)) |= ((y[i] >> 9) & 1) << (i % 32);
		}
	}
	W(0x088) = p->loop_filter_across_tiles | (u32)p->loop_filter_across_slices << 1 |
		   (u32)p->deblocking_control_present << 2 | (u32)p->deblocking_override_enabled << 3 |
		   (u32)p->pps_deblocking_disabled << 4 | (u32)(p->log2_parallel_merge_level & 7) << 5 |
		   ((u32)p->beta_offset_div2 & 0xf) << 8 | ((u32)p->tc_offset_div2 & 0xf) << 12;
	W(0x090) = 1;
	W(0x098) = c->rpic_pa;
	W(0x09c) = c->rlist_pa;
	W(0x0d0) = (pic_ctbs > 1 ? log2_ceil(pic_ctbs) : 0) | (u32)(rps->num_negative & 0x1f) << 5 |
		   (u32)(rps->num_positive & 0x1f) << 10 |
		   (u32)((rps->inter_rps_pred && !sh->st_rps_sps) ? rps->ref_num_delta_pocs : 0) << 15 |
		   (u32)(sh->num_lt_sps & 0x3f) << 20 | (u32)(sh->num_lt & 0x3f) << 26;
	W(0x0d4) = sh->num_pic_total_curr ? log2_ceil(sh->num_pic_total_curr) : 0;
	W(0x0dc) = 0x41;
	W(0x0f4) = pic_ctbs - 1;
	W(0x0f8) = 0x77f;
	W(0x0fc) = ((u32)p->cb_qp_offset & 0x1f) | ((u32)p->cr_qp_offset & 0x1f) << 5 |
		   (u32)s->strong_intra_smoothing << 10 | (u32)(p->num_extra_slice_header_bits & 7) << 11;
	W(0x114) = 0xfffff001;
	W(0x120) = c->out_fmt;
	if (!bin) {
		W(0x08c) = c->wd_load;
		W(0x094) = c->bs_table_pa;
		W(0x0cc) = c->ad_dma_conf;
		W(0x0d8) = c->bin_pa;
		W(0x0e0) = c->bin_size;
		W(0x0ec) = c->au_size;
		W(0x104) = c->cmd_pa;
	} else {
		W(0x08c) = (u32)c->poc;
		W(0x094) = c->cmd_pa;
		W(0x0a4) = c->mv;
		W(0x0b8) = c->y;
		W(0x0bc) = c->uv;
		W(0x0c0) = (c->stride & 0xffff) | c->stride << 16;
		W(0x0c4) = c->scaling_pa;
		W(0x0cc) = h265_dma_conf_bin(s, p);
		W(0x0d8) = c->bin_pa;
		W(0x0e0) = c->wd_load;
		if (c->best >= 0 && c->best < c->n_refs) {
			W(0x104) = c->refs[c->best].y;
			W(0x108) = c->refs[c->best].uv;
			W(0x10c) = ((u32)c->refs[c->best].poc & 0xffff) | (u32)(c->best & 0xf) << 16;
		}
		W(0x130) = 0x19000;
		W(0x134) = 0x1b800;
		W(0x138) = 0xffff;
		W(0x150) = c->mcinfo_pa;
		W(0x1d0) = c->sub_word;
		W(0x1d4) = c->sub_y;
		W(0x1d8) = c->sub_uv;
		W(0x1dc) = (c->sub_stride & 0xffff) | c->sub_stride << 16;
	}
}

u32 h265_build_rpic(u8 *rpic, u8 *mcinfo, u32 *rlist, const struct h265_pic_cfg *c)
{
	u32 *r = (u32 *)rpic, *m = (u32 *)mcinfo;
	int i, n = c->n_temp;
	u32 l0[16], l1[16], a, b, cc, d, e;
	int k;

	/* every entry the current picture, then the references from 0 */
	for (i = 0; i < 16; i++) {
		r[4 * i + 0] = (u32)c->poc & 0xffff;
		r[4 * i + 1] = c->mv;
		r[4 * i + 2] = c->y;
		r[4 * i + 3] = c->uv;
	}
	memset(mcinfo, 0, H265_MCINFO_SIZE);
	for (i = 0; i < c->n_refs && i < 16; i++) {
		r[4 * i + 0] = (u32)c->refs[i].poc & 0xffff;
		r[4 * i + 1] = c->refs[i].mv;
		r[4 * i + 2] = c->refs[i].y;
		r[4 * i + 3] = c->refs[i].uv;
		m[4 * i] = (c->refs[i].stride & 0xffff) | c->refs[i].stride << 16;
	}
	/* the initial lists, NumPicTotalCurr entries repeated over 16 slots */
	memset(rlist, 0, H265_RLIST_SIZE);
	for (i = 0; i < 16; i++) {
		l0[i] = l1[i] = 0;
		if (!n)
			continue;
		l0[i] = (u32)c->temp0[i % n] & 0xf;
		l1[i] = c->temp1 ? (u32)c->temp1[i % n] & 0xf : l0[i];
		rlist[i / 8] |= l0[i] << (4 * (i % 8));
		rlist[2 + i / 8] |= l1[i] << (4 * (i % 8));
		if (c->refs[l0[i]].long_term)
			rlist[4] |= 1u << i;
		if (c->refs[l1[i]].long_term)
			rlist[4] |= 1u << (16 + i);
		if (c->refs[l0[i]].poc <= c->poc)
			rlist[5] |= 1u << i;
		if (c->refs[l1[i]].poc <= c->poc)
			rlist[5] |= 1u << (16 + i);
	}
	if (!n)
		return 0;
	/* MC cache hints (docs/h26xdec.md) */
	a = l0[0];
	b = l0[15];
	for (k = 1; k < 16; k++)
		if (l0[k] != a) {
			b = l0[k];
			break;
		}
	cc = a;
	for (k = k + 1; k < 16; k++) {
		if (cc != a && cc != b)
			break;
		cc = l0[k];
	}
	d = b;
	for (k = 1; k < 16 && d == a; k++)
		d = l1[k];
	e = l1[0];
	for (; k < 16; k++) {
		if (e != a && e != d)
			break;
		e = l1[k];
	}
	return a | d << 4 | a << 8 | b << 12 | (u32)((c->sps->log2_ctb - 4) & 3) << 16 |
	       e << 20 | cc << 24;
}

void h265_build_bs_table(u32 *tbl, u32 slice_pa, u32 size, u32 pa2, u32 len2)
{
	u32 n = 0, k;

	memset(tbl, 0, H265_BS_TABLE_SIZE);
	if (!len2) {
		/* the vendor's form: 512 KiB entries from the first slice */
		n = (size + H265_BS_CHUNK - 1) / H265_BS_CHUNK;
		if (n > 63)
			n = 63;
		for (k = 0; k < n; k++) {
			tbl[1 + 2 * k] = slice_pa + k * H265_BS_CHUNK;
			tbl[2 + 2 * k] = H265_BS_CHUNK;
		}
	} else {
		/* a wrapped ring buffer: the two pieces with their lengths (unverified) */
		tbl[1] = slice_pa;
		tbl[2] = size;
		tbl[3] = pa2;
		tbl[4] = len2;
		n = 2;
	}
	tbl[0] = n;
}

void h265_build_scaling(u8 *tbl, const struct h265_sps *sps, const struct h265_pps *pps)
{
	const u8 (*sl)[6][64] = pps->scaling_list_data_present ? pps->sl : sps->sl;
	const u8 (*dc)[6] = pps->scaling_list_data_present ? pps->sl_dc : sps->sl_dc;
	int m;

	memset(tbl, 0, H265_SCALING_SIZE);
	for (m = 0; m < 6; m++) {
		memcpy(tbl + 16 * m, sl[0][m], 16);
		memcpy(tbl + 96 + 64 * m, sl[1][m], 64);
		memcpy(tbl + 480 + 64 * m, sl[2][m], 64);
		tbl[992 + m] = dc[2][m];
	}
	memcpy(tbl + 864, sl[3][0], 64);
	memcpy(tbl + 928, sl[3][3], 64);
	tbl[998] = dc[3][0];
	tbl[999] = dc[3][3];
}

/* the words each stage's part of the list writes, [first, last] */
static const u16 ad_words[][2] = {
	{ 0x004, 0x094 }, { 0x0cc, 0x0e0 }, { 0x0ec, 0x0ec }, { 0x0f4, 0x0fc },
	{ 0x104, 0x108 }, { 0x114, 0x114 }, { 0x120, 0x12c }, { 0x13c, 0x144 },
};
static const u16 bin_words[][2] = {
	{ 0x004, 0x0c4 }, { 0x0cc, 0x0d4 }, { 0x0dc, 0x0e0 }, { 0x0ec, 0x0ec },
	{ 0x0f0, 0x0fc }, { 0x104, 0x114 }, { 0x120, 0x120 }, { 0x130, 0x13c },
	{ 0x150, 0x150 }, { 0x1d0, 0x1e0 }, { 0x1fc, 0x200 }, { 0x208, 0x210 },
};

#if !H26XD_CHIP_OWN_LL
int h265d_sub_layout(u32 ratio, u32 w, u32 h, u32 ctb, u32 *word, u32 *out_fmt,
		     u32 *stride, u32 *lines)
{
	u32 code, aw = (w + ctb - 1) & ~(ctb - 1), ah = (h + ctb - 1) & ~(ctb - 1), sw, shh;

	switch (ratio) {
	case 4: code = 0; sw = aw / 4; shh = ah / 4; break;
	case 2: code = 1; sw = aw / 2; shh = ah / 2; break;
	case 32: code = 2; sw = aw * 5 / 8; shh = ah * 5 / 8; break;
	case 64: code = 3; sw = aw * 3 / 4; shh = ah * 3 / 4; break;
	default: return 0;
	}
	*stride = (sw + 15) & ~15u;
	*lines = (shh + 1) & ~1u;
	*out_fmt = 1u << 31 | code << 29;
	*word = 1 | code << 8 | code << 12;	/* width, height: as H264D_SUB_CTRL_WORD */
	return 1;
}

void h265_build_ll(struct h26xd_ll *ll, const struct h265_pic_cfg *c, u32 cache_word, u8 slot)
{
	u32 img[H265_IMG_WORDS];
	unsigned int i;
	u32 off;

	h26xd_ll_write(ll, H26XD_CORE_CTRL, 0x300000);
	h26xd_ll_write(ll, H265_AD_BASE, H265_STS_MASK);
	h265_build_image(img, c, 0);
	for (i = 0; i < sizeof(ad_words) / sizeof(ad_words[0]); i++)
		for (off = ad_words[i][0]; off <= ad_words[i][1]; off += 4)
			h26xd_ll_write(ll, H265_AD_BASE + off, W(off));
	h26xd_ll_write(ll, H265_AD_BASE, 0xe);
	h26xd_ll_link_next(ll);
	h26xd_ll_special(ll, H26XD_LL_OP_SPECIAL_READ, H265_AD_BIN_LEN, slot);
	h265_build_image(img, c, 1);
	for (i = 0; i < sizeof(bin_words) / sizeof(bin_words[0]); i++)
		for (off = bin_words[i][0]; off <= bin_words[i][1]; off += 4) {
			if (off == 0x0ec)
				h26xd_ll_special(ll, H26XD_LL_OP_SPECIAL_WRITE, H265_BIN_BASE + off, slot);
			else
				h26xd_ll_write(ll, H265_BIN_BASE + off, W(off));
		}
	h26xd_ll_write(ll, 0x0020, cache_word);
	h26xd_ll_write(ll, 0x001c, cache_word);
	h26xd_ll_write(ll, 0x0010, 0x3302f);
	h26xd_ll_write(ll, 0x0014, 0x3302f);
	h26xd_ll_write(ll, 0x0018, 0x3302f);
	h26xd_ll_write(ll, 0x0008, 0x01010101);
	h26xd_ll_write(ll, 0x000c, 0x01010101);
	h26xd_ll_write(ll, H265_BIN_BASE, 6);
	h26xd_ll_end(ll);
}
#endif
