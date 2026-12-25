/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51068 JPEG codec (Faraday FTMCP100 JPEG in sequencer mode, "nvt,nvt_jpg",
 * 0xFAC00000, SPI 26): the hardware-independent part of open_kdrv_jpg --
 * register map, the engine's quantisation and Huffman table formats and
 * the encode register programming -- free of kernel calls, so
 * tests/kdrv_jpg68_test.c runs it on the host.
 *
 * Register names are the NT9832x SDK's GPL jpeg_reg.h; what the vendor
 * kdrv_jpg.ko 1.00.022 writes, and in which order, is in
 * docs/jpeg68.md.  The standard tables, the quality scaling and the header
 * writer are NA51103's (../../na51103/kdrv_jpg/jpg_logic.h).
 */
#ifndef KDRV_JPG68_HW_H
#define KDRV_JPG68_HW_H

#include "../../na51103/kdrv_jpg/jpg_logic.h"

/* ---- the window: SRAM at 0x10000, registers at 0x20000, DMA at 0x20400 ---- */
#define J68_SRAM		0x10000
#define J68_REG			0x20000
#define J68_WIN_SIZE		0x100000

/* SRAM: the local DMA's command chain and the tables */
#define J68_LDMA_CMD(n, w)	(J68_SRAM + 0x500 + 0x10 * (n) + 4 * (w))	/* 3 commands x 4 words */
#define J68_QTBL(t)		(J68_SRAM + 0x7C00 + 0x100 * (t))	/* 64 words, luma / chroma */
#define J68_HUF_AC(t)		(J68_SRAM + 0x8000 + 0x400 * (t))	/* encode: 256 words */
#define J68_HUF_DC(t)		(J68_SRAM + 0x8800 + 0x400 * (t))	/* encode: 15 words */

/* the codec */
#define J68_MCUBR		(J68_REG + 0x08)	/* [3:0] blocks an MCU (decode) */
#define J68_MCCTL		(J68_REG + 0x1C)
#define   J68_MCCTL_ENC		0x01000202u	/* encode_mode | jpeg_mod | intra_block */
#define   J68_MCCTL_DEC		0x00000202u
#define J68_CPSTS		(J68_REG + 0x28)
#define J68_MCUTIR		(J68_REG + 0x2C)	/* blocks' components / tables */
#define   J68_MCUTIR_420	0xDD000900u	/* Y Y Y Y Cb Cr, AC/DC tables 0 1 1 */
#define J68_PYDCR		(J68_REG + 0x30)
#define J68_PUVDCR		(J68_REG + 0x34)
#define J68_DAZR		(J68_REG + 0x38)
#define J68_VADR		(J68_REG + 0x44)
#define J68_VLC_VAL		(J68_REG + 0x4C)	/* jpeg_put_bits: the bits */
#define J68_VLC_LEN		(J68_REG + 0x50)	/* jpeg_put_bits: how many; writing puts them */
#define J68_UV_STADR		(J68_REG + 0x58)
#define J68_VLDCTL		(J68_REG + 0x5C)
#define J68_VLDSTS		(J68_REG + 0x74)
#define J68_ABADR		(J68_REG + 0x78)	/* bitstream address; bit 0: write (encode) */
#define J68_INTMASK		(J68_REG + 0x94)	/* [14:9] enables, as INTSTS [30:25] */
#define J68_INTSTS		(J68_REG + 0x98)	/* write 1 to clear */
#define   J68_INT_SHIFT_EN	9
#define   J68_INT_SHIFT_STS	25
#define   J68_INT_FRAMEDONE	(1u << 0)		/* the bits below, shifted */
#define   J68_INT_FFD7		(1u << 1)
#define   J68_INT_SYSBUF_FULL	(1u << 2)		/* the bitstream buffer is full */
#define   J68_INT_SYSBUF_EMPTY	(1u << 3)
#define   J68_INT_VLDERR	(1u << 4)
#define   J68_INT_H2XIDLE	(1u << 5)
#define   J68_INT_ENC		(J68_INT_FRAMEDONE | J68_INT_SYSBUF_FULL | J68_INT_SYSBUF_EMPTY)
#define   J68_INT_ERRORS	(J68_INT_FFD7 | J68_INT_SYSBUF_FULL | J68_INT_SYSBUF_EMPTY | J68_INT_VLDERR)
#define J68_SEQCTL		(J68_REG + 0xA0)	/* bit 1: start */
#define   J68_SEQ_START		(1u << 1)
#define J68_FRAMEINFO1		(J68_REG + 0xA4)	/* MCU cols - 1, rows - 1, format, scan, rotation */
#define   J68_FI1_ENC420	0x38000000u	/* yuvfmt 6, mbscan */
#define   J68_FI1_ROT_SHIFT	30
#define J68_FRAMEINFO2		(J68_REG + 0xA8)	/* [15:0] restart interval, bit 18 gray */
#define J68_FRAMEINFO3		(J68_REG + 0xAC)	/* bytes coded since the start */
#define J68_GRAY_U		(J68_REG + 0xB4)
#define J68_GRAY_V		(J68_REG + 0xB8)
#define J68_GRAY_CSIZE		(J68_REG + 0xBC)

/* the DMA */
#define J68_DMA			(J68_REG + 0x400)
#define J68_DMA_BLKWIDTH	(J68_DMA + 0x08)
#define J68_DMA_CTRL		(J68_DMA + 0x0C)
#define   J68_DMA_RESET		(1u << 27)
#define J68_DMA_STATUS		(J68_DMA + 0x14)
#define J68_SYSBUFSIZE		(J68_DMA + 0x30)	/* the bitstream buffer's size */
#define J68_FRAMEINFO4		(J68_DMA + 0x34)	/* Y row offset */
#define J68_FRAMEINFO5		(J68_DMA + 0x38)
#define J68_FRAMEINFO6		(J68_DMA + 0x3C)

/* outside the window: the vendor's jpeg_open sets bits 2 and 4 here */
#define J68_SYS_CTRL_PA		0xFE620000u
#define J68_SYS_CTRL_BITS	0x14u

#define J68_MAX_DIM		8192	/* 13-bit MCU counts of 16 */

/* rotation_type -> FRAMEINFO1 [31:30] (jpeg_set_SEQenc): 1 (90 ccw) 3, 2 (90 cw) 2 */
static inline u32 j68_rot_bits(u32 rotation)
{
	return rotation == 2 ? 2 : rotation == 1 ? 3 : 0;
}

/*
 * The quantiser's table word for a Q value (jpeg_add_quant_table): the
 * value in [7:0], (65536 / q + 1) in [24:8].
 */
static inline u32 j68_qword(u32 q)
{
	return (((65536 / q + 1) << 8) & 0x1ffff00u) | q;
}

/*
 * The 64 words of a table, from Q values in zig-zag order: the engine
 * takes them column by column (word 8 * col + row is the coefficient at
 * row, col), or row by row when it rotates (it reads the picture
 * transposed): jpeg_set_Qtablenc.
 */
static inline void j68_qtable(const u8 *zz, u32 rotated, u32 out[64])
{
	u32 nat[64], i;

	for (i = 0; i < 64; i++)
		nat[jpg_zigzag[i]] = zz[i];
	for (i = 0; i < 64; i++)
		out[i] = j68_qword(rotated ? nat[i] : nat[(i % 8) * 8 + i / 8]);
}

/*
 * The encoder's Huffman tables (dchuftbl* / achuftbl*): an entry per
 * symbol, AC at run * 16 + size (256), DC at size (15), each the code
 * shifted left by 5 + size (the engine ORs the magnitude bits in) with
 * code length + size in [4:0]; 0 for symbols without a code.
 */
static inline void j68_huff_table(const u8 *bits, const u8 *vals, u32 *out, u32 n, int ac)
{
	u32 code = 0, k = 0, len, i;

	memset(out, 0, n * 4);
	for (len = 1; len <= 16; len++) {
		for (i = 0; i < bits[len - 1]; i++, k++) {
			u32 sym = vals[k], size = ac ? sym & 15 : sym;

			if (sym < n)
				out[sym] = (code << (5 + size)) | (len + size);
			code++;
		}
		code <<= 1;
	}
}

/* ---- encode ---- */

struct j68_enc {
	u32 y_pa, c_pa;		/* NV12 4:2:0 source */
	u32 y_lofs;		/* source line offset (bytes) */
	u32 width, height;	/* the source's, multiples of 16 */
	u32 rotation;		/* 0, 1 (90 ccw), 2 (90 cw) */
	u32 restart;		/* MCUs, 0 none */
	u32 bs_pa, bs_size;	/* bitstream buffer */
	const u8 *hdr;		/* the JPEG header, written through the engine */
	u32 hdr_len;
	const u32 *qy, *qc;	/* j68_qtable() words */
};

struct j68_io {
	void *ctx;
	void (*wr)(void *ctx, u32 off, u32 val);
	u32 (*rd)(void *ctx, u32 off);		/* decode only */
};

static inline int j68_enc_check(const struct j68_enc *e)
{
	if (!e->width || !e->height || (e->width & 15) || (e->height & 15) ||
	    e->width > J68_MAX_DIM || e->height > J68_MAX_DIM)
		return -1;
	if (e->y_lofs < e->width || (e->y_lofs & 7) || !e->y_pa || !e->c_pa)
		return -1;
	if (e->rotation > 2 || e->restart > 0xffff || !e->bs_pa)
		return -1;
	if (e->bs_size <= e->hdr_len + 64)
		return -1;
	return 0;
}

/*
 * jpeg_trigger's encode programming: the bitstream (jpeg_set_ABFenc),
 * the header through the VLC (jpg_async_enc_setheader), the tables, the
 * source DMA (jpeg_set_localmemenc), restart, interrupts, frame size and
 * the start (jpeg_set_frameinfo4, jpeg_set_SEQenc).
 */
static inline int j68_enc_program(const struct j68_enc *e, const struct j68_io *io,
				  const u32 *huf_ac[2], const u32 *huf_dc[2])
{
	u32 ow = e->rotation ? e->height : e->width;	/* the coded picture */
	u32 oh = e->rotation ? e->width : e->height;
	u32 i, t;

	if (j68_enc_check(e))
		return -1;
#define W(o, v) io->wr(io->ctx, (o), (v))
	/* quantisation */
	for (i = 0; i < 64; i++)
		W(J68_QTBL(0) + 4 * i, e->qy[i]);
	for (i = 0; i < 64; i++)
		W(J68_QTBL(1) + 4 * i, e->qc[i]);
	/* the bitstream buffer */
	W(J68_MCCTL, J68_MCCTL_ENC);
	W(J68_VLDCTL, 0x20);			/* stop */
	W(J68_PYDCR, 0);
	W(J68_PUVDCR, 0);
	W(J68_DAZR, 0);
	W(J68_VADR, 0x10c00);
	W(J68_VLC_VAL, 0);
	W(J68_VLC_LEN, 0);
	W(J68_ABADR, (e->bs_pa & ~3u) | 1);	/* write */
	W(J68_VLDCTL, 0x50);			/* start, endian */
	W(J68_SYSBUFSIZE, e->bs_size);
	W(J68_DMA_STATUS, 1);
	W(J68_DMA_BLKWIDTH, 0);
	/* the header, a byte at a time */
	for (i = 0; i < e->hdr_len; i++) {
		W(J68_VLC_VAL, e->hdr[i]);
		W(J68_VLC_LEN, 8);
	}
	/* Huffman */
	for (t = 0; t < 2; t++) {
		for (i = 0; i < 15; i++)
			W(J68_HUF_DC(t) + 4 * i, huf_dc[t][i]);
		for (i = 0; i < 256; i++)
			W(J68_HUF_AC(t) + 4 * i, huf_ac[t][i]);
	}
	/* the source: Y and CbCr through the local DMA */
	W(J68_LDMA_CMD(0, 1), 0xa000);
	W(J68_LDMA_CMD(0, 2), 0);
	W(J68_LDMA_CMD(0, 3), 0x14a01040);
	W(J68_LDMA_CMD(1, 1), 0xa080);
	W(J68_LDMA_CMD(1, 2), 0);
	W(J68_LDMA_CMD(1, 3), 0x802020);
	W(J68_LDMA_CMD(2, 1), 0xa080);
	W(J68_LDMA_CMD(2, 2), 0);
	W(J68_LDMA_CMD(2, 3), 0);
	W(J68_LDMA_CMD(0, 0), e->y_pa & 0x7fffffffu);
	W(J68_LDMA_CMD(1, 0), e->c_pa & 0x7fffffffu);
	W(J68_LDMA_CMD(2, 0), 0);
	W(J68_FRAMEINFO2, e->restart & 0xffff);
	W(J68_INTMASK, (J68_INT_ENC) << J68_INT_SHIFT_EN);
	W(J68_FRAMEINFO5, 8);
	W(J68_FRAMEINFO6, 8);
	W(J68_FRAMEINFO4, e->y_lofs);
	W(J68_FRAMEINFO1, ((ow >> 4) - 1) | (((oh >> 4) - 1) << 13) | J68_FI1_ENC420 |
	  (j68_rot_bits(e->rotation) << J68_FI1_ROT_SHIFT));
	W(J68_FRAMEINFO3, 0);
	W(J68_MCUTIR, J68_MCUTIR_420);
	W(J68_SEQCTL, J68_SEQ_START);
#undef W
	return 0;
}


/* ---- decode ---- */

#define J68_DEC_AC(t)		(J68_SRAM + 0x8000 + 0x800 * (t))	/* 1024 entries */
#define J68_DEC_DC(t)		(J68_SRAM + 0x9000 + 0x100 * (t))	/* 128 entries */
#define J68_DEC_AC_ENTRIES	1024
#define J68_DEC_DC_ENTRIES	128
#define J68_VLDLUTR		(J68_REG + 0x68)	/* root bits - 1: DC0 [2:0], AC0 [6:4], DC1 [10:8], AC1 [14:12] */
#define J68_ABF_READY		0x801u			/* VLDSTS: VLD done, ABF ready */

/*
 * The decoder's Huffman tables: FTMCP100 multi-level lookup tables, as
 * the vendor's huft_build (zlib 1.1's, made MSB-first) lays them out and
 * ftmcp100_store_multilevel_huffman_table stores them.  An entry is 16
 * bits, two to a word (the even entry in [31:16]): bit 15 a pointer to a
 * subtable, bit 14 valid, [13:11] n - 1, [9:0] the symbol (a leaf: the
 * code's last n bits at this level) or the subtable's first entry (a
 * pointer: the subtable takes n bits).  A table indexes the next bits of
 * the stream, MSB first; the root takes 8 bits for AC, 6 for DC (fewer if
 * no code is that long, more if none is that short).  Subtables follow
 * the root, each aligned to its own size; their sizes are zlib's choice
 * (the smallest that the remaining codes fill, up to the root's bits).
 */
struct j68_huff {
	struct { u8 len, sym; u16 code; } c[256];
	u32 ncodes, cnt[17], left[17], maxlen, root, next, size;
	u16 *ent;
};

static inline u16 j68_hleaf(u32 n, u32 sym)
{
	return (u16)(0x4000 | (n - 1) << 11 | sym);
}

static int j68_hfill(struct j68_huff *h, u32 off, u32 tb, u32 w, u32 first, u32 last)
{
	u32 i = first, e;

	while (i < last) {
		u32 l = h->c[i].len, code = h->c[i].code;

		if (l <= w + tb) {		/* a leaf at this level */
			u32 rem = l - w, base = (code & ((1u << rem) - 1)) << (tb - rem);

			for (e = 0; e < 1u << (tb - rem); e++)
				h->ent[off + base + e] = j68_hleaf(rem, h->c[i].sym);
			h->left[l]--;
			i++;
		} else {			/* a subtable for this prefix */
			u32 p = (code >> (l - w - tb)) & ((1u << tb) - 1), j, z, f, k, n, end;
			u32 ww = w + tb;

			for (end = i; end < last; end++) {
				u32 l2 = h->c[end].len;

				if (l2 <= ww || ((h->c[end].code >> (l2 - ww)) & ((1u << tb) - 1)) != p)
					break;
			}
			j = l - ww;
			z = h->maxlen - ww < h->root ? h->maxlen - ww : h->root;
			f = 1u << j;
			if (f > h->left[l]) {	/* too few codes of this length: try more bits */
				f -= h->left[l];
				k = l;
				while (++j < z) {
					f <<= 1;
					if (f <= h->left[++k])
						break;
					f -= h->left[k];
				}
			}
			if (j > z)
				j = z;
			if (j > 8 || j < 1)
				return -1;
			n = (h->next + (1u << j) - 1) & ~((1u << j) - 1);
			if (n + (1u << j) > h->size || n > 0x3ff)
				return -1;
			h->next = n + (1u << j);
			h->ent[off + p] = (u16)(0xc000 | (j - 1) << 11 | n);
			if (j68_hfill(h, n, j, ww, i, end))
				return -1;
			i = end;
		}
	}
	return 0;
}

/*
 * Build a table from a DHT's bits[16] / vals into ent[size] (zeroed
 * here).  Returns the root's bits, or -1 for a table the engine cannot
 * take (bad code lengths, too large).
 */
static inline int j68_dec_huff(struct j68_huff *h, const u8 *bits, const u8 *vals, u32 root,
			       u16 *ent, u32 size)
{
	u32 l, i, code = 0, minlen = 0;

	memset(h, 0, sizeof(*h));
	h->ent = ent;
	h->size = size;
	memset(ent, 0, size * sizeof(*ent));
	for (l = 1; l <= 16; l++) {
		for (i = 0; i < bits[l - 1]; i++) {
			if (h->ncodes >= 256 || code >= 1u << l)
				return -1;
			h->c[h->ncodes].len = (u8)l;
			h->c[h->ncodes].code = (u16)code;
			h->c[h->ncodes].sym = vals[h->ncodes];
			h->ncodes++;
			code++;
			h->cnt[l]++;
			h->left[l]++;
			if (!minlen)
				minlen = l;
			h->maxlen = l;
		}
		code <<= 1;
	}
	if (!h->ncodes)
		return -1;
	h->root = root < minlen ? minlen : root;
	if (h->root > h->maxlen)
		h->root = h->maxlen;
	h->next = 1u << h->root;
	if (h->next > size || j68_hfill(h, 0, h->root, 0, 0, h->ncodes))
		return -1;
	return (int)h->root;
}

struct j68_dec {
	u32 bs_pa;		/* the JPEG, word aligned */
	u32 skip;		/* header bytes before the scan */
	u32 y_pa, c_pa;		/* NV12 output */
	u32 width, height;	/* multiples of 16 */
	u32 restart;
	const u32 *qy, *qc;	/* j68_dec_qtable() words */
	const u16 *ac[2], *dc[2];	/* j68_dec_huff() tables */
	u32 ac_used[2], dc_used[2];	/* entries to store */
	u32 ac_root[2], dc_root[2];
};

/* the decoder's quantisation words: plain Q, column by column (jpeg_set_Qtabl) */
static inline void j68_dec_qtable(const u8 *zz, u32 out[64])
{
	u32 i;

	for (i = 0; i < 64; i++) {
		u32 n = jpg_zigzag[i];

		out[(n % 8) * 8 + n / 8] = zz[i];
	}
}

/*
 * jpeg_trigger's decode programming for a 4:2:0 picture: the bitstream
 * and the header skipped through the VLC (jpeg_set_ABF), the Huffman
 * tables and their root bits (ftmcp100_store_multilevel_huffman_table),
 * quantisation, restart interval, interrupts, the output through the
 * local DMA (jpeg_set_localmem mode 2), the row offsets
 * (jpeg_set_frameinfo), the frame and the start (jpeg_set_SEQ).
 * Returns -1 if the ABF never became ready.
 */
static inline int j68_dec_program(const struct j68_dec *d, const struct j68_io *io)
{
	u32 w = d->width, i, t, polls;

#define W(o, v) io->wr(io->ctx, (o), (v))
	W(J68_VLDCTL, 0x20);
	W(J68_VADR, 0xd00);
	W(J68_ABADR, d->bs_pa & 0x7ffffffcu);
	W(J68_MCCTL, J68_MCCTL_DEC);
	W(J68_VLDCTL, 0x58);
	for (polls = 0; (io->rd(io->ctx, J68_VLDSTS) & J68_ABF_READY) != J68_ABF_READY; polls++)
		if (polls > 100000)
			return -1;
	W(J68_SYSBUFSIZE, 0xff00000);
	for (i = 0; i < d->skip; i++)
		W(J68_VLC_LEN, 8);
	for (t = 0; t < 2; t++) {
		for (i = 0; i < (d->ac_used[t] + 1) / 2; i++)
			W(J68_DEC_AC(t) + 4 * i, (u32)d->ac[t][2 * i] << 16 | d->ac[t][2 * i + 1]);
		for (i = 0; i < (d->dc_used[t] + 1) / 2; i++)
			W(J68_DEC_DC(t) + 4 * i, (u32)d->dc[t][2 * i] << 16 | d->dc[t][2 * i + 1]);
	}
	W(J68_MCUBR, 6);
	W(J68_VLDLUTR, (d->dc_root[0] - 1) | (d->ac_root[0] - 1) << 4 |
	  (d->dc_root[1] - 1) << 8 | (d->ac_root[1] - 1) << 12);
	for (i = 0; i < 64; i++)
		W(J68_QTBL(0) + 4 * i, d->qy[i]);
	for (i = 0; i < 64; i++)
		W(J68_QTBL(1) + 4 * i, d->qc[i]);
	W(J68_FRAMEINFO2, d->restart & 0xffff);
	W(J68_INTMASK, 0x3fu << J68_INT_SHIFT_EN);
	W(J68_LDMA_CMD(0, 1), 0x8f12a000);
	W(J68_LDMA_CMD(0, 2), ((w - 12) * 16 & 0xfffc0) | 0xf200002);
	W(J68_LDMA_CMD(0, 3), 0x14bd0040);
	W(J68_LDMA_CMD(1, 1), 0x8011a080);
	W(J68_LDMA_CMD(1, 2), ((w - 4) * 16 & 0xfffc0) | 0xf200001);
	W(J68_LDMA_CMD(1, 3), 0x14bd0010);
	W(J68_LDMA_CMD(2, 1), 0x8011a0a0);
	W(J68_LDMA_CMD(2, 2), ((w - 4) * 16 & 0xfffc0) | 0xf200001);
	W(J68_LDMA_CMD(2, 3), 0x109d0010);
	W(J68_LDMA_CMD(0, 0), (d->y_pa & 0x7ffffff8u) | 2);
	W(J68_LDMA_CMD(1, 0), (d->c_pa & 0x7ffffff8u) | 2);
	W(J68_LDMA_CMD(2, 0), (d->c_pa & 0x7ffffff0u) | 10);
	W(J68_FRAMEINFO5, w * 7 + 16);
	W(J68_FRAMEINFO6, w * 7 + 16);
	W(J68_FRAMEINFO4, w * 15 + 16);
	W(J68_MCUBR, 6);
	W(J68_MCUTIR, J68_MCUTIR_420);
	W(J68_FRAMEINFO1, ((w >> 4) - 1) | (((d->height >> 4) - 1) << 13));
	W(J68_SEQCTL, J68_SEQ_START);
#undef W
	return 0;
}

/* INTMASK / INTSTS -> the pending J68_INT_* bits (jpeg_isr) */
static inline u32 j68_int_pending(u32 intmask, u32 intsts)
{
	return (intmask >> J68_INT_SHIFT_EN) & (intsts >> J68_INT_SHIFT_STS) & 0x3f;
}

/*
 * The JPEG header the engine is handed (jpg_async_enc_setheader's
 * template: SOI, DQT, SOF0, DHT, [DRI], SOS, no APP0): with the size
 * as coded, after rotation.  No padding: it goes through the VLC, the
 * scan follows it directly.  Returns the length, 0 on error.
 */
static inline u32 j68_header(u8 *buf, u32 room, u32 width, u32 height, const u8 *qy,
			     const u8 *qc, u32 restart)
{
	struct jpg_hdr_cfg c = {
		.width = width, .height = height, .fmt = JPG_FMT_420,
		.qy = qy, .qc = qc, .restart = restart, .jfif = false,
	};
	u32 len = 0, best = 0, a;

	/* jpg_write_header pads to a word with a COM segment: pick the base without */
	for (a = 0; a < 4; a++) {
		c.align_base = a;
		len = jpg_write_header(buf, room, &c);
		if (!len)
			return 0;
		if (!best || len < best)
			best = len;
	}
	for (a = 0; a < 4; a++) {
		c.align_base = a;
		if (jpg_write_header(buf, room, &c) == best)
			break;
	}
	return best;
}

#endif
