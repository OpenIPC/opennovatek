// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests of open_kdrv_venc's hardware-independent part: the bit
 * writer, the parameter sets and slice headers (parsed back by a small
 * reader written from the H.264 / H.265 syntax tables), the register image
 * of a reference configuration, the BSDMA list, the link list and the
 * report.
 */
#include "host.h"
#include "../kdrv_venc/venc_bs.c"
#include "../kdrv_venc/venc_hdr.c"
#include "../kdrv_venc/venc_codec.c"

/* ---- a reader ---- */
struct rd {
	u8 b[512];
	u32 len, pos;
	int err;
};

/* NAL payload (after the NAL header) without emulation prevention */
static void rd_nal(struct rd *r, const u8 *p, u32 len)
{
	u32 i, z = 0;

	r->len = r->pos = 0;
	r->err = 0;
	for (i = 0; i < len; i++) {
		if (z == 2 && p[i] == 3) {
			z = 0;
			continue;
		}
		r->b[r->len++] = p[i];
		z = p[i] ? 0 : z + 1;
	}
}

static u32 u(struct rd *r, u32 n)
{
	u32 v = 0;

	while (n--) {
		if (r->pos >= r->len * 8) {
			r->err = 1;
			return 0;
		}
		v = v << 1 | ((r->b[r->pos >> 3] >> (7 - (r->pos & 7))) & 1);
		r->pos++;
	}
	return v;
}

static u32 ue(struct rd *r)
{
	u32 lz = 0;

	while (!u(r, 1) && !r->err && lz < 32)
		lz++;
	return ((1u << lz) - 1) + u(r, lz);
}

static s32 se(struct rd *r)
{
	u32 k = ue(r);

	return k & 1 ? (s32)((k + 1) / 2) : -(s32)(k / 2);
}

/* the stop bit and zeros to the end */
static int trailing_ok(struct rd *r)
{
	if (u(r, 1) != 1)
		return 0;
	while (r->pos & 7)
		if (u(r, 1))
			return 0;
	return r->pos == r->len * 8;
}

/* next Annex B NAL in p[0..len): start of payload (header), its end */
static int next_nal(const u8 *p, u32 len, u32 *pos, u32 *s, u32 *e)
{
	u32 i = *pos;

	while (i + 3 <= len && !(p[i] == 0 && p[i + 1] == 0 && p[i + 2] == 1))
		i++;
	if (i + 3 > len)
		return 0;
	*s = i + 3;
	for (i = *s; i + 3 <= len; i++)
		if (p[i] == 0 && p[i + 1] == 0 && (p[i + 2] == 1 ||
		    (p[i + 2] == 0 && i + 3 < len && p[i + 3] == 1)))
			break;
	*e = i + 3 <= len ? i : len;
	*pos = *e;
	return 1;
}

/* ---- bit writer ---- */
static void test_bits(void)
{
	u8 buf[16], out[32];
	struct venc_bs bs;
	struct rd r;
	u32 n;

	venc_bs_init(&bs, buf, sizeof(buf));
	venc_bs_ue(&bs, 0);	/* 1 */
	venc_bs_ue(&bs, 1);	/* 010 */
	venc_bs_ue(&bs, 2);	/* 011 */
	venc_bs_ue(&bs, 7);	/* 0001000 */
	venc_bs_se(&bs, -3);	/* ue 6: 00111 */
	CHECK_EQ(bs.bits, 1 + 3 + 3 + 7 + 5);
	CHECK_EQ(buf[0], 0xa6);		/* 1 010 011 0 */
	CHECK_EQ(buf[1], 0x20);		/* 001000 00 */
	CHECK_EQ(buf[2], 0xe0);		/* 111 */
	venc_bs_trailing(&bs);
	CHECK_EQ(bs.bits, 24);
	CHECK_EQ(buf[2], 0xf0);

	venc_bs_init(&bs, buf, sizeof(buf));
	venc_bs_ue(&bs, 0xfffffffe);
	CHECK_EQ(bs.bits, 63);
	memcpy(r.b, buf, 8);
	r.len = 8;
	r.pos = 0;
	r.err = 0;
	CHECK_EQ(ue(&r), 0xfffffffeu);

	venc_bs_init(&bs, buf, 1);
	venc_bs_put(&bs, 0x1ff, 9);
	CHECK(bs.err);

	{
		static const u8 in[] = { 0, 0, 1, 0, 0, 0, 0, 0, 4, 0, 0 };
		static const u8 want[] = { 0, 0, 3, 1, 0, 0, 3, 0, 0, 3, 0, 4,
					   0, 0 };

		n = venc_rbsp_to_ebsp(out, in, sizeof(in));
		CHECK_EQ(n, sizeof(want));
		CHECK(!memcmp(out, want, sizeof(want)));
	}
}

static void base_cfg(struct venc_cfg *c, u32 codec)
{
	memset(c, 0, sizeof(*c));
	c->codec = codec;
	c->width = 320;
	c->height = 240;
	c->gop = 25;
	c->profile_idc = 100;
	c->cabac = 1;
	c->init_i_qp = c->init_p_qp = 30;
	c->min_i_qp = c->min_p_qp = 10;
	c->max_i_qp = c->max_p_qp = 45;
	c->frame_rate = 30000;
	c->vui_en = 1;
	c->video_format = 5;
	c->colour_primaries = c->transfer = c->matrix = 2;
	c->timing_en = 1;
	c->sao_en = 1;
	c->sao_luma = c->sao_chroma = 1;
}

/* ---- H.264 ---- */
static void test_h264_seq(void)
{
	struct venc_cfg cfg;
	struct venc_ctx c;
	struct rd r;
	u32 pos = 0, s, e, nal = 0;

	base_cfg(&cfg, VENC_CODEC_H264);
	cfg.width = 330;		/* cropped: coded 336 */
	CHECK_EQ(venc_ctx_init(&c, &cfg), -2);	/* width not a multiple of 8 */
	cfg.width = 328;
	cfg.height = 244;
	CHECK_EQ(venc_ctx_init(&c, &cfg), 0);
	CHECK_EQ(c.vps_len, 0);
	CHECK_EQ(c.sps_len + c.pps_len, c.seq_len);
	while (next_nal(c.seq_hdr, c.seq_len, &pos, &s, &e)) {
		u8 t = c.seq_hdr[s] & 0x1f;

		CHECK(s >= 4 && c.seq_hdr[s - 4] == 0);	/* 4-byte start codes */
		rd_nal(&r, c.seq_hdr + s + 1, e - s - 1);
		if (t == 7) {
			CHECK_EQ(c.seq_hdr[s], 0x67);
			CHECK_EQ(u(&r, 8), 100);	/* profile */
			u(&r, 8);
			CHECK_EQ(u(&r, 8), c.seq.level_idc);
			CHECK_EQ(ue(&r), 0);
			CHECK_EQ(ue(&r), 1);		/* chroma 4:2:0 */
			ue(&r);
			ue(&r);
			u(&r, 2);
			CHECK_EQ(ue(&r), 12 - 4);	/* log2_max_frame_num */
			CHECK_EQ(ue(&r), 0);		/* poc type */
			CHECK_EQ(ue(&r) + 4, c.seq.log2_max_poc);
			CHECK_EQ(ue(&r), 1);		/* ref frames */
			u(&r, 1);
			CHECK_EQ(ue(&r) + 1, 21);	/* 336 / 16 */
			CHECK_EQ(ue(&r) + 1, 16);	/* 256 / 16 */
			CHECK_EQ(u(&r, 1), 1);		/* frame_mbs_only */
			u(&r, 1);
			CHECK_EQ(u(&r, 1), 1);		/* cropping */
			CHECK_EQ(ue(&r), 0);
			CHECK_EQ(ue(&r), 4);		/* (336 - 328) / 2 */
			CHECK_EQ(ue(&r), 0);
			CHECK_EQ(ue(&r), 6);		/* (256 - 244) / 2 */
			CHECK_EQ(u(&r, 1), 1);		/* VUI */
			CHECK_EQ(u(&r, 1), 0);		/* no SAR */
			u(&r, 1);
			CHECK_EQ(u(&r, 1), 1);
			CHECK_EQ(u(&r, 3), 5);
			CHECK_EQ(u(&r, 1), 0);
			CHECK_EQ(u(&r, 1), 0);		/* colours all 2 */
			u(&r, 1);
			CHECK_EQ(u(&r, 1), 1);		/* timing */
			CHECK_EQ(u(&r, 32), 1000);
			CHECK_EQ(u(&r, 32), 60000);
			u(&r, 1);
			CHECK_EQ(u(&r, 4), 0);
			CHECK(trailing_ok(&r));
		} else if (t == 8) {
			CHECK_EQ(ue(&r), 0);
			CHECK_EQ(ue(&r), 0);
			CHECK_EQ(u(&r, 1), 1);		/* CABAC */
			u(&r, 1);
			CHECK_EQ(ue(&r), 0);
			CHECK_EQ(ue(&r), 0);
			CHECK_EQ(ue(&r), 0);
			CHECK_EQ(u(&r, 3), 0);
			CHECK_EQ(se(&r), 0);
			CHECK_EQ(se(&r), 0);
			CHECK_EQ(se(&r), 0);
			CHECK_EQ(u(&r, 1), 1);		/* deblocking control */
			CHECK_EQ(u(&r, 2), 0);
			CHECK_EQ(u(&r, 1), 1);		/* 8x8 transform */
			CHECK_EQ(u(&r, 1), 0);
			CHECK_EQ(se(&r), 0);
			CHECK(trailing_ok(&r));
		}
		CHECK(!r.err);
		nal++;
	}
	CHECK_EQ(nal, 2);

	/* Baseline: CAVLC, no 8x8 */
	cfg.profile_idc = 66;
	CHECK_EQ(venc_ctx_init(&c, &cfg), 0);
	CHECK_EQ(c.seq.cabac, 0);
	CHECK_EQ(c.seq.trans8x8, 0);
}

static void check_h264_slice(const struct venc_ctx *c, const u8 *p, u32 len,
			     u32 bits, u32 type, u32 frame_num, u32 qp)
{
	struct rd r;
	u32 idr = type == VENC_IDR_SLICE, st;

	CHECK_EQ(p[0], 0);
	CHECK_EQ(p[3], 1);
	CHECK_EQ(p[4] & 0x1f, idr ? 5 : 1);
	CHECK((p[4] >> 5) != 0);
	rd_nal(&r, p + 5, len - 5);
	CHECK_EQ(ue(&r), 0);
	st = ue(&r);
	CHECK_EQ(st, type == VENC_P_SLICE ? 5 : 7);
	CHECK_EQ(ue(&r), 0);
	CHECK_EQ(u(&r, 12), frame_num);
	if (idr)
		ue(&r);
	CHECK_EQ(u(&r, c->seq.log2_max_poc), (frame_num * 2) &
		 ((1u << c->seq.log2_max_poc) - 1));
	if (!idr) {
		CHECK_EQ(u(&r, 1), 0);
		CHECK_EQ(u(&r, 1), 0);
	}
	if (idr)
		CHECK_EQ(u(&r, 2), 0);
	else
		CHECK_EQ(u(&r, 1), 0);
	if (c->seq.cabac && !idr)
		CHECK_EQ(ue(&r), 0);
	CHECK_EQ(se(&r) + 26, (s32)qp);
	CHECK_EQ(ue(&r), 2);			/* disable_db 0: not across slices */
	CHECK_EQ(se(&r), 0);
	CHECK_EQ(se(&r), 0);
	if (c->seq.cabac) {
		while (r.pos & 7)
			CHECK_EQ(u(&r, 1), 1);
		CHECK_EQ(bits, 8);
		CHECK_EQ(r.pos, r.len * 8);
	} else {
		CHECK_EQ(r.pos - (r.len - 1) * 8, bits);
	}
	CHECK(!r.err);
}

static u8 ctl[VENC_CTL_SIZE];

static void test_h264_pictures(void)
{
	struct venc_cfg cfg;
	struct venc_ctx c;
	struct venc_io io;
	struct venc_picinfo pi;
	u32 *bsdma = (u32 *)(ctl + VENC_CTL_BSDMA);
	u32 *img = (u32 *)(ctl + VENC_CTL_IMG);
	u32 i, t, cabac;

	for (cabac = 0; cabac < 2; cabac++) {
		base_cfg(&cfg, VENC_CODEC_H264);
		cfg.gop = 3;
		cfg.profile_idc = cabac ? 77 : 66;
		CHECK_EQ(venc_ctx_init(&c, &cfg), 0);
		c.work_pa = 0x10000000;
		memset(&io, 0, sizeof(io));
		io.src_y = 0x20000000;
		io.src_c = 0x20000000 + 320 * 240;
		io.src_y_lofs = io.src_c_lofs = 320;
		io.bs = 0x30000000;
		io.bs_size = 0x40000;
		io.ctl_pa = 0x40000000;
		io.ctl_va = ctl;
		for (i = 0; i < 7; i++) {
			t = venc_next_type(&c);
			CHECK_EQ(t, i % 3 ? VENC_P_SLICE : VENC_IDR_SLICE);
			CHECK_EQ(venc_prepare(&c, &io, t, 20 + i, &pi), 0);
			CHECK_EQ(pi.qp, 20 + i);
			/* the picture's time-out: 4 x max(3600, 320 x 240 / 256) */
			CHECK_EQ(*venc_img_reg(img, VENC_FRAME_TO) & 0xffffff, 4 * 3600);
			CHECK_EQ(bsdma[0], 1);
			CHECK_EQ(bsdma[1], io.ctl_pa + VENC_CTL_HDR);
			CHECK_EQ(bsdma[2] & 0x0fffffff, pi.hdr_len);
			if (t == VENC_IDR_SLICE) {
				CHECK_EQ(pi.seq_len, c.seq_len);
				CHECK(!memcmp(ctl, c.seq_hdr, c.seq_len));
			} else {
				CHECK_EQ(pi.seq_len, 0);
			}
			check_h264_slice(&c, ctl + pi.seq_len,
					 pi.hdr_len - pi.seq_len, bsdma[2] >> 28,
					 t, i % 3, 20 + i);
			/* the picture's registers */
			CHECK_EQ(*venc_img_reg(img, VENC_INT_EN), INT_EN_JOB);
			CHECK_EQ(*venc_img_reg(img, VENC_FUNC0) & 1, 1);
			CHECK_EQ(*venc_img_reg(img, VENC_QP0) & 0x3f, 20 + i);
			CHECK_EQ(*venc_img_reg(img, VENC_PIC) & 1, t == VENC_P_SLICE);
			CHECK_EQ(*venc_img_reg(img, VENC_REF_Y),
				 *venc_img_reg(img, VENC_REC_Y));
			venc_done(&c, t, 1);
		}
	}

	/* the reference configuration's sequence registers */
	CHECK_EQ(*venc_img_reg(img, VENC_SRC_Y), 0x20000000);
	CHECK_EQ(*venc_img_reg(img, VENC_BSOUT), 0x30000000);
	CHECK_EQ(*venc_img_reg(img, VENC_BSOUT_SIZE), 0x40000);
	CHECK_EQ(*venc_img_reg(img, VENC_BSDMA), 0x40000000 + VENC_CTL_BSDMA);
	CHECK_EQ(*venc_img_reg(img, VENC_SRC_LOFS), (80 << 16) | 80);
	CHECK_EQ(*venc_img_reg(img, VENC_REC_LOFS), (80 << 16) | 80);
	CHECK_EQ(*venc_img_reg(img, VENC_SEQ0), (240 << 16) | 320);
	CHECK_EQ(*venc_img_reg(img, VENC_SEQ1), (240 << 16) | 320);
	CHECK_EQ(*venc_img_reg(img, VENC_FUNC0), 0x04021091);	/* CbCr order bit 17: the vendor default */
	CHECK_EQ(*venc_img_reg(img, VENC_FUNC1), 0x11400000);	/* Main: CABAC, no 8x8 */
	CHECK_EQ(*venc_img_reg(img, VENC_QP1), (45 << 8) | 10);
	CHECK_EQ(*venc_img_reg(img, VENC_ILF0), 0x5);
	CHECK_EQ(*venc_img_reg(img, VENC_RDO0), 0x55505551);	/* the last was an IDR */

	/* a failed picture forces an IDR */
	venc_done(&c, VENC_P_SLICE, 0);
	CHECK_EQ(venc_next_type(&c), VENC_IDR_SLICE);
	/* QP clamped to the range */
	CHECK_EQ(venc_prepare(&c, &io, VENC_IDR_SLICE, 60, &pi), 0);
	CHECK_EQ(pi.qp, 45);
}

/* ---- H.265 ---- */
static void test_h265(void)
{
	struct venc_cfg cfg;
	struct venc_ctx c;
	struct venc_io io;
	struct venc_picinfo pi;
	struct rd r;
	u32 *bsdma = (u32 *)(ctl + VENC_CTL_BSDMA);
	u32 *img = (u32 *)(ctl + VENC_CTL_IMG);
	u32 pos = 0, s, e, i, types = 0, t;

	base_cfg(&cfg, VENC_CODEC_H265);
	cfg.height = 232;		/* coded 240, cropped */
	CHECK_EQ(venc_ctx_init(&c, &cfg), 0);
	CHECK_EQ(c.vps_len + c.sps_len + c.pps_len, c.seq_len);
	while (next_nal(c.seq_hdr, c.seq_len, &pos, &s, &e)) {
		u32 type = (c.seq_hdr[s] >> 1) & 0x3f, j;

		CHECK_EQ(c.seq_hdr[s + 1], 1);
		rd_nal(&r, c.seq_hdr + s + 2, e - s - 2);
		types |= 1u << (type - 32);
		if (type == 33) {
			CHECK_EQ(u(&r, 4), 0);
			CHECK_EQ(u(&r, 3), 0);
			CHECK_EQ(u(&r, 1), 1);
			CHECK_EQ(u(&r, 8), 1);		/* Main */
			CHECK_EQ(u(&r, 32), 0x60000000);
			u(&r, 32);
			u(&r, 16);
			CHECK_EQ(u(&r, 8), c.seq.level_idc);
			CHECK_EQ(ue(&r), 0);
			CHECK_EQ(ue(&r), 1);
			CHECK_EQ(ue(&r), 320);
			CHECK_EQ(ue(&r), 240);
			CHECK_EQ(u(&r, 1), 1);
			CHECK_EQ(ue(&r), 0);
			CHECK_EQ(ue(&r), 0);
			CHECK_EQ(ue(&r), 0);
			CHECK_EQ(ue(&r), 4);		/* (240 - 232) / 2 */
			ue(&r);
			ue(&r);
			CHECK_EQ(ue(&r) + 4, c.seq.log2_max_poc);
			CHECK_EQ(u(&r, 1), 1);
			CHECK_EQ(ue(&r), 1);		/* dpb 2 */
			ue(&r);
			ue(&r);
			CHECK_EQ(ue(&r), 1);
			CHECK_EQ(ue(&r), 2);
			CHECK_EQ(ue(&r), 0);
			CHECK_EQ(ue(&r), 2);
			CHECK_EQ(ue(&r), 0);
			CHECK_EQ(ue(&r), 1);
			CHECK_EQ(u(&r, 2), 0);
			CHECK_EQ(u(&r, 1), 1);		/* SAO */
			CHECK_EQ(u(&r, 1), 0);
			CHECK_EQ(ue(&r), 1);		/* one st RPS */
			CHECK_EQ(ue(&r), 1);
			CHECK_EQ(ue(&r), 0);
			CHECK_EQ(ue(&r), 0);
			CHECK_EQ(u(&r, 1), 1);
			CHECK_EQ(u(&r, 1), 0);		/* no long-term */
			CHECK_EQ(u(&r, 1), 1);		/* TMVP */
			CHECK_EQ(u(&r, 1), 1);
			CHECK_EQ(u(&r, 1), 1);		/* VUI */
			for (j = 0; j < 3; j++)
				u(&r, 1);
			CHECK_EQ(u(&r, 3), 5);
			u(&r, 1);
			CHECK_EQ(u(&r, 1), 1);		/* colour description */
			CHECK_EQ(u(&r, 24), 0x020202);
			CHECK_EQ(u(&r, 5), 0);
			CHECK_EQ(u(&r, 1), 1);		/* timing */
			CHECK_EQ(u(&r, 32), 900000);
			CHECK_EQ(u(&r, 32), 27000000);
			CHECK_EQ(u(&r, 3), 0);
			CHECK_EQ(u(&r, 1), 0);		/* extension */
			CHECK(trailing_ok(&r));
		} else if (type == 34) {
			CHECK_EQ(ue(&r), 0);
			CHECK_EQ(ue(&r), 0);
			CHECK_EQ(u(&r, 7), 0);
			CHECK_EQ(ue(&r), 0);
			CHECK_EQ(ue(&r), 0);
			CHECK_EQ(se(&r), 0);
			CHECK_EQ(u(&r, 2), 0);
			CHECK_EQ(u(&r, 1), 1);		/* cu_qp_delta */
			CHECK_EQ(ue(&r), 2);
			CHECK_EQ(se(&r), 0);
			CHECK_EQ(se(&r), 0);
			CHECK_EQ(u(&r, 6), 0);
			CHECK_EQ(u(&r, 1), 0);		/* across slices */
			CHECK_EQ(u(&r, 1), 1);
			CHECK_EQ(u(&r, 1), 1);
			CHECK_EQ(u(&r, 1), 0);
			CHECK_EQ(se(&r), 0);
			CHECK_EQ(se(&r), 0);
			CHECK_EQ(u(&r, 2), 0);
			CHECK_EQ(ue(&r), 0);
			CHECK_EQ(u(&r, 2), 0);
			CHECK(trailing_ok(&r));
		}
		CHECK(!r.err);
	}
	CHECK_EQ(types, 7);

	c.work_pa = 0x10000000;
	memset(&io, 0, sizeof(io));
	io.src_y = 0x20000000;
	io.src_c = 0x20000000 + 320 * 240;
	io.src_y_lofs = io.src_c_lofs = 320;
	io.bs = 0x30000000;
	io.bs_size = 0x40000;
	io.ctl_pa = 0x40000000;
	io.ctl_va = ctl;
	for (i = 0; i < 4; i++) {
		u32 idr, len, nt;

		t = venc_next_type(&c);
		idr = t == VENC_IDR_SLICE;
		CHECK_EQ(idr, i == 0);
		CHECK_EQ(venc_prepare(&c, &io, t, 32, &pi), 0);
		CHECK_EQ(bsdma[0], 2);
		len = bsdma[2];
		CHECK_EQ(bsdma[3], bsdma[1] + len);
		CHECK_EQ(bsdma[4] & 0xfffff, 1);
		CHECK_EQ(pi.hdr_len, (len + 3) / 4 * 4 + 4);
		CHECK_EQ(*venc_img_reg(img, VENC_HDR_LEN), pi.hdr_len);
		CHECK_EQ(*venc_img_reg(img, VENC_FUNC0) & 1, 0);
		CHECK_EQ(*venc_img_reg(img, VENC_DSF), 0x100100);
		CHECK(*venc_img_reg(img, VENC_ILF1) != 0);
		/* the slice header */
		pos = pi.seq_len;
		CHECK(next_nal(ctl, len, &pos, &s, &e));
		nt = (ctl[s] >> 1) & 0x3f;
		CHECK_EQ(nt, idr ? 19 : 1);
		rd_nal(&r, ctl + s + 2, e - s - 2);
		CHECK_EQ(u(&r, 1), 1);
		if (idr)
			CHECK_EQ(u(&r, 1), 0);
		CHECK_EQ(ue(&r), 0);
		CHECK_EQ(ue(&r), idr ? 2 : 1);
		if (!idr) {
			CHECK_EQ(u(&r, c.seq.log2_max_poc), i);
			CHECK_EQ(u(&r, 1), 1);
			CHECK_EQ(u(&r, 1), 1);		/* TMVP */
		}
		CHECK_EQ(u(&r, 2), 3);			/* SAO luma, chroma */
		if (!idr) {
			CHECK_EQ(u(&r, 1), 0);
			CHECK_EQ(ue(&r), 3);
		}
		CHECK_EQ(se(&r), 6);			/* QP 32 */
		CHECK_EQ(u(&r, 1), 1);
		CHECK_EQ(u(&r, 1), 0);
		CHECK_EQ(se(&r), 0);
		CHECK_EQ(se(&r), 0);
		CHECK(trailing_ok(&r));
		venc_done(&c, t, 1);
	}
	/* QPc table (H.265 Table 8-10) and the weights */
	CHECK_EQ(h265_qpc(29), 29);
	CHECK_EQ(h265_qpc(30), 29);
	CHECK_EQ(h265_qpc(42), 37);
	CHECK_EQ(h265_qpc(43), 37);
	CHECK_EQ(h265_qpc(51), 45);
	CHECK_EQ(h265_sao_weight(30, 0, 1), (h265_lambda[30] / h265_qpw[13] + 2) >> 2);
}

static void test_ll_report(void)
{
	static u32 img[VENC_IMG_WORDS], ll[VENC_LL_WORDS];
	u32 i, n, rpt[VENC_REPORT_WORDS] = { 0 };
	struct venc_cfg cfg;
	struct venc_ctx c;
	struct venc_result res;

	for (i = 0; i < VENC_IMG_WORDS; i++)
		img[i] = 0x1000 + i;
	n = venc_ll_build(ll, img, 5, 0x1234, 0);
	CHECK(n <= VENC_LL_WORDS);
	CHECK(n * 4 + VENC_CTL_LL <= VENC_CTL_IMG);
	CHECK_EQ(ll[0], 0x00500000);
	CHECK_EQ(ll[1], 0x1050088c);		/* 140 words at 0x020 */
	CHECK_EQ(ll[2], 0x1000);		/* the image's first word */
	CHECK_EQ(ll[142], 0x10510051);		/* 81 words at 0x400 */
	CHECK_EQ(ll[143], img[(0x400 - 0x20) / 4]);
	CHECK_EQ(ll[n - 4], 0x20534555);	/* dump 85 words of 0xD14 */
	CHECK_EQ(ll[n - 3], 0x1234);
	CHECK_EQ(ll[n - 2], 0xf0500000);
	CHECK_EQ(ll[n - 1], 0);
	CHECK_EQ(n, 716);			/* the vendor's list length */

	base_cfg(&cfg, VENC_CODEC_H264);
	CHECK_EQ(venc_ctx_init(&c, &cfg), 0);
	rpt[RPT_BS_LEN] = 1234;
	rpt[RPT_QP_SUM] = 300 * 28 + 100;
	rpt[RPT_INTER] = 7;
	venc_report(&c, rpt, 33, &res);
	CHECK_EQ(res.bs_len, 1234);
	CHECK_EQ(res.avg_qp, 28);
	CHECK_EQ(res.inter, 7);
	rpt[RPT_QP_SUM] = 0;
	venc_report(&c, rpt, 33, &res);
	CHECK_EQ(res.avg_qp, 33);
}

/*
 * NA51103's kdrv_venc.ko sizes (h264/h265Enc_queryPaMemSize as
 * h26xenc_start_job and h26xenc_get_mem_size call them), worked out by
 * hand from the binary: a reference frame buffer of each codec and
 * VDOENC_GET_MEM_SIZE's answer.  Sofia's / the App's sizes.
 */
static const struct { u32 w, h, ref264, ref265, get; } vendor103[] = {
	{  960, 1080, 1636672, 1634496, 1632320 },
	{  704,  576,  635648,  634784,  769952 },
	{ 1920, 1080, 3272480, 3268672, 5664832 },
	{ 1280,  720, 1443936, 1538240, 2521280 },
	{ 2560, 1440, 5774720, 6195904, 10373824 },	/* H.265: two tile columns */
	{  720,  576,  693248,  692384,  913568 },
	{  352,  288,  173568,  192640,  229504 },
	{  320,  240,  120704,  128576,  159296 },
};

static void test_layout(void)
{
	struct venc_layout l;
	unsigned int i, codec;

	venc_layout(&l, VENC_CODEC_H264, 1920, 1080, 1);
	CHECK_EQ(l.nfb, 1);
	CHECK_EQ(l.rec_lofs, 1920);
	CHECK_EQ(l.rec_c[0] - l.rec_y[0], 1920 * 1088);
	CHECK(l.total >= 1920 * 1088 * 3 / 2);
	venc_layout(&l, VENC_CODEC_H265, 1920, 1080, 1);
	CHECK_EQ(l.rec_c[0] - l.rec_y[0], 1920 * 1088);
	CHECK(venc_mem_size(1920, 1080, 0, 0, 0) >= l.fb_stride);
	/* three frame buffers (three layers and a long-term picture) */
	venc_layout(&l, VENC_CODEC_H265, 1920, 1080, 3);
	CHECK_EQ(l.nfb, 3);
	CHECK_EQ(l.rec_y[1], l.fb_stride);
	CHECK_EQ(l.colmv[2] - l.rec_y[2], l.colmv[0] - l.rec_y[0]);
	CHECK(l.colmv[0] + 30 * 17 * 256 <= l.fb_size);
	CHECK_EQ(l.ext_off, 3 * l.fb_stride);
	CHECK(l.aux >= l.ext_off && l.rrc[5][1] < l.total);
	CHECK(venc_mem_size(1920, 1080, 2, 10, 0) >= 3 * l.fb_stride);
	CHECK_EQ(venc_mem_size(1920, 1080, 2, 10, 0), 3 * venc_mem_size(1920, 1080, 0, 0, 0));
	CHECK_EQ(venc_default_level(VENC_CODEC_H264, 1920, 1080, 30000), 40);
	CHECK_EQ(venc_default_level(VENC_CODEC_H265, 2560, 1440, 30000), 150);

	/* the vendor's sizes; a frame-buffer block fits the vendor's reference */
	for (i = 0; i < sizeof(vendor103) / sizeof(vendor103[0]); i++) {
		u32 w = vendor103[i].w, h = vendor103[i].h;

		CHECK_EQ(venc_ref_size(VENC_CODEC_H264, w, h), vendor103[i].ref264);
		CHECK_EQ(venc_ref_size(VENC_CODEC_H265, w, h), vendor103[i].ref265);
		CHECK_EQ(venc_vendor_mem_size(w, h, 0), vendor103[i].get);
		for (codec = 0; codec < 2; codec++) {
			venc_layout(&l, codec, w, h, 1);
			CHECK(l.fb_size <= venc_ref_size(codec, w, h));
		}
	}
	/* Sofia's main / sub stream pool buffers (AHB80N16T-LM-V2's libhdal) */
	for (codec = 0; codec < 2; codec++) {
		CHECK(venc_ref_size(codec, 960, 1080) <= 1662976);
		CHECK(venc_ref_size(codec, 704, 576) <= 647168);
	}
	/* VDOENC_GET_MEM_SIZE: the vendor's, but at least a block of ours */
	CHECK_EQ(venc_mem_size(704, 576, 0, 0, 0), 769952);
	venc_layout(&l, VENC_CODEC_H264, 960, 1080, 1);
	CHECK(l.fb_stride > 1632320);			/* the vendor's quirk: */
	CHECK_EQ(venc_mem_size(960, 1080, 0, 0, 0), l.fb_stride);	/* H.264's block */
	/* a tile mode: no tiles in the query */
	CHECK(venc_vendor_mem_size(2560, 1440, 1) < 10373824);
}

/* the blocks apart: each frame buffer's addresses in its own block */
static void test_split(void)
{
	struct venc_cfg cfg;
	struct venc_ctx c;
	struct venc_io io;
	struct venc_picinfo pi;
	u32 *img = (u32 *)(ctl + VENC_CTL_IMG);

	base_cfg(&cfg, VENC_CODEC_H265);
	CHECK_EQ(venc_ctx_init(&c, &cfg), 0);
	c.split = true;
	c.fb_pa[0] = 0x20000000;
	c.ext_pa = 0x30000000;
	memset(&io, 0, sizeof(io));
	io.src_y_lofs = io.src_c_lofs = 320;
	io.ctl_va = ctl;
	CHECK_EQ(venc_prepare(&c, &io, VENC_IDR_SLICE, 30, &pi), 0);
	CHECK_EQ(*venc_img_reg(img, VENC_REC_Y), 0x20000000 + c.lay.rec_y[0]);
	CHECK_EQ(*venc_img_reg(img, VENC_REC_C), 0x20000000 + c.lay.rec_c[0]);
	CHECK_EQ(*venc_img_reg(img, VENC_SIDE_WR), 0x20000000 + c.lay.side[0]);
	CHECK_EQ(*venc_img_reg(img, VENC_COLMV_WR), 0x20000000 + c.lay.colmv[0]);
	CHECK_EQ(*venc_img_reg(img, VENC_H265_AUX), 0x30000000 + c.lay.aux - c.lay.ext_off);
	CHECK(*venc_img_reg(img, VENC_RRC_WR) >= 0x30000000 &&
	      *venc_img_reg(img, VENC_RRC_WR) < 0x30000000 + c.lay.ext_size);
	CHECK_EQ(venc_fb_addr(&c, 0), 0x20000000);
	CHECK_EQ(venc_fb_addr(&c, 1), 0x30000000);
}

static void test_overlay(void)
{
	static struct venc_overlay ov;
	struct venc_cfg cfg;
	struct venc_ctx c;
	struct venc_io io;
	struct venc_picinfo pi;
	struct venc_osg_win w;
	u32 *img = (u32 *)(ctl + VENC_CTL_IMG);
	u32 pt[8] = { 10, 10, 50, 10, 50, 40, 10, 40 };
	u32 far[8] = { 10, 10, 500, 10, 500, 40, 10, 40 };

	base_cfg(&cfg, VENC_CODEC_H264);
	CHECK_EQ(venc_ctx_init(&c, &cfg), 0);
	venc_overlay_defaults(&ov);
	c.ov = &ov;
	memset(&io, 0, sizeof(io));
	io.ctl_va = ctl;
	/* nothing set: no overlay registers */
	CHECK_EQ(venc_prepare(&c, &io, VENC_IDR_SLICE, 30, &pi), 0);
	CHECK_EQ(*venc_img_reg(img, VENC_OSG_MASK), 0);
	CHECK_EQ(*venc_img_reg(img, VENC_OSG_RGB(0)), 0);
	CHECK_EQ(*venc_img_reg(img, VENC_FUNC1) >> 31, 0);

	memset(&w, 0, sizeof(w));
	w.enable = 1;
	w.type = 1;
	w.addr = 0x12345678;
	CHECK_EQ(venc_osg_set(&ov, 2, &w), -1);		/* type 1 */
	w.type = 2;
	w.addr = 0;
	CHECK_EQ(venc_osg_set(&ov, 2, &w), -1);		/* no graphic */
	w.addr = 0x12345678;
	w.width = 64;
	w.height = 32;
	w.lofs_words = 32;
	w.x = 16;
	w.y = 8;
	w.fg_alpha = 255;
	w.qp = -3;
	w.key_en = 1;
	w.key_r = 1;
	w.key_g = 2;
	w.key_b = 3;
	w.key_a = 4;
	CHECK_EQ(venc_osg_set(&ov, 8, &w), -1);
	CHECK_EQ(venc_osg_set(&ov, 2, &w), 0);
	w.x = 300;					/* 300 + 64 > 320 */
	CHECK_EQ(venc_osg_set(&ov, 3, &w), 0);
	CHECK_EQ(venc_mosaic_set(&ov, 16, 32), -1);
	CHECK_EQ(venc_mosaic_set(&ov, 12, 12), -1);
	CHECK_EQ(venc_mosaic_set(&ov, 32, 32), 0);
	CHECK_EQ(venc_mask_set(&ov, 1, 1, 0, 3, 0, 3, pt), -1);	/* line hit 3 */
	CHECK_EQ(venc_mask_set(&ov, 1, 1, 0, 0, 0, 3, pt), 0);
	CHECK_EQ(venc_mask_set(&ov, 2, 1, 1, 1, 100, 0, far), 0);
	CHECK_EQ(venc_prepare(&c, &io, VENC_P_SLICE, 30, &pi), 0);

	/* OSG window 2 (h26xEnc_wrapOsgWinCfg's packing) */
	CHECK_EQ(*venc_img_reg(img, VENC_OSG_WIN(2)), 0x3d23);
	CHECK_EQ(*venc_img_reg(img, VENC_OSG_WIN(2) + 4), 0x12345678);
	CHECK_EQ(*venc_img_reg(img, VENC_OSG_WIN(2) + 8), 0x00200040);
	CHECK_EQ(*venc_img_reg(img, VENC_OSG_WIN(2) + 12), 0x00080010);
	CHECK_EQ(*venc_img_reg(img, VENC_OSG_WIN(2) + 16), 0x0100ff00);
	CHECK_EQ(*venc_img_reg(img, VENC_OSG_WIN(2) + 32), 0x04010203);
	CHECK_EQ(*venc_img_reg(img, VENC_OSG_WIN(3)), 0);	/* outside: left out */
	CHECK_EQ(*venc_img_reg(img, VENC_OSG_RGB(0)), 0x000f4b26);
	CHECK_EQ(*venc_img_reg(img, VENC_FUNC1) >> 31, 1);	/* chroma alpha */
	/* mask 1: a 40x30 rectangle, palette 3 */
	CHECK_EQ(*venc_img_reg(img, VENC_OSG_MASK), 0x2020002a);
	CHECK_EQ(*venc_img_reg(img, VENC_MASK_WIN(1)), 0x01000030);
	CHECK_EQ(*venc_img_reg(img, VENC_MASK_WIN(1) + 4), 0x00280000);
	CHECK_EQ(*venc_img_reg(img, VENC_MASK_WIN(1) + 8), 0x7ffffe70);
	CHECK_EQ(*venc_img_reg(img, VENC_MASK_WIN(1) + 12), 0xffe2);	/* edge 1: a = y1 - y2 = -30, b = 0 */
	CHECK_EQ(*venc_img_reg(img, VENC_MASK_WIN(2)), 0);	/* outside */
	/* palette 0 with the chroma swapped (SourceCbCrIv) */
	CHECK_EQ(*venc_img_reg(img, VENC_MASK_PAL(0)), 0x008080ff);
	CHECK_EQ(*venc_img_reg(img, VENC_MASK_PAL(2)), 0x0055ff4c);
}

static void test_rowrc_aq(void)
{
	struct venc_cfg cfg;
	struct venc_ctx c;
	struct venc_io io;
	struct venc_picinfo pi;
	u32 *img = (u32 *)(ctl + VENC_CTL_IMG);
	u32 rpt[VENC_REPORT_WORDS] = { 0 };
	u32 i, t;

	base_cfg(&cfg, VENC_CODEC_H264);
	CHECK_EQ(venc_ctx_init(&c, &cfg), 0);
	memset(&io, 0, sizeof(io));
	io.ctl_va = ctl;
	/* not given: row RC off, the initEncoder constants only */
	CHECK_EQ(venc_prepare(&c, &io, VENC_IDR_SLICE, 30, &pi), 0);
	CHECK_EQ(*venc_img_reg(img, VENC_RRC0), 0x04900001);
	CHECK_EQ(*venc_img_reg(img, VENC_RRC1), 0x7fc0001e);
	CHECK_EQ(*venc_img_reg(img, VENC_RRC1 + 36), 0);
	/* given (the vendor's parameter defaults), without a target: still off */
	venc_rowrc_vendor(&c.rrc);
	CHECK_EQ(venc_prepare(&c, &io, VENC_IDR_SLICE, 30, &pi), 0);
	CHECK_EQ(*venc_img_reg(img, VENC_RRC0), 0x04912401);
	CHECK_EQ(*venc_img_reg(img, VENC_RRC1), 0x7ff3011e);
	CHECK_EQ(*venc_img_reg(img, VENC_RRC1 + 36), 0x101);
	/* AQ on with the vendor's defaults, I strength 2 */
	CHECK_EQ(*venc_img_reg(img, VENC_AQ0), 0x180823b1);
	CHECK_EQ(*venc_img_reg(img, VENC_AQ1), 0x00033224);
	CHECK_EQ(*venc_img_reg(img, VENC_AQ_TH), 0x03900388);
	CHECK_EQ(*venc_img_reg(img, VENC_AQ_MODE), 1);
	for (i = 0; i < 6; i++) {
		t = venc_next_type(&c);
		c.rc_pred_bits = 80000;
		c.rc_level = t == VENC_P_SLICE ? 2 : 0;
		CHECK_EQ(venc_prepare(&c, &io, t, 30, &pi), 0);
		rpt[RPT_BS_LEN] = 10000;
		rpt[RPT_FRM_COST_LSB] = 1000 + i;
		rpt[RPT_RRC_COEFF] = 0x00030004;
		rpt[RPT_AQ_ACT] = 300 * 40;
		venc_report_update(&c, rpt, t);
		venc_done(&c, t, 1);
	}
	/* the sixth picture: row RC on, targets from 80000 bits */
	CHECK_EQ(*venc_img_reg(img, VENC_RRC0) & 2, 2);
	CHECK_EQ(*venc_img_reg(img, VENC_RRC1 + 4), 500);
	CHECK_EQ(*venc_img_reg(img, VENC_RRC1 + 8), 10000);
	CHECK_EQ(*venc_img_reg(img, VENC_RRC1 + 12), 9700);
	CHECK_EQ(*venc_img_reg(img, VENC_RRC1 + 16), 4);	/* level 2's history */
	CHECK_EQ(*venc_img_reg(img, VENC_RRC_COEFF1), 3);
	CHECK_EQ(*venc_img_reg(img, VENC_RRC1 + 20), 1004);
	CHECK_EQ(*venc_img_reg(img, VENC_AQ0) >> 12 & 15, 2);	/* P strength */
	CHECK_EQ(*venc_img_reg(img, VENC_AQ1) & 63, 40);		/* Aslog2 from the report */
	/* ROI in 16x16 blocks, QP map */
	CHECK_EQ(venc_roi_set(&c, 0, 1, 32, 48, 40, 20, -5, 0), 0);
	CHECK_EQ(venc_roi_set(&c, 1, 1, 300, 0, 40, 20, 0, 0), -1);
	CHECK_EQ(venc_roi_set(&c, 10, 1, 0, 0, 16, 16, 0, 0), -1);
	c.qpmap.enable = 1;
	c.qpmap.addr = 0x1000;
	c.qpmap.lofs = 80;
	c.aq.enable = 0;
	c.rrc.enable = 0;
	CHECK_EQ(venc_prepare(&c, &io, VENC_P_SLICE, 30, &pi), 0);
	CHECK_EQ(*venc_img_reg(img, VENC_RRC0) & 2, 0);
	CHECK_EQ(*venc_img_reg(img, VENC_AQ0) & 1, 0);
	CHECK_EQ(*venc_img_reg(img, VENC_ROI0), 0xa0001);
	CHECK_EQ(*venc_img_reg(img, VENC_ROI_WIN(0)), 0x3b003002);
	CHECK_EQ(*venc_img_reg(img, VENC_ROI_WIN(0) + 4), 0x5005);
	CHECK_EQ(*venc_img_reg(img, VENC_ROI_WIN(1)), 0);
	CHECK_EQ(*venc_img_reg(img, VENC_QPMAP), 0x1000);
	CHECK_EQ(*venc_img_reg(img, VENC_QPMAP_LOFS), 20);
	CHECK_EQ(*venc_img_reg(img, VENC_FUNC0) >> 8 & 1, 1);
}

static void test_slices(void)
{
	struct venc_cfg cfg;
	struct venc_ctx c;
	struct venc_io io;
	struct venc_picinfo pi;
	u32 *bsdma = (u32 *)(ctl + VENC_CTL_BSDMA);
	u32 *img = (u32 *)(ctl + VENC_CTL_IMG);
	struct rd r;
	u32 k, codec;

	for (codec = 0; codec < 2; codec++) {
		u32 h264 = codec == 0, srows = h264 ? 4 : 1, nsl = 4;
		u32 cols = h264 ? 20 : 5, end = 0;

		base_cfg(&cfg, h264 ? VENC_CODEC_H264 : VENC_CODEC_H265);
		CHECK_EQ(venc_ctx_init(&c, &cfg), 0);
		c.slice_rows = srows;
		memset(&io, 0, sizeof(io));
		io.ctl_va = ctl;
		io.ctl_pa = 0x40000000;
		CHECK_EQ(venc_prepare(&c, &io, VENC_IDR_SLICE, 30, &pi), 0);
		CHECK_EQ(pi.slices, nsl);
		CHECK_EQ(bsdma[0], h264 ? nsl : nsl + 1);
		CHECK_EQ(*venc_img_reg(img, VENC_PIC) >> 16, srows);
		for (k = 0; k < nsl; k++) {
			u32 a = bsdma[1 + 2 * k] - io.ctl_pa, len = bsdma[2 + 2 * k] & 0xfffffff;
			u8 *p = ctl + a + (k ? 0 : pi.seq_len);

			CHECK_EQ(a, end);	/* contiguous */
			end = a + len;
			CHECK(p[0] == 0 && p[1] == 0 && p[2] == 0 && p[3] == 1);
			if (h264) {
				rd_nal(&r, p + 5, ctl + end - p - 5);
				CHECK_EQ(ue(&r), k * srows * cols);
			} else {
				rd_nal(&r, p + 6, ctl + end - p - 6);
				CHECK_EQ(u(&r, 1), k == 0);
				u(&r, 1);
				CHECK_EQ(ue(&r), 0);
				if (k)
					CHECK_EQ(u(&r, 5), k * srows * cols);
			}
		}
		if (!h264)
			CHECK_EQ(bsdma[1 + 2 * nsl] - io.ctl_pa, end);
		c.slice_rows = 0;
		CHECK_EQ(venc_prepare(&c, &io, VENC_IDR_SLICE, 30, &pi), 0);
		CHECK_EQ(pi.slices, 1);
		CHECK_EQ(*venc_img_reg(img, VENC_PIC) >> 16, 0);
	}
}

static void test_gdr(void)
{
	struct venc_cfg cfg;
	struct venc_ctx c;
	struct venc_io io;
	struct venc_picinfo pi;
	u32 *img = (u32 *)(ctl + VENC_CTL_IMG);
	/*
	 * 15 MB rows, 4 a picture, period 3: the IDR puts the first sweep 3
	 * pictures on (0-4, 4-8, 8-12, 12-16), the next starts 3 after that
	 */
	static const u32 want[] = { 0, 0, 0, 0x40000, 0x80004, 0xc0008, 0x10000c,
				    0x40000, 0x80004 };
	u32 i, t;

	base_cfg(&cfg, VENC_CODEC_H264);
	cfg.gop = 100;
	CHECK_EQ(venc_ctx_init(&c, &cfg), 0);
	memset(&io, 0, sizeof(io));
	io.ctl_va = ctl;
	venc_gdr_set(&c, 1, 3, 4);
	for (i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
		t = venc_next_type(&c);
		CHECK_EQ(venc_prepare(&c, &io, t, 33, &pi), 0);
		CHECK_EQ(*venc_img_reg(img, VENC_GDR1), want[i]);
		CHECK_EQ(*venc_img_reg(img, VENC_GDR0) & 0xff,
			 want[i] ? (33 << 2) | 3 : 0);
		venc_done(&c, t, 1);
	}
}


/* ---- temporal layers and the long-term reference ---- */

/*
 * A model of the decoder's reference handling, written from the standards
 * (H.264 8.2.4 / 8.2.5: sliding window, MMCO 3, list initialisation and
 * modification; H.265 8.3.2: the RPS, list construction), run over the
 * slice headers the driver writes.  Each P picture's RefPicList0[0] must be
 * the picture the engine reads (the frame buffer at REF_Y), and the DPB
 * must fit the SPS.
 */
#define DPB_MAX 8
struct dpb_pic {
	int used, lt, ltidx;
	u32 fn;		/* H.264 frame_num */
	s32 poc;	/* H.265 PicOrderCnt */
	u32 n;		/* picture number since the start */
};

struct engine_fb {
	u32 addr[4];
	u32 n[4];
	int valid[4];
};

static int fb_find(struct engine_fb *e, u32 addr, int add)
{
	int i;

	for (i = 0; i < 4; i++)
		if (e->valid[i] && e->addr[i] == addr)
			return i;
	if (!add)
		return -1;
	for (i = 0; i < 4; i++)
		if (!e->valid[i]) {
			e->valid[i] = 1;
			e->addr[i] = addr;
			return i;
		}
	return -1;
}

struct h264_sh {
	u32 nri, idr, frame_num, poc_lsb, nreo, reo_idc[4], reo_val[4];
	u32 idr_lt, mmco3, mmco3_diff;
};

static void parse_h264_sh(const struct venc_ctx *c, const u8 *p, u32 len,
			  struct h264_sh *h)
{
	struct rd r;
	u32 st, k;

	memset(h, 0, sizeof(*h));
	CHECK_EQ(p[3], 1);
	h->nri = (p[4] >> 5) & 3;
	h->idr = (p[4] & 0x1f) == 5;
	rd_nal(&r, p + 5, len - 5);
	ue(&r);
	st = ue(&r);
	ue(&r);
	h->frame_num = u(&r, c->seq.log2_max_frm);
	if (h->idr)
		ue(&r);
	h->poc_lsb = u(&r, c->seq.log2_max_poc);
	if (st == 5) {
		CHECK_EQ(u(&r, 1), 0);
		if (u(&r, 1)) {
			for (k = 0; k < 4; k++) {
				u32 idc = ue(&r);

				if (idc == 3)
					break;
				h->reo_idc[k] = idc;
				h->reo_val[k] = ue(&r);
				h->nreo++;
			}
			CHECK(k < 4);
		}
	}
	if (h->nri) {
		if (h->idr) {
			u(&r, 1);
			h->idr_lt = u(&r, 1);
		} else if (u(&r, 1)) {
			u32 mmco;

			while ((mmco = ue(&r)) != 0) {
				CHECK_EQ(mmco, 3);
				h->mmco3 = 1;
				h->mmco3_diff = ue(&r);
				CHECK_EQ(ue(&r), 0);
			}
		}
	}
	CHECK(!r.err);
}

/* H.264: PicNum of a short-term frame */
static s32 h264_picnum(u32 fn, u32 cur, u32 max)
{
	return fn > cur ? (s32)fn - (s32)max : (s32)fn;
}

static int h264_ref0(struct dpb_pic *dpb, const struct h264_sh *h, u32 max_fn)
{
	int list[DPB_MAX], n = 0, i, j, k;
	s32 pred = h->frame_num;

	/* short-term by PicNum descending, then long-term by index ascending */
	for (i = 0; i < DPB_MAX; i++)
		if (dpb[i].used && !dpb[i].lt)
			list[n++] = i;
	for (i = 0; i < n; i++)
		for (j = i + 1; j < n; j++)
			if (h264_picnum(dpb[list[j]].fn, h->frame_num, max_fn) >
			    h264_picnum(dpb[list[i]].fn, h->frame_num, max_fn)) {
				k = list[i];
				list[i] = list[j];
				list[j] = k;
			}
	for (i = 0; i < DPB_MAX; i++)
		if (dpb[i].used && dpb[i].lt)
			list[n++] = i;
	for (k = 0; k < (int)h->nreo; k++) {
		int pick = -1;

		if (h->reo_idc[k] == 0)
			pred -= h->reo_val[k] + 1;
		for (i = 0; i < DPB_MAX; i++) {
			if (!dpb[i].used)
				continue;
			if (h->reo_idc[k] == 2 && dpb[i].lt && dpb[i].ltidx == (int)h->reo_val[k])
				pick = i;
			if (h->reo_idc[k] == 0 && !dpb[i].lt &&
			    h264_picnum(dpb[i].fn, h->frame_num, max_fn) == pred)
				pick = i;
		}
		CHECK(pick >= 0);
		if (pick < 0)
			return -1;
		if (k == 0)
			list[0] = pick;
	}
	return n ? list[0] : -1;
}

static void h264_mark(struct dpb_pic *dpb, const struct h264_sh *h, u32 n,
		      u32 max_refs, u32 max_fn)
{
	int i, cnt = 0, old = -1;

	if (!h->nri)
		return;
	if (h->idr) {
		memset(dpb, 0, sizeof(*dpb) * DPB_MAX);
	} else if (h->mmco3) {
		s32 x = (s32)h->frame_num - (s32)(h->mmco3_diff + 1);

		for (i = 0; i < DPB_MAX; i++)
			if (dpb[i].used && dpb[i].lt && dpb[i].ltidx == 0)
				dpb[i].used = 0;
		for (i = 0; i < DPB_MAX; i++)
			if (dpb[i].used && !dpb[i].lt &&
			    h264_picnum(dpb[i].fn, h->frame_num, max_fn) == x)
				break;
		CHECK(i < DPB_MAX);
		if (i < DPB_MAX)
			dpb[i].lt = 1;
	} else {
		for (i = 0; i < DPB_MAX; i++)
			if (dpb[i].used) {
				cnt++;
				if (!dpb[i].lt && (old < 0 ||
				    h264_picnum(dpb[i].fn, h->frame_num, max_fn) <
				    h264_picnum(dpb[old].fn, h->frame_num, max_fn)))
					old = i;
			}
		if (cnt >= (int)max_refs && old >= 0)
			dpb[old].used = 0;
	}
	for (i = 0; i < DPB_MAX && dpb[i].used; i++)
		;
	CHECK(i < DPB_MAX);
	dpb[i].used = 1;
	dpb[i].lt = h->idr && h->idr_lt;
	dpb[i].ltidx = 0;
	dpb[i].fn = h->frame_num;
	dpb[i].n = n;
	for (i = cnt = 0; i < DPB_MAX; i++)
		cnt += dpb[i].used;
	CHECK(cnt <= (int)max_refs);
}

struct h265_sh {
	u32 idr, tid1, poc_lsb, rps, nlt, lt_lsb, lt_used;
};

static void parse_h265_sh(const struct venc_ctx *c, const u8 *p, u32 len,
			  struct h265_sh *h)
{
	struct rd r;
	u32 n = 0;

	memset(h, 0, sizeof(*h));
	h->idr = ((p[4] >> 1) & 0x3f) == 19;
	CHECK(h->idr || ((p[4] >> 1) & 0x3f) == 1);
	h->tid1 = p[5] & 7;
	rd_nal(&r, p + 6, len - 6);
	CHECK_EQ(u(&r, 1), 1);
	if (h->idr)
		u(&r, 1);
	ue(&r);
	ue(&r);
	if (!h->idr) {
		h->poc_lsb = u(&r, c->seq.log2_max_poc);
		CHECK_EQ(u(&r, 1), 1);
		while ((1u << n) < c->seq.num_st_rps)
			n++;
		h->rps = u(&r, n);
		if (c->seq.lt_present) {
			h->nlt = ue(&r);
			if (h->nlt) {
				CHECK_EQ(h->nlt, 1);
				h->lt_lsb = u(&r, c->seq.log2_max_poc);
				h->lt_used = u(&r, 1);
				CHECK_EQ(u(&r, 1), 0);
			}
		}
	}
	CHECK(!r.err);
}

/* H.265: apply the RPS, give RefPicList0[0] */
static int h265_ref0(const struct venc_ctx *c, struct dpb_pic *dpb,
		     const struct h265_sh *h, s32 poc)
{
	u32 mask = (1u << c->seq.log2_max_poc) - 1, k;
	int keep[DPB_MAX] = { 0 }, cur[DPB_MAX], ncur = 0, lt = -1, i;

	if (h->idr) {
		memset(dpb, 0, sizeof(*dpb) * DPB_MAX);
		return -1;
	}
	CHECK(h->rps < c->seq.num_st_rps);
	for (k = 0; k < c->seq.rps_neg[h->rps]; k++) {
		s32 want = poc + c->seq.rps_delta[h->rps][k];

		for (i = 0; i < DPB_MAX; i++)
			if (dpb[i].used && !dpb[i].lt && dpb[i].poc == want)
				break;
		CHECK(i < DPB_MAX);	/* a picture the RPS names is missing */
		if (i < DPB_MAX) {
			keep[i] = 1;
			cur[ncur++] = i;
		}
	}
	if (h->nlt) {
		for (i = 0; i < DPB_MAX; i++)
			if (dpb[i].used && ((u32)dpb[i].poc & mask) == h->lt_lsb &&
			    !keep[i])
				break;
		CHECK(i < DPB_MAX);
		if (i < DPB_MAX) {
			keep[i] = 1;
			dpb[i].lt = 1;
			if (h->lt_used)
				lt = i;
		}
	}
	for (i = 0; i < DPB_MAX; i++)
		if (!keep[i])
			dpb[i].used = 0;
	return ncur ? cur[0] : lt;
}

static FILE *svc_dump(u32 codec, u32 svc, u32 ltr, u32 pre, u32 multi)
{
	const char *dir = getenv("VENC_DUMP");
	char name[256];

	if (!dir)
		return NULL;
	snprintf(name, sizeof(name), "%s/svc%u_ltr%u_pre%u%s.%s", dir, svc, ltr,
		 pre, multi ? "_tl" : "", codec == VENC_CODEC_H264 ? "h264" : "h265");
	return fopen(name, "wb");
}

static void run_svc_ltr(u32 codec, u32 svc, u32 ltr, u32 pre, u32 multi)
{
	struct venc_cfg cfg;
	struct venc_ctx c;
	struct venc_io io;
	struct venc_picinfo pi;
	struct dpb_pic dpb[DPB_MAX];
	struct engine_fb e;
	u32 *bsdma = (u32 *)(ctl + VENC_CTL_BSDMA);
	u32 *img = (u32 *)(ctl + VENC_CTL_IMG);
	u32 n, t, max_fn = 1u << 12, kp = 0, labels[4] = { 0 }, total = 40;
	s32 poc = 0;
	FILE *f = svc_dump(codec, svc, ltr, pre, multi);
	static const u8 junk[] = { 0x88, 0x84, 0x21, 0xa0, 0x55, 0x55, 0x80 };
	int fails0 = test_failures;

	base_cfg(&cfg, codec);
	cfg.gop = 16;
	cfg.svc = svc;
	cfg.ltr_interval = ltr;
	cfg.ltr_pre_ref = pre;
	cfg.multi_layer = multi;
	CHECK_EQ(venc_ctx_init(&c, &cfg), 0);
	CHECK_EQ(c.lay.nfb, venc_fb_count(svc, ltr));
	CHECK_EQ(c.cfg.ltr_pre_ref, pre && (codec == VENC_CODEC_H265 || ltr > (1u << svc)));
	if (codec == VENC_CODEC_H264)
		CHECK_EQ(c.seq.num_ref_frames, venc_fb_count(svc, ltr));
	c.work_pa = 0x10000000;
	memset(&io, 0, sizeof(io));
	io.src_y = 0x20000000;
	io.src_c = 0x20000000 + 320 * 240;
	io.src_y_lofs = io.src_c_lofs = 320;
	io.bs = 0x30000000;
	io.bs_size = 0x40000;
	io.ctl_pa = 0x40000000;
	io.ctl_va = ctl;
	memset(dpb, 0, sizeof(dpb));
	memset(&e, 0, sizeof(e));
	if (f)
		fwrite(c.seq_hdr, 1, c.seq_len, f);
	for (n = 0; n < total; n++) {
		u32 recout, rec, ref, hl, ltr_frame, label;
		const u8 *h;
		int d = -1, fr;

		if (n == 27)
			c.force_idr = 1;	/* an IDR in the middle of a GOP */
		t = venc_next_type(&c);
		venc_rc_hint(&c, t, &ltr_frame, &label);
		CHECK_EQ(venc_prepare(&c, &io, t, 30, &pi), 0);
		h = ctl + pi.seq_len;
		hl = (bsdma[2] & 0x0fffffff) - pi.seq_len;
		if (f) {
			fwrite(ctl, 1, bsdma[2] & 0x0fffffff, f);
			fwrite(junk, 1, sizeof(junk), f);
		}
		rec = *venc_img_reg(img, VENC_REC_Y);
		ref = *venc_img_reg(img, VENC_REF_Y);
		recout = (*venc_img_reg(img, VENC_PIC) >> 4) & 1;
		/* in place: the same index (a non-reference picture aliases ST0, bit off) */
		if ((*venc_img_reg(img, VENC_PIC) >> 8) & 1)
			CHECK_EQ(rec, ref);
		CHECK_EQ(*venc_img_reg(img, VENC_SIDE_WR) - c.work_pa -
			 c.lay.side[0], rec - c.work_pa - c.lay.rec_y[0]);
		if (t == VENC_IDR_SLICE)
			poc = 0;
		if (codec == VENC_CODEC_H264) {
			struct h264_sh sh;

			parse_h264_sh(&c, h, hl, &sh);
			CHECK_EQ(sh.idr, t == VENC_IDR_SLICE);
			CHECK_EQ(recout, sh.nri != 0);	/* non-reference: no reconstruction */
			CHECK_EQ(sh.poc_lsb, ((u32)poc * 2) & ((1u << c.seq.log2_max_poc) - 1));
			if (t == VENC_P_SLICE)
				d = h264_ref0(dpb, &sh, max_fn);
			if (d >= 0) {
				fr = fb_find(&e, ref, 0);
				CHECK(fr >= 0);
				if (fr >= 0)
					CHECK_EQ(e.n[fr], dpb[d].n);
			} else {
				CHECK(t != VENC_P_SLICE);
			}
			h264_mark(dpb, &sh, n, c.seq.num_ref_frames, max_fn);
		} else {
			struct h265_sh sh;
			u32 cnt = 0, i;

			parse_h265_sh(&c, h, hl, &sh);
			CHECK_EQ(sh.idr, t == VENC_IDR_SLICE);
			if (!sh.idr)
				CHECK_EQ(sh.poc_lsb, (u32)poc & ((1u << c.seq.log2_max_poc) - 1));
			if (!multi)
				CHECK_EQ(sh.tid1, 1);
			else
				CHECK(sh.tid1 >= 1 && sh.tid1 <= c.seq.max_sub_layers_minus1 + 1);
			d = h265_ref0(&c, dpb, &sh, poc);
			if (t == VENC_P_SLICE) {
				CHECK(d >= 0);
				fr = d >= 0 ? fb_find(&e, ref, 0) : -1;
				CHECK(fr >= 0);
				if (fr >= 0 && d >= 0)
					CHECK_EQ(e.n[fr], dpb[d].n);
				/* the engine is told when its reference is the long-term one */
				CHECK_EQ((*venc_img_reg(img, VENC_DSF) >> 16) & 1,
					 d >= 0 && dpb[d].lt);
			}
			for (i = 0; i < DPB_MAX && dpb[i].used; i++)
				;
			dpb[i].used = 1;
			dpb[i].lt = 0;
			dpb[i].poc = poc;
			dpb[i].n = n;
			for (i = 0; i < DPB_MAX; i++)
				cnt += dpb[i].used;
			CHECK(cnt <= c.seq.num_ref_frames);
		}
		/* the key P pictures: every ltr_interval pictures in the GOP */
		CHECK_EQ(pi.kp, t == VENC_P_SLICE && ltr && poc % ltr == 0);
		CHECK_EQ(ltr_frame, ltr && (t == VENC_P_SLICE ? poc % ltr == 0 : ltr_frame));
		kp += pi.kp;
		CHECK(pi.svc_label <= svc);
		labels[pi.svc_label]++;
		if (recout) {
			fr = fb_find(&e, rec, 1);
			CHECK(fr >= 0);
			if (fr >= 0)
				e.n[fr] = n;
		}
		venc_done(&c, t, 1);
		poc++;
	}
	if (f)
		fclose(f);
	if (test_failures != fails0)
		fprintf(stderr, "  (%s svc %u ltr %u pre %u multi %u)\n",
			codec == VENC_CODEC_H264 ? "H.264" : "H.265", svc, ltr, pre, multi);
	CHECK_EQ(!!kp, !!ltr);
	if (svc)
		CHECK(labels[svc] > 0);
	CHECK(fb_find(&e, 0, 0) < 0);
}

static void test_svc_ltr(void)
{
	static const u32 ltrs[][2] = { { 0, 0 }, { 4, 0 }, { 4, 1 }, { 3, 0 }, { 5, 1 } };
	u32 codec, svc, l;

	for (codec = 0; codec < 2; codec++)
		for (svc = 0; svc < 3; svc++)
			for (l = 0; l < sizeof(ltrs) / sizeof(ltrs[0]); l++) {
				run_svc_ltr(codec ? VENC_CODEC_H264 : VENC_CODEC_H265,
					    svc, ltrs[l][0], ltrs[l][1], 0);
				if (!codec)
					run_svc_ltr(VENC_CODEC_H265, svc, ltrs[l][0],
						    ltrs[l][1], 1);
			}
}


/* ---- TMNR ---- */
static void test_tmnr(void)
{
	struct venc_cfg cfg;
	struct venc_ctx c;
	struct venc_io io;
	struct venc_picinfo pi;
	struct venc_tmnr t;
	u32 *img = (u32 *)(ctl + VENC_CTL_IMG);
	u32 off, i;

	/* h26xEnc_queryTmnrPaBufSize: 320x240 */
	CHECK_EQ(venc_tmnr_size(VENC_CODEC_H264, 320, 240, 0, 0), 384 * 240 * 3 / 2 + 640);
	CHECK_EQ(venc_tmnr_size(VENC_CODEC_H264, 320, 240, 1, 1), 288 * 240 + 640);
	CHECK_EQ(venc_tmnr_size(VENC_CODEC_H265, 320, 240, 0, 0), 4 * 5 * 0x1000 * 3 / 2 + 640);
	CHECK_EQ(venc_tmnr_size(VENC_CODEC_H265, 320, 240, 1, 0), 256 * 240 * 3 / 2 + 640);
	/*
	 * libhdal's reference pools hold a channel's frame buffer and its
	 * TMNR buffer sized with reference compression (the default):
	 * AHB80N04R-MH-V3 App 4055040 / 2949120 (1080p H.265 main),
	 * 565248 (704x480 sub); AHB80N16T-LM-V2 Sofia 1662976 / 1269760
	 * (960x1080 main), 647168 (704x576 sub). Uncompressed, the 1080p
	 * TMNR buffer (3149824) needs a main stream's frame-buffer slot.
	 */
	CHECK(venc_ref_size(VENC_CODEC_H265, 1920, 1080) <= 4055040);
	CHECK_EQ(venc_tmnr_size(VENC_CODEC_H265, 1920, 1080, 1, 0), 2366464);
	CHECK(venc_tmnr_size(VENC_CODEC_H265, 1920, 1080, 0, 0) > 2949120);
	CHECK(venc_ref_size(VENC_CODEC_H265, 704, 480) <= 565248);
	CHECK(venc_tmnr_size(VENC_CODEC_H265, 704, 480, 1, 0) <= 565248);
	CHECK(venc_ref_size(VENC_CODEC_H265, 960, 1080) <= 1662976);
	CHECK(venc_tmnr_size(VENC_CODEC_H265, 960, 1080, 1, 0) <= 1269760);
	CHECK(venc_ref_size(VENC_CODEC_H265, 704, 576) <= 647168);
	CHECK(venc_tmnr_size(VENC_CODEC_H265, 704, 576, 1, 0) <= 647168);

	memset(&t, 0, sizeof(t));
	venc_tmnr_defaults(&t);
	base_cfg(&cfg, VENC_CODEC_H264);
	CHECK_EQ(venc_ctx_init(&c, &cfg), 0);
	c.tmnr = &t;
	memset(&io, 0, sizeof(io));
	io.ctl_va = ctl;
	io.ctl_pa = 0x40000000;
	/* not set: nothing programmed */
	CHECK_EQ(venc_prepare(&c, &io, VENC_IDR_SLICE, 30, &pi), 0);
	for (off = 0x1000; off <= 0x112C; off += 4)
		CHECK_EQ(*venc_img_reg(img, off), 0);
	venc_done(&c, VENC_IDR_SLICE, 1);

	t.given = t.enable = 1;
	venc_tmnr_place(&t, VENC_CODEC_H264, 320, 240, 0, 0x50000000);
	CHECK_EQ(t.y, 0x50000000 + 640);
	CHECK_EQ(t.c, 0x50000000 + 640 + 288 * 240);	/* reference compression on by default */
	CHECK_EQ(venc_prepare(&c, &io, VENC_P_SLICE, 30, &pi), 0);
	/* the vendor's defaults, packed as h26xEnc_wrapTmnrCfg does */
	CHECK_EQ(*venc_img_reg(img, 0x1000), 0x5000115b);
	CHECK_EQ(*venc_img_reg(img, 0x1004), 0x08050805);
	CHECK_EQ(*venc_img_reg(img, 0x1008), 0x00070083);	/* on, first frame, compression */
	CHECK_EQ(*venc_img_reg(img, 0x100C), 0x140c0808);
	CHECK_EQ(*venc_img_reg(img, 0x1010), (54 << 16) | 256);
	CHECK_EQ(*venc_img_reg(img, 0x1014), (66 << 16) | 12);
	CHECK_EQ(*venc_img_reg(img, 0x104C), (77 << 16) | 12);
	CHECK_EQ(*venc_img_reg(img, 0x1050), (44 << 16) | 74);
	CHECK_EQ(*venc_img_reg(img, 0x108C), (41 << 16) | 40);
	CHECK_EQ(*venc_img_reg(img, 0x1090), 0x6044290b);	/* 11 41 68 96 */
	CHECK_EQ(*venc_img_reg(img, 0x10A8), 0x03070e28);
	CHECK_EQ(*venc_img_reg(img, 0x1094), 0x0805);
	CHECK_EQ(*venc_img_reg(img, 0x1098), 0x1010);
	CHECK_EQ(*venc_img_reg(img, 0x10CC), 0);
	CHECK_EQ(*venc_img_reg(img, 0x10D0), t.y);
	CHECK_EQ(*venc_img_reg(img, 0x10D4), t.c);
	CHECK_EQ(*venc_img_reg(img, 0x10D8), t.y);
	CHECK_EQ(*venc_img_reg(img, 0x10E0), t.mot);
	CHECK_EQ(*venc_img_reg(img, 0x10EC), 0x04041010);
	CHECK_EQ(*venc_img_reg(img, 0x10F0), 0x24000);
	CHECK_EQ(*venc_img_reg(img, 0x10FC), 0x75614e3a);
	CHECK_EQ(*venc_img_reg(img, 0x1100), 0xc3af9c88);
	CHECK_EQ(*venc_img_reg(img, 0x1104), 0x05040301);
	CHECK_EQ(*venc_img_reg(img, 0x1110), 0x13100f0e);
	CHECK_EQ(*venc_img_reg(img, 0x1124), 0x940);
	venc_done(&c, VENC_P_SLICE, 1);
	/* the second picture is not the first frame */
	CHECK_EQ(venc_prepare(&c, &io, VENC_P_SLICE, 30, &pi), 0);
	CHECK_EQ(*venc_img_reg(img, 0x1008), 0x00070003);
	CHECK_EQ(*venc_img_reg(img, 0x10F0), 0x20000);
	/* the link list sends 0x1000..0x123C */
	{
		static u32 ll[VENC_LL_WORDS];
		u32 n = venc_ll_build(ll, img, 0, 0, 0), k = 0;

		CHECK(n <= VENC_LL_WORDS);
		for (i = 0; i < n; i++)
			if (ll[i] == LL_CMD(LL_OP_WRITE, 0, 0x1000, 143))
				k = i;
		CHECK(k);
		CHECK_EQ(ll[k + 1 + 2], 0x00070003);	/* 0x1008 */
	}
	/* without reference compression: no tables, larger frames */
	t.ref_cmpr = 0;
	venc_tmnr_place(&t, VENC_CODEC_H264, 320, 240, 0, 0x50000000);
	CHECK_EQ(t.c, 0x50000000 + 640 + 384 * 240);
	CHECK_EQ(venc_prepare(&c, &io, VENC_P_SLICE, 30, &pi), 0);
	CHECK_EQ(*venc_img_reg(img, 0x1008) >> 18 & 1, 0);
	CHECK_EQ(*venc_img_reg(img, 0x10FC), 0);
}


/* ---- rotation ---- */
static void test_rotation(void)
{
	struct venc_cfg cfg;
	struct venc_ctx c;
	struct venc_io io;
	struct venc_picinfo pi;
	struct venc_layout l;
	struct rd r;
	u32 *img = (u32 *)(ctl + VENC_CTL_IMG);
	u32 pos = 0, s, e, codec, seen;

	for (codec = 0; codec < 2; codec++) {
		/* 320x240 rotated: coded 240 wide, 320 high (as h26x*enc_set_feature) */
		base_cfg(&cfg, codec ? VENC_CODEC_H265 : VENC_CODEC_H264);
		cfg.rotate = 1;
		cfg.width = 240;
		cfg.height = 320;
		CHECK_EQ(venc_src_width(&cfg), 320);
		CHECK_EQ(venc_src_height(&cfg), 240);
		CHECK_EQ(venc_ctx_init(&c, &cfg), 0);
		memset(&io, 0, sizeof(io));
		io.ctl_va = ctl;
		io.src_y_lofs = io.src_c_lofs = 320;	/* the source's lines */
		CHECK_EQ(venc_prepare(&c, &io, VENC_IDR_SLICE, 30, &pi), 0);
		CHECK_EQ((*venc_img_reg(img, VENC_FUNC0) >> 9) & 3, 1);
		CHECK_EQ(*venc_img_reg(img, VENC_SEQ0), (320 << 16) | 240);
		CHECK_EQ(*venc_img_reg(img, VENC_SEQ1), (320 << 16) | 240);
		CHECK_EQ(*venc_img_reg(img, VENC_SRC_LOFS), (80 << 16) | 80);
		CHECK_EQ(*venc_img_reg(img, VENC_REC_LOFS), (64 << 16) | 64);	/* align64(240) */
		venc_layout(&l, cfg.codec, 240, 320, 1);
		CHECK(venc_mem_size(320, 240, 0, 0, 0) >= l.fb_stride);
		/* the SPS: 240x320 */
		pos = 0;
		seen = 0;
		while (next_nal(c.seq_hdr, c.seq_len, &pos, &s, &e)) {
			if (!codec && (c.seq_hdr[s] & 0x1f) == 7) {
				rd_nal(&r, c.seq_hdr + s + 1, e - s - 1);
				u(&r, 24);
				ue(&r);
				ue(&r); ue(&r); ue(&r); u(&r, 2);
				ue(&r); ue(&r); ue(&r); ue(&r); u(&r, 1);
				CHECK_EQ(ue(&r) + 1, 15);	/* 240 / 16 */
				CHECK_EQ(ue(&r) + 1, 20);	/* 320 / 16 */
				seen = 1;
			}
			if (codec && ((c.seq_hdr[s] >> 1) & 0x3f) == 33) {
				rd_nal(&r, c.seq_hdr + s + 2, e - s - 2);
				u(&r, 8);
				u(&r, 96);	/* profile_tier_level */
				ue(&r);
				ue(&r);
				CHECK_EQ(ue(&r), 240);
				CHECK_EQ(ue(&r), 320);
				seen = 1;
			}
		}
		CHECK(seen);
	}
	/* 208x144 is the smallest source, either way */
	base_cfg(&cfg, VENC_CODEC_H264);
	cfg.rotate = 2;
	cfg.width = 144;
	cfg.height = 208;
	CHECK_EQ(venc_ctx_init(&c, &cfg), 0);
	CHECK_EQ(c.seq.width, 144);
	cfg.height = 200;		/* a 200 wide source */
	CHECK_EQ(venc_ctx_init(&c, &cfg), -2);
	cfg.rotate = 4;
	CHECK_EQ(venc_ctx_init(&c, &cfg), -2);
}

/*
 * A compressed (SCE) source, as h264/h265Enc_wrapPicCfg program it: FUNC_CFG0
 * bits 2 (luma) and 3 (chroma) from the picture's decompression flags, the
 * line offsets as given (HDAL's 3/4 of the width) in words; nothing else
 * changes.  The trigger's check takes a compressed line there.
 */
static void test_sce(void)
{
	struct venc_cfg cfg;
	struct venc_ctx c;
	struct venc_io io;
	struct venc_picinfo pi;
	u32 *img = (u32 *)(ctl + VENC_CTL_IMG);
	u32 codec, func, t;

	for (codec = 0; codec < 2; codec++) {
		base_cfg(&cfg, codec ? VENC_CODEC_H265 : VENC_CODEC_H264);
		cfg.width = 960;
		cfg.height = 1080;
		CHECK_EQ(venc_ctx_init(&c, &cfg), 0);
		memset(&io, 0, sizeof(io));
		io.src_y = 0x13856600;		/* Sofia's 960x1080 SCE frame */
		io.src_c = 0x13856600 + 720 * 1080;
		io.src_y_lofs = io.src_c_lofs = 720;
		io.src_cmpr = 1;
		io.bs = 0x30000000;
		io.bs_size = 0x80000;
		io.ctl_pa = 0x40000000;
		io.ctl_va = ctl;
		t = venc_next_type(&c);
		CHECK_EQ(venc_prepare(&c, &io, t, 30, &pi), 0);
		func = *venc_img_reg(img, VENC_FUNC0);
		CHECK_EQ(func & 0xc, 0xc);
		CHECK_EQ(*venc_img_reg(img, VENC_SRC_Y), 0x13856600);
		CHECK_EQ(*venc_img_reg(img, VENC_SRC_C), 0x13856600 + 720 * 1080);
		CHECK_EQ(*venc_img_reg(img, VENC_SRC_LOFS), (180 << 16) | 180);
		CHECK_EQ(*venc_img_reg(img, VENC_REC_LOFS), (240 << 16) | 240);
		CHECK_EQ(*venc_img_reg(img, VENC_SEQ0), (1080 << 16) | 960);
		/* the picture's time-out above its floor: 4 x 960 x 1080 / 256 */
		CHECK_EQ(*venc_img_reg(img, VENC_FRAME_TO) & 0xffffff, 16200);
		venc_done(&c, t, 1);
		/* the next plain picture clears them, the rest as before */
		io.src_cmpr = 0;
		io.src_y_lofs = io.src_c_lofs = 960;
		t = venc_next_type(&c);
		CHECK_EQ(venc_prepare(&c, &io, t, 30, &pi), 0);
		CHECK_EQ(*venc_img_reg(img, VENC_FUNC0), func & ~0xcu);
		CHECK_EQ(*venc_img_reg(img, VENC_SRC_LOFS), (240 << 16) | 240);
	}

	/* the trigger's line offsets: a compressed line for SCE */
	base_cfg(&cfg, VENC_CODEC_H264);
	cfg.width = 960;
	cfg.height = 1080;
	CHECK_EQ(venc_sce_line(960), 720);
	CHECK_EQ(venc_sce_line(704), 528);
	CHECK_EQ(venc_sce_line(352), 264);
	CHECK_EQ(venc_src_check(&cfg, 960, 960, 0), 0);
	CHECK(venc_src_check(&cfg, 720, 720, 0) < 0);	/* Sofia's "bad frame" */
	CHECK_EQ(venc_src_check(&cfg, 720, 720, 1), 0);
	CHECK_EQ(venc_src_check(&cfg, 960, 960, 1), 0);
	CHECK(venc_src_check(&cfg, 716, 716, 1) < 0);
	CHECK(venc_src_check(&cfg, 722, 720, 1) < 0);
	CHECK(venc_src_check(&cfg, 720, 722, 1) < 0);
	cfg.width = 704;
	cfg.height = 576;
	CHECK_EQ(venc_src_check(&cfg, 528, 528, 1), 0);
	/* rotated: the source's lines (1920 wide, coded 1088x1920) */
	cfg.rotate = 1;
	cfg.width = 1088;
	cfg.height = 1920;
	CHECK_EQ(venc_src_check(&cfg, 1440, 1440, 1), 0);
	CHECK(venc_src_check(&cfg, 1088 * 3 / 4, 816, 1) < 0);
}

/*
 * The reference pool as the AHB80N04R-MH-V3 App fills it (19 buffers), the
 * driver's choices (venc_pool_pick, venc_pool_victims) simulated: the App
 * first sets up all eight channels as 704x480 H.264 (frame buffer, then
 * TMNR), then the four mains again as 1080p H.265 while the subs keep
 * coding, then a 1280x720 H.265 channel with two frame buffers. Every
 * buffer must find a place once channels that were made to give theirs
 * back have taken new ones.
 */
#define POOL_N 19
#define SIM_CHN 9

struct sim {
	struct venc_pool_ent e[POOL_N];
	u32 need[SIM_CHN + 1][4];	/* per channel: what it wants (0: nothing) */
	int lost[SIM_CHN + 1];		/* gave its buffers back: takes them again */
	int fails;
};

static void sim_drop(struct sim *m, u8 user)
{
	int i;

	for (i = 0; i < POOL_N; i++)
		if (m->e[i].owner == user)
			m->e[i].owner = 0;
}

/* one buffer for channel user; reclaim as the driver does when reclaim is set */
static int sim_take(struct sim *m, u8 user, u32 need, int reclaim)
{
	u8 v[16];
	int i, n, k;

	i = venc_pool_pick(m->e, POOL_N, need);
	if (i < 0 && reclaim) {
		n = venc_pool_victims(m->e, POOL_N, need, user, v, 16);
		for (k = 0; k < n && i < 0; k++) {
			sim_drop(m, v[k]);
			m->lost[v[k]] = 1;
			i = venc_pool_pick(m->e, POOL_N, need);
		}
	}
	if (i < 0)
		return -1;
	m->e[i].owner = user;
	m->e[i].need = need;
	return 0;
}

/* channel user sets up again: its buffers back, then all of need[user] */
static void sim_setup(struct sim *m, u8 user, int reclaim)
{
	int k;

	sim_drop(m, user);
	m->lost[user] = 0;
	for (k = 0; k < 4 && m->need[user][k]; k++)
		if (sim_take(m, user, m->need[user][k], reclaim)) {
			m->fails++;
			sim_drop(m, user);
			m->lost[user] = 1;
			return;
		}
}

static int sim_app(int reclaim)
{
	static const u32 sizes[POOL_N] = {
		4055040, 4055040, 4055040, 4055040, 2949120, 2949120, 2949120, 2949120,
		671744, 671744, 671744, 671744, 565248, 565248, 565248, 565248,
		1622016, 1622016, 1179648,
	};
	struct venc_layout l;
	struct sim m;
	u32 d1, d1_t, main_f, main_t, hd_f, hd_t;
	int i, round, again;

	memset(&m, 0, sizeof(m));
	for (i = 0; i < POOL_N; i++)
		m.e[i].size = sizes[i];
	venc_layout(&l, VENC_CODEC_H264, 704, 480, 1);
	d1 = venc_ref_size(VENC_CODEC_H264, 704, 480);
	d1 = d1 > l.fb_size ? d1 : l.fb_size;
	d1_t = venc_tmnr_size(VENC_CODEC_H264, 704, 480, 1, 0);
	venc_layout(&l, VENC_CODEC_H265, 1920, 1080, 1);
	main_f = venc_ref_size(VENC_CODEC_H265, 1920, 1080);
	main_f = main_f > l.fb_size ? main_f : l.fb_size;
	main_t = venc_tmnr_size(VENC_CODEC_H265, 1920, 1080, 1, 0);
	venc_layout(&l, VENC_CODEC_H265, 1280, 720, 2);
	hd_f = venc_ref_size(VENC_CODEC_H265, 1280, 720);
	hd_f = hd_f > l.fb_size ? hd_f : l.fb_size;
	hd_t = venc_tmnr_size(VENC_CODEC_H265, 1280, 720, 1, 0);

	for (i = 1; i <= 8; i++) {
		m.need[i][0] = d1;
		m.need[i][1] = d1_t;
		sim_setup(&m, i, reclaim);
	}
	CHECK_EQ(m.fails, 0);
	for (i = 1; i <= 7; i += 2) {
		m.need[i][0] = main_f;
		m.need[i][1] = main_t;
		sim_setup(&m, i, reclaim);
	}
	m.need[9][0] = hd_f;
	m.need[9][1] = hd_f;
	m.need[9][2] = hd_t;
	sim_setup(&m, 9, reclaim);
	/* channels that gave theirs back take them again at their next picture */
	for (round = 0; round < 8; round++) {
		again = 0;
		for (i = 1; i <= SIM_CHN; i++)
			if (m.lost[i]) {
				again = 1;
				sim_setup(&m, i, reclaim);
			}
		if (!again)
			break;
	}
	for (i = 1; i <= SIM_CHN; i++)
		if (m.lost[i])
			return -1;
	return 0;
}

static void test_pool(void)
{
	struct venc_pool_ent e[4] = {
		{ 4000, 0, 0 }, { 2000, 0, 0 }, { 3000, 0, 0 }, { 0, 0, 0 },
	};
	u8 v[4];

	/* the smallest free one that fits */
	CHECK_EQ(venc_pool_pick(e, 4, 2500), 2);
	CHECK_EQ(venc_pool_pick(e, 4, 1000), 1);
	CHECK_EQ(venc_pool_pick(e, 4, 4001), -1);
	CHECK_EQ(venc_pool_pick(e, 4, 0), 1);		/* a size 0 entry is no buffer */
	/* victims: took it for less than the need, not self, most wasted first */
	e[0].owner = 3; e[0].need = 1000;
	e[1].owner = 2; e[1].need = 2000;		/* too small anyway */
	e[2].owner = 1; e[2].need = 2500;		/* needs as much: kept */
	CHECK_EQ(venc_pool_victims(e, 4, 2500, 9, v, 4), 1);
	CHECK_EQ(v[0], 3);
	e[2].need = 1500;
	CHECK_EQ(venc_pool_victims(e, 4, 2500, 9, v, 4), 2);
	CHECK_EQ(v[0], 3);				/* wastes 3000, 1 wastes 1500 */
	CHECK_EQ(v[1], 1);
	e[2].need = 2500;
	CHECK_EQ(venc_pool_victims(e, 4, 2500, 1, v, 4), 1);
	CHECK_EQ(v[0], 3);
	CHECK_EQ(venc_pool_victims(e, 4, 3500, 9, v, 4), 1);
	/* the App's start-up: two mains are left without a frame buffer unless reclaimed */
	CHECK_EQ(sim_app(0), -1);
	CHECK_EQ(sim_app(1), 0);
}

int main(void)
{
	/* the codec 0x3000 into the window, the wrapper at 0 (vendor h26x_open) */
	CHECK_EQ(VENC_REG_OFS, 0x3000);
	CHECK_EQ(INT_EN_OPEN, 0x12101701);	/* h26x_open, all three vendor builds */
	test_bits();
	test_h264_seq();
	test_h264_pictures();
	test_h265();
	test_ll_report();
	test_layout();
	test_overlay();
	test_rowrc_aq();
	test_slices();
	test_gdr();
	test_svc_ltr();
	test_tmnr();
	test_rotation();
	test_sce();
	test_split();
	test_pool();
	TEST_DONE();
}
