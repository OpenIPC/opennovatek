// SPDX-License-Identifier: GPL-2.0
/*
 * audcodec: G.711 A-law and mu-law (ITU-T G.711; the compression follows
 * the ITU-T G.191 reference: negative samples are taken in one's
 * complement, the magnitude is truncated to 12 (A-law) or 13 (mu-law) bits).
 */
#include "ac_priv.h"

static u8 ac_alaw(s16 x)
{
	unsigned int m = (unsigned int)(x < 0 ? ~x : x) >> 4, c;	/* 0..2047 */
	int e;

	if (m < 32) {
		c = m;
	} else {
		e = ac_fls(m) - 3;
		c = (unsigned int)e << 4 | ((m >> (e - 1)) & 15);
	}
	if (x >= 0)
		c |= 0x80;
	return c ^ 0x55;
}

static u8 ac_ulaw(s16 x)
{
	unsigned int m = ((unsigned int)(x < 0 ? ~x : x) >> 2) + 33, c;
	int seg;

	if (m > 0x1fff)
		m = 0x1fff;
	seg = ac_fls(m >> 6) + 2;
	c = (unsigned int)(8 - seg) << 4 | (15 - ((m >> seg) & 15));
	if (x >= 0)
		c |= 0x80;
	return c;
}

unsigned int ac_g711_encode(int alaw, const s16 *pcm, unsigned int n, u8 *out)
{
	unsigned int i;

	if (alaw) {
		for (i = 0; i < n; i++)
			out[i] = ac_alaw(pcm[i]);
	} else {
		for (i = 0; i < n; i++)
			out[i] = ac_ulaw(pcm[i]);
	}
	return n;
}

unsigned int ac_g711_decode(int alaw, const u8 *in, unsigned int n, s16 *pcm)
{
	const s16 *t = alaw ? ac_alaw_lin : ac_ulaw_lin;
	unsigned int i;

	for (i = 0; i < n; i++)
		pcm[i] = t[in[i]];
	return n;
}
