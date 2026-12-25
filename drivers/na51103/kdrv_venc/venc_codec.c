// SPDX-License-Identifier: GPL-2.0
/*
 * Channel logic of the NA51103 H.26x encoder: sequence set-up, memory
 * layout, picture order, headers, BSDMA list, register image, link list
 * and report.  The register fields and the values put in them are those
 * the vendor driver (kdrv_venc.ko) programs, as worked out and written
 * down in docs/h26x-enc.md; the picture order (temporal layers, the
 * long-term reference) is ported from the Novatek NS02501 (NT98533) HDAL
 * SDK's GPL nvt_vdocdc code (h264/src/h264enc_int.c, h264enc_api.c,
 * h265/src/h265enc_int.c, h265enc_api.c), with NA51103's differences;
 * the headers, see venc_hdr.c.
 */
#include "venc_codec.h"

#define ALIGN_UP(x, a)	(((x) + (a) - 1) / (a) * (a))

void venc_setf(u32 *img, u32 off, u32 val, u32 shift, u32 width)
{
	u32 mask = width >= 32 ? 0xffffffffu : (1u << width) - 1;
	u32 *r = venc_img_reg(img, off);

	*r = (*r & ~(mask << shift)) | ((val & mask) << shift);
}

/* ---- memory ---- */

static u32 take(u32 *pos, u32 size)
{
	u32 at = *pos;

	*pos += ALIGN_UP(size, 64);
	return at;
}

/*
 * nfb frame buffers, each with its side info and co-located MVs, as
 * h264/h265Enc_initEncoder lay them out per reference (H.264 codes with
 * one co-located MV buffer, the first's); then the channel's buffers.
 */
void venc_layout(struct venc_layout *l, u32 codec, u32 width, u32 height, u32 nfb)
{
	u32 w = ALIGN_UP(width, 16), h16 = ALIGN_UP(height, 16) / 16;
	u32 h64 = ALIGN_UP(height, 64) / 64, w64 = ALIGN_UP(w, 64) / 64;
	u32 rows = codec == VENC_CODEC_H265 ? h64 * 64 : h16 * 16;
	u32 side, colmv, rrc, pos = 0, i, y, c, sd, mv;

	memset(l, 0, sizeof(*l));
	if (nfb < 1)
		nfb = 1;
	if (nfb > VENC_FB_MAX)
		nfb = VENC_FB_MAX;
	l->nfb = nfb;
	l->rec_lofs = ALIGN_UP(w, 64);
	if (codec == VENC_CODEC_H264) {
		side = h16 * ALIGN_UP(4 * w64, 8);
		colmv = h16 * w64 * 64;
		rrc = 16 * ALIGN_UP(h16, 4);
	} else {
		side = ALIGN_UP(8 * w64, 32) * h64;
		colmv = w64 * h64 * 256;
		rrc = 64 * ALIGN_UP(h64, 4);
	}
	/* one block */
	y = take(&pos, l->rec_lofs * rows);
	c = take(&pos, l->rec_lofs * rows / 2);
	sd = take(&pos, side);
	mv = take(&pos, colmv);
	l->fb_size = pos;
	l->fb_stride = ALIGN_UP(pos, 256);
	for (i = 0; i < nfb; i++) {
		l->rec_y[i] = i * l->fb_stride + y;
		l->rec_c[i] = i * l->fb_stride + c;
		l->side[i] = i * l->fb_stride + sd;
		l->colmv[i] = i * l->fb_stride + mv;
	}
	l->ext_off = pos = nfb * l->fb_stride;
	l->aux = codec == VENC_CODEC_H265 ? take(&pos, w64 * h64 * 256) : 0;
	for (i = 0; i < VENC_RRC_LEVELS; i++) {
		l->rrc[i][0] = take(&pos, rrc);
		l->rrc[i][1] = take(&pos, rrc);
	}
	l->ext_size = pos - l->ext_off;
	l->total = pos;
}

#ifdef VENC_REF_SIZE_NA51068
/*
 * NA51068's h26xenc.ko: h264Enc_queryPaMemSize(w, h) and
 * h265Enc_queryPaMemSize(w, h, tile_mode) (tiles only with a tile mode,
 * which neither the query nor this driver use).
 */
static u32 vendor_h264(u32 w, u32 h)
{
	u32 c64 = (w + 63) >> 6;

	return ((h + 15) >> 4) * (ALIGN_UP(c64 * 4, 32) + c64 * 64) +
	       ALIGN_UP(w, 64) * ALIGN_UP(h, 16) * 3 / 2 + 0x80;
}

static u32 vendor_h265(u32 w, u32 h)
{
	u32 rows = (h + 63) >> 6, cols = (w + 63) >> 6;

	return ALIGN_UP(w, 64) * ALIGN_UP(h, 64) * 3 / 2 + rows * cols * 256 +
	       0x80 + rows * ALIGN_UP(cols * 8, 32);
}

u32 venc_ref_size(u32 codec, u32 width, u32 height)
{
	/* h26xenc_start_job: the channel's width and height */
	return codec == VENC_CODEC_H264 ? vendor_h264(width, height) :
	       vendor_h265(width, height);
}

u32 venc_vendor_mem_size(u32 width, u32 height, u32 tile)
{
	u32 a = vendor_h264(width, height), b = vendor_h265(width, height);

	(void)tile;			/* h26xenc_get_mem_size passes 0 */
	return a > b ? a : b;
}
#else
/*
 * NA51103's kdrv_venc.ko: h264Enc_getPaMemSize(full, lofs, w, h) and
 * h265Enc_getPaMemSize, behind h264/h265Enc_queryPaMemSize (which align
 * the line offset to 16 / 64 and add 64).  "full" (start_job: always;
 * VDOENC_GET_MEM_SIZE: H.265 only) adds the side info and takes the line
 * offset against the height, else against the width; H.265 pictures over
 * 2176 wide without a tile mode are two tile columns (set_tile_config,
 * tile_extra_method 0), which add a column buffer each.
 */
static u32 vendor_h264(u32 full, u32 lofs, u32 w, u32 h)
{
	u32 mbr = (h + 15) >> 4, c64 = (w + 63) >> 6;
	u32 l = ALIGN_UP(ALIGN_UP(lofs, 16), 4), frame, side = 0;

	if (full) {
		if (l < h)
			l = h;
		frame = l * ALIGN_UP(w, 64);
		side = mbr * ALIGN_UP(c64 * 4, 8);
	} else {
		if (l < w)
			l = w;
		frame = l * ALIGN_UP(h, 16);
	}
	return ((mbr * c64 * 64 + 0x11f + side + frame * 3 / 2) & ~31u) + 64;
}

static u32 vendor_h265(u32 full, u32 lofs, u32 w, u32 h, u32 tile)
{
	u32 rows = (h + 63) >> 6, cols = (w + 63) >> 6;
	u32 l = ALIGN_UP(ALIGN_UP(lofs, 64), 4), frame, side = 0, extra = 0;
	u32 tiles = !tile && w > 0x880, tw[2], k;

	if (tiles) {
		tw[0] = ((w >> 1) + 0x7f) & 0xff80;
		tw[1] = (w - tw[0]) & 0xffff;
		extra = ALIGN_UP((h >> 6), 64) * 0xa0 +
			((h + 63) * 0x80 & ~0x1fffu) * 3 / 2;
	}
	if (full) {
		if (l < h)
			l = h;
		frame = l * ALIGN_UP(w, 64);
		if (!tiles)
			side = rows * ALIGN_UP(cols * 8, 32);
		else
			for (k = 0; k < 2; k++)
				side += rows * ALIGN_UP(((tw[k] + 63) >> 6) * 8, 32) * 2;
	} else {
		if (l < w)
			l = w;
		frame = l * ALIGN_UP(h, 64);
	}
	return ((rows * cols * 256 + 0x11f + extra + side + frame * 3 / 2) & ~31u) + 64;
}

u32 venc_ref_size(u32 codec, u32 width, u32 height)
{
	/* h26xenc_start_job: (1, height, width, height) */
	return codec == VENC_CODEC_H264 ? vendor_h264(1, height, width, height) :
	       vendor_h265(1, height, width, height, 0);
}

u32 venc_vendor_mem_size(u32 width, u32 height, u32 tile)
{
	u32 a = vendor_h264(0, width, width, height);
	u32 b = vendor_h265(1, width, width, height, tile);

	return a > b ? a : b;
}
#endif

u32 venc_mem_size(u32 width, u32 height, u32 svc, u32 ltr, u32 tile)
{
	u32 n = venc_fb_count(svc > 2 ? 0 : svc, ltr), m, k;
	struct venc_layout l;

	m = n * venc_vendor_mem_size(width, height, tile);
	for (k = 0; k < 4; k++) {
		venc_layout(&l, k & 1 ? VENC_CODEC_H265 : VENC_CODEC_H264,
			    k & 2 ? height : width, k & 2 ? width : height, n);
		if (n * l.fb_stride > m)
			m = n * l.fb_stride;
	}
	return m;
}

/* ---- the reference pool's choices ---- */

int venc_pool_pick(const struct venc_pool_ent *e, int n, u32 need)
{
	int i, best = -1;

	for (i = 0; i < n; i++)
		if (e[i].size && e[i].size >= need && !e[i].owner &&
		    (best < 0 || e[i].size < e[best].size))
			best = i;
	return best;
}

int venc_pool_victims(const struct venc_pool_ent *e, int n, u32 need, u8 self,
		      u8 *users, int max)
{
	u32 waste[256], w;
	int i, k, m = 0;
	u8 u;

	if (max > 256)
		max = 256;
	for (i = 0; i < n; i++) {
		/* only for a larger need: equals would take turns at a buffer */
		if (!e[i].owner || e[i].owner == self || e[i].size < need ||
		    e[i].need >= need)
			continue;
		w = e[i].size - e[i].need;
		for (k = 0; k < m && users[k] != e[i].owner; k++)
			;
		if (k < m) {			/* that user again: its largest waste counts */
			if (w > waste[k])
				waste[k] = w;
			continue;
		}
		if (m == max)
			continue;
		users[m] = e[i].owner;
		waste[m++] = w;
	}
	/*
	 * The one wasting most first: a TMNR buffer in a main stream's frame
	 * buffer slot goes before a main stream's frame buffer, which only
	 * has the pool's margin over its need (two mains would take each
	 * other's slots in turn).
	 */
	for (i = 1; i < m; i++)
		for (k = i; k > 0 && waste[k] > waste[k - 1]; k--) {
			w = waste[k];
			u = users[k];
			waste[k] = waste[k - 1];
			users[k] = users[k - 1];
			waste[k - 1] = w;
			users[k - 1] = u;
		}
	return m;
}

/* ---- set-up ---- */

static u32 log2_ceil(u32 v)
{
	u32 n = 0;

	while ((1u << n) < v && n < 31)
		n++;
	return n;
}

static u32 clampu(u32 v, u32 lo, u32 hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

/*
 * H.265 temporal layers, RPS and long-term set-up (h265Enc_initCfg, its
 * init_tid): the "layers" count is the vendor's: 1 without SVC and
 * long-term reference, else svc + 2 + long-term.
 */
static void h265_layers(struct venc_ctx *c)
{
	struct venc_seq *s = &c->seq;
	struct venc_order *o = &c->ord;
	u32 svc = c->cfg.svc, ltr = c->cfg.ltr_interval, i, k;

	if (!svc && !ltr) {
		o->layers = 1;
	} else {
		o->layers = svc + 2 + (ltr != 0);
		o->en4x = svc > 1;
		o->en2x = svc != 0;
		o->enlt = ltr != 0;
	}
	o->tid1x = 4;
	o->tid2x = 3;
	o->tid4x = 2;
	o->tidlt = 1;
	if (!o->enlt) {
		o->tidlt = 0;
		o->tid4x--;
		o->tid2x--;
		o->tid1x--;
	}
	if (!o->en4x) {
		o->tid4x = 0;
		o->tid2x--;
		o->tid1x--;
	}
	if (!o->en2x) {
		o->tid2x = 0;
		o->tid1x--;
	}
	if (o->layers == 1)
		o->tid1x = 0;
	if (svc == 0)
		o->tid2x = o->tid4x = -1;
	else if (svc == 1)
		o->tid4x = -1;

	s->num_st_rps = svc == 1 ? 2 : svc == 2 ? 4 : 1;
	s->num_ref_frames = svc == 2 ? 3 : 2;
	if (o->enlt) {
		s->num_st_rps++;
		s->num_ref_frames++;
		s->lt_present = 1;
	}
	s->max_sub_layers_minus1 = c->cfg.multi_layer ? o->layers - 1 : 0;
	s->tid_nesting = c->cfg.multi_layer ? o->layers == 1 : 1;
	for (i = 0; i < s->num_st_rps; i++) {
		if (i == s->num_st_rps - 1 && o->enlt) {
			s->rps_neg[i] = 0;	/* only the long-term picture */
			continue;
		}
		s->rps_neg[i] = i == 2 && o->en4x ? 2 : 1;
		for (k = 0; k < s->rps_neg[i]; k++)
			s->rps_delta[i][k] = i == 0 ? -1 : i == 1 ? -2 :
					     i == 2 ? (k ? -3 : -1) : -4;
	}
	/* the long-term picture is refreshed every ltr (pre_ref) or GOP pictures */
	o->lt_refresh = c->cfg.ltr_pre_ref ? ltr : c->cfg.gop;
	o->poc_lt = -1;
	for (i = 0; i < VENC_FB_IDX; i++)
		o->fb_poc[i] = -1;
}

/* index to frame buffer: ST0, then ST1 (three layers), then the long-term one */
static void fb_map(struct venc_ctx *c)
{
	struct venc_order *o = &c->ord;
	u32 n = 1;

	o->fb[VENC_FB_ST0] = 0;
	o->fb[VENC_FB_NONREF] = 0;
	o->fb[VENC_FB_ST1] = c->cfg.svc == 2 ? n++ : 0;
	o->fb[VENC_FB_LT] = c->cfg.ltr_interval ? n++ : 0;
}

int venc_ctx_init(struct venc_ctx *c, const struct venc_cfg *cfg)
{
	struct venc_seq *s = &c->seq;
	u32 gop2;

	if (cfg->codec != VENC_CODEC_H264 && cfg->codec != VENC_CODEC_H265)
		return -1;
	/* the source: 208x144 at least, width a multiple of 8; the coded width even */
	if (cfg->rotate > 3 || venc_src_width(cfg) < 208 ||
	    venc_src_height(cfg) < 144 || cfg->width > 4096 ||
	    cfg->height > 4096 || (venc_src_width(cfg) & 7) ||
	    (cfg->width & 1) || (cfg->height & 1))
		return -2;
	if (cfg->min_i_qp > cfg->max_i_qp || cfg->max_i_qp > 51 ||
	    cfg->min_p_qp > cfg->max_p_qp || cfg->max_p_qp > 51)
		return -3;
	/* h26x*enc_set_feature turns these off; the driver checks them first */
	if (cfg->svc > 2 || (cfg->ltr_interval && cfg->ltr_interval >= cfg->gop))
		return -5;

	memset(c, 0, sizeof(*c));
	c->cfg = *cfg;
	c->cfg.ltr_pre_ref = cfg->ltr_interval && cfg->ltr_pre_ref;
	/*
	 * H.264 with ltr_pre_ref marks the key picture long-term (MMCO 3) at
	 * POC % interval == 1 << svc; with an interval not above that the
	 * vendor never marks it and its key P slices name a long-term picture
	 * that does not exist.  Not copied: those refer to the IDR instead.
	 */
	if (cfg->codec == VENC_CODEC_H264 && c->cfg.ltr_pre_ref &&
	    cfg->ltr_interval <= (1u << cfg->svc))
		c->cfg.ltr_pre_ref = 0;
	s->codec = cfg->codec;
	s->width = ALIGN_UP(cfg->width, 16);
	s->height = cfg->height;
	s->disp_width = cfg->width;
	s->level_idc = cfg->level_idc ? cfg->level_idc :
		venc_default_level(cfg->codec, cfg->width, cfg->height,
				   cfg->frame_rate);
	if (cfg->codec == VENC_CODEC_H264) {
		s->profile_idc = cfg->profile_idc;
		/* Baseline: CAVLC; 8x8 transform: High only (h264Enc_initCfg) */
		s->cabac = s->profile_idc == 66 ? 0 : !!cfg->cabac;
		s->trans8x8 = s->profile_idc >= 100;
		s->direct8x8 = s->profile_idc != 66;
	} else {
		s->profile_idc = 1;	/* Main */
		s->cabac = 1;
		s->sao_en = !!cfg->sao_en;
		s->sao_luma = s->sao_en && cfg->sao_luma;
		s->sao_chroma = s->sao_en && cfg->sao_chroma;
		if (s->sao_en && !s->sao_luma && !s->sao_chroma)
			s->sao_luma = s->sao_chroma = 1;
		s->tmvp_en = 1;
		s->sis_en = 1;
	}
	s->cb_qp_ofs = cfg->cb_qp_ofs;
	s->cr_qp_ofs = cfg->cr_qp_ofs;
	s->disable_db = cfg->disable_db;
	s->db_alpha = cfg->db_alpha;
	s->db_beta = cfg->db_beta;
	/* h264Enc_initCfg / h265Enc_initCfg: frame_num 4096, POC from the GOP */
	s->log2_max_frm = 12;
	gop2 = cfg->gop ? 2 * cfg->gop - 1 : 4096;
	s->log2_max_poc = clampu(log2_ceil(gop2 + 1), 4, 16);
	/* H.264: one reference, a second for three layers, one for the long-term picture */
	s->num_ref_frames = venc_fb_count(cfg->svc, cfg->ltr_interval);
	if (cfg->codec == VENC_CODEC_H265)
		h265_layers(c);
	fb_map(c);
	s->vui_en = cfg->vui_en;
	s->sar_w = cfg->sar_w;
	s->sar_h = cfg->sar_h;
	s->video_format = cfg->video_format;
	s->full_range = cfg->full_range;
	s->colour_primaries = cfg->colour_primaries;
	s->transfer = cfg->transfer;
	s->matrix = cfg->matrix;
	s->timing_en = cfg->timing_en;
	s->frame_rate = cfg->frame_rate;

	c->cbcr_iv = 1;		/* the vendor's SourceCbCrIv default */
	venc_rowrc_defaults(&c->rrc, cfg->codec);
	venc_aq_defaults(&c->aq);
	c->seq_len = venc_seq_header(s, c->seq_hdr, sizeof(c->seq_hdr),
				     &c->vps_len, &c->sps_len, &c->pps_len);
	if (!c->seq_len)
		return -4;
	venc_layout(&c->lay, cfg->codec, cfg->width, cfg->height,
		    venc_fb_count(cfg->svc, cfg->ltr_interval));
	return 0;
}

/*
 * The vendor takes a picture's line offsets as given (h26xenc_start_job
 * copies them; the wrap functions write them in words).  A compressed
 * (SCE) source -- KDRV_VDOENC_PARAM's src_cmps_en, which the vendor's
 * kflow sets for HDAL's YUV420 SCE buffers -- has lines of about 3/4 of
 * the width (HDAL: 720 for 960 pixels), so the luma line offset is held
 * against a compressed line there, against the width otherwise.
 */
int venc_src_check(const struct venc_cfg *cfg, u32 y_lofs, u32 c_lofs, u32 cmpr)
{
	u32 w = venc_src_width(cfg);

	if ((y_lofs & 3) || (c_lofs & 3))
		return -1;
	if (y_lofs < (cmpr ? venc_sce_line(w) : w))
		return -1;
	return 0;
}

/* ---- picture order ---- */

u32 venc_next_type(const struct venc_ctx *c)
{
	if (c->force_idr || !c->pic_cnt || !c->gop_pos ||
	    (c->cfg.gop && c->gop_pos >= c->cfg.gop))
		return VENC_IDR_SLICE;
	return VENC_P_SLICE;
}

static s32 smod(s32 a, u32 b)
{
	return b ? a % (s32)b : a;
}

/* h264Enc_getSVCLabel / h265Enc_getSVCLabel, as rate control is told */
void venc_rc_hint(const struct venc_ctx *c, u32 type, u32 *ltr_frame, u32 *svc_label)
{
	const struct venc_order *o = &c->ord;
	u32 ltr = c->cfg.ltr_interval;
	s32 poc = c->seq.codec == VENC_CODEC_H264 ? o->poc : o->ipoc;
	s32 rp = smod(poc, ltr);

	/* the POC before an IDR resets it, as the vendor's h26xEnc_getRcQuant */
	*ltr_frame = ltr && rp == 0;
	*svc_label = 0;
	if (type != VENC_P_SLICE)
		return;
	if (c->seq.codec == VENC_CODEC_H264) {
		if (c->cfg.svc == 2)
			*svc_label = !(rp & 3) ? 0 : (rp & 3) == 2 ? 1 : 2;
		else if (c->cfg.svc == 1)
			*svc_label = rp & 1;
	} else if (o->layers == 1) {
		/* H.265 compares the internal layer count (1 without SVC/LTR) */
		*svc_label = rp & 1;
	}
}

/*
 * H.264: nal_ref_idc, the reference list modification and long-term
 * marking (h264Enc_encSliceHeader), then the frame buffers
 * (h264Enc_modifyRefFrm).
 */
static void h264_order(struct venc_ctx *c, u32 type, struct venc_pic *pic)
{
	struct venc_order *o = &c->ord;
	u32 svc = c->cfg.svc, ltr = c->cfg.ltr_interval, pre = c->cfg.ltr_pre_ref;
	s32 rp;

	o->ref_poc = smod(o->poc, ltr);
	if (type == VENC_IDR_SLICE) {
		o->frame_num = 0;
		o->poc = o->ref_poc = 0;
		o->nri = 3;
	} else if (type == VENC_I_SLICE) {
		o->nri = 2;
	} else {
		rp = o->ref_poc;
		if (!svc)
			o->nri = 1;
		else if (rp & 1)
			o->nri = 0;
		else if (rp & 3)
			o->nri = ltr && svc == 1 ? 1 : (svc == 1 ? 3 : 2) - (ltr != 0);
		else
			o->nri = svc == 1 && ltr ? 1 : 3;
		if (ltr && rp == 0)
			o->nri = 2;
	}
	rp = o->ref_poc;

	pic->nal_ref_idc = o->nri;
	pic->frame_num = o->frame_num;
	pic->poc = o->poc;
	pic->idr_pic_id = o->idr_id;
	if (type == VENC_P_SLICE) {
		if (ltr && rp == 0)
			pic->reorder = VENC_REORDER_LT0;
		else if (svc == 2 && !(rp & 3))
			pic->reorder = o->poc == 4 && ltr && !pre ?
				       VENC_REORDER_LT0 : VENC_REORDER_ST2;
	}
	if (type == VENC_IDR_SLICE)
		pic->idr_lt = ltr && !pre;
	else if (ltr && pre && smod(o->poc, ltr) == (1 << svc) && o->nri) {
		pic->mmco3 = 1;
		pic->mmco3_diff = svc == 2;
	}

	/* frame buffers */
	o->ref = o->last_rec_lt ? VENC_FB_LT :
		 o->rec != VENC_FB_NONREF ? o->rec : VENC_FB_ST0;
	o->rec = o->nri ? VENC_FB_ST0 : VENC_FB_NONREF;
	o->label = o->nri ? 0 : svc;
	if (svc == 2) {
		if ((rp & 3) == 3)
			o->ref = VENC_FB_ST1;
		if ((rp & 3) == 2) {
			o->label = 1;
			o->rec = VENC_FB_ST1;
			goto out;
		}
	}
	if (ltr && rp == 0) {
		o->ref = VENC_FB_LT;
		o->rec = pre || !o->poc ? VENC_FB_LT : VENC_FB_ST0;
	}
	if (o->rec == VENC_FB_ST0)
		o->last_rec_lt = 0;
	else if (o->rec == VENC_FB_LT)
		o->last_rec_lt = 1;
out:
	o->kp = type == VENC_P_SLICE && ltr && rp == 0;
}

/* the H.265 co-located MV distance scale (h265Enc_modifyRefFrm) */
static s32 h265_dist(s32 b, s32 d)
{
	s32 tdb, tdd, ix, v;

	if (d == b)
		return 256;
	if (b < 128) {
		tdb = b < -128 ? -128 : b;
		if (d > 127)
			return (tdb * 129 + 32) >> 6;
	} else {
		if (d > 127)
			return 256;
		tdb = 127;
	}
	if (!d)
		return 256;
	tdd = d < -128 ? -128 : d;
	ix = (0x4000 + (tdd / 2 < 0 ? -(tdd / 2) : tdd / 2)) / tdd;
	v = (tdb * ix + 32) >> 6;
	return v < -4096 ? -4096 : v > 4095 ? 4095 : v;
}

/*
 * H.265: temporal id and RPS (h265Enc_preparePicCfg), then the frame
 * buffers, long-term flags and co-located MV scale (h265Enc_modifyRefFrm).
 */
static void h265_order(struct venc_ctx *c, u32 type, struct venc_pic *pic)
{
	struct venc_order *o = &c->ord;
	const struct venc_seq *s = &c->seq;
	u32 ltr = c->cfg.ltr_interval, pre = c->cfg.ltr_pre_ref;
	s32 no_ref = o->enlt ? (s32)s->num_st_rps - 1 : -1;
	u32 lidx = 0, intra = type != VENC_P_SLICE, i;
	s32 t, pre_poc, col_poc, m;
	static const u8 order4[4] = { 0, 1, 0, 3 };	/* 1x 2x 1x 4x */

	if (type == VENC_IDR_SLICE)
		o->ipoc = 0;
	/* temporal id */
	if (o->layers < 3) {
		t = o->nth % o->layers;
	} else if (type == VENC_IDR_SLICE) {
		t = 0;
		o->layer_cnt = 0;
	} else if (s->lt_present && ltr && smod(o->ipoc, ltr) == 0) {
		t = o->tidlt;
		o->layer_cnt = 0;
	} else if (!o->en2x) {
		t = o->tid1x;
	} else {
		lidx = o->layer_cnt % (o->en4x ? 4 : 2);
		t = order4[lidx] == 0 ? o->tid1x : order4[lidx] == 1 ? o->tid2x : o->tid4x;
		o->layer_cnt++;
	}
	o->tid = t;
	/* short-term RPS */
	if (type == VENC_IDR_SLICE) {
		o->rps_idx = 0;
	} else if (t == o->tid1x) {
		if (o->poc_lt >= 0 && o->poc_lt == o->ipoc + s->rps_delta[0][0])
			o->rps_idx = no_ref;
		else if (lidx != 2)
			o->rps_idx = 0;
		else if (!o->enlt)
			o->rps_idx = 2;
		else if (!pre)
			o->rps_idx = o->poc_lt == o->ipoc - 3 ||
				     !((o->ipoc + 1) % (s32)o->lt_refresh) ? 0 : 2;
		else
			o->rps_idx = !((o->ipoc - 3) % (s32)o->lt_refresh) ? 0 : 2;
	} else if (t == o->tid2x) {
		o->rps_idx = o->poc_lt >= 0 && o->poc_lt == o->ipoc + s->rps_delta[1][0] ?
			     no_ref : 1;
	} else if (t == o->tidlt) {
		o->rps_idx = no_ref;
	} else if (t == o->tid4x) {
		o->rps_idx = o->poc_lt >= 0 && o->poc_lt == o->ipoc + s->rps_delta[3][0] ?
			     no_ref : 3;
	} else {
		o->rps_idx = 0;
	}
	/* is the long-term picture used by this one */
	o->used_lt = 0;
	if (no_ref >= 0 && o->rps_idx == (u32)no_ref && type != VENC_IDR_SLICE) {
		if (t == o->tidlt)
			o->used_lt = 1;
		else if (t == o->tid2x)
			o->used_lt = o->poc_lt == o->ipoc - 2;
		else if (t == o->tid1x)
			o->used_lt = o->poc_lt == o->ipoc - 1;
		else if (t == o->tid4x)
			o->used_lt = o->poc_lt == o->ipoc - 4;
	}

	/* frame buffers */
	o->ref = o->last_rec_lt ? VENC_FB_LT :
		 o->rec != VENC_FB_NONREF ? o->rec : VENC_FB_ST0;
	if (o->en2x && o->layers >= 2 && t == o->tid1x) {
		o->rec = VENC_FB_NONREF;
		o->label = o->en2x + o->en4x;
	} else {
		o->rec = VENC_FB_ST0;
		o->label = 0;
	}
	if (o->en4x) {
		m = smod(o->ipoc, ltr) & 3;
		if (m == 2) {
			o->rec = VENC_FB_ST1;
			o->label = 1;
		} else if (m == 3) {
			o->ref = VENC_FB_ST1;
		}
	}
	if (ltr && smod(o->ipoc, ltr) == 0) {
		o->ref = VENC_FB_LT;
		o->rec = pre || !o->ipoc ? VENC_FB_LT : VENC_FB_ST0;
	}
	if (o->rec == VENC_FB_ST0 || o->rec == VENC_FB_LT)
		o->last_rec_lt = o->rec == VENC_FB_LT;

	o->col_ref_lt = o->fb_lt[o->ref];
	o->fb_lt[o->rec] = 0;
	for (i = 0; i < VENC_FB_IDX; i++)
		if (o->used_lt && o->poc_lt != -1 && o->poc_lt == o->fb_poc[i])
			o->fb_lt[o->rec] = 1;
	pre_poc = o->fb_poc[o->ref];
	o->fb_poc[o->rec] = o->ipoc;
	if (type == VENC_IDR_SLICE) {
		for (i = 0; i < VENC_FB_IDX; i++)
			if (i != o->rec)
				o->fb_poc[i] = -1;
		o->fb_colpoc[o->rec] = pre_poc;
		o->fb_intra[o->rec] = 1;
		o->dist = 256;
	} else {
		u32 pre_intra = o->fb_intra[o->ref];

		col_poc = o->fb_colpoc[o->ref];
		o->fb_colpoc[o->rec] = pre_poc;
		o->fb_intra[o->rec] = intra;
		if (intra || pre_intra || o->col_ref_lt || o->fb_lt[o->rec])
			o->dist = 256;
		else
			o->dist = h265_dist(o->ipoc - pre_poc, pre_poc - col_poc);
	}
	o->kp = type == VENC_P_SLICE && ltr && smod(o->ipoc, ltr) == 0;

	pic->poc = (u32)o->ipoc;
	pic->rps_idx = o->rps_idx;
	pic->num_lt = s->lt_present;
	pic->lt_poc = (u32)o->poc_lt;
	pic->lt_used = o->used_lt;
	/* nuh_temporal_id_plus1 (h265Enc_encSliceHeader) */
	if (!s->max_sub_layers_minus1)
		pic->tid_plus1 = 1;
	else if (!o->en4x)
		pic->tid_plus1 = o->en2x && !o->enlt && t == 1 ? 1 : t + 1;
	else
		pic->tid_plus1 = o->enlt || !t ? t + 1 : t;
}

void venc_done(struct venc_ctx *c, u32 type, int ok)
{
	struct venc_order *o = &c->ord;

	if (!ok) {
		/* the reference may be half written: start again */
		c->force_idr = 1;
		return;
	}
	if (c->seq.codec == VENC_CODEC_H264) {
		/* h264Enc_updatePicCfg */
		if (type == VENC_IDR_SLICE)
			o->idr_id = (o->idr_id + 1) % 0xfff;
		if (o->nri)
			o->frame_num = (o->frame_num + 1) & ((1u << c->seq.log2_max_frm) - 1);
		o->poc = (o->poc + 1) & ((1 << c->seq.log2_max_poc) - 1);
	} else {
		/* h265Enc_updateLtPOC, h265Enc_updatePicCnt */
		if (c->seq.lt_present && o->enlt && o->lt_refresh &&
		    !smod(o->ipoc, o->lt_refresh) &&
		    (c->cfg.ltr_pre_ref || type == VENC_IDR_SLICE))
			o->poc_lt = o->ipoc;
		o->ipoc = (s16)(o->ipoc + 1);
		o->nth++;
	}
	c->pic_cnt++;
	if (c->tmnr && c->tmnr->given)
		c->tmnr->cnt++;
	if (type == VENC_IDR_SLICE) {
		c->gop_pos = 1;
		c->idr_cnt++;
		c->force_idr = 0;
	} else {
		c->gop_pos++;
	}
}

/* ---- the register image ---- */

/*
 * The tuning registers the vendor driver programs when a channel starts
 * (h26xenc_start_job: h264Enc_setRdoCfg / setFroCfg, h265Enc_InitRdoCfg /
 * setFroCfg, h26xEnc_setVarCfg / setScdCfg), from its parameter defaults
 * (the enc_*_syntax tables behind /proc/kdrv_venc/param), packed as its wrap
 * functions pack them.  Field by field in docs/h26x-enc.md.
 */
struct venc_regval {
	u16 off;
	u32 val;
};

static const struct venc_regval tune_common[] = {
	{ 0x1CC, 0x0ff1f014 }, { 0x1D0, 0x00020000 }, { 0x1D8, 0x00013fff },
};

static const struct venc_regval tune_h264[] = {
	/* FRO: FUNC_CFG bit 7 and 0x0D8..0x110 */
	{ 0x0D8, 0x0060c0fa }, { 0x0DC, 0x002180f3 }, { 0x0E0, 0x000000d2 },
	{ 0x0E4, 0x0000008c }, { 0x0E8, 0x0021c0ff }, { 0x0EC, 0x002180f3 },
	{ 0x0F0, 0x000000ff }, { 0x0F4, 0x000000d2 }, { 0x0F8, 0x0030f0ff },
	{ 0x0FC, 0x0030c050 }, { 0x100, 0x007060f0 }, { 0x104, 0x00000096 },
	{ 0x108, 0x3c55dbee }, { 0x10C, 0x5555dbe3 }, { 0x110, 0x4b553cff },
	/* RDO (the slopes in 0x234 [19:4] go in by picture type) */
	{ 0x234, 0x55500001 }, { 0x238, 0x45080808 }, { 0x23C, 0x00000808 },
	{ 0x240, 0x00080505 },
};

static const struct venc_regval tune_h265[] = {
	/* FRO: FUNC_CFG bit 7 and 0x0D8..0x128 */
	{ 0x0D8, 0x00e060ff }, { 0x0DC, 0x0060c0ff }, { 0x0E0, 0x00e080c0 },
	{ 0x0E4, 0x006100b8 }, { 0x0E8, 0x0060c0ff }, { 0x0EC, 0x002180ff },
	{ 0x0F0, 0x006100a4 }, { 0x0F4, 0x0022009c }, { 0x0F8, 0x00e080a0 },
	{ 0x0FC, 0x00610098 }, { 0x100, 0x00610094 }, { 0x104, 0x0022008e },
	{ 0x108, 0x9ca4ffff }, { 0x10C, 0x848cf0f5 }, { 0x110, 0x72787c84 },
	{ 0x114, 0xff1e30ff }, { 0x118, 0xff0230ff }, { 0x11C, 0x940240b0 },
	{ 0x120, 0xfa0e0cff }, { 0x124, 0x8c1e40a8 }, { 0x128, 0x7e0e109a },
	/* RDO */
	{ 0x1D4, 0x00fc771c }, { 0x234, 0xe73bdef5 }, { 0x238, 0x3ffffffc },
	{ 0x23C, 0x00007fff }, { 0x240, 0x00000000 }, { 0x244, 0x00000000 },
};

static void put_vals(u32 *img, const struct venc_regval *v, u32 n)
{
	u32 i;

	for (i = 0; i < n; i++)
		*venc_img_reg(img, v[i].off) = v[i].val;
}

#define PUT_VALS(img, t)	put_vals(img, t, sizeof(t) / sizeof((t)[0]))

/* H.265 SAO chroma weights (h265Enc_wrapPicCfg): lambda by QP, I then P */
static const u32 h265_lambda[104] = {
	18678, 23533, 29649, 37356, 47065, 59298, 74711, 94130, 118596,
	149422, 188260, 237193, 298844, 376520, 474386, 597688, 753040,
	948771, 1195377, 1506080, 1897542, 2390753, 3012160, 3795084,
	4781507, 6024321, 7590169, 9563013, 12048642, 15180337, 19126026,
	24097283, 30360674, 38252052, 48194566, 60721348, 76504105,
	96389132, 121442697, 153008210, 192778264, 242885393, 306016420,
	385556529, 485770787, 612032840, 771113058, 971541574, 1224065679,
	1542226116, 1943083147, 2448131359u,
	17993, 22670, 28562, 35986, 45339, 57124, 71972, 90679, 114248,
	143943, 181357, 228496, 287887, 362714, 456991, 575773, 725429,
	913983, 1151546, 1450857, 1827966, 2303092, 2901715, 3655931,
	4606185, 5803429, 7311862, 9212369, 11606858, 14623725, 18424739,
	23213716, 29247449, 36849477, 46427432, 58494899, 73698954,
	92854864, 116989798, 147397909, 185709728, 233979596, 294795818,
	371419456, 467959191, 589591636, 742838912, 935918383, 1179183271,
	1485677825, 1871836765, 2358366542u,
};

/* 8192 * 2^(i/3) */
static const u32 h265_qpw[29] = {
	8192, 10321, 13004, 16384, 20643, 26008, 32768, 41285, 52016, 65536,
	82570, 104032, 131072, 165140, 208064, 262144, 330281, 416128,
	524288, 660561, 832255, 1048576, 1321123, 1664511, 2097152, 2642246,
	3329021, 4194304, 5284492,
};

/* H.265 QpC from qPi (Table 8-10) */
static u32 h265_qpc(s32 qpi)
{
	static const u8 t[] = { 29, 30, 31, 32, 33, 33, 34, 34, 35, 35,
				36, 36, 37, 37 };

	if (qpi < 0)
		qpi = 0;
	if (qpi > 57)
		qpi = 57;
	if (qpi < 30)
		return qpi;
	if (qpi >= 43)
		return qpi - 6;
	return t[qpi - 30];
}

static u32 h265_sao_weight(u32 qp, s32 ofs, int intra)
{
	s32 i = (s32)qp + 12 - (s32)h265_qpc((s32)qp + ofs);

	if (i < 0)
		i = 0;
	if (i > 28)
		i = 28;
	return (h265_lambda[(intra ? 0 : 52) + qp] / h265_qpw[i] + 2) >> 2;
}

static void img_seq(const struct venc_ctx *c, u32 *img)
{
	const struct venc_seq *s = &c->seq;
	const struct venc_cfg *cfg = &c->cfg;
	u32 w64 = ALIGN_UP(s->width, 64) / 64;
	u32 range;

	memset(img, 0, VENC_IMG_WORDS * 4);
	*venc_img_reg(img, VENC_INT_EN) = INT_EN_JOB;
	venc_setf(img, VENC_REC_LOFS, c->lay.rec_lofs / 4, 0, 16);
	venc_setf(img, VENC_REC_LOFS, c->lay.rec_lofs / 4, 16, 16);
	venc_setf(img, VENC_FUNC0, 1, 4, 1);
	venc_setf(img, VENC_FUNC0, cfg->fast_search, 5, 1);
	venc_setf(img, VENC_FUNC0, cfg->rotate, 9, 2);	/* rotation */
	venc_setf(img, VENC_FUNC0, cfg->gray, 11, 2);
	venc_setf(img, VENC_FUNC0, cfg->hw_padding, 18, 1);
	venc_setf(img, VENC_SEQ0, s->disp_width, 0, 16);
	venc_setf(img, VENC_SEQ0, s->height, 16, 16);
	venc_setf(img, VENC_SEQ1, s->width, 0, 16);
	venc_setf(img, VENC_SEQ1, ALIGN_UP(s->height, 16), 16, 16);
	venc_setf(img, VENC_QP0, (u32)s->cb_qp_ofs, 8, 6);
	venc_setf(img, VENC_QP0, (u32)s->cr_qp_ofs, 16, 6);
	venc_setf(img, VENC_ROI0, 10, 16, 4);	/* ROI windows */
	venc_setf(img, VENC_RRC0, 1, 0, 1);	/* row rate control statistics */

	if (s->codec == VENC_CODEC_H264) {
		range = s->width <= VENC_H264_WIDE_MAX;
		venc_setf(img, VENC_FUNC0, 1, 0, 1);		/* H.264 */
		venc_setf(img, VENC_FUNC0, VENC_H264_FUNC0_B26, 26, 1);
		venc_setf(img, VENC_FUNC1, range, 22, 2);	/* search range */
		venc_setf(img, VENC_FUNC1, range, 24, 2);
		venc_setf(img, VENC_FUNC1, s->cabac, 28, 1);
		venc_setf(img, VENC_FUNC1, s->trans8x8, 29, 1);
		venc_setf(img, VENC_SIDE_LOFS, w64, 0, 16);
		venc_setf(img, VENC_ILF0, (s->disable_db & 3) != 1, 0, 1);
		venc_setf(img, VENC_ILF0, s->disable_db == 0, 2, 1);
		venc_setf(img, VENC_ILF0, (u32)s->db_beta, 4, 4);
		venc_setf(img, VENC_ILF0, (u32)s->db_alpha, 8, 4);
		venc_setf(img, VENC_AEAD, s->log2_max_frm, 10, 4);
		venc_setf(img, VENC_AEAD, s->log2_max_poc, 28, 4);
		PUT_VALS(img, tune_h264);
	} else {
		range = s->width <= 2176 ? 1 : s->width <= 2560 ? 0 : 2;
		venc_setf(img, VENC_FUNC0, 1, 15, 1);		/* NAL length report */
		venc_setf(img, VENC_FUNC1, s->tmvp_en, 0, 1);
		venc_setf(img, VENC_FUNC1, 1, 1, 1);
		venc_setf(img, VENC_FUNC1, 1, 2, 1);
		venc_setf(img, VENC_FUNC1, 1, 5, 1);
		venc_setf(img, VENC_FUNC1, 6, 16, 3);
		venc_setf(img, VENC_FUNC1, range, 22, 2);
		venc_setf(img, VENC_FUNC1, range, 24, 2);
		venc_setf(img, VENC_SIDE_LOFS, ALIGN_UP(8 * w64, 32) >> 2, 0, 16);
		venc_setf(img, VENC_ILF0, !(s->disable_db & 1), 0, 1);
		venc_setf(img, VENC_ILF0, (s->disable_db >> 1) & 1, 2, 1);
		venc_setf(img, VENC_ILF0, (u32)s->db_beta, 4, 4);
		venc_setf(img, VENC_ILF0, (u32)s->db_alpha, 8, 4);
		venc_setf(img, VENC_ILF0, (s->disable_db >> 2) & 1, 12, 1);
		venc_setf(img, VENC_ILF0, s->sao_en, 16, 1);
		venc_setf(img, VENC_ILF0, s->sao_luma, 17, 1);
		venc_setf(img, VENC_ILF0, s->sao_chroma, 18, 1);
		venc_setf(img, VENC_ILF0, s->sao_en, 20, 1);
		venc_setf(img, VENC_ILF0, s->sao_en, 21, 1);
		venc_setf(img, VENC_ILF0, s->sao_en ? 4 : 0, 24, 4);
		venc_setf(img, VENC_AEAD, 0, 24, 2);		/* QP map unit */
		venc_setf(img, VENC_AEAD, 1, 26, 1);		/* cu_qp_delta */
		venc_setf(img, VENC_GDR0, ALIGN_UP(s->height, 64) / 64, 16, 16);
		venc_setf(img, VENC_SCD, 11, 8, 5);
		PUT_VALS(img, tune_h265);
	}
	PUT_VALS(img, tune_common);
	venc_setf(img, VENC_FUNC0, 1, 7, 1);	/* FRO */
	venc_setf(img, VENC_FUNC0, 1, 12, 1);	/* PSNR statistics */
}

int venc_roi_set(struct venc_ctx *c, u32 idx, u32 enable, u32 x, u32 y,
		 u32 w, u32 h, s32 qp, u32 mode)
{
	struct venc_roi *r;

	if (idx >= VENC_ROI_WINS)
		return -1;
	r = &c->roi[idx];
	memset(r, 0, sizeof(*r));
	if (!enable)
		return 0;
	if (x + w > c->seq.width || y + h > ALIGN_UP(c->seq.height, 16) ||
	    qp < -32 || qp > 51)
		return -1;
	/* h26xenc_start_job: position >> 4, size rounded up */
	r->enable = 1;
	r->x = x >> 4;
	r->y = y >> 4;
	r->x_end = r->x + ((w + 15) >> 4);
	r->y_end = r->y + ((h + 15) >> 4);
	r->qp = qp;
	r->mode = mode;
	return 0;
}

/* h26xEnc_wrapRoiCfg (0x1E0, two words a window from 0x1E4), h26xEnc_wrapUsrQpCfg */
static void img_roi_qpmap(const struct venc_ctx *c, u32 *img)
{
	u32 i, n = 0;

	for (i = 0; i < VENC_ROI_WINS; i++) {
		const struct venc_roi *r = &c->roi[i];
		u32 b = 0x1E4 + 8 * i;

		if (!r->enable)
			continue;
		n++;
		venc_setf(img, b, r->x, 0, 9);
		venc_setf(img, b, r->y, 12, 9);
		venc_setf(img, b, (u32)(s32)r->qp, 24, 6);
		venc_setf(img, b + 4, r->x_end, 0, 9);
		venc_setf(img, b + 4, r->y_end, 12, 9);
		venc_setf(img, b + 4, r->mode, 24, 8);
	}
	venc_setf(img, VENC_ROI0, n != 0, 0, 1);
	if (c->qpmap.enable) {
		venc_setf(img, VENC_FUNC0, 1, 8, 1);
		*venc_img_reg(img, VENC_QPMAP) = c->qpmap.addr;
		venc_setf(img, VENC_QPMAP_LOFS, c->qpmap.lofs >> 2, 0, 16);
	}
}

/* h26xEnc_setGdrCfg: a sweep starts at the next picture */
void venc_gdr_set(struct venc_ctx *c, u32 enable, u32 period, u32 number)
{
	struct venc_gdr *g = &c->gdr;

	g->enable = !!enable;
	g->period = period;
	g->number = number;
	g->start = 0;
	g->next = c->pic_cnt;
}

/*
 * h26xEnc_wrapGdrCfg: from picture `next` on, `number` MB (CTB) rows a
 * picture are coded intra, top to bottom; when the sweep reaches the
 * bottom the next one starts `period` pictures later.  An I picture
 * starts the wait again; its QP becomes the refresh QP.
 */
static void img_gdr(struct venc_ctx *c, u32 *img, u32 intra, u32 qp)
{
	struct venc_gdr *g = &c->gdr;
	u32 unit = c->seq.codec == VENC_CODEC_H264 ? 16 : 64;
	u32 rows = (c->seq.height + unit - 1) / unit, cnt = c->pic_cnt;
	u32 end;

	if (!g->enable)
		return;
	if (intra) {
		g->qp_en = 1;
		g->qp = qp;
		g->start = 0;
		g->next = cnt + g->period;
	}
	if (cnt < g->next)
		return;		/* the fields stay 0 */
	end = g->start + g->number;
	venc_setf(img, VENC_GDR0, 1, 0, 1);
	venc_setf(img, VENC_GDR0, g->qp_en, 1, 1);
	venc_setf(img, VENC_GDR0, g->qp, 2, 6);
	venc_setf(img, VENC_GDR1, g->start, 0, 16);
	venc_setf(img, VENC_GDR1, end, 16, 16);
	if (end < rows) {
		g->start = end;
		if (end)
			return;
	} else {
		g->start = 0;
	}
	g->next += g->period;
}

/* the frame level of a picture: rate control's, else I 0 / P 1 (h26xEnc_getRcQuant) */
static u32 venc_level(const struct venc_ctx *c, u32 type)
{
	if (c->rc_pred_bits && c->rc_level < VENC_RRC_LEVELS)
		return c->rc_level;
	return type == VENC_P_SLICE ? 1 : 0;
}

/*
 * Row RC before VDOENC_SET_ROWRC: off, only the constants of
 * h264/h265Enc_initEncoder (the vendor programs its row RC parameters only
 * once the channel was given them); venc_rowrc_vendor() fills in its
 * parameter defaults (enc_row_rc_syntax) for a SET_ROWRC to start from.
 */
void venc_rowrc_defaults(struct venc_rowrc *r, u32 codec)
{
	memset(r, 0, sizeof(*r));
	r->min_cost_th = codec == VENC_CODEC_H264 ? 9 : 7;
	r->zero_bit = 4;
	r->idx_start = 511;
}

void venc_rowrc_vendor(struct venc_rowrc *r)
{
	r->enable = 1;
	r->pred_wt[0] = 0;
	r->pred_wt[1] = 4;
	r->scale = 4;
	r->qp_range[0] = 2;
	r->qp_range[1] = 4;
	r->qp_step[0] = r->qp_step[1] = 1;
	r->min_qp[0] = r->min_qp[1] = 1;
	r->max_qp[0] = r->max_qp[1] = 51;
	r->nd_range = r->nd_step = 1;
}

/* enc_aq_syntax */
void venc_aq_defaults(struct venc_aq *a)
{
	u32 i;

	memset(a, 0, sizeof(*a));
	a->enable = 1;
	a->mode = 1;
	a->ic2 = 59;
	a->i_str = a->i_str32 = 2;
	a->i_str16 = 1;
	a->p_str = a->p_str32 = 2;
	a->p_str16 = 1;
	a->max_dqp = 8;
	a->min_dqp = -8;
	a->aslog2 = 36;
	a->depth = 2;
	a->plane_x = a->plane_y = 3;
	for (i = 0; i < 15; i++) {
		a->th[i] = -120 + 8 * (s32)i;
		a->th[15 + i] = 7 + 8 * (s32)i;
	}
}

/* h26xEnc_wrapRowRcPicUpdate, h264/h265Enc_updateRowRcCfg */
static void img_rowrc(const struct venc_ctx *c, u32 *img, u32 type, u32 qp,
		      u32 lvl)
{
	const struct venc_rowrc *r = &c->rrc;
	u32 p = type == VENC_P_SLICE, pred = r->enable ? c->rc_pred_bits : 0;
	u32 plan = pred;

	/* H.265 plans with the frame level's bias taken off */
	if (c->seq.codec == VENC_CODEC_H265 && pred)
		plan = (u32)((s32)pred - r->bias[lvl]);
	venc_setf(img, VENC_RRC0, pred && c->pic_cnt > 4, 1, 1);
	venc_setf(img, VENC_RRC0, r->pred_wt[p], 4, 4);
	venc_setf(img, VENC_RRC0, r->scale, 8, 3);
	venc_setf(img, VENC_RRC0, r->qp_range[p], 12, 4);
	venc_setf(img, VENC_RRC0, r->qp_step[p], 16, 4);
	venc_setf(img, VENC_RRC0, r->min_cost_th, 20, 4);
	venc_setf(img, VENC_RRC0, r->zero_bit, 24, 3);
	venc_setf(img, VENC_RRC1, qp, 0, 6);
	venc_setf(img, VENC_RRC1, r->min_qp[p], 8, 6);
	venc_setf(img, VENC_RRC1, r->max_qp[p], 16, 6);
	venc_setf(img, VENC_RRC1, r->idx_start, 22, 9);
	/* planned stop / top / bottom from the target (stop factor 5) */
	*venc_img_reg(img, VENC_RRC1 + 4) = plan * 5 / 800;
	*venc_img_reg(img, VENC_RRC1 + 8) = plan >> 3;
	*venc_img_reg(img, VENC_RRC1 + 12) = plan < 44000000 ?
		(97 * plan + 50) / 800 : plan / 800 * 97;
	*venc_img_reg(img, VENC_RRC1 + 16) = r->coeff[lvl][0];
	*venc_img_reg(img, VENC_RRC_COEFF1) = r->coeff[lvl][1];
	*venc_img_reg(img, VENC_RRC1 + 20) = r->cost[lvl][0];
	*venc_img_reg(img, VENC_RRC1 + 24) = r->cost[lvl][1];
	*venc_img_reg(img, VENC_RRC1 + 28) = r->cost[lvl][2];
	*venc_img_reg(img, VENC_RRC1 + 32) = r->cost[lvl][3];
	venc_setf(img, VENC_RRC1 + 36, r->nd_range, 0, 4);
	venc_setf(img, VENC_RRC1 + 36, r->nd_step, 8, 4);
}

/* h26xEnc_wrapAqCfg, and the strengths of the picture type (wrapPicCfg) */
static void img_aq(const struct venc_ctx *c, u32 *img, u32 intra)
{
	const struct venc_aq *a = &c->aq;
	u32 i;

	venc_setf(img, VENC_AQ0, a->enable, 0, 1);
	venc_setf(img, VENC_AQ0, a->ic2, 4, 8);
	venc_setf(img, VENC_AQ0, (u32)a->max_dqp, 16, 5);
	venc_setf(img, VENC_AQ0, (u32)a->min_dqp, 24, 5);
	venc_setf(img, VENC_AQ1, a->depth, 8, 2);
	venc_setf(img, VENC_AQ1, a->plane_x, 12, 2);
	venc_setf(img, VENC_AQ1, a->plane_y, 16, 2);
	for (i = 0; i < 15; i++) {
		venc_setf(img, VENC_AQ_TH + 4 * i, (u32)a->th[2 * i], 0, 10);
		venc_setf(img, VENC_AQ_TH + 4 * i, (u32)a->th[2 * i + 1], 16, 10);
	}
	venc_setf(img, VENC_AQ_MODE, a->mode, 0, 1);
	if (!a->enable)
		return;
	venc_setf(img, VENC_AQ0, intra ? a->i_str : a->p_str, 12, 4);
	venc_setf(img, VENC_AQ1, a->aslog2, 0, 6);
	if (c->seq.codec == VENC_CODEC_H265) {
		venc_setf(img, VENC_AQ_MODE, intra ? a->i_str32 : a->p_str32, 4, 4);
		venc_setf(img, VENC_AQ_MODE, intra ? a->i_str16 : a->p_str16, 8, 4);
	}
}

/* ---- TMNR ---- */

#ifdef VENC_TMNR_IMPL	/* another chip's TMNR layout (VENC_CHIP_HDR) */
#include VENC_TMNR_IMPL
#else

/* h26xEnc_qureyTmnrFrmSize: the luma plane (ycc: compressed reference) */
static u32 tmnr_frm(u32 codec, u32 w, u32 h, u32 ycc)
{
	if (codec == VENC_CODEC_H264) {
		u32 lofs = ALIGN_UP(w, 128);

		return ALIGN_UP(h, 16) * (ycc ? lofs * 3 / 4 : lofs);
	}
	if (!ycc)
		return ALIGN_UP(h, 64) / 64 * (ALIGN_UP(w, 64) / 64) * 0x1000;
	return ALIGN_UP(h, 64) * (ALIGN_UP(w, 64) * 3 / 4);
}

/* h26xEnc_qureyTmnrMotSize: motion flags, 2 bytes an MB / 32 a CTB */
static u32 tmnr_mot(u32 codec, u32 w, u32 h)
{
	if (codec == VENC_CODEC_H264)
		return ALIGN_UP(ALIGN_UP(h, 16) / 16 * (ALIGN_UP(w, 16) / 16) * 2, 128);
	return ALIGN_UP(ALIGN_UP(h, 64) / 64 * (ALIGN_UP(w, 64) / 64) * 32, 128);
}

u32 venc_tmnr_size(u32 codec, u32 width, u32 height, u32 ycc, u32 gray)
{
	u32 f = tmnr_frm(codec, width, height, ycc);

	return (gray ? f : f + f / 2) + tmnr_mot(codec, width, height);
}

/* h26xEnc_setTmnrInitCfg: motion, then luma, then chroma (none for gray) */
void venc_tmnr_place(struct venc_tmnr *t, u32 codec, u32 width, u32 height,
		     u32 gray, u32 pa)
{
	t->mot = pa;
	t->y = pa + tmnr_mot(codec, width, height);
	t->c = gray ? 0 : t->y + tmnr_frm(codec, width, height, t->ref_cmpr);
}

/* the vendor's parameter defaults (h26xenc_reset_tmnr_param, its tables) */
void venc_tmnr_defaults(struct venc_tmnr *t)
{
	static const u16 y_std[8] = { 54, 65, 54, 43, 37, 32, 32, 32 };
	static const u16 y_coefb[8] = { 66, 77, 77, 77, 77, 77, 77, 77 };
	static const u16 cb_mean[8] = { 74, 74, 74, 74, 73, 72, 72, 72 };
	static const u16 cr_mean[8] = { 41, 41, 41, 41, 40, 40, 40, 40 };
	static const u16 cb_std[8] = { 44, 60, 63, 52, 49, 47, 47, 47 };
	static const u16 cr_std[8] = { 42, 52, 45, 45, 42, 42, 41, 41 };
	static const u8 lut_y_2d[4] = { 11, 41, 68, 96 };
	static const u8 lut_y_3d1[4] = { 11, 33, 55, 77 };
	static const u8 lut_y_3d2[4] = { 40, 14, 7, 3 };
	static const u8 lut_c_2d[4] = { 11, 41, 68, 96 };
	static const u8 lut_c_3d[4] = { 40, 14, 7, 3 };
	static const u8 ycc_q[8] = { 58, 78, 97, 117, 136, 156, 175, 195 };
	static const u8 ycc_t[16] = { 1, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13,
				      14, 15, 16, 19 };
	u32 given = t->given, en = t->enable, mot = t->mot, y = t->y, c = t->c;
	u32 i;

	memset(t, 0, sizeof(*t));
	t->given = given;
	t->enable = en;
	t->mot = mot;
	t->y = y;
	t->c = c;
	t->r1008_1 = 1;
	t->init[0] = t->init[1] = 4;
	t->init[2] = t->init[3] = 16;
	t->cmpr16 = t->cmpr17 = t->ref_cmpr = 1;
	t->err_comp = 1;
	t->luma_dn = t->chroma_dn = 1;
	t->avoid_y = t->avoid_c = 1;
	t->y3d = 8;
	t->y2d = 12;
	t->cw2d = t->cw3d = 1;
	t->blur = 1;
	t->r1000_24 = 80;
	t->y_k1 = t->c_k1 = 5;
	t->y_k2 = t->c_k2 = 8;
	t->y_th2_k1 = 5;
	t->y_th2_k2 = 8;
	t->r1098[0] = t->r1098[1] = 16;
	t->c3d = 8;
	t->c2d = 20;
	for (i = 0; i < 8; i++) {
		t->y_base[i] = 256;
		t->y_std[i] = y_std[i];
		t->y_coefa[i] = 12;
		t->y_coefb[i] = y_coefb[i];
		t->cb_mean[i] = cb_mean[i];
		t->cr_mean[i] = cr_mean[i];
		t->cb_std[i] = cb_std[i];
		t->cr_std[i] = cr_std[i];
	}
	memcpy(t->lut_y_2d, lut_y_2d, 4);
	memcpy(t->lut_y_3d1, lut_y_3d1, 4);
	memcpy(t->lut_y_3d2, lut_y_3d2, 4);
	memcpy(t->lut_c_2d, lut_c_2d, 4);
	memcpy(t->lut_c_3d, lut_c_3d, 4);
	memcpy(t->ycc_q, ycc_q, 8);
	memcpy(t->ycc_t, ycc_t, 16);
	t->dith_y = 2;
	t->dith_cb = t->dith_cr = 1;
}

/* h26xEnc_wrapTmnrCfg, wrapTmnrInitCfg, wrapTmnrFirstFrame, wrapDitherCfg */
static void img_tmnr(const struct venc_ctx *c, u32 *img)
{
	const struct venc_tmnr *t = c->tmnr;
	u32 i, first;

	if (!t || !t->given)
		return;
	first = !t->cnt;
	venc_setf(img, 0x1000, t->luma_dn, 0, 1);
	venc_setf(img, 0x1000, t->chroma_dn, 1, 1);
	venc_setf(img, 0x1000, t->small_vib, 2, 1);
	venc_setf(img, 0x1000, t->cw2d, 3, 1);
	venc_setf(img, 0x1000, t->cw3d, 4, 1);
	venc_setf(img, 0x1000, t->blur, 6, 2);
	venc_setf(img, 0x1000, t->avoid_y, 8, 3);
	venc_setf(img, 0x1000, t->avoid_c, 12, 3);
	venc_setf(img, 0x1000, t->r1000_16, 16, 8);
	venc_setf(img, 0x1000, t->r1000_24, 24, 8);
	venc_setf(img, 0x1004, t->y_k1, 0, 8);
	venc_setf(img, 0x1004, t->y_k2, 8, 8);
	venc_setf(img, 0x1004, t->c_k1, 16, 8);
	venc_setf(img, 0x1004, t->c_k2, 24, 8);
	venc_setf(img, 0x1008, t->enable, 0, 1);
	venc_setf(img, 0x1008, t->r1008_1, 1, 1);
	venc_setf(img, 0x1008, t->r1008_2, 2, 1);
	venc_setf(img, 0x1008, t->r1008_3, 3, 1);
	venc_setf(img, 0x1008, t->r1008_4, 4, 2);
	venc_setf(img, 0x1008, t->r1008_6, 6, 1);
	venc_setf(img, 0x1008, first ? 1 : t->r1008_7, 7, 1);	/* first frame */
	venc_setf(img, 0x1008, t->r1008_8, 8, 1);
	venc_setf(img, 0x1008, t->r1008_9, 9, 1);
	venc_setf(img, 0x1008, t->cmpr16, 16, 1);
	venc_setf(img, 0x1008, t->cmpr17, 17, 1);
	venc_setf(img, 0x1008, t->ref_cmpr, 18, 1);
	venc_setf(img, 0x100C, t->y3d, 0, 8);
	venc_setf(img, 0x100C, t->c3d, 8, 8);
	venc_setf(img, 0x100C, t->y2d, 16, 8);
	venc_setf(img, 0x100C, t->c2d, 24, 8);
	for (i = 0; i < 8; i++) {
		venc_setf(img, 0x1010 + 8 * i, t->y_base[i], 0, 16);
		venc_setf(img, 0x1010 + 8 * i, t->y_std[i], 16, 16);
		venc_setf(img, 0x1014 + 8 * i, t->y_coefa[i], 0, 8);
		venc_setf(img, 0x1014 + 8 * i, t->y_coefb[i], 16, 16);
		venc_setf(img, 0x1050 + 4 * i, t->cb_mean[i], 0, 16);
		venc_setf(img, 0x1050 + 4 * i, t->cb_std[i], 16, 16);
		venc_setf(img, 0x1070 + 4 * i, t->cr_mean[i], 0, 16);
		venc_setf(img, 0x1070 + 4 * i, t->cr_std[i], 16, 16);
	}
	for (i = 0; i < 4; i++) {
		venc_setf(img, 0x1090, t->lut_y_2d[i], 8 * i, 8);
		venc_setf(img, 0x109C, t->lut_y_3d1[i], 8 * i, 8);
		venc_setf(img, 0x10A8, t->lut_y_3d2[i], 8 * i, 8);
		venc_setf(img, 0x10B4, t->lut_c_2d[i], 8 * i, 8);
		venc_setf(img, 0x10C0, t->lut_c_3d[i], 8 * i, 8);
	}
	venc_setf(img, 0x1094, t->y_th2_k1, 0, 8);
	venc_setf(img, 0x1094, t->y_th2_k2, 8, 8);
	venc_setf(img, 0x1098, t->r1098[0], 0, 8);
	venc_setf(img, 0x1098, t->r1098[1], 8, 8);
	venc_setf(img, 0x10CC, t->fcs_en, 0, 1);
	venc_setf(img, 0x10CC, t->fcs_str, 4, 4);
	venc_setf(img, 0x10CC, t->fcs_th, 8, 8);
	/* buffers: the reconstruction is the reference, updated in place */
	*venc_img_reg(img, 0x10D0) = t->y;
	*venc_img_reg(img, 0x10D4) = t->c;
	*venc_img_reg(img, 0x10D8) = t->y;
	*venc_img_reg(img, 0x10DC) = t->c;
	*venc_img_reg(img, 0x10E0) = t->mot;
	*venc_img_reg(img, 0x10E4) = t->mot;
	venc_setf(img, 0x10EC, t->init[2], 0, 8);
	venc_setf(img, 0x10EC, t->init[3], 8, 8);
	venc_setf(img, 0x10EC, t->init[0], 16, 8);
	venc_setf(img, 0x10EC, t->init[1], 24, 8);
	venc_setf(img, 0x10F0, first ? 1 : t->r10f0_14, 14, 1);	/* first frame */
	venc_setf(img, 0x10F0, t->r10f0_15, 15, 2);
	venc_setf(img, 0x10F0, t->err_comp, 17, 1);
	venc_setf(img, 0x10F4, t->ycc_a, 16, 15);
	venc_setf(img, 0x10F8, t->ycc_b, 0, 4);
	if (t->ref_cmpr) {
		venc_setf(img, 0x10F4, t->ycc_d, 4, 1);
		venc_setf(img, 0x10F4, t->ycc_c, 8, 1);
		venc_setf(img, 0x10F4, t->ycc_e, 10, 1);
		for (i = 0; i < 8; i++)
			venc_setf(img, 0x10FC + 4 * (i >> 2), t->ycc_q[i], 8 * (i & 3), 8);
		for (i = 0; i < 16; i++)
			venc_setf(img, 0x1104 + 4 * (i >> 2), t->ycc_t[i], 8 * (i & 3), 5);
	}
	venc_setf(img, 0x1124, t->dith_en, 4, 1);
	venc_setf(img, 0x1124, t->dith_y, 5, 3);
	venc_setf(img, 0x1124, t->dith_cb, 8, 3);
	venc_setf(img, 0x1124, t->dith_cr, 11, 3);
	*venc_img_reg(img, 0x1128) = t->dith_seed[0];
	*venc_img_reg(img, 0x112C) = t->dith_seed[1];
}
#endif	/* VENC_TMNR_IMPL */

u32 venc_fb_addr(const struct venc_ctx *c, u32 k)
{
	if (!c->split)
		return c->work_pa + k * c->lay.fb_stride;
	return k < c->lay.nfb ? c->fb_pa[k] : c->ext_pa;
}

/* a layout offset's address: one allocation, or the blocks apart */
static u32 lay_addr(const struct venc_ctx *c, u32 off)
{
	const struct venc_layout *l = &c->lay;

	if (!c->split)
		return c->work_pa + off;
	if (off >= l->ext_off)
		return c->ext_pa + off - l->ext_off;
	return c->fb_pa[off / l->fb_stride] + off % l->fb_stride;
}

int venc_prepare(struct venc_ctx *c, const struct venc_io *io, u32 type,
		 u32 qp, struct venc_picinfo *pi)
{
	const struct venc_seq *s = &c->seq;
	const struct venc_cfg *cfg = &c->cfg;
	struct venc_pic pic;
	u8 *hdr = io->ctl_va + VENC_CTL_HDR;
	u32 *bsdma = (u32 *)(io->ctl_va + VENC_CTL_BSDMA);
	u32 *img = (u32 *)(io->ctl_va + VENC_CTL_IMG);
	u32 hdr_pa = io->ctl_pa + VENC_CTL_HDR;
	u32 pos = 0, n, bits, intra = type != VENC_P_SLICE;
	u32 unit, cols, rows, srows, nsl, k;
	u32 lvl = venc_level(c, type), cnt = c->pic_cnt;
	u32 qmin = intra ? cfg->min_i_qp : cfg->min_p_qp;
	u32 qmax = intra ? cfg->max_i_qp : cfg->max_p_qp;
	u32 recout, first;

	memset(pi, 0, sizeof(*pi));
	qp = clampu(qp, qmin, qmax);
	pi->type = type;
	pi->qp = qp;

	/* headers */
	if (type == VENC_IDR_SLICE) {
		memcpy(hdr, c->seq_hdr, c->seq_len);
		pos = c->seq_len;
		pi->seq_len = c->seq_len;
		pi->vps_len = c->vps_len;
		pi->sps_len = c->sps_len;
		pi->pps_len = c->pps_len;
	}
	memset(&pic, 0, sizeof(pic));
	pic.type = type;
	pic.qp = qp;
	if (s->codec == VENC_CODEC_H264)
		h264_order(c, type, &pic);
	else
		h265_order(c, type, &pic);
	pi->kp = c->ord.kp;
	pi->svc_label = c->ord.label;
	/* slices of slice_rows MB / CTB rows (h26xEnc_setSliceSplitCfg) */
	unit = s->codec == VENC_CODEC_H264 ? 16 : 64;
	cols = (s->width + unit - 1) / unit;
	rows = (s->height + unit - 1) / unit;
	srows = c->slice_rows && c->slice_rows < rows ? c->slice_rows : rows;
	nsl = (rows + srows - 1) / srows;
	if (nsl > VENC_MAX_SLICES)
		return -1;
	bsdma[0] = s->codec == VENC_CODEC_H264 ? nsl : nsl + 1;
	pi->hdr_len = 0;
	for (k = 0; k < nsl; k++) {
		u32 start = k ? pos : 0;

		pic.first = k * srows * cols;
		n = venc_slice_header(s, &pic, hdr + pos,
				      VENC_CTL_HDR_SIZE - pos - 4, &bits);
		if (!n)
			return -1;
		pos += n;
		/* the first entry takes the parameter sets in front */
		bsdma[1 + 2 * k] = hdr_pa + start;
		bsdma[2 + 2 * k] = pos - start;
		if (s->codec == VENC_CODEC_H264) {
			bsdma[2 + 2 * k] |= bits << 28;
		} else {
			pi->hdr_len += ALIGN_UP(pos - start, 4);
		}
	}
	if (s->codec == VENC_CODEC_H264) {
		pi->hdr_len = pos;
	} else {
		/* H.265 adds a 1-byte entry past the last slice (h265enc_header.c) */
		bsdma[1 + 2 * nsl] = hdr_pa + pos;
		bsdma[2 + 2 * nsl] = 1 | (((hdr_pa + pos) & 1) << 20);
		pi->hdr_len += 4;
	}
	pi->slices = nsl;

	/* registers */
	recout = c->ord.rec != VENC_FB_NONREF;
	img_seq(c, img);
#ifndef VENC_NO_FRAME_TO
	/*
	 * The picture's frame time-out, as the vendor's h26x_getHWFrameTOCnt:
	 * 4 x max(3600, width x height / 256). Left 0, every picture ended at
	 * once with INT_FRAME_TIMEOUT on silicon (qemu-bench ignores it).
	 */
	{
		u32 to = (c->seq.width * c->seq.height) >> 8;

		venc_setf(img, VENC_FRAME_TO, 4 * (to < 3600 ? 3600 : to), 0, 24);
	}
#endif
	*venc_img_reg(img, VENC_SRC_Y) = io->src_y;
	*venc_img_reg(img, VENC_SRC_C) = io->src_c;
	/* the reconstruction and the reference: the same buffer is updated in place */
	*venc_img_reg(img, VENC_REC_Y) = lay_addr(c, c->lay.rec_y[c->ord.fb[c->ord.rec]]);
	*venc_img_reg(img, VENC_REC_C) = lay_addr(c, c->lay.rec_c[c->ord.fb[c->ord.rec]]);
	*venc_img_reg(img, VENC_REF_Y) = lay_addr(c, c->lay.rec_y[c->ord.fb[c->ord.ref]]);
	*venc_img_reg(img, VENC_REF_C) = lay_addr(c, c->lay.rec_c[c->ord.fb[c->ord.ref]]);
	/* H.264: one co-located MV buffer, the first frame buffer's */
	*venc_img_reg(img, VENC_COLMV_WR) = lay_addr(c, c->lay.colmv[s->codec ==
		VENC_CODEC_H264 ? 0 : c->ord.fb[c->ord.rec]]);
	*venc_img_reg(img, VENC_COLMV_RD) = lay_addr(c, c->lay.colmv[s->codec ==
		VENC_CODEC_H264 ? 0 : c->ord.fb[c->ord.ref]]);
	*venc_img_reg(img, VENC_SIDE_WR) = lay_addr(c, c->lay.side[c->ord.fb[c->ord.rec]]);
	*venc_img_reg(img, VENC_SIDE_RD) = lay_addr(c, c->lay.side[c->ord.fb[c->ord.ref]]);
	if (s->codec == VENC_CODEC_H265)
		*venc_img_reg(img, VENC_H265_AUX) = lay_addr(c, c->lay.aux);
	*venc_img_reg(img, VENC_RRC_WR) = lay_addr(c, c->lay.rrc[lvl][c->rrc_flip[lvl]]);
	*venc_img_reg(img, VENC_RRC_RD) = lay_addr(c, c->lay.rrc[lvl][!c->rrc_flip[lvl]]);
	c->rrc_flip[lvl] ^= 1;
	*venc_img_reg(img, VENC_NAL_LEN) = io->ctl_pa + VENC_CTL_NAL_LEN;
	*venc_img_reg(img, VENC_BSDMA) = io->ctl_pa + VENC_CTL_BSDMA;
	*venc_img_reg(img, VENC_BSOUT) = io->bs;
	*venc_img_reg(img, VENC_BSOUT_SIZE) = io->bs_size;
	*venc_img_reg(img, VENC_HDR_LEN) = pi->hdr_len;
	venc_setf(img, VENC_SRC_LOFS, io->src_y_lofs >> 2, 0, 16);
	venc_setf(img, VENC_SRC_LOFS, io->src_c_lofs >> 2, 16, 16);
	/* SCE: the engine decompresses luma and chroma as it reads them */
	venc_setf(img, VENC_FUNC0, !!io->src_cmpr, 2, 1);
	venc_setf(img, VENC_FUNC0, !!io->src_cmpr, 3, 1);
	venc_setf(img, VENC_FUNC0, c->cbcr_iv, 17, 1);

	venc_setf(img, VENC_PIC, type == VENC_P_SLICE, 0, 1);
	/* a picture nothing refers to writes no reconstruction */
	venc_setf(img, VENC_PIC, recout, 4, 1);		/* reconstruction out */
	venc_setf(img, VENC_PIC, cnt != 0 && recout, 5, 1);	/* col MVs out */
	venc_setf(img, VENC_PIC, recout, 6, 1);		/* side info out */
	venc_setf(img, VENC_PIC, c->ord.rec == c->ord.ref, 8, 1);	/* in place */
	first = cfg->svc ? cnt <= 2 : cnt <= 1;
	if (s->codec == VENC_CODEC_H265 &&
	    ((cfg->svc == 2 && cnt == 4) ||
	     (c->ord.lt_refresh && cfg->ltr_pre_ref && c->ord.lt_refresh == cnt)))
		first = 1;
	venc_setf(img, VENC_PIC, VENC_PIC_FIRST && first, 9, 1);
	venc_setf(img, VENC_PIC, nsl > 1 ? srows : 0, 16, 16);	/* slice rows */
	venc_setf(img, VENC_QP0, qp, 0, 6);
	venc_setf(img, VENC_QP1, qmin, 0, 6);
	venc_setf(img, VENC_QP1, qmax, 8, 6);

	if (s->codec == VENC_CODEC_H264) {
		/* RDO slopes, by picture type (h264Enc_wrapPicCfg) */
		venc_setf(img, VENC_RDO0, 5, 4, 4);
		venc_setf(img, VENC_RDO0, 5, 8, 4);
		venc_setf(img, VENC_RDO0, 5, 12, 4);
		venc_setf(img, VENC_RDO0, intra ? 0 : 5, 16, 4);
	} else {
		venc_setf(img, VENC_FUNC1, 1, 0, 1);	/* slice TMVP */
		venc_setf(img, VENC_DSF, (u32)c->ord.dist, 0, 13);	/* col MV scale */
		venc_setf(img, VENC_DSF, c->ord.ref == VENC_FB_LT, 16, 1);	/* long-term reference */
		venc_setf(img, VENC_DSF, c->ord.col_ref_lt, 17, 1);	/* its col reference long-term */
		venc_setf(img, VENC_DSF, 1, 20, 1);
		venc_setf(img, VENC_ILF1,
			  h265_sao_weight(qp, s->cb_qp_ofs, intra), 0, 14);
		venc_setf(img, VENC_ILF1,
			  h265_sao_weight(qp, s->cr_qp_ofs, intra), 16, 14);
	}
	img_rowrc(c, img, type, qp, lvl);
	img_gdr(c, img, intra, qp);
	img_roi_qpmap(c, img);
	img_aq(c, img, intra);
	img_tmnr(c, img);
	venc_img_overlay(c, img);
	return 0;
}

/* ---- link list ---- */

/* the image's parts the vendor's h26xEnc_wrapLLCmd sends: offset, words */
static const struct { u16 off, cnt; } ll_parts[] = { VENC_LL_PARTS };

u32 venc_ll_build(u32 *ll, const u32 *img, u32 job, u32 report_pa, u32 next_pa)
{
	u32 n = 0, i, k;

	ll[n++] = LL_CMD(LL_OP_START, job, 0, 0);
	for (i = 0; i < sizeof(ll_parts) / sizeof(ll_parts[0]); i++) {
		ll[n++] = LL_CMD(LL_OP_WRITE, job, ll_parts[i].off, ll_parts[i].cnt);
		for (k = 0; k < ll_parts[i].cnt; k++)
			ll[n++] = img[(ll_parts[i].off - VENC_IMG_START) / 4 + k];
	}
	ll[n++] = LL_CMD(LL_OP_DUMP, job, VENC_REPORT, VENC_REPORT_WORDS);
	ll[n++] = report_pa;
	ll[n++] = LL_CMD(LL_OP_END, job, 0, 0);
	ll[n++] = next_pa;
	return n;
}

/* ---- the report ---- */

/*
 * After a picture: the row RC statistics of its frame level and the AQ
 * activity (h26xEnc_getRowRcState, h26*Enc_getResult).
 */
void venc_report_update(struct venc_ctx *c, const u32 *rpt, u32 type)
{
	struct venc_rowrc *r = &c->rrc;
	u32 lvl = venc_level(c, type), pred = c->rc_pred_bits, n, k;
	u32 bits = rpt[RPT_BS_LEN] * 8;

	for (k = 0; k < 4; k++)
		r->cost[lvl][k] = rpt[RPT_FRM_COST_LSB + k];
	r->coeff[lvl][0] = rpt[RPT_RRC_COEFF] & 0xffff;
	r->coeff[lvl][1] = rpt[RPT_RRC_COEFF] >> 16;
	r->bias[lvl] = ((s32)bits - (s32)rpt[RPT_RRC_BITS] + r->bias[lvl]) >> 1;
	/* a picture far from its target: start the biases again */
	if (bits < pred / 2 || bits > 2 * pred)
		memset(r->bias, 0, sizeof(r->bias));
	/* AQ activity over the AQ units */
	if (c->seq.codec == VENC_CODEC_H264)
		n = 16;
	else
		n = c->aq.mode == 1 ? 16 : c->aq.depth == 1 ? 32 :
		    c->aq.depth ? 16 : 64;
	n = ((c->seq.width + n - 1) / n) * ((c->seq.height + n - 1) / n);
	if (n)
		c->aq.aslog2 = (rpt[RPT_AQ_ACT] + n / 2) / n;
}

void venc_report(const struct venc_ctx *c, const u32 *rpt, u32 qp,
		 struct venc_result *r)
{
	u32 mbs = (ALIGN_UP(c->seq.width, 16) / 16) *
		  (ALIGN_UP(c->seq.height, 16) / 16);
	/* the QP sum is over 16x16 blocks (H.264) or 64x64 CTBs (H.265) */
	u32 units = c->seq.codec == VENC_CODEC_H264 ? mbs :
		    (ALIGN_UP(c->seq.width, 64) / 64) *
		    (ALIGN_UP(c->seq.height, 64) / 64);
	u32 avg = 0;

	memset(r, 0, sizeof(*r));
	r->bs_len = rpt[RPT_BS_LEN];
	r->cycles = rpt[RPT_CYCLES];
	if (units)
		avg = (rpt[RPT_QP_SUM] + units / 2) / units;
	/* a sum the engine did not fill in (or not in these units) */
	r->avg_qp = avg && avg <= 51 ? avg : qp;
	if (c->pic_cnt && mbs)
		r->motion_ratio = ((rpt[RPT_SCD] >> 16) * 100 + mbs / 2) / mbs;
	r->inter = rpt[RPT_INTER];
	r->skip = rpt[RPT_SKIP];
	r->merge = rpt[RPT_MERGE];
	r->intra4 = rpt[RPT_INTRA4];
	r->intra8 = rpt[RPT_INTRA8];
	r->intra16 = rpt[RPT_INTRA16];
	r->intra32 = rpt[RPT_INTRA32];
	r->cu64 = rpt[RPT_CU64];
	r->cu32 = rpt[RPT_CU32];
	r->cu16 = rpt[RPT_CU16];
}

/* ---- OSG and mask ---- */

/* the vendor's parameter defaults (enc_osg_*_syntax, enc_mask_init_syntax) */
static const u8 rgb2yuv_def[9] = { 38, 75, 15, 234, 213, 65, 65, 201, 245 };
static const u8 pal_y_def[8] = { 255, 0, 76, 147, 29, 223, 176, 105 };
static const u8 pal_cb_def[8] = { 128, 128, 85, 45, 255, 2, 172, 212 };
static const u8 pal_cr_def[8] = { 128, 128, 255, 22, 107, 150, 2, 234 };

void venc_overlay_defaults(struct venc_overlay *ov)
{
	memset(ov, 0, sizeof(*ov));
	ov->chroma_alpha = 1;
	memcpy(ov->rgb2yuv, rgb2yuv_def, 9);
	ov->mosaic_w = ov->mosaic_h = 16;
	memcpy(ov->pal_y, pal_y_def, 8);
	memcpy(ov->pal_cb, pal_cb_def, 8);
	memcpy(ov->pal_cr, pal_cr_def, 8);
}

/* h26xenc_set_osg_win_param's checks */
int venc_osg_set(struct venc_overlay *ov, u32 idx, const struct venc_osg_win *w)
{
	if (idx >= VENC_OSG_WINS || w->type == 1 || w->type > 6 ||
	    (w->lofs_words & 0xc000))
		return -1;
	if (w->enable && (w->mode > 1 || (!w->mode && !w->addr)))
		return -1;
	ov->osg[idx] = *w;
	ov->osg_used = 1;
	return 0;
}

void venc_osg_rgb_set(struct venc_overlay *ov, const u8 *rgb2yuv)
{
	memcpy(ov->rgb2yuv, rgb2yuv, 9);
	ov->osg_used = 1;
}

int venc_mosaic_set(struct venc_overlay *ov, u32 w, u32 h)
{
	if (w != h || (w != 8 && w != 16 && w != 32 && w != 64))
		return -1;
	ov->mosaic_w = w;
	ov->mosaic_h = h;
	ov->mask_used = 1;
	return 0;
}

void venc_mask_pal_set(struct venc_overlay *ov, const u8 *y, const u8 *cb,
		       const u8 *cr)
{
	memcpy(ov->pal_y, y, 8);
	memcpy(ov->pal_cb, cb, 8);
	memcpy(ov->pal_cr, cr, 8);
	ov->mask_used = 1;
}

int venc_mask_set(struct venc_overlay *ov, u32 idx, u32 enable, u32 mosaic,
		  u32 line_hit, u32 alpha, u32 pal_sel, const u32 *pt)
{
	struct venc_mask_win *m;
	u32 i;

	if (idx >= VENC_MASK_WINS || line_hit > 2 || (!mosaic && pal_sel > 7))
		return -1;
	m = &ov->mask[idx];
	m->enable = !!enable;
	m->mosaic = mosaic;
	m->pal_sel = pal_sel;
	m->line_hit = line_hit;
	m->alpha = !alpha ? 256 : 255 - (alpha > 255 ? 255 : alpha);
	for (i = 0; i < 8; i++)
		m->pt[i] = pt[i];
	ov->mask_used = 1;
	return 0;
}

/* h26xEnc_wrapOsgWinCfg: 9 words a window from 0x600 */
static void img_osg_win(u32 *img, u32 idx, const struct venc_osg_win *w)
{
	u32 b = 0x600 + 36 * idx;

	venc_setf(img, b, w->enable, 0, 1);
	venc_setf(img, b, w->key_en, 1, 1);
	venc_setf(img, b, w->mode, 2, 2);
	venc_setf(img, b, w->type, 4, 3);
	venc_setf(img, b, w->key_alpha_en, 7, 1);
	venc_setf(img, b, (u32)(s32)w->qp, 8, 6);
	venc_setf(img, b, w->uv_type, 24, 1);
	*venc_img_reg(img, b + 4) = w->enable && !w->mode ? w->addr : 0;
	venc_setf(img, b + 8, w->width, 0, 13);
	venc_setf(img, b + 8, w->height, 16, 13);
	venc_setf(img, b + 12, w->x, 0, 13);
	venc_setf(img, b + 12, w->y, 16, 13);
	venc_setf(img, b + 16, w->bg_alpha, 0, 8);
	venc_setf(img, b + 16, w->fg_alpha, 8, 8);
	venc_setf(img, b + 16, w->mask_type, 16, 1);
	venc_setf(img, b + 16, w->mask_bd, 17, 2);
	venc_setf(img, b + 16, w->lofs_words, 19, 13);
	venc_setf(img, b + 20, w->mask_cb, 0, 8);
	venc_setf(img, b + 20, w->mask_y0, 8, 8);
	venc_setf(img, b + 20, w->mask_cr, 16, 8);
	venc_setf(img, b + 20, w->mask_y1, 24, 8);
	venc_setf(img, b + 32, w->key_b, 0, 8);
	venc_setf(img, b + 32, w->key_g, 8, 8);
	venc_setf(img, b + 32, w->key_r, 16, 8);
	venc_setf(img, b + 32, w->key_a, 24, 8);
}

/*
 * h26xEnc_wrapMaskWinCfg: a window's set-up word at 0x404 + 36 * idx and
 * its four edges as lines a*x + b*y + c, from (x0,y0)..(x3,y3) in order.
 */
static void img_mask_win(u32 *img, u32 idx, const struct venc_mask_win *m)
{
	u32 b = 0x404 + 36 * idx, k;
	s32 x[4], y[4];
	u32 inside = (m->line_hit & ~2u) == 0;

	venc_setf(img, VENC_OSG_MASK, m->enable, 4 + idx, 1);
	if (!m->enable)
		return;
	venc_setf(img, b, m->mosaic, 0, 2);
	venc_setf(img, b, m->pal_sel, 4, 3);
	venc_setf(img, b, m->line_hit, 7, 2);
	venc_setf(img, b, m->alpha, 16, 9);
	for (k = 0; k < 4; k++) {
		x[k] = m->pt[2 * k];
		y[k] = m->pt[2 * k + 1];
	}
	for (k = 0; k < 4; k++) {
		u32 n = (k + 1) & 3;
		s32 a = y[k] - y[n], bb = x[n] - x[k];
		s32 cc = y[n] * x[k] - y[k] * x[n];

		venc_setf(img, b + 4 + 8 * k, (u32)a, 0, 16);
		venc_setf(img, b + 4 + 8 * k, (u32)bb, 16, 16);
		venc_setf(img, b + 8 + 8 * k, (u32)cc, 0, 30);
		venc_setf(img, b + 8 + 8 * k, inside, 30, 2);
	}
}

void venc_img_overlay(const struct venc_ctx *c, u32 *img)
{
	const struct venc_overlay *ov = c->ov;
	u32 w = c->cfg.width, h = c->cfg.height, i, k;

	if (!ov)
		return;
	if (ov->mask_used) {
		/* the palette's chroma in the source's order (SourceCbCrIv) */
		const u8 *cb = c->cbcr_iv ? ov->pal_cr : ov->pal_cb;
		const u8 *cr = c->cbcr_iv ? ov->pal_cb : ov->pal_cr;

		venc_setf(img, VENC_OSG_MASK, 1, 1, 2);
		venc_setf(img, VENC_OSG_MASK, ov->mosaic_w, 16, 8);
		venc_setf(img, VENC_OSG_MASK, ov->mosaic_h, 24, 8);
		for (i = 0; i < 8; i++) {
			venc_setf(img, 0x524 + 4 * i, ov->pal_y[i], 0, 8);
			venc_setf(img, 0x524 + 4 * i, cb[i], 8, 8);
			venc_setf(img, 0x524 + 4 * i, cr[i], 16, 8);
		}
		for (i = 0; i < VENC_MASK_WINS; i++) {
			struct venc_mask_win m = ov->mask[i];

			/* a window outside the picture is left out (h26xenc_start_job) */
			for (k = 0; m.enable && k < 8; k++)
				if (m.pt[k] > (k & 1 ? h : w))
					m.enable = 0;
			img_mask_win(img, i, &m);
		}
		venc_setf(img, VENC_OSG_MASK,
			  (*venc_img_reg(img, VENC_OSG_MASK) & 0xff0) != 0, 3, 1);
	}
	if (ov->osg_used) {
		venc_setf(img, VENC_FUNC1, ov->chroma_alpha, 31, 1);
		for (i = 0; i < 3; i++) {
			venc_setf(img, 0xA88 + 4 * i, ov->rgb2yuv[3 * i], 0, 8);
			venc_setf(img, 0xA88 + 4 * i, ov->rgb2yuv[3 * i + 1], 8, 8);
			venc_setf(img, 0xA88 + 4 * i, ov->rgb2yuv[3 * i + 2], 16, 8);
		}
		for (i = 0; i < VENC_OSG_WINS; i++) {
			const struct venc_osg_win *o = &ov->osg[i];

			if (o->enable && (o->x + o->width > w ||
					  o->y + o->height > h))
				continue;
			img_osg_win(img, i, o);
		}
	}
}
