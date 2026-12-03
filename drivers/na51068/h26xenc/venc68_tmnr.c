// SPDX-License-Identifier: GPL-2.0
/*
 * NA51068's TMNR (the encoder's noise reduction of the source), included
 * by NA51103's venc_codec.c in place of its own (VENC_TMNR_IMPL): the
 * same register fields from 0x1000 to 0x10CC and 0x10F0 as NA51103, but
 * an extra statistics buffer (0x10E8), two more words at 0x10C4 / 0x10C8,
 * other reference-compression tables (0x10FC..0x121B), the dithering at
 * 0x121C..0x1224, other buffer sizes and order, and other defaults.
 * Worked out from the vendor's h26xenc.ko 0.2.76: h26xEnc_wrapTmnrCfg,
 * wrapTmnrInitCfg, wrapTmnrFirstFrame, wrapDitherCfg, setTmnrInitCfg,
 * h26xEnc_queryTmnrPaBufSize and the frame / motion size helpers,
 * h26xenc_reset_tmnr_param's tables (docs/h26x-enc68.md).
 */

/* the luma plane (ycc: compressed reference), as NA51103's */
static u32 tmnr_frm(u32 codec, u32 w, u32 h, u32 ycc)
{
	if (codec == VENC_CODEC_H264) {
		u32 lofs = ALIGN_UP(w, 128);

		return ALIGN_UP(h, 16) * (ycc ? lofs * 3 / 4 : lofs);
	}
	if (!ycc)
		return ALIGN_UP(w, 64) / 64 * (ALIGN_UP(h, 64) / 64) * 0x1000;
	return ALIGN_UP(h, 64) * (ALIGN_UP(w, 64) * 3 / 4);
}

/* motion flags (h26xEnc_queryTmnrPaBufSize's second term) */
static u32 tmnr_mot(u32 codec, u32 w, u32 h)
{
	u32 n;

	if (codec == VENC_CODEC_H264) {
		n = ((ALIGN_UP(h, 16) * ALIGN_UP(w, 16) >> 7) + 7) >> 3;
		return ALIGN_UP(ALIGN_UP(n, 4) * 8, 128);
	}
	n = ALIGN_UP(h, 64) / 64 * (ALIGN_UP(w, 64) / 64);
	return n * 32 + (n & 1 ? 32 : 0);
}

/* the statistics buffer (0x10E8), from the block sizes init[0..3] */
static u32 tmnr_ext(u32 codec, u32 w, u32 h, const u8 *init)
{
	u32 i0 = init[0] ? init[0] : 4, i1 = init[1] ? init[1] : 4;
	u32 i2 = init[2] ? init[2] : 16, i3 = init[3] ? init[3] : 16;

	if (codec == VENC_CODEC_H264) {
		u32 bw = (ALIGN_UP(w, 16) / 16 + i2 - 1) / i2;
		u32 bh = (ALIGN_UP(h, 16) / 16 + i3 - 1) / i3;

		return ALIGN_UP(bw * bh * ((i0 + 7) / i0) * ((i1 + 7) / i1) * 8, 128);
	} else {
		u32 bw = (ALIGN_UP(w, 64) / 64 + i2 - 1) / i2;
		u32 bh = (ALIGN_UP(h, 64) / 64 + i3 - 1) / i3;

		return bw * bh * ((i0 + 31) / i0) * ((i1 + 31) / i1) * 8;
	}
}

static const u8 tmnr68_init[4] = { 4, 4, 16, 16 };

/* h26xEnc_queryTmnrPaBufSize: luma, chroma (half), motion, statistics */
u32 venc_tmnr_size(u32 codec, u32 width, u32 height, u32 ycc, u32 gray)
{
	u32 f = tmnr_frm(codec, width, height, ycc);

	(void)gray;	/* the vendor keeps the chroma buffer for gray too */
	return f + f / 2 + tmnr_mot(codec, width, height) +
	       tmnr_ext(codec, width, height, tmnr68_init);
}

/* h26xEnc_setTmnrInitCfg (no reference FBC): luma, chroma, motion, statistics */
void venc_tmnr_place(struct venc_tmnr *t, u32 codec, u32 width, u32 height,
		     u32 gray, u32 pa)
{
	u32 f = tmnr_frm(codec, width, height, t->ref_cmpr);

	(void)gray;
	t->y = pa;
	t->c = pa + f;
	t->mot = t->c + f / 2;
	t->ext = t->mot + tmnr_mot(codec, width, height);
}

/* h26xenc_reset_tmnr_param: the vendor's tables (gEncTmnrCfg, gEncTmnrYccCfg) */
void venc_tmnr_defaults(struct venc_tmnr *t)
{
	static const u16 y_base[8] = { 146, 147, 107, 110, 102, 104, 104, 104 };
	static const u16 y_std[8] = { 20, 70, 70, 70, 70, 50, 28, 18 };
	static const u16 y_coefb[8] = { 27, 27, 20, 12, 7, 10, 10, 10 };
	static const u16 cb_mean[8] = { 33, 33, 34, 32, 29, 28, 28, 28 };
	static const u16 cr_mean[8] = { 23, 23, 25, 23, 20, 20, 21, 21 };
	static const u16 cb_std[8] = { 10, 9, 10, 10, 9, 9, 9, 9 };
	static const u16 cr_std[8] = { 7, 7, 8, 7, 7, 7, 7, 7 };
	static const u8 lut_y_2d[4] = { 11, 33, 55, 77 };
	static const u8 lut_y_3d1[4] = { 11, 33, 55, 77 };
	static const u8 lut_y_3d2[4] = { 40, 14, 7, 3 };
	static const u8 lut_c_2d[4] = { 11, 33, 55, 77 };
	static const u8 lut_c_3d[4] = { 37, 19, 11, 7 };
	/* reference compression: three tables of the quantiser steps */
	static const u16 ya[16][3] = {
		{ 4681, 2996, 1864 }, { 3641, 2280, 1446 }, { 3277, 2056, 1311 },
		{ 2979, 1872, 1198 }, { 2521, 1589, 1011 }, { 2341, 1477, 932 },
		{ 2048, 1295, 822 }, { 1820, 1152, 729 }, { 1638, 1038, 655 },
		{ 1489, 945, 595 }, { 1260, 794, 505 }, { 1170, 738, 469 },
		{ 1024, 647, 409 }, { 910, 576, 365 }, { 819, 519, 328 },
		{ 585, 371, 234 },
	};
	static const u16 yb[16][3] = {
		{ 28, 35, 45 }, { 36, 46, 58 }, { 40, 51, 64 }, { 44, 56, 70 },
		{ 52, 66, 83 }, { 56, 71, 90 }, { 64, 81, 102 }, { 72, 91, 115 },
		{ 80, 101, 128 }, { 88, 111, 141 }, { 104, 132, 166 },
		{ 112, 142, 179 }, { 128, 162, 205 }, { 144, 182, 230 },
		{ 160, 202, 256 }, { 224, 283, 358 },
	};
	static const u16 yc[8][2] = {
		{ 292, 227 }, { 204, 186 }, { 157, 146 }, { 128, 114 },
		{ 102, 93 }, { 79, 73 }, { 64, 57 }, { 51, 37 },
	};
	u32 given = t->given, en = t->enable;
	u32 mot = t->mot, y = t->y, c = t->c, ext = t->ext;
	u32 i;

	memset(t, 0, sizeof(*t));
	t->given = given;
	t->enable = en;
	t->mot = mot;
	t->y = y;
	t->c = c;
	t->ext = ext;
	memcpy(t->init, tmnr68_init, 4);
	t->r1008_1 = 1;
	t->cmpr16 = t->cmpr17 = t->ref_cmpr = 1;
	t->err_comp = 1;
	t->luma_dn = t->chroma_dn = 1;
	t->avoid_y = 2;
	t->avoid_c = 1;
	t->cw2d = t->cw3d = 1;
	t->blur = 1;
	t->r1000_24 = 80;
	t->y3d = 8;
	t->y2d = 16;
	t->c3d = 16;
	t->c2d = 16;
	t->y_k1 = t->y_k2 = t->c_k1 = t->c_k2 = 8;
	t->y_th2_k1 = t->y_th2_k2 = 8;
	t->r1098[0] = t->r1098[1] = 16;
	t->fcs_str = 4;
	t->fcs_th = 32;
	for (i = 0; i < 8; i++) {
		t->y_base[i] = y_base[i];
		t->y_std[i] = y_std[i];
		t->y_coefa[i] = 0;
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
	memcpy(t->ycc68_a, ya, sizeof(ya));
	memcpy(t->ycc68_b, yb, sizeof(yb));
	memcpy(t->ycc68_c, yc, sizeof(yc));
	t->dith_y = 2;
	t->dith_cb = t->dith_cr = 1;
}

/* h26xEnc_wrapTmnrCfg, wrapTmnrInitCfg, wrapTmnrFirstFrame, wrapDitherCfg */
static void img_tmnr(const struct venc_ctx *c, u32 *img)
{
	const struct venc_tmnr *t = c->tmnr;
	u32 i, first, seed;

	if (!t || !t->given)
		return;
	first = !t->cnt;
	/*
	 * h26xEnc_setRandomSeed: every picture gets a seed (the vendor's
	 * jiffies) for the dithering and the reference compression; here a
	 * value that changes from picture to picture.
	 */
	seed = 0x9E3779B9u * (c->pic_cnt + 1);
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
	venc_setf(img, 0x10C4, t->r10c4[0], 0, 12);
	venc_setf(img, 0x10C4, t->r10c4[1], 16, 12);
	venc_setf(img, 0x10C8, t->r10c4[2], 0, 12);
	venc_setf(img, 0x10C8, t->r10c4[3], 16, 12);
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
	*venc_img_reg(img, 0x10E8) = t->y ? t->ext : 0;
	venc_setf(img, 0x10EC, t->init[2], 0, 8);
	venc_setf(img, 0x10EC, t->init[3], 8, 8);
	venc_setf(img, 0x10EC, t->init[0], 16, 8);
	venc_setf(img, 0x10EC, t->init[1], 24, 8);
	venc_setf(img, 0x10F0, first ? 1 : t->r10f0_14, 14, 1);	/* first frame */
	venc_setf(img, 0x10F0, t->r10f0_15, 15, 2);
	venc_setf(img, 0x10F0, t->err_comp, 17, 1);
	venc_setf(img, 0x10F4, seed, 16, 15);
	venc_setf(img, 0x10F8, seed, 0, 4);
	if (t->ref_cmpr) {
		venc_setf(img, 0x10F4, t->ycc_d, 4, 1);
		venc_setf(img, 0x10F4, t->ycc_c, 8, 1);
		venc_setf(img, 0x10F4, t->ycc_e, 10, 1);
		for (i = 0; i < 16; i++) {
			*venc_img_reg(img, 0x10FC + 8 * i) =
				t->ycc68_a[i][0] | (u32)t->ycc68_a[i][1] << 16;
			*venc_img_reg(img, 0x1100 + 8 * i) = t->ycc68_a[i][2];
			*venc_img_reg(img, 0x119C + 8 * i) =
				t->ycc68_b[i][0] | (u32)t->ycc68_b[i][1] << 16;
			*venc_img_reg(img, 0x11A0 + 8 * i) = t->ycc68_b[i][2];
		}
		for (i = 0; i < 8; i++)
			*venc_img_reg(img, 0x117C + 4 * i) =
				t->ycc68_c[i][0] | (u32)t->ycc68_c[i][1] << 16;
	}
	venc_setf(img, 0x121C, t->dith_en, 4, 1);
	venc_setf(img, 0x121C, t->dith_y, 5, 3);
	venc_setf(img, 0x121C, t->dith_cb, 8, 3);
	venc_setf(img, 0x121C, t->dith_cr, 11, 3);
	*venc_img_reg(img, 0x1220) = seed;
	*venc_img_reg(img, 0x1224) = seed;
}
