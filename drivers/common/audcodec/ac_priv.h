/* SPDX-License-Identifier: GPL-2.0 */
/*
 * audcodec: internals shared by the encoder and the decoder (tables, the
 * fixed-point DCT-IV, bit reader and writer).
 */
#ifndef _AC_PRIV_H_
#define _AC_PRIV_H_

#include "audcodec.h"

/* ac_tables.c (GPL-2.0, computed by gen_tables.py) */
extern const s32 ac_win_long[2][1024];
extern const s32 ac_win_short[2][128];
extern const s32 ac_dct_pre_long[1024];
extern const s32 ac_dct_post_long[1024];
extern const s32 ac_dct_pre_short[128];
extern const s32 ac_dct_post_short[128];
extern const s32 ac_fft_tw[512];
extern const u16 ac_bitrev512[512];
extern const u32 ac_pow43[1032];
extern const u32 ac_pow34_mant[257];
extern const u32 ac_pow2_q4[4];
extern const u32 ac_pow2_q16[16];
extern const s32 ac_tns_coef[2][16];
extern const s16 ac_alaw_lin[256];
extern const s16 ac_ulaw_lin[256];

/* ac_aactab.c (LGPL-2.1-or-later, ISO 14496-3 data from FFmpeg's aactab.c) */
extern const u8 ac_num_swb_1024[13];
extern const u8 ac_num_swb_128[13];
extern const u8 ac_tns_max_bands_1024[13];
extern const u8 ac_tns_max_bands_128[13];
extern const u16 *const ac_swb_offset_1024[13];
extern const u16 *const ac_swb_offset_128[13];
extern const u32 ac_sf_code[121];
extern const u8 ac_sf_bits[121];
extern const u16 *const ac_spec_code[11];
extern const u8 *const ac_spec_bits[11];
extern const u16 *const ac_huff_tab[12];	/* [0] scalefactors, [cb] spectral */
extern const u8 ac_huff_root[12];

extern const u32 ac_aac_rates[13];

#define AC_ZERO_HCB	0
#define AC_ESC_HCB	11
#define AC_NOISE_HCB	13
#define AC_INTENSITY_HCB2 14
#define AC_INTENSITY_HCB 15

#define AC_ONLY_LONG	0
#define AC_LONG_START	1
#define AC_EIGHT_SHORT	2
#define AC_LONG_STOP	3

int ac_rate_index(unsigned int rate);

/*
 * In-place DCT-IV of n = 1024 or 128 values (|x| < 2^20 for 1024, 2^23 for
 * 128): x[k] = sum x[i] cos(pi / n (i + 1/2) (k + 1/2)); tmp holds n values.
 */
void ac_dct4(s32 *x, s32 *tmp, unsigned int n);

static inline s32 ac_sat32(s64 v)
{
	if (v > 0x7fffffff)
		return 0x7fffffff;
	if (v < -0x7fffffffLL - 1)
		return -0x7fffffff - 1;
	return (s32)v;
}

static inline s32 ac_clip(s32 v, s32 lim)
{
	return v > lim ? lim : v < -lim ? -lim : v;
}

static inline int ac_clamp(int v, int lo, int hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static inline int ac_fls(u32 v)	/* index of the highest set bit, -1 for 0 */
{
	int n = -1;

	while (v) {
		v >>= 1;
		n++;
	}
	return n;
}

/* ------------------------------------------------------------ bit reader */
struct ac_br {
	const u8 *buf;
	unsigned int len;	/* bytes */
	unsigned int pos;	/* bits */
};

static inline void ac_br_init(struct ac_br *b, const u8 *buf, unsigned int len)
{
	b->buf = buf;
	b->len = len;
	b->pos = 0;
}

/* the next n (1..25) bits; zeros past the end */
static inline u32 ac_br_show(const struct ac_br *b, unsigned int n)
{
	unsigned int p = b->pos >> 3, i;
	u32 v = 0;

	if (p + 4 <= b->len) {
		v = (u32)b->buf[p] << 24 | (u32)b->buf[p + 1] << 16 |
		    (u32)b->buf[p + 2] << 8 | b->buf[p + 3];
	} else {
		for (i = 0; i < 4; i++)
			v = v << 8 | (p + i < b->len ? b->buf[p + i] : 0);
	}
	return (v << (b->pos & 7)) >> (32 - n);
}

static inline void ac_br_skip(struct ac_br *b, unsigned int n)
{
	b->pos += n;
}

static inline u32 ac_br_get(struct ac_br *b, unsigned int n)
{
	u32 v = ac_br_show(b, n);

	b->pos += n;
	return v;
}

static inline u32 ac_br_get1(struct ac_br *b)
{
	return ac_br_get(b, 1);
}

/* read past the end */
static inline int ac_br_over(const struct ac_br *b)
{
	return b->pos > b->len * 8;
}

static inline unsigned int ac_br_left(const struct ac_br *b)
{
	return ac_br_over(b) ? 0 : b->len * 8 - b->pos;
}

/* ------------------------------------------------------------ bit writer */
struct ac_bw {
	u8 *buf;
	unsigned int pos;	/* bits */
};

/* n <= 24; the caller checked the size beforehand */
static inline void ac_bw_put(struct ac_bw *w, u32 v, unsigned int n)
{
	while (n) {
		unsigned int room = 8 - (w->pos & 7), k = n < room ? n : room;
		u32 bits = (v >> (n - k)) & ((1u << k) - 1);

		if (!(w->pos & 7))
			w->buf[w->pos >> 3] = 0;
		w->buf[w->pos >> 3] |= bits << (room - k);
		w->pos += k;
		n -= k;
	}
}

#endif /* _AC_PRIV_H_ */
