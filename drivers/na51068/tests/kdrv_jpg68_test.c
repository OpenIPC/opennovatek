// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests of NA51068's open_kdrv_jpg (FTMCP100 JPEG): the engine's
 * Huffman and quantisation table formats against words of the vendor's
 * tables, the header the engine is handed, the encode register
 * programming against a fake register file, the interrupt decoding and
 * the scan-offset finder of the decode path.
 */
#include "host.h"
#include <kdrv_videojpeg/kdrv_videodec_jpeg.h>
#include "../kdrv_jpg/jpg68_hw.h"
#include "../kdrv_jpg/jpg68_dec.h"

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))

static u32 regs[J68_WIN_SIZE / 4];
static u32 nwr, last_off[4096];

static void fake_wr(void *ctx, u32 off, u32 v)
{
	(void)ctx;
	if (off >= J68_WIN_SIZE || (off & 3)) {
		CHECK(0);
		return;
	}
	regs[off / 4] = v;
	if (nwr < 4096)
		last_off[nwr] = off;
	nwr++;
}

static u32 fake_rd(void *ctx, u32 off)
{
	(void)ctx;
	return regs[off / 4];
}

static void test_huffman(void)
{
	u32 dc[16], ac[256];

	/* the vendor's dchuftbl0 / dchuftbl1 / achuftbl0, as loaded */
	j68_huff_table(jpg_dc_lum_bits, jpg_dc_vals, dc, 16, 0);
	CHECK_EQ(dc[0], 0x2);
	CHECK_EQ(dc[1], 0x84);
	CHECK_EQ(dc[2], 0x185);
	CHECK_EQ(dc[6], 0x700a);
	CHECK_EQ(dc[11], 0x1fe0014);
	CHECK_EQ(dc[12], 0);
	j68_huff_table(jpg_dc_chr_bits, jpg_dc_vals, dc, 16, 0);
	CHECK_EQ(dc[0], 0x2);
	CHECK_EQ(dc[1], 0x43);
	CHECK_EQ(dc[11], 0x7fe0016);
	j68_huff_table(jpg_ac_lum_bits, jpg_ac_lum_vals, ac, 256, 1);
	CHECK_EQ(ac[0x00], 0x144);	/* EOB 1010 */
	CHECK_EQ(ac[0x01], 0x3);
	CHECK_EQ(ac[0x02], 0x84);
	CHECK_EQ(ac[0x03], 0x406);
	CHECK_EQ(ac[0x0a], 0x7fc1801a);
	CHECK_EQ(ac[0x0b], 0);
	CHECK_EQ(ac[0x11], 0x305);
	CHECK_EQ(ac[0xf0], 0xff2b);	/* ZRL */
	CHECK_EQ(ac[0xfa], 0x7fff001a);
}

static void test_quant(void)
{
	u8 qy[64], qc[64];
	u32 w[64], r[64], i;

	CHECK_EQ(j68_qword(16), 0x100110);	/* 65536 / 16 + 1 = 4097 */
	CHECK_EQ(j68_qword(1), 0x1000101);	/* 65537 in 17 bits */
	CHECK_EQ(j68_qword(255), (258u << 8) | 255);
	jpg_gen_qtables(50, qy, qc);		/* Annex K, zig-zag */
	j68_qtable(qy, 0, w);
	j68_qtable(qy, 1, r);
	/* natural (row 0, col 1) = 11, (row 1, col 0) = 12 */
	CHECK_EQ(w[0] & 0xff, 16);
	CHECK_EQ(w[1] & 0xff, 12);		/* column by column */
	CHECK_EQ(w[8] & 0xff, 11);
	CHECK_EQ(r[1] & 0xff, 11);		/* rotated: row by row */
	CHECK_EQ(r[8] & 0xff, 12);
	CHECK_EQ(w[63] & 0xff, 99);
	for (i = 0; i < 64; i++)
		CHECK_EQ(w[i], r[(i % 8) * 8 + i / 8]);
}

static void test_header(void)
{
	u8 h[JPG_HDR_MAX], qy[64], qc[64];
	u32 n;

	jpg_gen_qtables(80, qy, qc);
	n = j68_header(h, sizeof(h), 320, 240, qy, qc, 0);
	CHECK_EQ(n, 589);			/* the vendor's JPGHeader length */
	CHECK(h[0] == 0xff && h[1] == 0xd8 && h[2] == 0xff && h[3] == 0xdb);
	CHECK(!memcmp(h + 7, qy, 64) && !memcmp(h + 72, qc, 64));
	CHECK(h[n - 14] == 0xff && h[n - 13] == 0xda);	/* SOS last */
	CHECK(!memmem(h, n, "\xff\xfe", 2));		/* no COM padding */
	CHECK(!memmem(h, n, "\xff\xe0", 2));		/* no APP0 */
	CHECK_EQ(jpg68_scan_offset(h, n), n);
	n = j68_header(h, sizeof(h), 240, 320, qy, qc, 8);
	CHECK_EQ(n, 595);			/* with DRI */
	CHECK(memmem(h, n, "\xff\xdd\x00\x04\x00\x08", 6) != NULL);
	CHECK(memmem(h, n, "\xff\xc0\x00\x11\x08\x01\x40\x00\xf0\x03\x01\x22", 12) != NULL);
	CHECK_EQ(jpg68_scan_offset(h, n), n);
	CHECK_EQ(jpg68_scan_offset(h, n - 1), 0);	/* truncated */
	CHECK_EQ(j68_header(h, 100, 320, 240, qy, qc, 0), 0);
}

static void test_program(void)
{
	static u32 ac0[256], ac1[256], dc0[16], dc1[16];
	const u32 *ac[2] = { ac0, ac1 }, *dc[2] = { dc0, dc1 };
	struct j68_io io = { .ctx = NULL, .wr = fake_wr };
	u8 hdr[JPG_HDR_MAX], qy[64], qc[64];
	u32 qwy[64], qwc[64], i, nhdr = 0, ndc = 0, seq_at = 0;
	struct j68_enc e = {
		.y_pa = 0x8000000, .c_pa = 0x8000000 + 320 * 240, .y_lofs = 320,
		.width = 320, .height = 240, .bs_pa = 0x9000000, .bs_size = 0x20000,
	};

	j68_huff_table(jpg_dc_lum_bits, jpg_dc_vals, dc0, 16, 0);
	j68_huff_table(jpg_dc_chr_bits, jpg_dc_vals, dc1, 16, 0);
	j68_huff_table(jpg_ac_lum_bits, jpg_ac_lum_vals, ac0, 256, 1);
	j68_huff_table(jpg_ac_chr_bits, jpg_ac_chr_vals, ac1, 256, 1);
	jpg_gen_qtables(90, qy, qc);
	j68_qtable(qy, 0, qwy);
	j68_qtable(qc, 0, qwc);
	e.hdr = hdr;
	e.hdr_len = j68_header(hdr, sizeof(hdr), 320, 240, qy, qc, 0);
	e.qy = qwy;
	e.qc = qwc;

	memset(regs, 0, sizeof(regs));
	nwr = 0;
	CHECK_EQ(j68_enc_program(&e, &io, ac, dc), 0);
	CHECK_EQ(regs[J68_QTBL(0) / 4 + 5], qwy[5]);
	CHECK_EQ(regs[J68_QTBL(1) / 4 + 63], qwc[63]);
	CHECK_EQ(regs[J68_MCCTL / 4], 0x1000202);
	CHECK_EQ(regs[J68_VLDCTL / 4], 0x50);
	CHECK_EQ(regs[J68_VADR / 4], 0x10c00);
	CHECK_EQ(regs[J68_ABADR / 4], 0x9000001);
	CHECK_EQ(regs[J68_SYSBUFSIZE / 4], 0x20000);
	CHECK_EQ(regs[J68_HUF_DC(1) / 4 + 1], 0x43);
	CHECK_EQ(regs[J68_HUF_AC(0) / 4], 0x144);
	CHECK_EQ(regs[J68_LDMA_CMD(0, 0) / 4], 0x8000000);
	CHECK_EQ(regs[J68_LDMA_CMD(1, 0) / 4], 0x8000000 + 320 * 240);
	CHECK_EQ(regs[J68_LDMA_CMD(0, 3) / 4], 0x14a01040);
	CHECK_EQ(regs[J68_LDMA_CMD(1, 3) / 4], 0x802020);
	CHECK_EQ(regs[J68_INTMASK / 4], 0x1a00);	/* frame done, buffer full / empty */
	CHECK_EQ(regs[J68_FRAMEINFO4 / 4], 320);
	CHECK_EQ(regs[J68_FRAMEINFO1 / 4], 19 | (14 << 13) | 0x38000000);
	CHECK_EQ(regs[J68_MCUTIR / 4], 0xdd000900);
	CHECK_EQ(regs[J68_SEQCTL / 4], 2);
	/* every header byte went through the VLC, 8 bits at a time, before the start */
	for (i = 0; i < nwr && i < 4096; i++) {
		if (last_off[i] == J68_VLC_LEN)
			nhdr++;
		if (last_off[i] == J68_HUF_DC(0))
			ndc = i;
		if (last_off[i] == J68_SEQCTL)
			seq_at = i;
	}
	CHECK_EQ(nhdr, 1 + e.hdr_len);		/* one 0 write, then the bytes */
	CHECK(ndc && seq_at == nwr - 1);
	CHECK_EQ(regs[J68_VLC_VAL / 4], hdr[e.hdr_len - 1]);

	/* rotated 90 clockwise: the coded size swaps, the row offset is the source's */
	e.rotation = 2;
	CHECK_EQ(j68_enc_program(&e, &io, ac, dc), 0);
	CHECK_EQ(regs[J68_FRAMEINFO1 / 4], 14 | (19 << 13) | 0x38000000 | (2u << 30));
	CHECK_EQ(regs[J68_FRAMEINFO4 / 4], 320);
	e.rotation = 1;
	CHECK_EQ(j68_enc_program(&e, &io, ac, dc), 0);
	CHECK_EQ(regs[J68_FRAMEINFO1 / 4] >> 30, 3);
	e.rotation = 0;
	e.restart = 6;
	CHECK_EQ(j68_enc_program(&e, &io, ac, dc), 0);
	CHECK_EQ(regs[J68_FRAMEINFO2 / 4], 6);

	/* refused */
	e.width = 328;
	CHECK_EQ(j68_enc_program(&e, &io, ac, dc), -1);
	e.width = 320;
	e.y_lofs = 316;
	CHECK_EQ(j68_enc_check(&e), -1);
	e.y_lofs = 384;
	CHECK_EQ(j68_enc_check(&e), 0);
	e.bs_size = e.hdr_len + 10;
	CHECK_EQ(j68_enc_check(&e), -1);
	e.bs_size = 0x20000;
	e.rotation = 3;
	CHECK_EQ(j68_enc_check(&e), -1);
}

static void test_irq(void)
{
	CHECK_EQ(j68_int_pending(0x1a00, 1u << 25), J68_INT_FRAMEDONE);
	CHECK_EQ(j68_int_pending(0x1a00, 1u << 27), J68_INT_SYSBUF_FULL);
	CHECK_EQ(j68_int_pending(0x1a00, 1u << 26), 0);	/* FFD7 not enabled */
	CHECK_EQ(j68_int_pending(0, 0xffffffff), 0);
	CHECK_EQ(j68_rot_bits(0), 0);
	CHECK_EQ(j68_rot_bits(1), 3);
	CHECK_EQ(j68_rot_bits(2), 2);
}

/* VDODEC_SET_CB_FUNC: set, cleared by NULL; other ids refused, nothing changed */
static void test_dec_set(void)
{
	static KDRV_CALLBACK_FUNC f;
	void *cb = NULL;

	CHECK_EQ(jpg68_dec_set(VDODEC_SET_CB_FUNC, &f, &cb), 0);
	CHECK(cb == &f);
	CHECK_EQ(jpg68_dec_set(VDODEC_SET_INIT, NULL, &cb), -1);
	CHECK(cb == &f);
	CHECK_EQ(jpg68_dec_set(VDODEC_SET_JPEG_FREQ, &f, &cb), -1);
	CHECK_EQ(jpg68_dec_set(VDODEC_SET_CB_FUNC, NULL, &cb), 0);	/* unload */
	CHECK(cb == NULL);
	CHECK_EQ(VDODEC_SET_CB_FUNC, 4);
}

/*
 * The decoder's multi-level tables against the vendor's: words its
 * kdrv_jpg.ko stored (run in qemu-bench on a JPEG with the Annex K
 * tables), at their SRAM offsets.
 */
/* the word holding entries idx, idx + 1 (idx even) */
static u32 hword(const u16 *e, u32 idx)
{
	return (u32)e[idx] << 16 | e[idx + 1];
}

static void test_dec_huff(void)
{
	static struct j68_huff h;
	static u16 ac0[1024], ac1[1024], dc0[128], dc1[128];
	static const struct { u32 off, w; } want_ac0[] = {
		{ 0x000, 0x48014801 }, { 0x080, 0x48024802 }, { 0x100, 0x50035003 },
		{ 0x140, 0x58005800 }, { 0x1d0, 0x68316831 }, { 0x1e0, 0x70067006 },
		{ 0x1f0, 0x78077822 }, { 0x1f4, 0x7871c100 }, { 0x1f8, 0xc102c904 },
		{ 0x1fc, 0xd108fa00 }, { 0x200, 0x40144032 }, { 0x204, 0x40814091 },
		{ 0x20c, 0x48084823 }, { 0x21c, 0x50155052 }, { 0x220, 0 },
		{ 0x400, 0x50d150d1 }, { 0x5f0, 0x78f478f5 }, { 0x5fc, 0x78fa0000 },
	}, want_ac1[] = {
		{ 0x100, 0x50025002 }, { 0x140, 0x58035803 }, { 0x1c8, 0x68126812 },
		{ 0x1ec, 0x78137822 }, { 0x1f0, 0x78327881 }, { 0x1f4, 0xc100c102 },
		{ 0x1f8, 0xc104c908 }, { 0x1fc, 0xd110fa00 }, { 0x3f0, 0 },
		{ 0x400, 0x50725072 },
	}, want_dc[] = {
		{ 0x00, 0x48004800 }, { 0x20, 0x50015001 }, { 0x30, 0x50025002 },
		{ 0x40, 0x50035003 },
	}, want_dc1[] = {
		{ 0x00, 0x48004800 }, { 0x20, 0x48014801 }, { 0x40, 0x48024802 },
	};
	u32 i;

	CHECK_EQ(j68_dec_huff(&h, jpg_ac_lum_bits, jpg_ac_lum_vals, 8, ac0, 1024), 8);
	CHECK_EQ(h.next, 768);
	for (i = 0; i < ARRAY_SIZE(want_ac0); i++)
		CHECK_EQ(hword(ac0, want_ac0[i].off / 2), want_ac0[i].w);
	CHECK_EQ(j68_dec_huff(&h, jpg_ac_chr_bits, jpg_ac_chr_vals, 8, ac1, 1024), 8);
	for (i = 0; i < ARRAY_SIZE(want_ac1); i++)
		CHECK_EQ(hword(ac1, want_ac1[i].off / 2), want_ac1[i].w);
	CHECK_EQ(j68_dec_huff(&h, jpg_dc_lum_bits, jpg_dc_vals, 6, dc0, 128), 6);
	CHECK_EQ(h.next, 72);
	for (i = 0; i < ARRAY_SIZE(want_dc); i++)
		CHECK_EQ(hword(dc0, want_dc[i].off / 2), want_dc[i].w);
	CHECK_EQ(j68_dec_huff(&h, jpg_dc_chr_bits, jpg_dc_vals, 6, dc1, 128), 6);
	CHECK_EQ(h.next, 96);
	for (i = 0; i < ARRAY_SIZE(want_dc1); i++)
		CHECK_EQ(hword(dc1, want_dc1[i].off / 2), want_dc1[i].w);
	/* a table whose longest code is 4 bits: the root shrinks to 4 */
	{
		static const u8 b[16] = { 0, 1, 2, 4 }, v[7] = { 9, 1, 2, 3, 4, 5, 6 };

		CHECK_EQ(j68_dec_huff(&h, b, v, 6, dc0, 128), 4);
		CHECK_EQ(dc0[0], 0x4809);	/* "00": 9, 2 bits */
		CHECK_EQ(dc0[11], 0x5806);	/* "1011": 6, 4 bits */
		CHECK_EQ(dc0[15], 0);		/* "1111": no code */
	}
	/* over-full code lengths are refused */
	{
		static const u8 b[16] = { 3 }, v[3] = { 1, 2, 3 };

		CHECK_EQ(j68_dec_huff(&h, b, v, 6, dc0, 128), -1);
	}
}

static void test_dec_program(void)
{
	static struct j68_huff h;
	static u16 ac[2][1024], dc[2][128];
	u32 qy[64], qc[64], i, nskip = 0, at_seq = 0, at_abf = 0;
	u8 zy[64], zc[64];
	struct j68_io io = { .ctx = NULL, .wr = fake_wr, .rd = fake_rd };
	struct j68_dec d = {
		.bs_pa = 0x5cb1800, .skip = 623, .y_pa = 0x52c0000, .c_pa = 0x52c0c00,
		.width = 64, .height = 48, .qy = qy, .qc = qc,
	};

	for (i = 0; i < 64; i++) {
		zy[i] = (u8)(i + 1);
		zc[i] = (u8)(100 + i);
	}
	j68_dec_qtable(zy, qy);
	j68_dec_qtable(zc, qc);
	CHECK_EQ(qy[0], 1);
	CHECK_EQ(qy[1], 3);		/* (row 1, col 0): zig-zag 2 */
	CHECK_EQ(qy[8], 2);		/* (row 0, col 1): zig-zag 1 */
	d.ac_root[0] = j68_dec_huff(&h, jpg_ac_lum_bits, jpg_ac_lum_vals, 8, ac[0], 1024);
	d.ac_used[0] = h.next;
	d.ac_root[1] = j68_dec_huff(&h, jpg_ac_chr_bits, jpg_ac_chr_vals, 8, ac[1], 1024);
	d.ac_used[1] = h.next;
	d.dc_root[0] = j68_dec_huff(&h, jpg_dc_lum_bits, jpg_dc_vals, 6, dc[0], 128);
	d.dc_used[0] = h.next;
	d.dc_root[1] = j68_dec_huff(&h, jpg_dc_chr_bits, jpg_dc_vals, 6, dc[1], 128);
	d.dc_used[1] = h.next;
	for (i = 0; i < 2; i++) {
		d.ac[i] = ac[i];
		d.dc[i] = dc[i];
	}
	memset(regs, 0, sizeof(regs));
	regs[J68_VLDSTS / 4] = J68_ABF_READY;
	nwr = 0;
	CHECK_EQ(j68_dec_program(&d, &io), 0);
	/* what the vendor's kdrv_jpg.ko left in the window for that JPEG (qemu) */
	CHECK_EQ(regs[J68_LDMA_CMD(0, 0) / 4], 0x052c0002);
	CHECK_EQ(regs[J68_LDMA_CMD(0, 1) / 4], 0x8f12a000);
	CHECK_EQ(regs[J68_LDMA_CMD(0, 2) / 4], 0x0f200342);
	CHECK_EQ(regs[J68_LDMA_CMD(0, 3) / 4], 0x14bd0040);
	CHECK_EQ(regs[J68_LDMA_CMD(1, 0) / 4], 0x052c0c02);
	CHECK_EQ(regs[J68_LDMA_CMD(1, 2) / 4], 0x0f2003c1);
	CHECK_EQ(regs[J68_LDMA_CMD(2, 0) / 4], 0x052c0c0a);
	CHECK_EQ(regs[J68_LDMA_CMD(2, 1) / 4], 0x8011a0a0);
	CHECK_EQ(regs[J68_LDMA_CMD(2, 3) / 4], 0x109d0010);
	CHECK_EQ(regs[J68_MCUBR / 4], 6);
	CHECK_EQ(regs[J68_MCCTL / 4], 0x202);
	CHECK_EQ(regs[J68_MCUTIR / 4], 0xdd000900);
	CHECK_EQ(regs[J68_VADR / 4], 0xd00);
	CHECK_EQ(regs[J68_VLDCTL / 4], 0x58);
	CHECK_EQ(regs[J68_VLDLUTR / 4], 0x7575);
	CHECK_EQ(regs[J68_ABADR / 4], 0x05cb1800);
	CHECK_EQ(regs[J68_INTMASK / 4], 0x7e00);
	CHECK_EQ(regs[J68_FRAMEINFO1 / 4], 0x4003);
	CHECK_EQ(regs[J68_SYSBUFSIZE / 4], 0xff00000);
	CHECK_EQ(regs[J68_FRAMEINFO4 / 4], 0x3d0);
	CHECK_EQ(regs[J68_FRAMEINFO5 / 4], 0x1d0);
	CHECK_EQ(regs[J68_FRAMEINFO6 / 4], 0x1d0);
	CHECK_EQ(regs[(J68_DEC_AC(0) + 0x1f4) / 4], 0x7871c100);
	CHECK_EQ(regs[(J68_DEC_DC(1) + 0x40) / 4], 0x48024802);
	CHECK_EQ(regs[(J68_QTBL(0) + 4) / 4], 3);
	for (i = 0; i < nwr && i < 4096; i++) {
		if (last_off[i] == J68_VLC_LEN)
			nskip++;
		if (last_off[i] == J68_VLDCTL)
			at_abf = i;
		if (last_off[i] == J68_SEQCTL)
			at_seq = i;
	}
	CHECK_EQ(nskip, 623);
	CHECK(at_abf < at_seq && at_seq == nwr - 1);
	/* the ABF never ready: refused, nothing started */
	regs[J68_VLDSTS / 4] = 0;
	regs[J68_SEQCTL / 4] = 0;
	CHECK_EQ(j68_dec_program(&d, &io), -1);
	CHECK_EQ(regs[J68_SEQCTL / 4], 0);
}

int main(void)
{
	test_dec_huff();
	test_dec_program();
	test_dec_set();
	test_huffman();
	test_quant();
	test_header();
	test_program();
	test_irq();
	TEST_DONE();
}
