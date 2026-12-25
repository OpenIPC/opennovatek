/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51103 JPEG codec: the hardware-independent part of open_kdrv_jpg --
 * register map, quantisation tables, the JPEG header writer and parser,
 * the bit-rate control and the encode register programming -- free of
 * kernel dependencies so tests/kdrv_jpg_test.c runs it on the host.
 *
 * Ported in part from the Novatek NS02501 (NT98533) HDAL SDK, GPL,
 * code/hdal/drivers/k_driver/source/kdrv_builtin/nvt_jpg/:
 *   nvt_jpg_header.c   standard tables (Q tables in zig-zag order, the
 *                      encoder Huffman tables in the engine's format, DHT)
 *   nvt_jpegbrc.c      jpgbrc_predict_quality(), jpgbrc_gen_qtable_y/uv()
 *   nvt_jpg_enc.c      the quality -> Q table scaling (JpegTransStdQTable)
 *                      and the BRC2 step rules (jpg_get_brc_qf, VBR state)
 * and the register layout of NA51089's jpeg_reg.h, checked against
 * NA51103's kdrv_jpg.ko (docs/jpeg.md). The header writer, the parser and
 * the register programming are written fresh from that description.
 */
#ifndef KDRV_JPG_LOGIC_H
#define KDRV_JPG_LOGIC_H

#ifndef HOST_TEST
#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/types.h>
#include <linux/math64.h>
#define jpg_div_u64(a, b)	div64_u64((a), (b))
#else
#define jpg_div_u64(a, b)	((a) / (b))
#endif

/* ---------------------------------------------------------------- */
/* registers (docs/jpeg.md)                                          */

#define JPG_CTRL		0x00
#define   JPG_CTRL_ACT		(1u << 0)	/* start; clears at frame end */
#define   JPG_CTRL_SRST		(1u << 3)	/* software reset, self-clearing */
#define   JPG_CTRL_DMA_ABORT	(1u << 4)
#define   JPG_CTRL_DMA_IDLE	(1u << 5)	/* read only */
#define JPG_CFG			0x04
#define   JPG_CFG_DEC		(1u << 0)	/* 0 encode, 1 decode */
#define   JPG_CFG_RSTR_EN	(1u << 1)
#define   JPG_CFG_COMP3		(1u << 14)	/* 3 components (else Y only) */
#define   JPG_CFG_FMT_UV2	(1u << 15)	/* 2 U / 2 V blocks per MCU */
#define   JPG_CFG_FMT_Y_SHIFT	16		/* [17:16] 0: 1 Y, 1: 2 Y, 3: 4 Y */
#define   JPG_CFG_FMT_VERT	(1u << 18)
#define   JPG_CFG_FMT_MASK	(0xfu << 15)
#define   JPG_CFG_UV_SWAP	(1u << 19)	/* source CrCb */
#define   JPG_CFG_EOF_EN	(1u << 20)	/* append EOI, flush */
#define   JPG_CFG_FMT_TRANS	(1u << 24)	/* 4:2:0 source -> 4:2:2 stream */
#define   JPG_CFG_NEW_DMA	(1u << 25)	/* new image DMA (4:2:0 only) */
#define   JPG_CFG_ROT_SHIFT	26		/* [27:26] rotation */
#define   JPG_CFG_ROT_MASK	(3u << 26)
#define   JPG_CFG_SDE_EN	(1u << 29)	/* source decompression */
#define JPG_RSTR		0x0c		/* [15:0] restart interval - 1 */
#define JPG_LUT			0x10
#define   JPG_LUT_ADR_MASK	0x3ffu
#define   JPG_LUT_SEL_SHIFT	12		/* [15:12] table select */
#define   JPG_LUT_SEL_MASK	(0xfu << 12)
#define   JPG_LUT_SEL_QUANT	1
#define   JPG_LUT_SEL_MINCODE	2
#define   JPG_LUT_SEL_BASEIDX	4
#define   JPG_LUT_SEL_HUFFMAN	8
#define   JPG_LUT_AUTOI		(1u << 16)
#define   JPG_LUT_ACCESS	(1u << 20)
#define JPG_LUT_DATA		0x14
#define JPG_INT_EN		0x18
#define JPG_INT_STA		0x1c		/* write 1 to clear */
#define   JPG_INT_FRAME_END	(1u << 0)
#define   JPG_INT_SLICE_DONE	(1u << 1)
#define   JPG_INT_DEC_ERR	(1u << 2)
#define   JPG_INT_BS_FULL	(1u << 3)
#define   JPG_INT_DECMP_ERR	(1u << 4)
#define   JPG_INT_ABORT_DONE	(1u << 5)
#define   JPG_INT_ENC_MASK	(JPG_INT_FRAME_END | JPG_INT_BS_FULL | JPG_INT_DECMP_ERR)
#define JPG_SCALE		0x20
#define JPG_DATA_SIZE		0x28		/* [12:0] MCU columns - 1, [28:16] rows - 1 */
#define JPG_MCU			0x2c		/* [25:0] MCUs - 1 */
#define JPG_PAD			0x30		/* [3:0] right, [19:16] bottom padding */
#define JPG_BS			0x3c
#define   JPG_BS_OUT_EN		(1u << 5)
#define   JPG_BS_BURST64	(1u << 8)
#define JPG_BS_STADR		0x40
#define JPG_BS_BUFLEN		0x44		/* [24:0] */
#define   JPG_BS_BUFLEN_MAX	0x1ffffffu
#define JPG_BS_CURADR		0x48
#define JPG_BS_CODECLEN		0x4c		/* encode: bytes incl. EOI */
#define JPG_VERSION		0x50
#define JPG_Y_STADR		0x54
#define JPG_UV_STADR		0x58
#define JPG_Y_LOFS		0x60		/* line offset - 1 */
#define JPG_UV_LOFS		0x64
#define JPG_CROP_ST		0x84
#define   JPG_CROP_EN		(1u << 31)
#define JPG_CROP_SIZE		0x88
#define JPG_RHO_FIRST		0x8c		/* 7 words: rho at Q/8 .. 8Q */
#define JPG_CYCLE_CNT		0xa8
#define JPG_ERR_STS		0xac
#define JPG_BS_ADDR_H		0xc4		/* vendor writes 0x100 */
#define JPG_Y_ADDR_H		0xc8		/* DRAM address bits 35:32 */
#define JPG_UV_ADDR_H		0xcc
#define JPG_REG_SIZE		0x3000

#define JPG_LINEOFFSET_MAX	0x1fffcu
#define JPG_MAX_DIM		65528
#define JPG_MIN_BS_SIZE		850		/* vendor: bs_size must be > 849 */

/* ---------------------------------------------------------------- */
/* tables                                                            */

static const u8 jpg_zigzag[64] = {	/* zig-zag index -> natural index */
	0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5,
	12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
	35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
	58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

/* Annex K quantisation at quality 50, zig-zag order (nvt_jpg_header.c) */
static const u8 jpg_std_lum_q[64] = {
	16, 11, 12, 14, 12, 10, 16, 14, 13, 14, 18, 17, 16, 19, 24, 40,
	26, 24, 22, 22, 24, 49, 35, 37, 29, 40, 58, 51, 61, 60, 57, 51,
	56, 55, 64, 72, 92, 78, 64, 68, 87, 69, 55, 56, 80, 109, 81, 87,
	95, 98, 103, 104, 103, 62, 77, 113, 121, 112, 100, 120, 92, 101, 103, 99,
};

static const u8 jpg_std_chr_q[64] = {
	17, 18, 18, 24, 21, 24, 47, 26, 26, 47, 99, 66, 56, 66, 99, 99,
	99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
	99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
	99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
};

/* Annex K.3 Huffman tables: BITS (16) and HUFFVAL, as in the DHT segment */
static const u8 jpg_dc_lum_bits[16] = { 0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0 };
static const u8 jpg_dc_chr_bits[16] = { 0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0 };
static const u8 jpg_dc_vals[12] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
static const u8 jpg_ac_lum_bits[16] = { 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d };
static const u8 jpg_ac_lum_vals[162] = {
	0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06,
	0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08,
	0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72,
	0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28,
	0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45,
	0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59,
	0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75,
	0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
	0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3,
	0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6,
	0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9,
	0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2,
	0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4,
	0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa,
};
static const u8 jpg_ac_chr_bits[16] = { 0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77 };
static const u8 jpg_ac_chr_vals[162] = {
	0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41,
	0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91,
	0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1,
	0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26,
	0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44,
	0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58,
	0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74,
	0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87,
	0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a,
	0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4,
	0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7,
	0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda,
	0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4,
	0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa,
};

/*
 * The same tables in the engine's encoder format (nvt_jpg_header.c
 * gstd_enc_*): one 16-bit entry per symbol in HUFFVAL order, code length
 * in the high byte, code in the low byte (low 8 bits of the code; longer
 * codes take their high bits from the canonical structure). Loaded through
 * the LUT port as table 8, two entries a word: luma AC (162), luma DC (14,
 * two padding), chroma AC (162), chroma DC (12).
 */
static const u16 jpg_hw_lum_ac[162] = {
	0x0100, 0x0101, 0x0204, 0x030B, 0x041A, 0x0678, 0x07F8, 0x09F6, 0x0F82, 0x0F83,
	0x030C, 0x041B, 0x0679, 0x08F6, 0x0AF6, 0x0F84, 0x0F85, 0x0F86, 0x0F87, 0x0F88,
	0x041C, 0x07F9, 0x09F7, 0x0BF4, 0x0F89, 0x0F8A, 0x0F8B, 0x0F8C, 0x0F8D, 0x0F8E,
	0x053A, 0x08F7, 0x0BF5, 0x0F8F, 0x0F90, 0x0F91, 0x0F92, 0x0F93, 0x0F94, 0x0F95,
	0x053B, 0x09F8, 0x0F96, 0x0F97, 0x0F98, 0x0F99, 0x0F9A, 0x0F9B, 0x0F9C, 0x0F9D,
	0x067A, 0x0AF7, 0x0F9E, 0x0F9F, 0x0FA0, 0x0FA1, 0x0FA2, 0x0FA3, 0x0FA4, 0x0FA5,
	0x067B, 0x0BF6, 0x0FA6, 0x0FA7, 0x0FA8, 0x0FA9, 0x0FAA, 0x0FAB, 0x0FAC, 0x0FAD,
	0x07FA, 0x0BF7, 0x0FAE, 0x0FAF, 0x0FB0, 0x0FB1, 0x0FB2, 0x0FB3, 0x0FB4, 0x0FB5,
	0x08F8, 0x0EC0, 0x0FB6, 0x0FB7, 0x0FB8, 0x0FB9, 0x0FBA, 0x0FBB, 0x0FBC, 0x0FBD,
	0x08F9, 0x0FBE, 0x0FBF, 0x0FC0, 0x0FC1, 0x0FC2, 0x0FC3, 0x0FC4, 0x0FC5, 0x0FC6,
	0x08FA, 0x0FC7, 0x0FC8, 0x0FC9, 0x0FCA, 0x0FCB, 0x0FCC, 0x0FCD, 0x0FCE, 0x0FCF,
	0x09F9, 0x0FD0, 0x0FD1, 0x0FD2, 0x0FD3, 0x0FD4, 0x0FD5, 0x0FD6, 0x0FD7, 0x0FD8,
	0x09FA, 0x0FD9, 0x0FDA, 0x0FDB, 0x0FDC, 0x0FDD, 0x0FDE, 0x0FDF, 0x0FE0, 0x0FE1,
	0x0AF8, 0x0FE2, 0x0FE3, 0x0FE4, 0x0FE5, 0x0FE6, 0x0FE7, 0x0FE8, 0x0FE9, 0x0FEA,
	0x0FEB, 0x0FEC, 0x0FED, 0x0FEE, 0x0FEF, 0x0FF0, 0x0FF1, 0x0FF2, 0x0FF3, 0x0FF4,
	0x0FF5, 0x0FF6, 0x0FF7, 0x0FF8, 0x0FF9, 0x0FFA, 0x0FFB, 0x0FFC, 0x0FFD, 0x0FFE,
	0x030A, 0x0AF9
};
static const u16 jpg_hw_chr_ac[162] = {
	0x0101, 0x0204, 0x030A, 0x0418, 0x0419, 0x0538, 0x0678, 0x08F4, 0x09F6, 0x0BF4,
	0x030B, 0x0539, 0x07F6, 0x08F5, 0x0AF6, 0x0BF5, 0x0F88, 0x0F89, 0x0F8A, 0x0F8B,
	0x041A, 0x07F7, 0x09F7, 0x0BF6, 0x0EC2, 0x0F8C, 0x0F8D, 0x0F8E, 0x0F8F, 0x0F90,
	0x041B, 0x07F8, 0x09F8, 0x0BF7, 0x0F91, 0x0F92, 0x0F93, 0x0F94, 0x0F95, 0x0F96,
	0x053A, 0x08F6, 0x0F97, 0x0F98, 0x0F99, 0x0F9A, 0x0F9B, 0x0F9C, 0x0F9D, 0x0F9E,
	0x053B, 0x09F9, 0x0F9F, 0x0FA0, 0x0FA1, 0x0FA2, 0x0FA3, 0x0FA4, 0x0FA5, 0x0FA6,
	0x0679, 0x0AF7, 0x0FA7, 0x0FA8, 0x0FA9, 0x0FAA, 0x0FAB, 0x0FAC, 0x0FAD, 0x0FAE,
	0x067A, 0x0AF8, 0x0FAF, 0x0FB0, 0x0FB1, 0x0FB2, 0x0FB3, 0x0FB4, 0x0FB5, 0x0FB6,
	0x07F9, 0x0FB7, 0x0FB8, 0x0FB9, 0x0FBA, 0x0FBB, 0x0FBC, 0x0FBD, 0x0FBE, 0x0FBF,
	0x08F7, 0x0FC0, 0x0FC1, 0x0FC2, 0x0FC3, 0x0FC4, 0x0FC5, 0x0FC6, 0x0FC7, 0x0FC8,
	0x08F8, 0x0FC9, 0x0FCA, 0x0FCB, 0x0FCC, 0x0FCD, 0x0FCE, 0x0FCF, 0x0FD0, 0x0FD1,
	0x08F9, 0x0FD2, 0x0FD3, 0x0FD4, 0x0FD5, 0x0FD6, 0x0FD7, 0x0FD8, 0x0FD9, 0x0FDA,
	0x08FA, 0x0FDB, 0x0FDC, 0x0FDD, 0x0FDE, 0x0FDF, 0x0FE0, 0x0FE1, 0x0FE2, 0x0FE3,
	0x0AF9, 0x0FE4, 0x0FE5, 0x0FE6, 0x0FE7, 0x0FE8, 0x0FE9, 0x0FEA, 0x0FEB, 0x0FEC,
	0x0DE0, 0x0FED, 0x0FEE, 0x0FEF, 0x0FF0, 0x0FF1, 0x0FF2, 0x0FF3, 0x0FF4, 0x0FF5,
	0x0EC3, 0x0FF6, 0x0FF7, 0x0FF8, 0x0FF9, 0x0FFA, 0x0FFB, 0x0FFC, 0x0FFD, 0x0FFE,
	0x0100, 0x09FA
};
static const u16 jpg_hw_lum_dc[14] = {
	0x0100, 0x0202, 0x0203, 0x0204, 0x0205, 0x0206, 0x030E, 0x041E, 0x053E, 0x067E, 0x07FE, 0x08FE, 0x0000, 0x0000
};
static const u16 jpg_hw_chr_dc[12] = {
	0x0100, 0x0101, 0x0102, 0x0206, 0x030E, 0x041E, 0x053E, 0x067E, 0x07FE, 0x08FE, 0x09FE, 0x0AFE
};

/* ---------------------------------------------------------------- */
/* quantisation                                                      */

static inline u8 jpg_q_clamp(u32 v)
{
	return v < 1 ? 1 : v > 255 ? 255 : (u8)v;
}

/*
 * Quality 1..99 -> the IJG scaling of the Annex K tables (5000/q below 50,
 * 200 - 2q from 50), rounded; 100 and above: all ones; 0: quality 50.
 * (The vendor, ported from JpegTransStdQTable, also maps 0 to a built-in
 * table; 0 is not a valid quality at the API and is clamped to 1 there.)
 */
static inline void jpg_gen_qtables(u32 quality, u8 *qy, u8 *qc)
{
	u32 scale, i;

	if (quality >= 100) {
		memset(qy, 1, 64);
		memset(qc, 1, 64);
		return;
	}
	if (quality == 0)
		quality = 50;
	scale = quality < 50 ? 5000 / quality : 200 - quality * 2;
	for (i = 0; i < 64; i++) {
		qy[i] = jpg_q_clamp((jpg_std_lum_q[i] * scale + 50) / 100);
		qc[i] = jpg_q_clamp((jpg_std_chr_q[i] * scale + 50) / 100);
	}
}

/* nvt_jpegbrc.c: QF 0..512 scales a table by QF/512 (0: all ones) */
static inline void jpgbrc_gen_qtable(u32 qf, const u8 *std, u8 *out)
{
	u32 i;

	if (qf == 0) {
		memset(out, 1, 64);
		return;
	}
	for (i = 0; i < 64; i++)
		out[i] = jpg_q_clamp((std[i] * qf + 256) >> 9);
}

/* ---------------------------------------------------------------- */
/* header writer                                                     */

enum jpg_fmt {
	JPG_FMT_422 = 0,	/* KDRV_JPEGYUV_FORMAT_422: H2V1 */
	JPG_FMT_420 = 1,	/* KDRV_JPEGYUV_FORMAT_420: H2V2 */
	JPG_FMT_400 = 4,	/* Y only */
	JPG_FMT_OTHER = 0xff,
};

struct jpg_hdr_cfg {
	u32 width, height;	/* as in the stream (after rotation) */
	u32 fmt;		/* enum jpg_fmt */
	const u8 *qy, *qc;	/* zig-zag order */
	u32 restart;		/* MCUs, 0: no DRI */
	bool jfif;		/* APP0 JFIF segment */
	u32 align_base;		/* the header ends at (align_base + len) % 4 == 0 */
};

#define JPG_HDR_MAX		700

static inline u8 *jpg_put16(u8 *p, u32 v)
{
	p[0] = (u8)(v >> 8);
	p[1] = (u8)v;
	return p + 2;
}

static inline u8 *jpg_put_dht(u8 *p, u32 tc_th, const u8 *bits, const u8 *vals)
{
	u32 i, n = 0;

	*p++ = (u8)tc_th;
	for (i = 0; i < 16; i++) {
		*p++ = bits[i];
		n += bits[i];
	}
	memcpy(p, vals, n);
	return p + n;
}

/*
 * SOI, [APP0 JFIF], DQT, SOF0, DHT, [DRI], [COM padding], SOS: everything
 * before the entropy-coded data the engine writes. Returns the length, or
 * 0 if 'room' is too small or the configuration is invalid.
 */
static inline u32 jpg_write_header(u8 *buf, u32 room, const struct jpg_hdr_cfg *c)
{
	u8 tmp[JPG_HDR_MAX], *p = tmp, *sos;
	u32 ncomp, len, pad;

	if (!c->width || !c->height || c->width > JPG_MAX_DIM || c->height > JPG_MAX_DIM ||
	    (c->fmt != JPG_FMT_420 && c->fmt != JPG_FMT_422 && c->fmt != JPG_FMT_400) ||
	    c->restart > 0xffff)
		return 0;
	ncomp = c->fmt == JPG_FMT_400 ? 1 : 3;

	p = jpg_put16(p, 0xffd8);
	if (c->jfif) {
		p = jpg_put16(p, 0xffe0);
		p = jpg_put16(p, 16);
		memcpy(p, "JFIF", 5);
		p += 5;
		*p++ = 1;		/* version 1.01 */
		*p++ = 1;
		*p++ = 0;		/* no units, aspect 1:1 */
		p = jpg_put16(p, 1);
		p = jpg_put16(p, 1);
		*p++ = 0;		/* no thumbnail */
		*p++ = 0;
	}
	p = jpg_put16(p, 0xffdb);
	p = jpg_put16(p, 2 + 65 * (ncomp == 3 ? 2 : 1));
	*p++ = 0;
	memcpy(p, c->qy, 64);
	p += 64;
	if (ncomp == 3) {
		*p++ = 1;
		memcpy(p, c->qc, 64);
		p += 64;
	}
	p = jpg_put16(p, 0xffc0);
	p = jpg_put16(p, 8 + 3 * ncomp);
	*p++ = 8;
	p = jpg_put16(p, c->height);
	p = jpg_put16(p, c->width);
	*p++ = (u8)ncomp;
	*p++ = 1;
	*p++ = ncomp == 1 ? 0x11 : c->fmt == JPG_FMT_420 ? 0x22 : 0x21;
	*p++ = 0;
	if (ncomp == 3) {
		*p++ = 2; *p++ = 0x11; *p++ = 1;
		*p++ = 3; *p++ = 0x11; *p++ = 1;
	}
	p = jpg_put16(p, 0xffc4);
	p = jpg_put16(p, ncomp == 3 ? 0x1a2 : 2 + 17 + 12 + 17 + 162);
	p = jpg_put_dht(p, 0x00, jpg_dc_lum_bits, jpg_dc_vals);
	p = jpg_put_dht(p, 0x10, jpg_ac_lum_bits, jpg_ac_lum_vals);
	if (ncomp == 3) {
		p = jpg_put_dht(p, 0x01, jpg_dc_chr_bits, jpg_dc_vals);
		p = jpg_put_dht(p, 0x11, jpg_ac_chr_bits, jpg_ac_chr_vals);
	}
	if (c->restart) {
		p = jpg_put16(p, 0xffdd);
		p = jpg_put16(p, 4);
		p = jpg_put16(p, c->restart);
	}
	/* SOS is 8 + 2 * ncomp bytes; pad with a COM segment (4 + pad bytes) so the
	 * entropy-coded data starts word aligned (the engine needs it) */
	len = (u32)(p - tmp) + 8 + 2 * ncomp;
	pad = (4 - ((c->align_base + len) & 3)) & 3;
	if (pad) {
		p = jpg_put16(p, 0xfffe);
		p = jpg_put16(p, 2 + pad);
		memset(p, 0, pad);
		p += pad;
	}
	sos = p;
	p = jpg_put16(p, 0xffda);
	p = jpg_put16(p, 6 + 2 * ncomp);
	*p++ = (u8)ncomp;
	*p++ = 1; *p++ = 0x00;
	if (ncomp == 3) {
		*p++ = 2; *p++ = 0x11;
		*p++ = 3; *p++ = 0x11;
	}
	*p++ = 0;		/* Ss */
	*p++ = 63;		/* Se */
	*p++ = 0;		/* Ah/Al */
	(void)sos;
	len = (u32)(p - tmp);
	if (len > room)
		return 0;
	memcpy(buf, tmp, len);
	return len;
}

/* ---------------------------------------------------------------- */
/* header parser                                                     */

/* error codes as nvt_jpg_parseheader.c's JPG_HEADER_ER */
#define JPG_HDR_OK		0x0000
#define JPG_HDR_ER_MARKER	0xffff	/* invalid or reserved marker, truncated */
#define JPG_HDR_ER_SOI_NF	0xd8ff
#define JPG_HDR_ER_DQT_LEN	0xdb00
#define JPG_HDR_ER_DQT_TYPE	0xdb01
#define JPG_HDR_ER_SOF_NBL	0xc1cf	/* not baseline */
#define JPG_HDR_ER_SOF_P	0xc004	/* precision != 8 */
#define JPG_HDR_ER_SOF_NC	0xc005	/* components / sampling the engine lacks */
#define JPG_HDR_ER_DHT_LEN	0xc400
#define JPG_HDR_ER_DHT_TYPE	0xc401
#define JPG_HDR_ER_SOS_NF	0xdaff

struct jpg_hdr_info {
	u32 width, height;
	u32 fmt;		/* enum jpg_fmt */
	u32 ncomp;
	u32 restart;
	u32 header_len;		/* offset of the entropy-coded data */
	const u8 *q[4];		/* by table id, zig-zag, 8-bit tables only */
	const u8 *dc_bits[2], *dc_vals[2], *ac_bits[2], *ac_vals[2];
	u8 comp_q[3];		/* Q table of each component */
	u8 comp_td[3], comp_ta[3];	/* Huffman tables of each component (SOS) */
};

/*
 * Bytes a decode writes at y_addr: Y lines of ALIGN64(w), ALIGN16(h) of
 * them, then the chroma after it. In 64 bits: 65528 x 65528, the largest
 * SOF, aligns to 65536 x 65536, which is 0 in 32.
 */
static inline u64 jpg_dec_out_size(const struct jpg_hdr_info *h)
{
	return (u64)((h->width + 63) & ~63u) * ((h->height + 15) & ~15u) * 3 / 2;
}

static inline u32 jpg_get16(const u8 *p)
{
	return ((u32)p[0] << 8) | p[1];
}

/*
 * Parse a JPEG header up to and including SOS. Baseline (SOF0) only, 8-bit
 * Q tables; formats: 3 components H2V2 / H2V1 (or 1 component), the
 * chroma 1x1. Every length is checked against 'size', by subtraction
 * (pos <= end <= size throughout: no sum can wrap whatever size is).
 */
static inline u32 jpg_parse_header(const u8 *buf, u32 size, struct jpg_hdr_info *h)
{
	u32 pos = 2, seg, len, i, n, total, end;
	bool sof = false;

	memset(h, 0, sizeof(*h));
	if (size < 4 || buf[0] != 0xff || buf[1] != 0xd8)
		return JPG_HDR_ER_SOI_NF;
	for (;;) {
		if (size - pos < 4)
			return JPG_HDR_ER_MARKER;
		if (buf[pos] != 0xff)
			return JPG_HDR_ER_MARKER;
		while (buf[pos + 1] == 0xff) {		/* fill bytes */
			if (size - ++pos < 4)
				return JPG_HDR_ER_MARKER;
		}
		seg = buf[pos + 1];
		if (seg == 0xd8 || seg == 0xd9 || (seg >= 0xd0 && seg <= 0xd7) || seg == 0x01)
			return JPG_HDR_ER_MARKER;
		len = jpg_get16(buf + pos + 2);
		if (len < 2 || len > size - pos - 2)
			return seg == 0xdb ? JPG_HDR_ER_DQT_LEN :
			       seg == 0xc4 ? JPG_HDR_ER_DHT_LEN : JPG_HDR_ER_MARKER;
		end = pos + 2 + len;
		switch (seg) {
		case 0xdb:			/* DQT */
			for (i = pos + 4; i < end; i += 65) {
				if ((buf[i] >> 4) != 0 || (buf[i] & 0xf) > 3)
					return JPG_HDR_ER_DQT_TYPE;
				if (end - i < 65)
					return JPG_HDR_ER_DQT_LEN;
				h->q[buf[i] & 3] = buf + i + 1;
			}
			break;
		case 0xc4:			/* DHT */
			for (i = pos + 4; i < end; i += 17 + total) {
				u32 tc = buf[i] >> 4, th = buf[i] & 0xf;

				if (end - i < 17)
					return JPG_HDR_ER_DHT_LEN;
				for (total = 0, n = 0; n < 16; n++)
					total += buf[i + 1 + n];
				if (tc > 1 || th > 1 || (tc == 0 && total > 12) || total > 162)
					return JPG_HDR_ER_DHT_TYPE;
				if (end - i - 17 < total)
					return JPG_HDR_ER_DHT_LEN;
				if (tc) {
					h->ac_bits[th] = buf + i + 1;
					h->ac_vals[th] = buf + i + 17;
				} else {
					h->dc_bits[th] = buf + i + 1;
					h->dc_vals[th] = buf + i + 17;
				}
			}
			break;
		case 0xc0:			/* SOF0 */
			if (len < 8)
				return JPG_HDR_ER_MARKER;
			if (buf[pos + 4] != 8)
				return JPG_HDR_ER_SOF_P;
			h->height = jpg_get16(buf + pos + 5);
			h->width = jpg_get16(buf + pos + 7);
			h->ncomp = buf[pos + 9];
			if ((h->ncomp != 1 && h->ncomp != 3) || len != 8 + 3 * h->ncomp)
				return JPG_HDR_ER_SOF_NC;
			if (!h->width || !h->height)
				return JPG_HDR_ER_MARKER;
			for (i = 0; i < h->ncomp; i++) {
				h->comp_q[i] = buf[pos + 12 + 3 * i] & 3;
				if (i && buf[pos + 11 + 3 * i] != 0x11)
					h->fmt = JPG_FMT_OTHER;
			}
			if (h->ncomp == 1)
				h->fmt = JPG_FMT_400;
			else if (h->fmt != JPG_FMT_OTHER)
				h->fmt = buf[pos + 11] == 0x22 ? JPG_FMT_420 :
					 buf[pos + 11] == 0x21 ? JPG_FMT_422 : JPG_FMT_OTHER;
			sof = true;
			break;
		case 0xc1: case 0xc2: case 0xc3: case 0xc5: case 0xc6: case 0xc7:
		case 0xc9: case 0xca: case 0xcb: case 0xcd: case 0xce: case 0xcf:
			return JPG_HDR_ER_SOF_NBL;
		case 0xdd:			/* DRI */
			if (len != 4)
				return JPG_HDR_ER_MARKER;
			h->restart = jpg_get16(buf + pos + 4);
			break;
		case 0xda:			/* SOS */
			if (!sof)
				return JPG_HDR_ER_MARKER;
			n = buf[pos + 4];
			if (n != h->ncomp || len != 6 + 2 * n)
				return JPG_HDR_ER_SOF_NC;
			for (i = 0; i < n; i++) {
				h->comp_td[i] = buf[pos + 6 + 2 * i] >> 4;
				h->comp_ta[i] = buf[pos + 6 + 2 * i] & 0xf;
				if (h->comp_td[i] > 1 || h->comp_ta[i] > 1 ||
				    !h->dc_bits[h->comp_td[i]] || !h->ac_bits[h->comp_ta[i]])
					return JPG_HDR_ER_DHT_TYPE;
				if (!h->q[h->comp_q[i]])
					return JPG_HDR_ER_DQT_TYPE;
			}
			if (buf[pos + 5 + 2 * n] != 0 || buf[pos + 6 + 2 * n] != 63 ||
			    buf[pos + 7 + 2 * n] != 0)
				return JPG_HDR_ER_SOF_NBL;
			h->header_len = end;
			return JPG_HDR_OK;
		default:			/* APPn, COM, DNL...: skipped */
			break;
		}
		pos = end;
	}
}

/* ---------------------------------------------------------------- */
/* bit-rate control                                                  */

#define JPGBRC_QUALITY_MIN	1
#define JPGBRC_QUALITY_MAX	512
#define JPG_BRC_UPPER		105	/* % of the frame target */
#define JPG_BRC_LOWER		95
#define JPG_BRC_STEP		2
#define JPG_BRC_MIN_Q		5
#define JPG_BRC_MAX_Q		99
#define JPG_BRC_RECORDS		120	/* the byte-rate window, frames */

enum { JPGBRC_RESULT_OK, JPGBRC_RESULT_OVERFLOW, JPGBRC_RESULT_UNDERFLOW };

/*
 * nvt_jpegbrc.c jpgbrc_predict_quality(): from the coded size of a frame
 * at QF cur_qf and the engine's rho counters (zero coefficients the frame
 * would have had at QF/8 .. 8QF, JPG_RHO_FIRST..), the QF that would hit
 * target bytes: Rc / (T - Zc) = Rt / (T - Zt).
 */
static inline u32 jpgbrc_predict_quality(u32 width, u32 height, u32 fmt, u32 target_byte,
					 u32 cur_qf, u32 cur_rate, const u32 rho[7],
					 int *result)
{
	u64 total, ratio, target_rho, qf = 0, q0, q1, r0, r1, t;
	s64 trho;
	u32 i;

	*result = JPGBRC_RESULT_OK;
	if (!target_byte || !width || !height || !cur_rate)
		return cur_qf;
	total = (u64)width * height;
	if (fmt == JPG_FMT_420)
		total += total >> 1;
	else if (fmt == JPG_FMT_422)
		total <<= 1;
	ratio = jpg_div_u64(((u64)target_byte << 16) + (cur_rate >> 1), cur_rate);
	trho = (s64)total * (s64)(65536 - (s64)ratio) + (s64)(ratio * rho[3]);
	if (trho < 0) {
		*result = JPGBRC_RESULT_UNDERFLOW;
		return JPGBRC_QUALITY_MIN;
	}
	target_rho = (u64)trho >> 16;
	for (i = 0; i < 7; i++) {
		if (target_rho < rho[i]) {
			if (i == 0) {
				qf = cur_qf >> 3;
				if (qf == 16 && target_rho + rho[1] < ((u64)rho[0] << 1))
					qf = 8;
			} else {
				r0 = rho[i - 1];
				r1 = rho[i];
				q0 = ((u64)cur_qf << (i - 1)) >> 3;
				q1 = ((u64)cur_qf << i) >> 3;
				t = jpg_div_u64(((target_rho - r0) << 7) + ((r1 - r0) >> 1), r1 - r0);
				qf = ((q0 << 7) + t * (q1 - q0) + (1 << 6)) >> 7;
			}
			break;
		}
	}
	if (i == 7)
		qf = (u64)cur_qf << 8;
	if (qf > JPGBRC_QUALITY_MAX) {
		*result = JPGBRC_RESULT_OVERFLOW;
		qf = JPGBRC_QUALITY_MAX;
	} else if (qf < JPGBRC_QUALITY_MIN) {
		*result = JPGBRC_RESULT_UNDERFLOW;
		qf = JPGBRC_QUALITY_MIN;
	}
	return (u32)qf;
}

/* per-channel rate control state (the vendor's BRC2 scheme) */
struct jpg_rc {
	/* settings (VDOJPGE_SET_JPEG_RC) */
	u32 enable, base_qp, vbr_mode, min_q, max_q, bitrate, fr_base, fr_incr;
	bool update;			/* settings changed: re-initialise */
	/* state */
	u32 quality;			/* CBR quality (std-table quality 1..100) */
	u32 vbr_quality;		/* VBR: the fixed quality of the normal state */
	bool vbr_cbr;			/* VBR: over budget, running as CBR */
	u32 target, ubound, lbound;	/* bytes per frame */
	u32 overflow_rate;		/* VBR: bytes per measure period */
	u32 qf;				/* rho prediction, for /proc */
	u32 rec[JPG_BRC_RECORDS], push, pop, num, period;
	u32 byterate;			/* bytes over the last 'period' frames */
	u32 last_size;
};

static inline u32 jpg_clamp_q(const struct jpg_rc *rc, u32 q)
{
	if (rc->min_q && q < rc->min_q)
		q = rc->min_q;
	if (rc->max_q && q > rc->max_q)
		q = rc->max_q;
	return q;
}

static inline u32 jpg_q1_100(u32 q)
{
	return q < 1 ? 1 : q > 100 ? 100 : q;
}

static inline void jpg_rc_set(struct jpg_rc *rc, u32 enable, u32 base_qp, u32 vbr_mode,
			      u32 min_q, u32 max_q, u32 bitrate, u32 fr_base, u32 fr_incr)
{
	rc->enable = enable;
	rc->base_qp = jpg_q1_100(base_qp);
	rc->vbr_mode = vbr_mode;
	if (max_q && max_q < min_q) {	/* the vendor's rule */
		min_q = 1;
		max_q = 100;
	}
	rc->min_q = min_q ? jpg_q1_100(min_q) : 0;	/* 0: no limit */
	rc->max_q = max_q ? jpg_q1_100(max_q) : 0;
	rc->bitrate = bitrate;
	rc->fr_base = fr_base;
	rc->fr_incr = fr_incr;
	rc->update = true;
}

static inline void jpg_rc_init(struct jpg_rc *rc)
{
	if (!rc->fr_base || !rc->fr_incr) {
		rc->fr_base = 30;
		rc->fr_incr = 1;
	}
	rc->quality = jpg_clamp_q(rc, rc->base_qp);
	rc->vbr_quality = rc->quality;
	rc->vbr_cbr = false;
	rc->target = (u32)jpg_div_u64((u64)(rc->bitrate >> 3) * rc->fr_incr, rc->fr_base);
	rc->ubound = (u32)jpg_div_u64((u64)rc->target * JPG_BRC_UPPER, 100);
	rc->lbound = (u32)jpg_div_u64((u64)rc->target * JPG_BRC_LOWER, 100);
	rc->period = (rc->fr_base + rc->fr_incr - 1) / rc->fr_incr;
	if (rc->period > JPG_BRC_RECORDS)
		rc->period = JPG_BRC_RECORDS;
	if (!rc->period)
		rc->period = 1;
	rc->overflow_rate = (u32)jpg_div_u64((u64)rc->target * rc->period, 1);
	rc->push = rc->pop = rc->num = 0;
	rc->byterate = 0;
	rc->qf = 0;
	rc->update = false;
}

/* the quality to encode the next frame with; frame_q: the frame's own */
static inline u32 jpg_rc_quality(struct jpg_rc *rc, u32 frame_q)
{
	if (!rc->enable || !rc->bitrate)
		return jpg_q1_100(frame_q);
	if (rc->update)
		jpg_rc_init(rc);
	if (rc->vbr_mode && !rc->vbr_cbr)
		return rc->vbr_quality;
	rc->quality = jpg_clamp_q(rc, rc->quality);
	return rc->quality;
}

static inline void jpg_rc_step(struct jpg_rc *rc, u32 size)
{
	if (size > rc->ubound) {
		rc->quality = rc->quality > JPG_BRC_STEP ? rc->quality - JPG_BRC_STEP : 1;
		if (rc->quality < JPG_BRC_MIN_Q)
			rc->quality = JPG_BRC_MIN_Q;
	}
	if (size < rc->lbound) {
		rc->quality += JPG_BRC_STEP;
		if (rc->quality > JPG_BRC_MAX_Q)
			rc->quality = JPG_BRC_MAX_Q;
	}
	rc->quality = jpg_clamp_q(rc, rc->quality);
}

/* after a frame of 'size' bytes (header included) at 'width' x 'height' */
static inline void jpg_rc_update(struct jpg_rc *rc, u32 size, u32 width, u32 height,
				 u32 fmt, const u32 rho[7])
{
	int res;

	if (!rc->enable || !rc->bitrate || rc->update)
		return;
	rc->last_size = size;
	if (rc->num >= rc->period) {
		rc->byterate -= rc->rec[rc->pop];
		rc->pop = (rc->pop + 1) % JPG_BRC_RECORDS;
	} else {
		rc->num++;
	}
	rc->byterate += size;
	rc->rec[rc->push] = size;
	rc->push = (rc->push + 1) % JPG_BRC_RECORDS;
	if (rho)
		rc->qf = jpgbrc_predict_quality(width, height, fmt, rc->target,
						rc->qf ? rc->qf : 256, size, rho, &res);
	if (rc->vbr_mode) {
		if (!rc->vbr_cbr) {
			if (rc->num >= rc->period && rc->byterate > rc->overflow_rate) {
				rc->vbr_cbr = true;	/* VBR -> CBR from the VBR quality */
				rc->quality = rc->vbr_quality;
			}
		} else {
			jpg_rc_step(rc, size);
			if (rc->quality > rc->vbr_quality)
				rc->vbr_cbr = false;	/* CBR -> VBR */
		}
		return;
	}
	jpg_rc_step(rc, size);
}

/* ---------------------------------------------------------------- */
/* encode register programming                                       */

struct jpg_write {
	u32 off, val;
};

/* what one encode needs, all validated by jpg_enc_check() */
struct jpg_enc_job {
	u32 width, height;		/* source size */
	u32 fmt;			/* JPG_FMT_420 / JPG_FMT_422 */
	u32 y_pa, c_pa, y_lofs, c_lofs;
	u32 bs_pa, bs_len;		/* where the engine writes (after the header) */
	u32 restart;
	u32 rotate;			/* 0..3 */
	bool uv_swap, fmt_trans;
	const u8 *qy, *qc;
};

#define JPG_ENC_MAX_WRITES	(64 + 180 + 40)

static inline int jpg_enc_check(const struct jpg_enc_job *j)
{
	if (!j->width || !j->height || j->width > JPG_MAX_DIM || j->height > JPG_MAX_DIM)
		return -1;
	if (j->fmt != JPG_FMT_420 && j->fmt != JPG_FMT_422)
		return -1;
	if (!j->y_lofs || j->y_lofs > JPG_LINEOFFSET_MAX || (j->y_lofs & 3) ||
	    !j->c_lofs || j->c_lofs > JPG_LINEOFFSET_MAX || (j->c_lofs & 3))
		return -1;
	if (j->y_lofs < j->width || j->c_lofs < j->width)
		return -1;
	if (!j->y_pa || !j->c_pa || !j->bs_pa || (j->bs_pa & 3) || j->bs_len < 256)
		return -1;
	if (j->restart > 0x10000 || j->rotate > 3)
		return -1;
	if (j->fmt_trans && (j->fmt != JPG_FMT_420 || j->rotate || j->uv_swap))
		return -1;
	return 0;
}

/*
 * The register writes of one encode, in the vendor's order (docs/jpeg.md,
 * "Encode sequence"), up to but not including the software reset and the
 * start (CTRL), which need a poll. CFG is computed whole (decode bit 0).
 */
static inline int jpg_enc_program(const struct jpg_enc_job *j, struct jpg_write *w)
{
	u32 cfg, mcu_w, mcu_h, i, n = 0, pr, pb, y_pa = j->y_pa, c_pa = j->c_pa;
	u32 ah = (j->height + 15) & ~15u;

#define W(o, v) do { w[n].off = (o); w[n].val = (v); n++; } while (0)
	/* quantisation: LUT table 1, auto-increment, luma then chroma */
	W(JPG_LUT, JPG_LUT_ACCESS);
	W(JPG_LUT, JPG_LUT_ACCESS | JPG_LUT_AUTOI | (JPG_LUT_SEL_QUANT << JPG_LUT_SEL_SHIFT));
	for (i = 0; i < 64; i += 4)
		W(JPG_LUT_DATA, j->qy[i] | j->qy[i + 1] << 8 | j->qy[i + 2] << 16 |
				(u32)j->qy[i + 3] << 24);
	for (i = 0; i < 64; i += 4)
		W(JPG_LUT_DATA, j->qc[i] | j->qc[i + 1] << 8 | j->qc[i + 2] << 16 |
				(u32)j->qc[i + 3] << 24);
	W(JPG_LUT, JPG_LUT_ACCESS);
	W(JPG_LUT, 0);

	/* format and size: MCU is 16x16 (4:2:0) or 16x8 (4:2:2) */
	cfg = JPG_CFG_COMP3 | JPG_CFG_EOF_EN;
	cfg |= (j->fmt == JPG_FMT_420 ? 3u : 1u) << JPG_CFG_FMT_Y_SHIFT;
	mcu_w = (j->width + 15) >> 4;
	mcu_h = j->fmt == JPG_FMT_420 ? (j->height + 15) >> 4 : (j->height + 7) >> 3;
	W(JPG_DATA_SIZE, ((mcu_w - 1) & 0x1fff) | (((mcu_h - 1) & 0x1fff) << 16));
	W(JPG_MCU, (mcu_w * mcu_h - 1) & 0x3ffffff);
	W(JPG_Y_LOFS, j->y_lofs - 1);
	W(JPG_UV_LOFS, j->c_lofs - 1);

	/* Huffman: LUT table 8, AC/DC luma, AC/DC chroma, two entries a word */
	W(JPG_LUT, JPG_LUT_ACCESS);
	W(JPG_LUT, JPG_LUT_ACCESS | JPG_LUT_AUTOI | (JPG_LUT_SEL_HUFFMAN << JPG_LUT_SEL_SHIFT));
	for (i = 0; i < 162; i += 2)
		W(JPG_LUT_DATA, jpg_hw_lum_ac[i] | (u32)jpg_hw_lum_ac[i + 1] << 16);
	for (i = 0; i < 14; i += 2)
		W(JPG_LUT_DATA, jpg_hw_lum_dc[i] | (u32)jpg_hw_lum_dc[i + 1] << 16);
	for (i = 0; i < 162; i += 2)
		W(JPG_LUT_DATA, jpg_hw_chr_ac[i] | (u32)jpg_hw_chr_ac[i + 1] << 16);
	for (i = 0; i < 12; i += 2)
		W(JPG_LUT_DATA, jpg_hw_chr_dc[i] | (u32)jpg_hw_chr_dc[i + 1] << 16);
	W(JPG_LUT, JPG_LUT_ACCESS);
	W(JPG_LUT, 0);

	W(JPG_BS, JPG_BS_OUT_EN | JPG_BS_BURST64);
	W(JPG_CROP_ST, 0);
	if (j->uv_swap)
		cfg |= JPG_CFG_UV_SWAP | JPG_CFG_NEW_DMA;

	/* 2 (90 clockwise) and 3 (180): the engine reads bottom-up from the padded height */
	if (j->rotate == 2 || j->rotate == 3) {
		y_pa -= j->y_lofs * (ah - j->height);
		c_pa -= (j->c_lofs * (ah - j->height)) >> 1;
	}
	W(JPG_Y_STADR, y_pa);
	W(JPG_Y_ADDR_H, 0);
	W(JPG_UV_STADR, c_pa);
	W(JPG_UV_ADDR_H, 0);
	if (j->fmt_trans)
		cfg |= JPG_CFG_FMT_TRANS;
	if (j->restart) {
		W(JPG_RSTR, j->restart - 1);
		cfg |= JPG_CFG_RSTR_EN;
	}
	W(JPG_BS_BUFLEN, j->bs_len > JPG_BS_BUFLEN_MAX ? JPG_BS_BUFLEN_MAX : j->bs_len);
	W(JPG_BS_STADR, j->bs_pa);
	W(JPG_BS_ADDR_H, 0x100);
	if (j->rotate)
		cfg |= (j->rotate << JPG_CFG_ROT_SHIFT) | JPG_CFG_NEW_DMA;
	if (j->fmt == JPG_FMT_420) {
		pr = ((j->width + 15) & ~15u) - j->width;
		pb = ah - j->height;
		if (j->rotate == 1 || j->rotate == 2) {
			i = pr;
			pr = pb;
			pb = i;
		}
		if (pr | pb)
			cfg |= JPG_CFG_NEW_DMA;
		W(JPG_PAD, (pr & 0xf) | ((pb & 0xf) << 16));
		cfg |= JPG_CFG_NEW_DMA;		/* new image DMA: 4:2:0 */
	}
	W(JPG_INT_STA, 0xffffffff);
	W(JPG_INT_EN, JPG_INT_ENC_MASK);
	W(JPG_CFG, cfg);
#undef W
	return (int)n;
}

/* ---------------------------------------------------------------- */
/* decode register programming                                       */

/*
 * What the engine decodes (vendor jpeg_start_job / jpg_supported_format):
 * baseline 3-component 4:2:0. The engine has one table set for luma and
 * one for chroma, so Cb and Cr must share their quantisation and Huffman
 * tables (the vendor passes tables 0 and 1 whatever the components use;
 * the open driver passes the ones the components name). 0, or why not.
 */
static inline const char *jpg_dec_hw_refuses(const struct jpg_hdr_info *h)
{
	u32 i, c;

	if (h->fmt != JPG_FMT_420 || h->ncomp != 3)
		return "not 4:2:0";
	if (h->comp_q[1] != h->comp_q[2] || h->comp_td[1] != h->comp_td[2] ||
	    h->comp_ta[1] != h->comp_ta[2])
		return "Cb and Cr use different tables";
	if (h->width > JPG_MAX_DIM || h->height > JPG_MAX_DIM ||
	    ((h->width + 63) & ~63u) > JPG_LINEOFFSET_MAX)
		return "too large";
	for (c = 0; c < 2; c++)
		for (i = 0; i < 64; i++)
			if (!h->q[h->comp_q[c]][i])
				return "a quantiser of 0";
	return 0;
}

/* one decode, all from a parsed header (jpg_dec_hw_refuses() == 0) */
struct jpg_dec_job {
	const struct jpg_hdr_info *h;
	u32 bs_pa;			/* the JPEG (SOI); the scan at bs_pa + header_len */
	u32 bs_size;			/* the JPEG's bytes */
	u32 y_pa, c_pa;			/* NV12: stride ALIGN64(width), c_pa = y_pa + stride * ALIGN16(h) */
	bool uv_swap;			/* jpeg_dec_uv_swap: CrCb */
};

#define JPG_DEC_MAX_WRITES	300
#define JPG_DEC_INT_MASK	(JPG_INT_FRAME_END | JPG_INT_BS_FULL | JPG_INT_DECMP_ERR | \
				 JPG_INT_DEC_ERR)

/* a symbol table padded to n entries (the vendor reads a fixed 162 / 12) */
static inline void jpg_dec_syms(u8 *out, u32 n, const u8 *bits, const u8 *vals)
{
	u32 i, total = 0;

	for (i = 0; i < 16; i++)
		total += bits[i];
	memset(out, 0, n);
	memcpy(out, vals, total < n ? total : n);
}

/*
 * jpeg_buildbaseidx_mincode: per code length 1..16, the index of its first
 * symbol and the low 8 bits of its first code
 */
static inline void jpg_dec_base_min(const u8 *bits, u8 *base, u8 *min)
{
	u32 i, idx = 0, code = 0;

	for (i = 0; i < 16; i++) {
		min[i] = (u8)code;
		base[i] = (u8)idx;
		idx += bits[i];
		code = (code + bits[i]) << 1;
	}
}

static inline int jpg_dec_check(const struct jpg_dec_job *j)
{
	if (!j->h || jpg_dec_hw_refuses(j->h) || !j->h->header_len)
		return -1;
	if (!j->bs_pa || ((j->bs_pa + j->h->header_len) & 3) || j->bs_size <= j->h->header_len)
		return -1;
	if (!j->y_pa || (j->y_pa & 3) || !j->c_pa || (j->c_pa & 3))
		return -1;
	return 0;
}

/*
 * The register writes of one decode, in the vendor's order (jpeg_init,
 * jpeg_set_decode_hufftabhw, jpeg_set_hwqtable, jpeg_set_format, the
 * addresses, restart, crop, bitstream, line offsets, uv swap, new image
 * DMA, burst, interrupts; docs/jpeg.md "Decode"), ending with CFG's decode
 * bit (jpeg_set_startdecode); the software reset and the start (CTRL)
 * follow. The interrupts add the decode error (the vendor's 0x19 leaves
 * it out) so a picture the engine cannot take fails at once.
 */
static inline int jpg_dec_program(const struct jpg_dec_job *j, struct jpg_write *w)
{
	const struct jpg_hdr_info *h = j->h;
	u8 sym[2][2][162], base[4][16], min[4][16];	/* [ac/dc][luma/chroma] */
	u32 cfg, i, t, n = 0, mw, mh, lofs, len;
	const u8 *b[4];

#define W(o, v) do { w[n].off = (o); w[n].val = (v); n++; } while (0)
	/* jpeg_reg_init */
	cfg = 0x80114000;
	W(JPG_CFG, cfg);
	W(JPG_INT_EN, 0);
	W(JPG_INT_STA, 0x3f);
	W(JPG_SCALE, 1);
	W(JPG_BS, JPG_BS_OUT_EN);
	W(JPG_CROP_ST, 0);

	/* Huffman: symbols (two a word, [7:0] and [23:16]), base index, mincode */
	for (t = 0; t < 2; t++) {
		jpg_dec_syms(sym[0][t], 162, h->ac_bits[h->comp_ta[t]], h->ac_vals[h->comp_ta[t]]);
		jpg_dec_syms(sym[1][t], 12, h->dc_bits[h->comp_td[t]], h->dc_vals[h->comp_td[t]]);
	}
	W(JPG_LUT, JPG_LUT_ACCESS);
	W(JPG_LUT, JPG_LUT_ACCESS | JPG_LUT_AUTOI | (JPG_LUT_SEL_HUFFMAN << JPG_LUT_SEL_SHIFT));
	for (t = 0; t < 2; t++)
		for (i = 0; i < 162; i += 2)
			W(JPG_LUT_DATA, sym[0][t][i] | (u32)sym[0][t][i + 1] << 16);
	for (t = 0; t < 2; t++)
		for (i = 0; i < 12; i += 2)
			W(JPG_LUT_DATA, sym[1][t][i] | (u32)sym[1][t][i + 1] << 16);
	W(JPG_LUT, JPG_LUT_ACCESS | JPG_LUT_AUTOI);
	/* luma AC, luma DC, chroma AC, chroma DC */
	b[0] = h->ac_bits[h->comp_ta[0]];
	b[1] = h->dc_bits[h->comp_td[0]];
	b[2] = h->ac_bits[h->comp_ta[1]];
	b[3] = h->dc_bits[h->comp_td[1]];
	for (t = 0; t < 4; t++)
		jpg_dec_base_min(b[t], base[t], min[t]);
	W(JPG_LUT, JPG_LUT_ACCESS | JPG_LUT_AUTOI | (JPG_LUT_SEL_BASEIDX << JPG_LUT_SEL_SHIFT));
	for (t = 0; t < 4; t++)
		for (i = 0; i < 16; i += 4)
			W(JPG_LUT_DATA, base[t][i] | base[t][i + 1] << 8 | base[t][i + 2] << 16 |
					(u32)base[t][i + 3] << 24);
	W(JPG_LUT, JPG_LUT_ACCESS | JPG_LUT_AUTOI);
	W(JPG_LUT, JPG_LUT_ACCESS | JPG_LUT_AUTOI | (JPG_LUT_SEL_MINCODE << JPG_LUT_SEL_SHIFT));
	for (t = 0; t < 4; t++)
		for (i = 0; i < 16; i += 4)
			W(JPG_LUT_DATA, min[t][i] | min[t][i + 1] << 8 | min[t][i + 2] << 16 |
					(u32)min[t][i + 3] << 24);
	W(JPG_LUT, JPG_LUT_ACCESS | JPG_LUT_AUTOI);
	W(JPG_LUT, JPG_LUT_AUTOI);

	/* quantisation, zig-zag as in the file: luma, then chroma */
	W(JPG_LUT, JPG_LUT_ACCESS);
	W(JPG_LUT, JPG_LUT_ACCESS | JPG_LUT_AUTOI | (JPG_LUT_SEL_QUANT << JPG_LUT_SEL_SHIFT));
	for (t = 0; t < 2; t++) {
		const u8 *q = h->q[h->comp_q[t]];

		for (i = 0; i < 64; i += 4)
			W(JPG_LUT_DATA, q[i] | q[i + 1] << 8 | q[i + 2] << 16 | (u32)q[i + 3] << 24);
	}
	W(JPG_LUT, JPG_LUT_ACCESS | JPG_LUT_AUTOI);
	W(JPG_LUT, JPG_LUT_AUTOI);

	/* jpeg_set_format: 4:2:0, 16x16 MCUs */
	cfg = (cfg & ~JPG_CFG_FMT_MASK) | (3u << JPG_CFG_FMT_Y_SHIFT) | JPG_CFG_COMP3;
	W(JPG_CFG, cfg);
	mw = (h->width + 15) >> 4;
	mh = (h->height + 15) >> 4;
	W(JPG_DATA_SIZE, ((mw - 1) & 0x1fff) | (((mh - 1) & 0x1fff) << 16));
	W(JPG_MCU, (mw * mh - 1) & 0x3ffffff);

	W(JPG_Y_STADR, j->y_pa);
	W(JPG_Y_ADDR_H, 0);
	W(JPG_UV_STADR, j->c_pa);
	W(JPG_UV_ADDR_H, 0);
	if (h->restart) {
		W(JPG_RSTR, h->restart - 1);
		cfg |= JPG_CFG_RSTR_EN;
		W(JPG_CFG, cfg);
	}
	W(JPG_CROP_ST, 0);

	/* the scan: the vendor's length, rounded up past a 256-byte block */
	len = ((j->bs_size - h->header_len + 0x203) & ~0xffu);
	W(JPG_BS_BUFLEN, len > JPG_BS_BUFLEN_MAX ? JPG_BS_BUFLEN_MAX : len < 256 ? 256 : len);
	W(JPG_BS_STADR, j->bs_pa + h->header_len);
	W(JPG_BS_ADDR_H, 0x100);

	lofs = (h->width + 63) & ~63u;
	W(JPG_Y_LOFS, lofs - 1);
	W(JPG_UV_LOFS, lofs - 1);
	if (j->uv_swap)
		cfg |= JPG_CFG_UV_SWAP | JPG_CFG_NEW_DMA;
	cfg |= JPG_CFG_NEW_DMA;
	W(JPG_CFG, cfg);
	W(JPG_BS, JPG_BS_OUT_EN);		/* burst 64 off */
	W(JPG_INT_EN, JPG_DEC_INT_MASK);
	W(JPG_CFG, cfg | JPG_CFG_DEC);
#undef W
	return (int)n;
}

/* ---------------------------------------------------------------- */
/* decode: a bitstream that wraps a ring buffer                      */

/*
 * A JPEG in two segments (KDRV_VDOJPGD_PARAM bs_addr[0..1] / bs_size[0..1]:
 * the tail of the ring buffer, then its start). The caller gives the
 * kernel virtual address of segment 0 only; segment 1 lies in the same
 * mapping, at its physical distance from segment 0 (the ring buffer is
 * one mapping). Returns the virtual address of segment 1, or 0 when it
 * cannot be: no second segment, or segment 1 overlapping segment 0.
 */
static inline uintptr_t jpg_seg1_va(uintptr_t va0, u32 pa0, u32 size0, u32 pa1, u32 size1)
{
	if (!pa1 || !size1)
		return 0;
	/* overlap: [pa0, pa0 + size0) against [pa1, pa1 + size1) */
	if ((u64)pa1 < (u64)pa0 + size0 && (u64)pa0 < (u64)pa1 + size1)
		return 0;
	return va0 + (uintptr_t)(long)(s32)(pa1 - pa0);
}

/*
 * Join the two segments into dst (room bytes): segment 0, then segment 1.
 * Returns the bytes written, or 0 when they do not fit. With max_len
 * non-zero, at most that many bytes are copied (a header-sized prefix).
 */
static inline u32 jpg_bs_join(u8 *dst, u32 room, const u8 *s0, u32 n0, const u8 *s1, u32 n1,
			      u32 max_len)
{
	u32 total = n0 + n1, a, b;

	if (total < n0)			/* overflow */
		return 0;
	if (max_len && total > max_len)
		total = max_len;
	if (total > room)
		return 0;
	a = n0 < total ? n0 : total;
	b = total - a;
	memcpy(dst, s0, a);
	if (b)
		memcpy(dst + a, s1, b);
	return total;
}

#endif /* KDRV_JPG_LOGIC_H */
