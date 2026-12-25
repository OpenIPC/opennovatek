// SPDX-License-Identifier: GPL-2.0
/*
 * audcodec: fixed-point DCT-IV (the core of the MDCT and the IMDCT) through
 * an n/2-point complex FFT, and the AAC sampling rates.
 */
#include "ac_priv.h"

const u32 ac_aac_rates[13] = {
	96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350,
};

int ac_rate_index(unsigned int rate)
{
	int i;

	for (i = 0; i < 13; i++)
		if (ac_aac_rates[i] == rate)
			return i;
	return -1;
}

#define AC_RND30	(1LL << 29)

/* radix-2 decimation in time over h complex values in bit-reversed order */
static void ac_fft(s32 *t, unsigned int h)
{
	unsigned int len, half, i, j, step;

	/* the first stage: twiddle 1 */
	for (i = 0; i < h; i += 2) {
		s32 *a = t + 2 * i, *b = a + 2;
		s32 br = b[0], bi = b[1];

		b[0] = a[0] - br;
		b[1] = a[1] - bi;
		a[0] += br;
		a[1] += bi;
	}
	for (len = 4; len <= h; len <<= 1) {
		half = len >> 1;
		step = 512 / len;
		for (j = 0; j < half; j++) {
			s64 wr = ac_fft_tw[2 * j * step], wi = ac_fft_tw[2 * j * step + 1];

			for (i = j; i < h; i += len) {
				s32 *a = t + 2 * i, *b = t + 2 * (i + half);
				s32 br = (s32)((b[0] * wr - b[1] * wi + AC_RND30) >> 30);
				s32 bi = (s32)((b[0] * wi + b[1] * wr + AC_RND30) >> 30);

				b[0] = a[0] - br;
				b[1] = a[1] - bi;
				a[0] += br;
				a[1] += bi;
			}
		}
	}
}

void ac_dct4(s32 *x, s32 *t, unsigned int n)
{
	unsigned int h = n / 2, k, rs = n == 1024 ? 0 : 3;
	const s32 *pre = n == 1024 ? ac_dct_pre_long : ac_dct_pre_short;
	const s32 *post = n == 1024 ? ac_dct_post_long : ac_dct_post_short;

	for (k = 0; k < h; k++) {
		s64 re = x[2 * k], im = x[n - 1 - 2 * k];
		s64 c = pre[2 * k], s = pre[2 * k + 1];
		unsigned int r = ac_bitrev512[k] >> rs;

		t[2 * r] = (s32)((re * c - im * s + AC_RND30) >> 30);
		t[2 * r + 1] = (s32)((re * s + im * c + AC_RND30) >> 30);
	}
	ac_fft(t, h);
	for (k = 0; k < h; k++) {
		s64 re = t[2 * k], im = t[2 * k + 1];
		s64 c = post[2 * k], s = post[2 * k + 1];

		x[2 * k] = (s32)((re * c - im * s + AC_RND30) >> 30);
		x[n - 1 - 2 * k] = (s32)(-((re * s + im * c + AC_RND30) >> 30));
	}
}
