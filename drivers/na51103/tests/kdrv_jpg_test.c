// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_kdrv_jpg: Q table scaling against the IJG formula,
 * the header writer (markers, lengths, alignment padding, rotation and
 * format variants), the parser (round trip, malformed input), the rho
 * quality prediction, the CBR/VBR rate control and the encode register
 * programming against a fake register file.
 */
#include "host.h"
#include "../kdrv_jpg/jpg_logic.h"

/* ---- quantisation ---- */

/* the IJG (libjpeg jcparam.c) scaling, on the natural-order Annex K tables */
static const unsigned ijg_lum[64] = {
	16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55,
	14, 13, 16, 24, 40, 57, 69, 56, 14, 17, 22, 29, 51, 87, 80, 62,
	18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64, 81, 104, 113, 92,
	49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99,
};
static const unsigned ijg_chr[64] = {
	17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99,
	24, 26, 56, 99, 99, 99, 99, 99, 47, 66, 99, 99, 99, 99, 99, 99,
	99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
	99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
};

static unsigned ijg(unsigned base, unsigned q)
{
	long s = q < 50 ? 5000 / q : 200 - q * 2;
	long v = (base * s + 50) / 100;

	return v < 1 ? 1 : v > 255 ? 255 : v;
}

static void test_qtables(void)
{
	u8 qy[64], qc[64];
	unsigned q, i, bad = 0;

	for (q = 1; q <= 100; q++) {
		jpg_gen_qtables(q, qy, qc);
		for (i = 0; i < 64; i++) {
			/* the tables are zig-zag ordered: qy[i] is coefficient zigzag[i] */
			if (qy[i] != ijg(ijg_lum[jpg_zigzag[i]], q) ||
			    qc[i] != ijg(ijg_chr[jpg_zigzag[i]], q))
				bad++;
		}
	}
	CHECK_EQ(bad, 0);
	jpg_gen_qtables(50, qy, qc);
	CHECK(!memcmp(qy, jpg_std_lum_q, 64));
	CHECK(!memcmp(qc, jpg_std_chr_q, 64));
	jpg_gen_qtables(100, qy, qc);
	CHECK_EQ(qy[0], 1);
	CHECK_EQ(qc[63], 1);
	jpg_gen_qtables(1, qy, qc);
	CHECK_EQ(qy[0], 255);	/* 16 * 5000 / 100 clamps */
	jpg_gen_qtables(0, qy, qc);	/* treated as 50 */
	CHECK(!memcmp(qy, jpg_std_lum_q, 64));

	/* nvt_jpegbrc.c: QF/512 */
	jpgbrc_gen_qtable(512, jpg_std_lum_q, qy);
	CHECK(!memcmp(qy, jpg_std_lum_q, 64));
	jpgbrc_gen_qtable(256, jpg_std_lum_q, qy);
	CHECK_EQ(qy[0], 8);
	CHECK_EQ(qy[1], 6);	/* (11 * 256 + 256) >> 9 = 6 */
	jpgbrc_gen_qtable(0, jpg_std_lum_q, qy);
	CHECK_EQ(qy[10], 1);
}

/* ---- header writer / parser ---- */

static u32 find_marker(const u8 *b, u32 len, u8 m)
{
	u32 pos = 2;

	while (pos + 4 <= len && b[pos] == 0xff) {
		if (b[pos + 1] == m)
			return pos;
		if (b[pos + 1] == 0xda)
			return 0;
		pos += 2 + jpg_get16(b + pos + 2);
	}
	return 0;
}

static void test_header(void)
{
	struct jpg_hdr_cfg c;
	struct jpg_hdr_info h;
	u8 qy[64], qc[64], buf[JPG_HDR_MAX];
	u32 len, base, pos;

	jpg_gen_qtables(75, qy, qc);
	memset(&c, 0, sizeof(c));
	c.width = 320;
	c.height = 240;
	c.fmt = JPG_FMT_420;
	c.qy = qy;
	c.qc = qc;
	c.jfif = true;

	/* every start address modulo 4: the scan starts word aligned */
	for (base = 0; base < 4; base++) {
		c.align_base = 0x1000 + base;
		len = jpg_write_header(buf, sizeof(buf), &c);
		CHECK(len > 600);
		CHECK_EQ((base + len) & 3, 0);
		CHECK_EQ(jpg_parse_header(buf, len, &h), JPG_HDR_OK);
		CHECK_EQ(h.header_len, len);
	}
	/* the vendor header (no JFIF, no DRI) is 589 bytes; ours adds 18 */
	c.align_base = 0;
	c.jfif = false;
	len = jpg_write_header(buf, sizeof(buf), &c);
	CHECK_EQ(len, 589 + ((4 - 589 % 4) % 4 ? 4 + (4 - 589 % 4) % 4 : 0));
	c.jfif = true;
	len = jpg_write_header(buf, sizeof(buf), &c);
	CHECK_EQ(buf[0], 0xff);
	CHECK_EQ(buf[1], 0xd8);
	CHECK_EQ(buf[2], 0xff);
	CHECK_EQ(buf[3], 0xe0);
	CHECK(!memcmp(buf + 6, "JFIF", 5));
	pos = find_marker(buf, len, 0xdb);
	CHECK(pos);
	CHECK_EQ(jpg_get16(buf + pos + 2), 132);
	CHECK(!memcmp(buf + pos + 5, qy, 64));
	CHECK(!memcmp(buf + pos + 70, qc, 64));
	pos = find_marker(buf, len, 0xc0);
	CHECK(pos);
	CHECK_EQ(jpg_get16(buf + pos + 5), 240);
	CHECK_EQ(jpg_get16(buf + pos + 7), 320);
	CHECK_EQ(buf[pos + 11], 0x22);
	pos = find_marker(buf, len, 0xc4);
	CHECK_EQ(jpg_get16(buf + pos + 2), 0x1a2);
	CHECK_EQ(find_marker(buf, len, 0xdd), 0);
	CHECK_EQ(buf[len - 14], 0xff);
	CHECK_EQ(buf[len - 13], 0xda);

	CHECK_EQ(jpg_parse_header(buf, len, &h), JPG_HDR_OK);
	CHECK_EQ(h.width, 320);
	CHECK_EQ(h.height, 240);
	CHECK_EQ(h.fmt, JPG_FMT_420);
	CHECK_EQ(h.ncomp, 3);
	CHECK_EQ(h.restart, 0);
	CHECK(h.q[0] && !memcmp(h.q[0], qy, 64));
	CHECK(h.q[1] && !memcmp(h.q[1], qc, 64));
	CHECK(h.dc_bits[0] && !memcmp(h.dc_bits[0], jpg_dc_lum_bits, 16));
	CHECK(h.ac_vals[1] && !memcmp(h.ac_vals[1], jpg_ac_chr_vals, 162));
	CHECK_EQ(h.comp_q[1], 1);
	CHECK_EQ(h.comp_td[2], 1);

	/* 4:2:2, restart interval, odd size */
	c.fmt = JPG_FMT_422;
	c.restart = 20;
	c.width = 1921;
	c.height = 1079;
	len = jpg_write_header(buf, sizeof(buf), &c);
	CHECK(find_marker(buf, len, 0xdd));
	CHECK_EQ(jpg_parse_header(buf, len, &h), JPG_HDR_OK);
	CHECK_EQ(h.fmt, JPG_FMT_422);
	CHECK_EQ(h.restart, 20);
	CHECK_EQ(h.width, 1921);

	/* Y only */
	c.fmt = JPG_FMT_400;
	c.restart = 0;
	len = jpg_write_header(buf, sizeof(buf), &c);
	CHECK(len);
	CHECK_EQ(jpg_parse_header(buf, len, &h), JPG_HDR_OK);
	CHECK_EQ(h.fmt, JPG_FMT_400);
	CHECK_EQ(h.ncomp, 1);

	/* invalid configurations */
	c.fmt = 7;
	CHECK_EQ(jpg_write_header(buf, sizeof(buf), &c), 0);
	c.fmt = JPG_FMT_420;
	c.width = 0;
	CHECK_EQ(jpg_write_header(buf, sizeof(buf), &c), 0);
	c.width = 320;
	CHECK_EQ(jpg_write_header(buf, 100, &c), 0);	/* no room */
}

/*
 * The decode's output size from a parsed header, in 64 bits: the largest
 * SOF, 65528 x 65528, aligns to 65536 x 65536, whose Y size alone is 2^32
 * (0 in 32 bits, which let any output buffer pass).
 */
static void test_dec_out_size(void)
{
	struct jpg_hdr_cfg c;
	struct jpg_hdr_info h;
	u8 qy[64], qc[64], buf[JPG_HDR_MAX];
	u32 len;

	jpg_gen_qtables(75, qy, qc);
	memset(&c, 0, sizeof(c));
	c.fmt = JPG_FMT_420;
	c.qy = qy;
	c.qc = qc;
	c.width = 1920;
	c.height = 1080;
	len = jpg_write_header(buf, sizeof(buf), &c);
	CHECK_EQ(jpg_parse_header(buf, len, &h), JPG_HDR_OK);
	CHECK_EQ(jpg_dec_out_size(&h), 1920ull * 1088 * 3 / 2);
	c.width = 65528;
	c.height = 65528;
	len = jpg_write_header(buf, sizeof(buf), &c);
	CHECK(len > 0);
	CHECK_EQ(jpg_parse_header(buf, len, &h), JPG_HDR_OK);
	CHECK_EQ(h.width, 65528);
	CHECK_EQ(h.height, 65528);
	CHECK_EQ((u32)(((h.width + 63) & ~63u) * ((h.height + 15) & ~15u)), 0);	/* the old wrap */
	CHECK_EQ(jpg_dec_out_size(&h), 6442450944ull);
	CHECK(jpg_dec_out_size(&h) > 0xffffffffull);	/* above any raw_size */
	h.width = 65535;	/* the most a SOF can say */
	h.height = 1;
	CHECK_EQ(jpg_dec_out_size(&h), 65536ull * 16 * 3 / 2);
}

static void test_parse_bad(void)
{
	struct jpg_hdr_cfg c;
	struct jpg_hdr_info h;
	u8 qy[64], qc[64], buf[JPG_HDR_MAX], bad[JPG_HDR_MAX];
	u32 len, pos, i;

	jpg_gen_qtables(50, qy, qc);
	memset(&c, 0, sizeof(c));
	c.width = 640;
	c.height = 480;
	c.fmt = JPG_FMT_420;
	c.qy = qy;
	c.qc = qc;
	len = jpg_write_header(buf, sizeof(buf), &c);

	/* truncated at every length: never OK, never past the end */
	for (i = 0; i < len; i++)
		CHECK(jpg_parse_header(buf, i, &h) != JPG_HDR_OK);
	memcpy(bad, buf, len);
	bad[1] = 0xd9;
	CHECK_EQ(jpg_parse_header(bad, len, &h), JPG_HDR_ER_SOI_NF);
	/* progressive */
	memcpy(bad, buf, len);
	pos = find_marker(bad, len, 0xc0);
	bad[pos + 1] = 0xc2;
	CHECK_EQ(jpg_parse_header(bad, len, &h), JPG_HDR_ER_SOF_NBL);
	/* 12-bit */
	memcpy(bad, buf, len);
	bad[pos + 4] = 12;
	CHECK_EQ(jpg_parse_header(bad, len, &h), JPG_HDR_ER_SOF_P);
	/* 16-bit Q table */
	memcpy(bad, buf, len);
	pos = find_marker(bad, len, 0xdb);
	bad[pos + 4] = 0x10;
	CHECK_EQ(jpg_parse_header(bad, len, &h), JPG_HDR_ER_DQT_TYPE);
	/* DQT length past the end */
	memcpy(bad, buf, len);
	bad[pos + 2] = 0x7f;
	CHECK_EQ(jpg_parse_header(bad, len, &h), JPG_HDR_ER_DQT_LEN);
	/* Huffman table class 2 */
	memcpy(bad, buf, len);
	pos = find_marker(bad, len, 0xc4);
	bad[pos + 4] = 0x20;
	CHECK_EQ(jpg_parse_header(bad, len, &h), JPG_HDR_ER_DHT_TYPE);
	/* DHT counts larger than the segment */
	memcpy(bad, buf, len);
	bad[pos + 5 + 15] = 0xff;
	CHECK(jpg_parse_header(bad, len, &h) != JPG_HDR_OK);
	/* 2 components */
	memcpy(bad, buf, len);
	pos = find_marker(bad, len, 0xc0);
	bad[pos + 9] = 2;
	CHECK_EQ(jpg_parse_header(bad, len, &h), JPG_HDR_ER_SOF_NC);
	/* 4:4:4 parses, as a format the engine lacks */
	memcpy(bad, buf, len);
	bad[pos + 11] = 0x11;
	CHECK_EQ(jpg_parse_header(bad, len, &h), JPG_HDR_OK);
	CHECK_EQ(h.fmt, JPG_FMT_OTHER);
	/* SOS before SOF */
	{
		static const u8 sos_first[] = { 0xff, 0xd8, 0xff, 0xda, 0x00, 0x08, 1, 1, 0, 0, 63, 0 };

		CHECK(jpg_parse_header(sos_first, sizeof(sos_first), &h) != JPG_HDR_OK);
	}
	/* zero-length segment */
	{
		static const u8 zero[] = { 0xff, 0xd8, 0xff, 0xe0, 0x00, 0x00, 0xff, 0xd9 };

		CHECK_EQ(jpg_parse_header(zero, sizeof(zero), &h), JPG_HDR_ER_MARKER);
	}
	/* a stray EOI before SOS */
	{
		static const u8 eoi[] = { 0xff, 0xd8, 0xff, 0xd9, 0x00, 0x00 };

		CHECK_EQ(jpg_parse_header(eoi, sizeof(eoi), &h), JPG_HDR_ER_MARKER);
	}
}

/* ---- rate control ---- */

static void test_predict(void)
{
	/* rho (zero coefficients) grows with QF; a frame over target needs a larger QF */
	u32 rho[7] = { 10000, 20000, 35000, 50000, 70000, 90000, 110000 };
	int res;
	u32 qf;

	qf = jpgbrc_predict_quality(320, 240, JPG_FMT_420, 8000, 256, 10000, rho, &res);
	CHECK_EQ(res, JPGBRC_RESULT_OK);
	CHECK(qf > 256);	/* QF scales the table up: coarser */
	qf = jpgbrc_predict_quality(320, 240, JPG_FMT_420, 20000, 256, 10000, rho, &res);
	CHECK(qf < 256);
	/* on target: QF unchanged (target rho = current rho at 1 QF) */
	qf = jpgbrc_predict_quality(320, 240, JPG_FMT_420, 10000, 256, 10000, rho, &res);
	CHECK(qf >= 255 && qf <= 257);
	/* all-zero rho counters (no hardware): overflow, clamped */
	memset(rho, 0, sizeof(rho));
	qf = jpgbrc_predict_quality(320, 240, JPG_FMT_420, 5000, 256, 10000, rho, &res);
	CHECK_EQ(qf, JPGBRC_QUALITY_MAX);
	CHECK_EQ(res, JPGBRC_RESULT_OVERFLOW);
	/* nothing to predict from */
	qf = jpgbrc_predict_quality(320, 240, JPG_FMT_420, 0, 77, 10000, rho, &res);
	CHECK_EQ(qf, 77);
}

static void test_rc(void)
{
	struct jpg_rc rc;
	u32 q, i, prev;

	memset(&rc, 0, sizeof(rc));
	/* disabled: the frame's own quality, clamped */
	CHECK_EQ(jpg_rc_quality(&rc, 70), 70);
	CHECK_EQ(jpg_rc_quality(&rc, 0), 1);
	CHECK_EQ(jpg_rc_quality(&rc, 300), 100);

	/* CBR, 30 fps, 240 kbit/s -> 1000 bytes a frame, +-5 % */
	jpg_rc_set(&rc, 1, 60, 0, 20, 90, 240000, 30, 1);
	q = jpg_rc_quality(&rc, 10);
	CHECK_EQ(q, 60);
	CHECK_EQ(rc.target, 1000);
	CHECK_EQ(rc.ubound, 1050);
	CHECK_EQ(rc.lbound, 950);
	CHECK_EQ(rc.period, 30);
	/* too big: -2 a frame down to min 20 */
	for (i = 0; i < 30; i++) {
		jpg_rc_update(&rc, 5000, 320, 240, JPG_FMT_420, NULL);
		q = jpg_rc_quality(&rc, 10);
	}
	CHECK_EQ(q, 20);
	/* too small: +2 a frame up to max 90 */
	for (i = 0; i < 50; i++) {
		jpg_rc_update(&rc, 100, 320, 240, JPG_FMT_420, NULL);
		q = jpg_rc_quality(&rc, 10);
	}
	CHECK_EQ(q, 90);
	/* inside the band: unchanged */
	jpg_rc_update(&rc, 1000, 320, 240, JPG_FMT_420, NULL);
	CHECK_EQ(jpg_rc_quality(&rc, 10), 90);
	/* the byte-rate window holds the last 30 frames */
	CHECK_EQ(rc.num, 30);
	CHECK_EQ(rc.byterate, 29 * 100 + 1000);
	/* no limits: the BRC2 bounds 5..99 */
	jpg_rc_set(&rc, 1, 50, 0, 0, 0, 240000, 30, 1);
	CHECK_EQ(rc.min_q, 0);
	for (i = 0; i < 60; i++) {
		jpg_rc_quality(&rc, 10);
		jpg_rc_update(&rc, 100000, 320, 240, JPG_FMT_420, NULL);
	}
	CHECK_EQ(jpg_rc_quality(&rc, 10), 5);
	/* min > max: forced to 1..100 (the vendor's rule) */
	jpg_rc_set(&rc, 1, 50, 0, 80, 20, 240000, 30, 1);
	CHECK_EQ(rc.min_q, 1);
	CHECK_EQ(rc.max_q, 100);
	/* frame rate 0: 30 fps */
	jpg_rc_set(&rc, 1, 50, 0, 0, 0, 240000, 0, 0);
	jpg_rc_quality(&rc, 10);
	CHECK_EQ(rc.target, 1000);

	/* VBR: fixed quality until a second of frames is over budget */
	jpg_rc_set(&rc, 1, 70, 1, 10, 90, 240000, 30, 1);
	for (i = 0; i < 29; i++) {
		CHECK_EQ(jpg_rc_quality(&rc, 10), 70);
		jpg_rc_update(&rc, 2000, 320, 240, JPG_FMT_420, NULL);
	}
	CHECK(!rc.vbr_cbr);		/* window not full yet */
	CHECK_EQ(jpg_rc_quality(&rc, 10), 70);
	jpg_rc_update(&rc, 2000, 320, 240, JPG_FMT_420, NULL);
	CHECK(rc.vbr_cbr);		/* 60000 > 30000 bytes */
	prev = jpg_rc_quality(&rc, 10);
	CHECK_EQ(prev, 70);
	jpg_rc_update(&rc, 2000, 320, 240, JPG_FMT_420, NULL);
	CHECK_EQ(jpg_rc_quality(&rc, 10), 68);
	/* small frames again: CBR climbs past the VBR quality -> back to VBR */
	jpg_rc_update(&rc, 10, 320, 240, JPG_FMT_420, NULL);
	CHECK(rc.vbr_cbr);		/* 70: not above the VBR quality yet */
	jpg_rc_update(&rc, 10, 320, 240, JPG_FMT_420, NULL);
	CHECK(!rc.vbr_cbr);		/* 72 */
	CHECK_EQ(jpg_rc_quality(&rc, 10), 70);
	/* a new setting resets the state */
	jpg_rc_set(&rc, 1, 40, 0, 0, 0, 480000, 25, 1);
	CHECK_EQ(jpg_rc_quality(&rc, 10), 40);
	CHECK_EQ(rc.num, 0);
	CHECK_EQ(rc.target, 2400);
}

/* ---- encode programming ---- */

static u32 regs[JPG_REG_SIZE / 4];
static u32 lut_q[32], lut_h[256], nq, nh;

static int run(const struct jpg_enc_job *j)
{
	static struct jpg_write w[JPG_ENC_MAX_WRITES];
	u32 sel = 0;
	int i, n;

	memset(regs, 0, sizeof(regs));
	nq = nh = 0;
	if (jpg_enc_check(j))
		return -1;
	n = jpg_enc_program(j, w);
	CHECK(n > 0 && n <= JPG_ENC_MAX_WRITES);
	for (i = 0; i < n; i++) {
		CHECK(w[i].off < JPG_REG_SIZE && !(w[i].off & 3));
		CHECK(w[i].off != JPG_CTRL);	/* start is the driver's */
		if (w[i].off == JPG_LUT)
			sel = (w[i].val >> JPG_LUT_SEL_SHIFT) & 0xf;
		if (w[i].off == JPG_LUT_DATA) {
			if (sel == JPG_LUT_SEL_QUANT && nq < 32)
				lut_q[nq++] = w[i].val;
			else if (sel == JPG_LUT_SEL_HUFFMAN && nh < 256)
				lut_h[nh++] = w[i].val;
			else
				CHECK(0);
		}
		regs[w[i].off / 4] = w[i].val;
	}
	CHECK_EQ(w[n - 1].off, JPG_CFG);	/* CFG last */
	return n;
}

#define R(off) regs[(off) / 4]

static void test_program(void)
{
	struct jpg_enc_job j;
	u8 qy[64], qc[64];
	u32 cfg;

	jpg_gen_qtables(50, qy, qc);
	memset(&j, 0, sizeof(j));
	j.width = 320;
	j.height = 240;
	j.fmt = JPG_FMT_420;
	j.y_pa = 0x01000000;
	j.c_pa = 0x01012c00;
	j.y_lofs = 320;
	j.c_lofs = 320;
	j.bs_pa = 0x02000260;
	j.bs_len = 0x10000;
	j.qy = qy;
	j.qc = qc;
	CHECK(run(&j) > 0);
	/* the quantisation tables, 4 bytes a word, little endian, zig-zag */
	CHECK_EQ(nq, 32);
	CHECK_EQ(lut_q[0], 16 | 11 << 8 | 12 << 16 | 14u << 24);
	CHECK_EQ(lut_q[16], 17 | 18 << 8 | 18 << 16 | 24u << 24);
	/* the Huffman table: 81 + 7 + 81 + 6 words */
	CHECK_EQ(nh, 175);
	CHECK_EQ(lut_h[0], 0x0100 | 0x0101u << 16);
	CHECK_EQ(lut_h[81], 0x0100 | 0x0202u << 16);
	CHECK_EQ(lut_h[174], 0x09FE | 0x0AFEu << 16);
	CHECK_EQ(R(JPG_LUT), 0);			/* access closed */
	CHECK_EQ(R(JPG_DATA_SIZE), 19 | 14 << 16);	/* 20 x 15 MCUs */
	CHECK_EQ(R(JPG_MCU), 299);
	CHECK_EQ(R(JPG_Y_LOFS), 319);
	CHECK_EQ(R(JPG_UV_LOFS), 319);
	CHECK_EQ(R(JPG_Y_STADR), 0x01000000);
	CHECK_EQ(R(JPG_UV_STADR), 0x01012c00);
	CHECK_EQ(R(JPG_BS_STADR), 0x02000260);
	CHECK_EQ(R(JPG_BS_BUFLEN), 0x10000);
	CHECK_EQ(R(JPG_BS_ADDR_H), 0x100);
	CHECK_EQ(R(JPG_BS), JPG_BS_OUT_EN | JPG_BS_BURST64);
	CHECK_EQ(R(JPG_INT_EN), JPG_INT_FRAME_END | JPG_INT_BS_FULL | JPG_INT_DECMP_ERR);
	CHECK_EQ(R(JPG_PAD), 0);
	cfg = R(JPG_CFG);
	CHECK_EQ(cfg & JPG_CFG_DEC, 0);
	CHECK_EQ((cfg >> JPG_CFG_FMT_Y_SHIFT) & 3, 3);	/* 4 Y blocks */
	CHECK(cfg & JPG_CFG_COMP3);
	CHECK(cfg & JPG_CFG_EOF_EN);
	CHECK(cfg & JPG_CFG_NEW_DMA);
	CHECK_EQ(cfg & (JPG_CFG_RSTR_EN | JPG_CFG_ROT_MASK | JPG_CFG_UV_SWAP), 0);
	/* encode, 4 Y + 1 U + 1 V, 3 components, EOF, new image DMA */
	CHECK_EQ(cfg, 0x02134000);

	/* 4:2:2, restart, 1080 lines: 16x8 MCUs */
	j.fmt = JPG_FMT_422;
	j.width = 1920;
	j.height = 1080;
	j.y_lofs = j.c_lofs = 1920;
	j.restart = 10;
	j.uv_swap = true;
	CHECK(run(&j) > 0);
	CHECK_EQ(R(JPG_DATA_SIZE), 119 | 134 << 16);
	CHECK_EQ(R(JPG_RSTR), 9);
	cfg = R(JPG_CFG);
	CHECK_EQ((cfg >> JPG_CFG_FMT_Y_SHIFT) & 3, 1);
	CHECK(cfg & JPG_CFG_RSTR_EN);
	CHECK(cfg & JPG_CFG_UV_SWAP);

	/* 4:2:0 1080: padding 8 lines; 180 degrees: start 8 lines up */
	j.fmt = JPG_FMT_420;
	j.restart = 0;
	j.uv_swap = false;
	j.rotate = 3;
	CHECK(run(&j) > 0);
	CHECK_EQ(R(JPG_PAD), 8 << 16);
	CHECK_EQ(R(JPG_Y_STADR), 0x01000000 - 1920 * 8);
	CHECK_EQ(R(JPG_UV_STADR), 0x01012c00 - 1920 * 4);
	CHECK_EQ((R(JPG_CFG) & JPG_CFG_ROT_MASK) >> JPG_CFG_ROT_SHIFT, 3);
	/* 90 degrees: right / bottom padding swap */
	j.rotate = 1;
	CHECK(run(&j) > 0);
	CHECK_EQ(R(JPG_PAD), 8);
	CHECK_EQ(R(JPG_Y_STADR), 0x01000000);

	/* rejected */
	j.rotate = 0;
	j.y_lofs = 1918;	/* not a multiple of 4 */
	CHECK_EQ(run(&j), -1);
	j.y_lofs = 1600;	/* shorter than a line */
	CHECK_EQ(run(&j), -1);
	j.y_lofs = 1920;
	j.bs_pa |= 2;		/* scan not word aligned */
	CHECK_EQ(run(&j), -1);
	j.bs_pa &= ~3u;
	j.fmt = 5;
	CHECK_EQ(run(&j), -1);
	j.fmt = JPG_FMT_420;
	j.fmt_trans = true;
	j.rotate = 1;		/* format transform excludes rotation */
	CHECK_EQ(run(&j), -1);
	j.rotate = 0;
	CHECK(run(&j) > 0);
	CHECK(R(JPG_CFG) & JPG_CFG_FMT_TRANS);
}

/* a JPEG that wraps a ring buffer: two segments joined back */
static void test_segments(void)
{
	static u8 ring[4096], jpeg[2048], out[4096];
	struct jpg_hdr_cfg c;
	struct jpg_hdr_info h;
	u8 qy[64], qc[64];
	u32 hdr, total, split, i, n;
	const u32 ring_pa = 0x8000000;
	uintptr_t va1;

	jpg_gen_qtables(60, qy, qc);
	memset(&c, 0, sizeof(c));
	c.width = 640;
	c.height = 480;
	c.fmt = JPG_FMT_420;
	c.qy = qy;
	c.qc = qc;
	c.jfif = true;
	hdr = jpg_write_header(jpeg, sizeof(jpeg), &c);
	CHECK(hdr > 0);
	/* scan data, then EOI */
	for (i = hdr; i < 1500; i++)
		jpeg[i] = (u8)(i * 7) == 0xff ? 0x00 : (u8)(i * 7);
	jpeg[1500] = 0xff;
	jpeg[1501] = 0xd9;
	total = 1502;

	/* split everywhere: inside SOI, inside the header, in the scan, before EOI */
	for (split = 1; split < total; split += (split < hdr + 8 ? 1 : 97)) {
		u32 pa0 = ring_pa + sizeof(ring) - split;	/* the ring's tail */
		const u8 *s0 = ring + sizeof(ring) - split;

		memset(ring, 0xee, sizeof(ring));
		memcpy(ring + sizeof(ring) - split, jpeg, split);
		memcpy(ring, jpeg + split, total - split);
		va1 = jpg_seg1_va((uintptr_t)s0, pa0, split, ring_pa, total - split);
		CHECK(va1 == (uintptr_t)ring);
		n = jpg_bs_join(out, sizeof(out), s0, split, (const u8 *)va1, total - split, 0);
		CHECK_EQ(n, total);
		CHECK(!memcmp(out, jpeg, total));
		/* the header from a prefix */
		n = jpg_bs_join(out, sizeof(out), s0, split, (const u8 *)va1, total - split, hdr + 4);
		CHECK_EQ(n, hdr + 4);
		CHECK_EQ(jpg_parse_header(out, n, &h), JPG_HDR_OK);
		CHECK_EQ(h.width, 640);
		CHECK_EQ(h.height, 480);
		CHECK_EQ(h.header_len, hdr);
		/* the first segment alone cannot be parsed when the header is cut */
		if (split < hdr)
			CHECK(jpg_parse_header(s0, split, &h) != JPG_HDR_OK);
	}
	/* no second segment, or one overlapping the first: none */
	CHECK_EQ(jpg_seg1_va(0x1000, ring_pa, 100, 0, 50), 0);
	CHECK_EQ(jpg_seg1_va(0x1000, ring_pa, 100, ring_pa + 10, 0), 0);
	CHECK_EQ(jpg_seg1_va(0x1000, ring_pa, 100, ring_pa + 50, 100), 0);
	CHECK_EQ(jpg_seg1_va(0x1000, ring_pa + 50, 100, ring_pa, 100), 0);
	CHECK_EQ(jpg_seg1_va(0x1000, ring_pa + 100, 100, ring_pa, 100), 0x1000 - 100);
	/* the join refuses what does not fit, and overflowing sizes */
	CHECK_EQ(jpg_bs_join(out, 10, jpeg, 8, jpeg, 8, 0), 0);
	CHECK_EQ(jpg_bs_join(out, 10, jpeg, 8, jpeg, 8, 10), 10);
	CHECK_EQ(jpg_bs_join(out, sizeof(out), jpeg, 0xffffffff, jpeg, 2, 0), 0);
	CHECK_EQ(jpg_bs_join(out, sizeof(out), jpeg, 5, jpeg, 0, 0), 5);
}

/* ---- decode programming ---- */

static u32 dlut[5][256], dn[5];		/* by select: 1 Q, 2 mincode, 4 base, 8 symbols */

static int dec_run(const struct jpg_dec_job *j)
{
	struct jpg_write w[JPG_DEC_MAX_WRITES];
	u32 i, sel = 0, k;
	int n;

	memset(regs, 0, sizeof(regs));
	memset(dn, 0, sizeof(dn));
	if (jpg_dec_check(j))
		return -1;
	n = jpg_dec_program(j, w);
	CHECK(n > 0 && n <= JPG_DEC_MAX_WRITES);
	for (i = 0; i < (u32)n; i++) {
		CHECK(w[i].off < JPG_REG_SIZE && !(w[i].off & 3));
		CHECK(w[i].off != JPG_CTRL);
		if (w[i].off == JPG_LUT)
			sel = (w[i].val >> JPG_LUT_SEL_SHIFT) & 0xf;
		if (w[i].off == JPG_LUT_DATA) {
			k = sel == 1 ? 0 : sel == 2 ? 1 : sel == 4 ? 2 : sel == 8 ? 3 : 4;
			CHECK(k < 4 && dn[k] < 256);
			if (k < 4 && dn[k] < 256)
				dlut[k][dn[k]++] = w[i].val;
		}
		regs[w[i].off / 4] = w[i].val;
	}
	CHECK_EQ(w[n - 1].off, JPG_CFG);		/* the decode bit last */
	CHECK_EQ(w[n - 1].val & JPG_CFG_DEC, JPG_CFG_DEC);
	CHECK_EQ(w[n - 2].off, JPG_INT_EN);
	return n;
}

/* byte i of table t in the base / mincode words (luma AC, DC, chroma AC, DC) */
static u8 dec_byte(const u32 *words, u32 t, u32 i)
{
	return (u8)(words[4 * t + i / 4] >> (8 * (i % 4)));
}

static void test_dec_program(void)
{
	static const u8 *bits[4] = { jpg_ac_lum_bits, jpg_dc_lum_bits, jpg_ac_chr_bits,
				     jpg_dc_chr_bits };
	struct jpg_hdr_cfg c;
	struct jpg_hdr_info h;
	struct jpg_dec_job j;
	u8 qy[64], qc[64], buf[JPG_HDR_MAX];
	u32 len, t, l, i, code;

	jpg_gen_qtables(80, qy, qc);
	memset(&c, 0, sizeof(c));
	c.width = 330;				/* 21 x 15 MCUs, ALIGN64 384 */
	c.height = 226;
	c.fmt = JPG_FMT_420;
	c.qy = qy;
	c.qc = qc;
	c.restart = 7;
	c.jfif = true;
	c.align_base = 0x02000000;
	len = jpg_write_header(buf, sizeof(buf), &c);
	CHECK_EQ(jpg_parse_header(buf, len, &h), JPG_HDR_OK);
	CHECK(!jpg_dec_hw_refuses(&h));
	memset(&j, 0, sizeof(j));
	j.h = &h;
	j.bs_pa = 0x02000000;
	j.bs_size = len + 5000;
	j.y_pa = 0x03000000;
	j.c_pa = 0x03000000 + 384 * 240;
	j.uv_swap = true;
	CHECK(dec_run(&j) > 0);

	/* symbols: luma AC, chroma AC, luma DC, chroma DC; two a word */
	CHECK_EQ(dn[3], 81 + 81 + 6 + 6);
	CHECK_EQ(dlut[3][0], jpg_ac_lum_vals[0] | (u32)jpg_ac_lum_vals[1] << 16);
	CHECK_EQ(dlut[3][80], jpg_ac_lum_vals[160] | (u32)jpg_ac_lum_vals[161] << 16);
	CHECK_EQ(dlut[3][81], jpg_ac_chr_vals[0] | (u32)jpg_ac_chr_vals[1] << 16);
	CHECK_EQ(dlut[3][162], 0x00010000);
	CHECK_EQ(dlut[3][167], 0x000b000a);
	CHECK_EQ(dlut[3][173], 0x000b000a);
	/* base index and mincode: the Annex K luma DC as the vendor's builder gives them */
	CHECK_EQ(dn[2], 16);
	CHECK_EQ(dn[1], 16);
	CHECK_EQ(dlut[2][4], 0x06010000);
	CHECK_EQ(dlut[2][5], 0x0a090807);
	CHECK_EQ(dlut[2][6], 0x0c0c0c0b);
	CHECK_EQ(dlut[2][7], 0x0c0c0c0c);
	CHECK_EQ(dlut[1][4], 0x0e020000);	/* first codes 0, 0, 2, 14 */
	/* every table: the code lengths come back from base / mincode */
	for (t = 0; t < 4; t++) {
		for (l = 0, code = 0, i = 0; l < 16; l++) {
			CHECK_EQ(dec_byte(dlut[2], t, l), i);
			CHECK_EQ(dec_byte(dlut[1], t, l), code & 0xff);
			if (l < 15)
				CHECK_EQ((u32)(dec_byte(dlut[2], t, l + 1) - dec_byte(dlut[2], t, l)),
					 bits[t][l]);
			i += bits[t][l];
			code = (code + bits[t][l]) << 1;
		}
	}
	/* quantisation: the file's zig-zag order, luma then chroma */
	CHECK_EQ(dn[0], 32);
	CHECK_EQ(dlut[0][0], qy[0] | qy[1] << 8 | qy[2] << 16 | (u32)qy[3] << 24);
	CHECK_EQ(dlut[0][16], qc[0] | qc[1] << 8 | qc[2] << 16 | (u32)qc[3] << 24);
	/* the picture */
	CHECK_EQ(R(JPG_DATA_SIZE), 20u | 14u << 16);
	CHECK_EQ(R(JPG_MCU), 21u * 15 - 1);
	CHECK_EQ(R(JPG_Y_STADR), 0x03000000);
	CHECK_EQ(R(JPG_UV_STADR), 0x03000000 + 384 * 240);
	CHECK_EQ(R(JPG_Y_LOFS), 383);
	CHECK_EQ(R(JPG_UV_LOFS), 383);
	CHECK_EQ(R(JPG_RSTR), 6);
	CHECK_EQ(R(JPG_BS_STADR), 0x02000000 + h.header_len);
	CHECK_EQ(R(JPG_BS_BUFLEN), (5000 + 0x203) & ~0xffu);
	CHECK_EQ(R(JPG_BS_ADDR_H), 0x100);
	CHECK_EQ(R(JPG_BS), JPG_BS_OUT_EN);
	CHECK_EQ(R(JPG_CROP_ST), 0);
	CHECK_EQ(R(JPG_SCALE), 1);
	CHECK_EQ(R(JPG_INT_EN), 0x1d);
	CHECK_EQ(R(JPG_CFG), 0x80114000 | 3u << 16 | JPG_CFG_COMP3 | JPG_CFG_RSTR_EN |
			     JPG_CFG_UV_SWAP | JPG_CFG_NEW_DMA | JPG_CFG_DEC);
	j.uv_swap = false;
	CHECK(dec_run(&j) > 0);
	CHECK_EQ(R(JPG_CFG) & (JPG_CFG_UV_SWAP | JPG_CFG_NEW_DMA), JPG_CFG_NEW_DMA);
	/* a short buffer still gets the vendor's minimum */
	j.bs_size = h.header_len + 1;
	CHECK(dec_run(&j) > 0);
	CHECK_EQ(R(JPG_BS_BUFLEN), 0x200);
	j.bs_size = len + 5000;

	/* refused: an unaligned scan, no output, 4:2:2, Cb / Cr on other tables */
	j.bs_pa = 0x02000001;
	CHECK_EQ(dec_run(&j), -1);
	j.bs_pa = 0x02000000;
	j.y_pa = 0;
	CHECK_EQ(dec_run(&j), -1);
	j.y_pa = 0x03000000;
	h.comp_q[2] = 0;
	CHECK(jpg_dec_hw_refuses(&h) != 0);
	h.comp_q[2] = h.comp_q[1];
	h.comp_ta[2] = 0;
	CHECK(jpg_dec_hw_refuses(&h) != 0);
	h.comp_ta[2] = h.comp_ta[1];
	h.fmt = JPG_FMT_422;
	CHECK(jpg_dec_hw_refuses(&h) != 0);
	CHECK_EQ(dec_run(&j), -1);
	h.fmt = JPG_FMT_420;
	CHECK(!jpg_dec_hw_refuses(&h));
	/* a Q entry of 0 (the engine refuses it, as the vendor's loader) */
	buf[find_marker(buf, len, 0xdb) + 5] = 0;	/* luma Q[0] */
	CHECK_EQ(jpg_parse_header(buf, len, &h), JPG_HDR_OK);
	CHECK(jpg_dec_hw_refuses(&h) != 0);
}

int main(void)
{
	test_segments();
	test_qtables();
	test_header();
	test_dec_out_size();
	test_parse_bad();
	test_predict();
	test_rc();
	test_program();
	test_dec_program();
	TEST_DONE();
}
