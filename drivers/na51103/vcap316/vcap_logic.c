// SPDX-License-Identifier: GPL-2.0
/*
 * open_vcap316: hardware-independent logic (see vcap_logic.h). Built into
 * open_vcap316_common and, with HOST_TEST, into tests/vcap316_test.
 */
#include "vcap_logic.h"

#ifndef HOST_TEST
#include <linux/kernel.h>
#include <linux/math64.h>
#define VCAP_DIV64(a, b)	div_u64((a), (b))
#else
#define VCAP_DIV64(a, b)	((a) / (b))
#endif

#define VCAP_ALIGN_UP(x, a)	(((x) + (a) - 1) & ~((a) - 1))

/* ---- scaler ---- */

/* src / dst <= num / den */
static int ratio_le(u32 src, u32 dst, u32 num, u32 den)
{
	return (u64)src * den <= (u64)dst * num;
}

static int ratio_eq(u32 src, u32 dst, u32 num, u32 den)
{
	return (u64)src * den == (u64)dst * num;
}

u32 vcap_sd_h_divisor(u32 src, u32 dst)
{
	static const u32 div[] = { 0x1000, 0x800, 0x555, 0x400, 0x333, 0x2ab, 0x249 };
	u32 k;

	for (k = 0; k < 7; k++)
		if (ratio_le(src, dst, k + 1, 1))
			return div[k];
	return 0x200;
}

u32 vcap_sd_v_divisor(u32 src, u32 dst, int yuv420)
{
	if (ratio_le(src, dst, 1, 1))
		return 0x1000;
	if (yuv420)
		return ratio_le(src, dst, 3, 2) ? 0x555 : 0x400;
	if (ratio_le(src, dst, 2, 1))
		return 0x800;
	return ratio_le(src, dst, 3, 1) ? 0x555 : 0x400;
}

u32 vcap_sd_h_average(u32 src, u32 dst)
{
	if (ratio_le(src, dst, 1, 1))
		return 0x08;
	if (ratio_le(src, dst, 2, 1))
		return 0x18;
	if (ratio_eq(src, dst, 3, 1))
		return 0x1c;
	if (ratio_le(src, dst, 3, 1))
		return 0x38;
	if (ratio_le(src, dst, 4, 1))
		return 0x3c;
	if (ratio_eq(src, dst, 5, 1))
		return 0x3e;
	if (ratio_le(src, dst, 5, 1))
		return 0x7c;
	if (ratio_le(src, dst, 6, 1))
		return 0x7e;
	if (ratio_eq(src, dst, 7, 1))
		return 0x7f;
	if (ratio_le(src, dst, 7, 1))
		return 0xfe;
	return 0xff;
}

u32 vcap_sd_v_average(u32 src, u32 dst, int yuv420)
{
	if (ratio_le(src, dst, 1, 1))
		return 2;
	if (yuv420) {
		if (ratio_eq(src, dst, 3, 2))
			return 7;
		return ratio_le(src, dst, 3, 2) ? 0xe : 0xf;
	}
	if (ratio_le(src, dst, 2, 1))
		return 6;
	if (ratio_eq(src, dst, 3, 1))
		return 7;
	return ratio_le(src, dst, 3, 1) ? 0xe : 0xf;
}

/* (src - 1) * 4096 / (dst - 1), saturated: 4.12 fixed point */
u32 vcap_sd_step(u32 src, u32 dst)
{
	u64 s;

	if (src <= 1 || dst <= 1 || src == dst)
		return VCAP_SD_ONE;
	s = VCAP_DIV64((u64)(src - 1) * 4096, dst - 1);
	return s > 0xffff ? 0xffff : (u32)s;
}

/* the scaler_rule band of a down-scaling ratio src / dst */
int vcap_sd_rule_index(u32 src, u32 dst)
{
	int k;

	if (!dst)
		return VCAP_SD_RULES - 1;
	for (k = 0; k <= 12; k++)		/* 1.00x .. 1/4 in quarter steps */
		if (ratio_le(src, dst, 4 + k, 4))
			return k;
	for (k = 5; k <= 7; k++)		/* 1/5, 1/6, 1/7 */
		if (ratio_le(src, dst, k, 1))
			return 13 + k - 5;
	return 16;
}

void vcap_sd_default_rules(struct vcap_ioc_scaler_rule_t *r)
{
	static const short h[VCAP_SD_RULES][4] = {
		{ 0, 0, 0, 64 }, { 0, 0, 3, 58 }, { 0, 0, 7, 50 }, { 0, 0, 11, 42 },
		{ 0, 1, 13, 36 }, { 0, 2, 15, 30 }, { 1, 4, 15, 24 }, { 1, 5, 15, 22 },
		{ 2, 7, 14, 18 }, { 2, 7, 14, 18 }, { 2, 7, 14, 18 }, { 3, 8, 13, 16 },
		{ 4, 8, 13, 14 }, { 4, 9, 12, 24 }, { 6, 9, 11, 12 }, { 6, 9, 11, 12 },
		{ 6, 9, 11, 12 },
	};
	int i, j;

	memset(r, 0, sizeof(*r) * VCAP_SD_RULES);
	for (i = 0; i < VCAP_SD_RULES; i++) {
		r[i].map_select = 1;
		for (j = 0; j < 4; j++) {
			r[i].h_coef[j] = h[i][j];
			r[i].v_coef[j] = i ? (j == 2 ? 20 : j == 3 ? 24 : 0) : (j == 3 ? 64 : 0);
		}
	}
}

/* two 10-bit signed coefficients: [9:0] and [25:16] */
u32 vcap_sd_coef_word(short a, short b)
{
	return ((u32)a & 0x3ff) | ((u32)b & 0x3ff) << 16;
}

/* ---- DMA geometry ---- */

/*
 * HDAL's compressed (SCE) layout for a YUV420 SCE output: both chips'
 * vendor tasklets compute it (below). NA51103's live view and main
 * streams take such outputs (the AHB80N04R-MH-V3 App's disp0_cap_out and
 * enc_cap_out pools, sized at 3/4 of the plain picture).
 */
#define VCAP_SCE_LAYOUT 1

/*
 * Where a picture of w pixels a line, placed at (x, y) of a bg_w x bg_h
 * buffer at base, is written: YUV422 packed 2 bytes a pixel, or YUV420
 * semi-planar with the CbCr plane after the Y plane. interleave: two
 * fields into one frame, field 1 one line further.
 *
 * sce (YUV420): HDAL's compressed layout, as the vendor's tasklet
 * computes it (NA51068's vcap316_common.ko 0x12570..0x12588,
 * 0x105cc..0x105e8; NA51103's, the AHB80N04R-MH-V3's, 0x11784..0x117b0
 * for the line and x, 0xff98..0xffe8 for DMA_CW and DMA_W):
 * the buffer's line is ((3 * ((bg_w + 31) & ~31)) / 4 + 15) & ~15 bytes,
 * x is 3 * (x & ~31) / 4 bytes in, DMA_W is (w / 32) * 24 bytes, the skip
 * and the CbCr plane follow from that line (FORMAT_SIZE_YUV420_SCE: 3/4 of
 * the plain picture).
 */
int vcap_dma_geometry(u32 base, int yuv420, int sce, u32 bg_w, u32 bg_h, u32 x, u32 y,
		      u32 w, int interleave, struct vcap_dma_geo *g)
{
	memset(g, 0, sizeof(*g));
	if (!w || w > bg_w)
		return -1;
	if (yuv420) {
		/*
		 * Interleaved fields [inf]: field 1 a line further, both stepping
		 * two lines; with the one UVOFS each field's CbCr lands a chroma
		 * line apart too, so the planes come out as a frame's.
		 */
		u32 line = bg_w;

		g->line_px = VCAP_ALIGN_UP(w, 8);
		if (g->line_px > bg_w)
			g->line_px = bg_w & ~7u;
		if (sce) {
			line = ((3 * VCAP_ALIGN_UP(bg_w, 32)) / 4 + 15) & ~15u;
			x = 3 * (x & ~31u) / 4;
			g->line_px = 24 * (g->line_px >> 5);
		}
		g->addr0 = (base + line * (y & ~1u) + x) & ~7u;
		g->addr1 = interleave ? g->addr0 + line : g->addr0;
		g->skip = (line - g->line_px + (interleave ? line : 0)) & ~7u;
		g->uvofs = (line * bg_h - line * y / 2) & ~7u;
	} else {
		g->line_px = VCAP_ALIGN_UP(w, 4);
		if (g->line_px > bg_w)
			g->line_px = bg_w & ~3u;
		g->addr0 = (base + (bg_w * y + x) * 2) & ~7u;
		g->skip = ((bg_w - g->line_px) * 2 + (interleave ? bg_w * 2 : 0)) & ~7u;
		g->addr1 = interleave ? g->addr0 + bg_w * 2 : g->addr0;
	}
	return 0;
}

/* ---- job properties ---- */

void vcap_job_parse(const struct video_property_t *p, unsigned int max, struct vcap_job_prm *jp)
{
	unsigned int i;

	memset(jp, 0, sizeof(*jp));
	for (i = 0; p && i < max && p[i].id; i++) {
		u32 v = p[i].value, hi = v >> 16, lo = v & 0xffff;

		switch (p[i].id) {
		case 0x002: jp->src_x = hi; jp->src_y = lo; break;
		case 0x003: jp->src_w = hi; jp->src_h = lo; break;
		case 0x004: jp->src_bg_w = hi; jp->src_bg_h = lo; break;
		case 0x100: jp->fmt = v; break;
		case 0x101: jp->dst_x = hi; jp->dst_y = lo; break;
		case 0x102: jp->dst_w = hi; jp->dst_h = lo; break;
		case 0x103: jp->bg_w = hi; jp->bg_h = lo; break;
		case 0x106: jp->crop_x = hi; jp->crop_y = lo; break;
		case 0x107: jp->crop_w = hi; jp->crop_h = lo; break;
		case 0x200: jp->cap_feature = v; break;
		case 0x201: jp->target_fps = v; break;
		case 0x202: jp->ext_h = v; break;
		case 0x203: jp->ext_v = v; break;
		case 0x401: jp->fps_ratio = v; break;
		case 0x403: jp->flip_rotate = v; break;
		case 0x404: jp->buf_offset = v; break;
		case 0x405: jp->buf_size = v; break;
		case 0x408: jp->md_offset = v; break;
		default: break;
		}
	}
}

static int fmt_supported(u32 fmt)
{
	return fmt == VCAP_FMT_YUV420 || fmt == VCAP_FMT_YUV420_SCE ||
	       fmt == VCAP_FMT_YUV422 || fmt == VCAP_FMT_YUV422_SCE;
}

/*
 * buf_size: out buf 0's size, 0 if unknown. A buffer-size property (0x405)
 * only narrows it. 64-bit sums: dimensions are 16-bit, the offset 32.
 */
int vcap_job_check(const struct vcap_job_prm *jp, u32 addr_pa, u32 buf_size)
{
	u32 method = jp->cap_feature & 0xf, w, h, d;
	unsigned long long need, size = ~0ull;
	int yuv420 = (jp->fmt & 0xf0) == 0x10;

	if (!addr_pa || addr_pa == 0xffffffff ||
	    (unsigned long long)addr_pa + jp->buf_offset > 0xffffffffull)
		return VCAP_JOB_ERR_ADDR;
	if (!fmt_supported(jp->fmt))
		return VCAP_JOB_ERR_FMT;
	if (method > VCAP_METHOD_TWO_FIELDS)
		return VCAP_JOB_ERR_METHOD;
	if ((addr_pa + jp->buf_offset) & 7)
		return VCAP_JOB_ERR_ALIGN;
	w = jp->crop_w ? jp->crop_w : jp->dst_w;
	h = jp->crop_h ? jp->crop_h : jp->dst_h;
	d = (method == VCAP_METHOD_TWO_FRAMES || method == VCAP_METHOD_TWO_FIELDS) ? 2 : 1;
	if (!w || !h || !jp->bg_w || !jp->bg_h || jp->dst_x + w > jp->bg_w ||
	    jp->dst_y + h / d > jp->bg_h)
		return VCAP_JOB_ERR_DIM;
	if (yuv420)
		need = (unsigned long long)jp->bg_w * jp->bg_h +
		       (unsigned long long)jp->bg_w * ((jp->dst_y + h / d + 1) / 2);
	else
		need = ((unsigned long long)jp->bg_w * (jp->dst_y + h / d - 1) + jp->dst_x + w) * 2;
	if (jp->fmt & 1)
		need = need * 3 / 4;
	if (buf_size)
		size = buf_size > jp->buf_offset ? buf_size - jp->buf_offset : 0;
	if (jp->buf_size && jp->buf_size < size)
		size = jp->buf_size;
	if (size != ~0ull && d == 2)
		size /= 2;
	if (size != ~0ull && need > size)
		return VCAP_JOB_ERR_SIZE;
	/* the whole picture (both fields) below 4 GiB */
	if ((unsigned long long)addr_pa + jp->buf_offset + need * d > 0x100000000ull)
		return VCAP_JOB_ERR_ADDR;
	return VCAP_JOB_OK;
}

const char *vcap_job_err_str(int err)
{
	switch (err) {
	case VCAP_JOB_OK: return "ok";
	case VCAP_JOB_ERR_ADDR: return "invalid buffer address";
	case VCAP_JOB_ERR_FMT: return "dst_fmt not support";
	case VCAP_JOB_ERR_METHOD: return "capture method not support";
	case VCAP_JOB_ERR_ALIGN: return "buffer address not 8 byte aligned";
	case VCAP_JOB_ERR_DIM: return "output over background";
	case VCAP_JOB_ERR_SIZE: return "buffer size not enough";
	}
	return "?";
}

/* ---- per-path registers ---- */

#define R(off)	chreg[(off) / 4]

/*
 * Border extension around the scaled picture (EXT_V / EXT_H). Manual: the
 * job's cap_extend_h (left << 16 | right) and cap_extend_v (top << 8 |
 * bottom). Auto [inf]: the picture is scaled to fit dst_dim with the
 * source's aspect ratio and the rest of dst_dim becomes border, split
 * between the sides cap_feature [27:24] enables (L, R, T, B). out_w/out_h
 * come in as dst_dim and go out as the scaled picture's size.
 */
void vcap_ext_sides(const struct vcap_job_prm *jp, u32 sc_w, u32 sc_h, u32 *out_w, u32 *out_h,
		    u32 *l, u32 *r, u32 *t, u32 *b)
{
	u32 mode = (jp->cap_feature >> 20) & 0xf, sides = (jp->cap_feature >> 24) & 0xf;
	u32 w = *out_w, h = *out_h, pw, ph, ew, eh;

	*l = *r = *t = *b = 0;
	if (mode == VCAP_EXT_MANUAL) {
		*l = (jp->ext_h >> 16) & 0xfffe;
		*r = jp->ext_h & 0xfffe;
		*t = (jp->ext_v >> 8) & 0xff;
		*b = jp->ext_v & 0xff;
		/* dst_dim is the whole output: the picture is what is left */
		*out_w = w > *l + *r ? w - *l - *r : 0;
		*out_h = h > *t + *b ? h - *t - *b : 0;
		return;
	}
	if (mode != VCAP_EXT_AUTO || !sc_w || !sc_h || !sides)
		return;
	if ((u64)w * sc_h > (u64)h * sc_w) {	/* wider than the source: pad left/right */
		pw = (u32)VCAP_DIV64((u64)h * sc_w, sc_h) & ~3u;
		ph = h;
	} else {
		pw = w;
		ph = (u32)VCAP_DIV64((u64)w * sc_h, sc_w);
	}
	ew = w - pw;
	eh = h - ph;
	if ((sides & 3) == 3) {
		*l = (ew / 2) & ~1u;
		*r = ew - *l;
	} else if (sides & 1) {
		*l = ew;
	} else if (sides & 2) {
		*r = ew;
	} else {
		pw = w;			/* no horizontal side: no horizontal fit */
	}
	if ((sides & 0xc) == 0xc) {
		*t = eh / 2;
		*b = eh - *t;
	} else if (sides & 4) {
		*t = eh;
	} else if (sides & 8) {
		*b = eh;
	} else {
		ph = h;
	}
	*out_w = pw;
	*out_h = ph;
}

int vcap_path_compute(const struct vcap_in *in, const struct vcap_job_prm *jp, u32 pa,
		      const struct vcap_ioc_scaler_rule_t *rules,
		      const struct vcap_sd_override *ov, int p, u32 *chreg,
		      struct vcap_frame_regs *fr)
{
	u32 el, er, et, eb, colour = (jp->cap_feature >> 28) & 7;
	u32 method = jp->cap_feature & 0xf, f = in->prog ? 1 : 2;
	u32 sc_x, sc_y, sc_w, sc_h, out_w, out_h, tc_x, tc_y, tc_w, tc_h;
	u32 hstep, vstep, cw;
	const short *hc, *vc;
	int yuv420 = (jp->fmt & 0xf0) == 0x10, sce = jp->fmt & 1, interleave, hr, vr;
	struct vcap_dma_geo g;

	memset(fr, 0, sizeof(*fr));
	if (!fmt_supported(jp->fmt))
		return VCAP_PATH_ERR_FMT;
	if (method == VCAP_METHOD_TWO_FRAMES || method == VCAP_METHOD_TWO_FIELDS)
		return VCAP_PATH_ERR_FMT;
	/* interlaced input written as a frame: both fields, interleaved */
	interleave = !in->prog && method == VCAP_METHOD_FRAME;

	/* source crop, in field lines when interlaced */
	sc_x = jp->src_x & ~1u;
	sc_y = jp->src_y;
	sc_w = (jp->src_w ? jp->src_w : in->width) & ~3u;
	sc_h = jp->src_h ? jp->src_h : in->height;
	if (!sc_w || !sc_h || sc_x + sc_w > in->width || sc_y + sc_h > in->height)
		return VCAP_PATH_ERR_SC;
	sc_y /= f;
	sc_h /= f;

	/* scaler output: dst_dim less any border; a frame's lines are split between the fields */
	out_w = jp->dst_w ? jp->dst_w : sc_w;
	out_h = jp->dst_h ? jp->dst_h : sc_h * (interleave ? f : 1);
	vcap_ext_sides(jp, sc_w, sc_h * f, &out_w, &out_h, &el, &er, &et, &eb);
	if (interleave) {
		out_h /= 2;
		et /= 2;
		eb /= 2;
	}
	out_w &= ~3u;
	if (!out_w || !out_h)
		return VCAP_PATH_ERR_DIM;
	if (out_w > sc_w || out_h > sc_h || sc_w > out_w * 16 || sc_h > out_h * 16)
		return VCAP_PATH_ERR_RATIO;

	/* target crop of the scaled picture */
	tc_x = jp->crop_w ? jp->crop_x : 0;
	tc_y = jp->crop_h ? jp->crop_y / (interleave ? 2 : 1) : 0;
	tc_w = jp->crop_w ? jp->crop_w : out_w;
	tc_h = jp->crop_h ? jp->crop_h / (interleave ? 2 : 1) : out_h;
	if (!tc_w || !tc_h || tc_x + tc_w > out_w || tc_y + tc_h > out_h)
		return VCAP_PATH_ERR_TC;

	/* the border goes around it: the DMA writes l + w + r pixels from dst_xy */
	if (vcap_dma_geometry(pa + jp->buf_offset, yuv420, VCAP_SCE_LAYOUT && sce && yuv420,
			      jp->bg_w, jp->bg_h, jp->dst_x, jp->dst_y, el + tc_w + er,
			      interleave, &g))
		return VCAP_PATH_ERR_DIM;

	hstep = vcap_sd_step(sc_w, out_w);
	vstep = vcap_sd_step(sc_h, out_h);
	hr = vcap_sd_rule_index(sc_w, out_w);
	vr = vcap_sd_rule_index(sc_h, out_h);

	R(CH_SC_X(p)) = sc_x | sc_w << 16;
	R(CH_SC_Y(p)) = sc_y | sc_h << 16;
	R(CH_SD_OUT(p)) = out_w | out_h << 16;
	/* [13:0]: map select at bit 8 [inf: the init value 0x100 with map 1] */
	R(CH_SD_CTRL(p)) = ((ov && ov->hstep_offset ? ov->hstep_offset : 0x800 - hstep / 2) &
			    0x3ffff) << 14 |
			   ((ov && ov->map_adj ? ov->map_select : rules[vr].map_select) & 1) << 8;
	R(CH_SD_STEP(p)) = hstep | vstep << 16;
	R(CH_SD_DIV(p)) = vcap_sd_h_divisor(sc_w, out_w) | vcap_sd_v_divisor(sc_h, out_h, yuv420) << 16;
	R(CH_SD_AVG(p)) = vcap_sd_h_average(sc_w, out_w) | vcap_sd_v_average(sc_h, out_h, yuv420) << 8;
	/* coefficient adjustment 1 or 3: manual H, 1 or 2: manual V */
	hc = ov && (ov->coef_adj == 1 || ov->coef_adj == 3) ? ov->h_coef : rules[hr].h_coef;
	vc = ov && (ov->coef_adj == 1 || ov->coef_adj == 2) ? ov->v_coef : rules[vr].v_coef;
	R(CH_SD_HCOEF(p, 0)) = vcap_sd_coef_word(hc[0], hc[1]);
	R(CH_SD_HCOEF(p, 1)) = vcap_sd_coef_word(hc[2], hc[3]);
	R(CH_SD_VCOEF(p, 0)) = vcap_sd_coef_word(vc[0], vc[1]);
	R(CH_SD_VCOEF(p, 1)) = vcap_sd_coef_word(vc[2], vc[3]);
	R(CH_TC_X(p)) = tc_x | (tc_x + tc_w - 1) << 16;
	R(CH_TC_Y(p)) = tc_y | (tc_y + tc_h - 1) << 16;
	R(CH_EXT_V(p)) = colour | et << 16 | eb << 24;
	R(CH_EXT_H(p)) = el | er << 16;
	R(CH_DMA_W(p)) = (R(CH_DMA_W(p)) & ~vcap_be_mask(vcap_half_be(p))) | vcap_half_val(p, g.line_px);
	cw = sce ? ((tc_w + 31) & ~31u) * 3 / 4 : 0;
	R(CH_DMA_CW(p)) = (R(CH_DMA_CW(p)) & ~vcap_be_mask(vcap_half_be(p))) | vcap_half_val(p, cw);

	fr->addr0 = g.addr0;
	fr->addr1 = g.addr1;
	fr->skip = g.skip;
	fr->uvofs = g.uvofs;
	fr->subch = SUBCH_RUN | (yuv420 ? SUBCH_YUV420 : 0) | (sce ? SUBCH_SCE : 0) |
		    (in->prog ? 0 : SUBCH_FIELD) |
		    (sc_w == out_w && sc_h == out_h ? SUBCH_BYPASS : 0) |
		    (el | er | et | eb ? SUBCH_EXT : 0);
	return VCAP_PATH_OK;
}

#undef R

/* ---- frame status ---- */

int vcap_status_decode(u32 s0_data, u32 s0_ctrl, u32 s1_ctrl, int ch, int p, u32 frame_filter,
		       u32 *errs)
{
	u32 e = 0;

	*errs = 0;
	if (!(s0_data & 1))
		return VCAP_FRAME_NOT_READY;
	if (vcap_lli_op(s0_ctrl) != LLI_OP_STATUS0 || vcap_lli_op(s1_ctrl) != LLI_OP_STATUS1 ||
	    ((s0_ctrl >> 24) & 0x1f) != (u32)ch || ((s0_ctrl >> 22) & 3) != (u32)p ||
	    ((s1_ctrl >> 24) & 0x1f) != (u32)ch || ((s1_ctrl >> 22) & 3) != (u32)p)
		return VCAP_FRAME_ID_MISMATCH;
	e |= (s0_data >> 8) & 0x3f;		/* bits 8..13: VI fifo .. SD fail */
	if (s0_data & ((1 << 14) | (1 << 2)))
		e |= VCAP_ERR_SD_JOB_OVF;
	if (s0_data & (1 << 1))
		e |= VCAP_ERR_DMA_OVF;
	*errs = e;
	return (e & ~frame_filter) ? VCAP_FRAME_FAIL : VCAP_FRAME_OK;
}

/* ---- frame-rate control: 10^6 / 90 per input frame ---- */

#define VCAP_FPS_UNIT	11111u

void vcap_fps_setup(struct vcap_fps *f, u32 src_fps, u32 target_fps, u32 fps_ratio)
{
	u32 m = fps_ratio >> 16, n = fps_ratio & 0xffff;

	f->thres = 0;
	if (!src_fps)
		return;
	if (m) {
		if (!n)
			n = src_fps;
		if (m < n)
			f->thres = (u32)VCAP_DIV64(1000000ULL * n, m * 90);
	} else if (target_fps && target_fps < src_fps) {
		f->thres = (u32)VCAP_DIV64(1000000ULL * src_fps, target_fps * 90);
	}
	/* the first frame is taken */
	f->acc = f->thres > VCAP_FPS_UNIT ? f->thres - VCAP_FPS_UNIT : 0;
}

int vcap_fps_take(struct vcap_fps *f)
{
	if (!f->thres)
		return 1;
	f->acc += VCAP_FPS_UNIT;
	if (f->acc < f->thres)
		return 0;
	f->acc -= f->thres;
	return 1;
}

/* ---- VI ---- */

/* channels that exist for a host vi_mode (VCAP_IOC_VI_MODE_*) */
u32 vcap_vi_mode_ch_mask(int vi_mode)
{
	static const u8 m[VCAP_IOC_VI_MODE_MAX] = { 0x0, 0x1, 0x5, 0xf, 0x5, 0xf, 0xd, 0x7, 0x5 };

	return vi_mode > 0 && vi_mode < VCAP_IOC_VI_MODE_MAX ? m[vi_mode] : 0;
}

bool vcap_ioc_version_ok(u32 version)
{
#ifdef VCAP_IOC_VERSION_OLD
	if (version == VCAP_IOC_VERSION_OLD)
		return true;
#endif
	return version == VCAP_IOC_VERSION;
}

/* channels a VI's TDM mode carries (VCAP_IOC_VI_TDM_*) */
u32 vcap_tdm_ch_mask(int tdm)
{
	static const u8 m[VCAP_IOC_VI_TDM_MAX] = { 0x1, 0xf, 0x5, 0x5, 0x5, 0xf, 0xd, 0x7, 0x5 };

	return tdm >= 0 && tdm < VCAP_IOC_VI_TDM_MAX ? m[tdm] : 0;
}

/* VI_CTRL [2:0]: 1CH_2P_DUP runs as 2CH_2P_BYPASS */
u32 vcap_tdm_hw(int tdm)
{
	if (tdm == VCAP_IOC_VI_TDM_1CH_2P_DUP)
		return VCAP_IOC_VI_TDM_2CH_2P_BYPASS;
	return tdm > 0 && tdm < VCAP_IOC_VI_TDM_MAX ? (u32)tdm : 0;
}

u32 vcap_vi_ch_cfg(const struct vcap_input_ch_t *c)
{
	u32 style = 1;

	if (!c->prog && c->field_order == 1)
		style = 6;
	else if (!c->prog && c->field_order == 2)
		style = 7;
	return (c->format & 7) | (c->prog ? 1 << 4 : 0) | (c->yc_swap & 3) << 5 |
	       (c->format == VCAP_INPUT_FMT_BT656DE ? 1 << 8 : 0) | VI_CH_CFG_MEASURE |
	       style << 12 | (c->h_scaling & 3) << 16 | (c->ds2 ? 1 << 18 : 0);
}

static u32 vi_width(const struct vcap_input_ch_t *c, int tdm)
{
	u32 w = c->width > 0 ? c->width : 0, max;

	if (c->ds2)
		w /= 2;
	if (c->h_scaling == 1 || c->h_scaling == 2)
		w /= 2;
	else if (c->h_scaling == 3)
		w /= 4;
	switch (tdm) {
	case VCAP_IOC_VI_TDM_1CH_BYPASS: max = 4096; break;
	case VCAP_IOC_VI_TDM_2CH_DUALEDGE:
	case VCAP_IOC_VI_TDM_2CH_MUX:
	case VCAP_IOC_VI_TDM_2CH_2P_BYPASS:
	case VCAP_IOC_VI_TDM_1CH_2P_DUP: max = 3840; break;
	default: max = 1920; break;
	}
	return (w > max ? max : w) & ~3u;
}

u32 vcap_vi_ch_size(const struct vcap_input_ch_t *c, int tdm)
{
	u32 h = c->height > 0 ? c->height : 0;

	if (!c->prog)
		h /= 2;
	return (vi_width(c, tdm) & 0x1fff) | (h & 0x1fff) << 16;
}

void vcap_vi_input(const struct vcap_input_ch_t *c, int tdm, struct vcap_in *in)
{
	in->width = vi_width(c, tdm);
	in->height = c->height > 0 ? (u32)c->height & (c->prog ? ~0u : ~1u) : 0;
	in->prog = c->prog;
	in->fps = c->fps > 0 ? c->fps : 30;
}

/* VI_CH_SET_NORM's format to the internal channel format */
int vcap_norm_format(u32 ioc_format, u32 latch_dual, int tdm, int ch)
{
	switch (ioc_format) {
	case VCAP_IOC_VI_CH_FMT_BT1120:
		return latch_dual ? VCAP_INPUT_FMT_BT1120DE : VCAP_INPUT_FMT_BT1120;
	case VCAP_IOC_VI_CH_FMT_BT656DH:
		return VCAP_INPUT_FMT_BT656DH;
#if VCAP_IOC_HAS_CSI
	case VCAP_IOC_VI_CH_FMT_CSI_16BIT:
		return VCAP_INPUT_FMT_CSI_16BIT;
#endif
	default:
		if (latch_dual &&
		    (tdm == VCAP_IOC_VI_TDM_1CH_BYPASS || tdm == VCAP_IOC_VI_TDM_2CH_2P_BYPASS ||
		     tdm == VCAP_IOC_VI_TDM_1CH_2P_DUP ||
		     (tdm == VCAP_IOC_VI_TDM_3CH_2P_MIX1 && ch < 2) ||
		     (tdm == VCAP_IOC_VI_TDM_3CH_2P_MIX2 && ch >= 2)))
			return VCAP_INPUT_FMT_BT656DE;
		return VCAP_INPUT_FMT_BT656;
	}
}

/* ---- motion and tamper detection (docs/vcap316-hw.md 8.1) ---- */

/*
 * The region the driver gives a channel: MBs of 32 above 1080p, else 16
 * (or the user's size), from the origin, x_num capped by the VI's TDM mode,
 * both counts by the host's MB maxima (0: 256).
 */
void vcap_md_region_auto(u32 w, u32 h, u32 user_size, u32 hw_tdm, int sub, u32 x_max,
			 u32 y_max, struct vcap_md_region *r)
{
	u32 cap;

	/*
	 * The vendor compares w * h with 2073599, which would give 1080p 32x32
	 * MBs; its own bring-up of 1080p uses 16 (120 x 67): "above 1080p" [inf]
	 */
	r->size = user_size ? user_size : (w > 2048 || w * h > 1920 * 1080 ? 32 : 16);
	r->x_start = 0;
	r->y_start = 0;
	r->x_num = w / r->size;
	r->y_num = h / r->size;
	switch (hw_tdm) {
	case 1: case 5: cap = 120; break;
	case 2: case 3: case 4: cap = 240; break;
	case 6: cap = sub == 0 ? 240 : 120; break;
	case 7: cap = sub == 2 ? 240 : 120; break;
	default: cap = 256; break;
	}
	if (r->x_num > cap)
		r->x_num = cap;
	x_max = x_max && x_max <= 256 ? x_max : 256;
	y_max = y_max && y_max <= 256 ? y_max : 256;
	if (r->x_num > x_max)
		r->x_num = x_max;
	if (r->y_num > y_max)
		r->y_num = y_max;
}

int vcap_md_region_check(const struct vcap_md_region *r)
{
	if (r->size != 16 && r->size != 32)
		return -1;
	if (r->x_num < 2 || r->x_num > 256 || r->y_num < 2 || r->y_num > 256)
		return -1;
	return 0;
}

u32 vcap_md_reg_start(const struct vcap_md_region *r)
{
	return (r->x_start & 0xff8) | (r->y_start & 0xfff) << 16;
}

u32 vcap_md_reg_mb(const struct vcap_md_region *r)
{
	return (r->size & 0x3f) | (r->size & 0x3f) << 8 | ((r->x_num - 1) & 0xff) << 16 |
	       ((r->y_num - 1) & 0xff) << 24;
}

/* a field of the MD block: register offset in the channel, shift, width */
struct md_field {
	u16 off;
	u8 shift, width;
};

static int md_field(u32 pid, u32 level, struct md_field *f)
{
	u16 l = CH_MD(0x150) + (level & 3) * 0x10;

	switch (pid) {
	case 0: *f = (struct md_field){ CH_MD(0x144), 8, 4 }; return 0;	/* time period */
	case 1: *f = (struct md_field){ CH_MD(0x140), 0, 16 }; return 0;	/* DxDy */
	case 2: *f = (struct md_field){ CH_MD(0x140), 16, 15 }; return 0;	/* TBG */
	case 3: *f = (struct md_field){ CH_MD(0x144), 24, 8 }; return 0;	/* scene change */
	case 4: *f = (struct md_field){ CH_MD(0x14c), 0, 2 }; return 0;	/* output mode */
	case 5: *f = (struct md_field){ l, 0, 15 }; return 0;		/* alpha */
	case 6: *f = (struct md_field){ l, 16, 15 }; return 0;		/* one minus alpha */
	case 7: *f = (struct md_field){ l + 0xc, 18, 14 }; return 0;	/* init weight */
	case 8: *f = (struct md_field){ l + 4, 0, 1 }; return 0;	/* model update */
	case 9: *f = (struct md_field){ l + 4, 1, 5 }; return 0;	/* TB */
	case 10: *f = (struct md_field){ l + 4, 6, 5 }; return 0;	/* sigma */
	case 11: *f = (struct md_field){ l + 4, 11, 5 }; return 0;	/* TG */
	case 12: *f = (struct md_field){ l + 4, 16, 16 }; return 0;	/* prune */
	case 13: *f = (struct md_field){ l + 8, 0, 8 }; return 0;	/* luma diff */
	case 14: *f = (struct md_field){ l + 8, 16, 11 }; return 0;	/* texture diff */
	case 16: *f = (struct md_field){ l + 8, 8, 8 }; return 0;	/* texture ratio */
	case 17: *f = (struct md_field){ l + 0xc, 6, 12 }; return 0;	/* GM MD2 */
	}
	return -1;
}

static u32 field_get(const u32 *r, struct md_field f)
{
	return (r[f.off / 4] >> f.shift) & ((1u << f.width) - 1);
}

static void field_set(u32 *r, struct md_field f, u32 v)
{
	u32 m = ((1u << f.width) - 1) << f.shift;

	r[f.off / 4] = (r[f.off / 4] & ~m) | ((v << f.shift) & m);
}

/* pid 15, the texture threshold: 11 bits, [4:0] in L+8 [31:27], [10:5] in L+0xC [5:0] */
int vcap_md_param_set(u32 *chreg, u32 pid, u32 level, u32 val)
{
	struct md_field f;

	if (level > 3)
		return -1;
	if (pid == 15) {
		u16 l = CH_MD(0x150) + level * 0x10;

		if (val > 0x7ff)
			return -1;
		field_set(chreg, (struct md_field){ l + 8, 27, 5 }, val & 0x1f);
		field_set(chreg, (struct md_field){ l + 0xc, 0, 6 }, val >> 5);
		return 0;
	}
	if (md_field(pid, level, &f) || (f.width < 32 && val >> f.width))
		return -1;
	field_set(chreg, f, val);
	/* alpha and 1 - alpha go together, as the vendor writes them */
	if (pid == 5)
		field_set(chreg, (struct md_field){ f.off, 16, 15 }, 32768 - val);
	return 0;
}

int vcap_md_param_get(const u32 *chreg, u32 pid, u32 level, u32 *val)
{
	struct md_field f;

	if (level > 3)
		return -1;
	if (pid == 15) {
		u16 l = CH_MD(0x150) + level * 0x10;

		*val = field_get(chreg, (struct md_field){ l + 8, 27, 5 }) |
		       field_get(chreg, (struct md_field){ l + 0xc, 0, 6 }) << 5;
		return 0;
	}
	if (md_field(pid, level, &f))
		return -1;
	*val = field_get(chreg, f);
	return 0;
}

static const struct md_field td_fields[VCAP_TD_PARAM_MAX] = {
	{ CH_MD(0x144), 16, 1 },	/* type: 0 edge, 1 intensity */
	{ CH_MD(0x148), 0, 8 },	/* edge texture threshold */
	{ CH_MD(0x148), 8, 8 },	/* edge window threshold */
	{ CH_MD(0x148), 16, 8 },	/* average texture threshold */
	{ CH_MD(0x148), 24, 8 },	/* average window threshold */
};

int vcap_td_param_set(u32 *chreg, u32 pid, u32 val)
{
	if (pid >= VCAP_TD_PARAM_MAX)
		return -1;
	if (pid == 0)
		val = val == 1;		/* 1 intensity, anything else edge */
	else if (val > 0xff)
		return -1;
	field_set(chreg, td_fields[pid], val);
	return 0;
}

int vcap_td_param_get(const u32 *chreg, u32 pid, u32 *val)
{
	if (pid >= VCAP_TD_PARAM_MAX)
		return -1;
	*val = field_get(chreg, td_fields[pid]);
	return 0;
}

/* vcap_md_init's register defaults (bring-up step 17) */
void vcap_md_defaults(u32 *chreg)
{
	int l;

	chreg[CH_MD(0x140) / 4] = 0x73320020;
	chreg[CH_MD(0x144) / 4] = 0x40000a00;
	chreg[CH_MD(0x148) / 4] = 0x4646401e;
	chreg[CH_MD(0x14c) / 4] = 0;
	for (l = 0; l < 4; l++) {
		chreg[(CH_MD(0x150) + l * 0x10) / 4] = 0x7fe00020;
		chreg[(CH_MD(0x154) + l * 0x10) / 4] = 0x00334e72;
		chreg[(CH_MD(0x158) + l * 0x10) / 4] = 0x00007f00;
		chreg[(CH_MD(0x15c) + l * 0x10) / 4] = 0x00800c80;
	}
}

/* EVT and LVL maps: 64-byte rows, 2 bits a MB, 16 MBs a little-endian word */
u32 vcap_md_map_get(const u8 *map, u32 x, u32 y)
{
	const u8 *b = map + y * VCAP_MD_ROW_BYTES + (x / 16) * 4 + (x % 16) / 4;

	return (*b >> ((x % 4) * 2)) & 3;
}

void vcap_md_map_set(u8 *map, u32 x, u32 y, u32 v)
{
	u8 *b = map + y * VCAP_MD_ROW_BYTES + (x / 16) * 4 + (x % 16) / 4;
	u32 sh = (x % 4) * 2;

	*b = (*b & ~(3u << sh)) | (v & 3) << sh;
}
