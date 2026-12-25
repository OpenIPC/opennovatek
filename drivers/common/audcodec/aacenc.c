// SPDX-License-Identifier: GPL-2.0
/*
 * audcodec: AAC-LC encoder (ISO/IEC 14496-3), integer only.
 *
 * Long windows only (ONLY_LONG_SEQUENCE, sine window), MDCT through the
 * fixed-point DCT-IV, one scalefactor for all bands (the global gain): the
 * finest that fits the frame's bit budget (average bitrate plus half of a
 * small reservoir), searched from the last frame's; sectioning with the
 * cheapest codebook per section (dynamic programming), SCE for mono, CPE
 * with a common window (no M/S) for stereo; no TNS, PNS, IS or pulses
 * (pulses only in AC_ENC_TEST_PULSE host builds, to test decoders).
 * Output: ADTS frames, protection_absent, buffer_fullness 0x7ff (VBR).
 *
 * Fixed point: the input windowed in Q4, the spectrum X in Q3
 * (X[k] = 2 sum z[n] cos(...), 1.0 = one PCM unit), |X|^(3/4) in Q8.
 */
#include "ac_priv.h"

#define AC_MAX_Q	8191
#define AC_NO_BITS	0xffff
#define AC_RAW_MAX	6144		/* bits per channel in a raw_data_block */

int ac_aacenc_init(struct ac_aacenc *e, unsigned int rate, unsigned int channels,
		   unsigned int bitrate)
{
	int sfi = ac_rate_index(rate);
	unsigned int maxbr, cutoff, bin, avg;

	if (sfi < 0 || sfi > 11 || channels < 1 || channels > AC_AAC_MAX_CH)
		return -EINVAL;
	maxbr = 6 * rate * channels;	/* 6144 bits per 1024 samples */
	if (!bitrate) {
		bitrate = 3 * rate < 64000 ? 3 * rate : 64000;
		bitrate *= channels;
	}
	if (bitrate > maxbr)
		bitrate = maxbr;
	if (bitrate < 1000 * channels)
		return -EINVAL;
	memset(e, 0, sizeof(*e));
	e->rate = rate;
	e->bitrate = bitrate;
	e->channels = channels;
	e->sf_index = sfi;
	e->num_swb = ac_num_swb_1024[sfi];
	e->swb = ac_swb_offset_1024[sfi];
	cutoff = 3000 + bitrate / channels / 4;
	if (cutoff > 20000)
		cutoff = 20000;
	bin = cutoff * 2048 / rate;
	while (e->bw_sfb < e->num_swb && e->swb[e->bw_sfb] < bin)
		e->bw_sfb++;
	avg = bitrate * 1024 / rate;
	e->res_max = AC_RAW_MAX * channels > avg ? AC_RAW_MAX * channels - avg : 0;
	if (e->res_max > (s32)avg)
		e->res_max = avg;
	e->last_gain = 100;
	return 0;
}

/* round(256 a^(3/4)), a <= 2^30 */
static u32 ac_pow34(u32 a)
{
	int ex, k, r;
	u32 m, i, fr;
	u64 p;

	if (!a)
		return 0;
	ex = ac_fls(a);
	m = a << (31 - ex);
	i = (m >> 23) & 255;
	fr = (m >> 15) & 255;
	p = ac_pow34_mant[i] + (((u64)(ac_pow34_mant[i + 1] - ac_pow34_mant[i]) * fr) >> 8);
	k = 3 * ex >> 2;
	r = 3 * ex & 3;
	p = (p * ac_pow2_q4[r]) >> 30;
	if (k >= 22)
		return (u32)(p << (k - 22));
	return (u32)((p + (1u << (21 - k))) >> (22 - k));
}

static s32 ac_wq4(s16 x, s32 w)	/* x * w in Q4 */
{
	return (s32)(((s64)x * w + (1 << 26)) >> 27);
}

/* MDCT of the previous and this frame of channel ch into x34[ch] */
static void ac_enc_mdct(struct ac_aacenc *e, unsigned int ch, const s16 *pcm)
{
	s32 *v = e->work[0];
	const s32 *w = ac_win_long[0];
	const s16 *prev = e->prev[ch];
	unsigned int i, nch = e->channels, bw = e->swb[e->bw_sfb];

	/* fold (a, b, c, d) into (-c_r - d, a - b_r) */
	for (i = 0; i < 512; i++) {
		s32 a = ac_wq4(prev[i], w[i]);
		s32 br = ac_wq4(prev[1023 - i], w[1023 - i]);
		s32 cr = ac_wq4(pcm[(511 - i) * nch + ch], w[512 + i]);
		s32 d = ac_wq4(pcm[(512 + i) * nch + ch], w[511 - i]);

		v[i] = -cr - d;
		v[512 + i] = a - br;
	}
	ac_dct4(v, e->work[1], 1024);
	for (i = 0; i < AC_AAC_FRAME_LEN; i++) {
		u32 a = v[i] < 0 ? -(u32)v[i] : (u32)v[i];

		if (i >= bw) {
			e->x34[ch][i] = 0;
			continue;
		}
		if (a > (1u << 30))
			a = 1u << 30;
		e->x34[ch][i] = ac_pow34(a) | (v[i] < 0 ? 0x80000000u : 0);
	}
}

/* quantize channel ch with the scalefactor g; the last band used, -1 if q too big */
static int ac_quantize(struct ac_aacenc *e, unsigned int ch, int g)
{
	int wv = 264 - 3 * g, sh = 22 - (wv >> 4), last = 0;
	u32 t = ac_pow2_q16[wv & 15];
	unsigned int i, b, end;
	s16 *q = e->q[ch];
	const u32 *x = e->x34[ch];

	for (b = 0; b < e->bw_sfb; b++) {
		end = e->swb[b + 1];
		for (i = e->swb[b]; i < end; i++) {
			u32 m = x[i] & 0x7fffffff;
			u32 v;

			if (!m) {
				q[i] = 0;
				continue;
			}
			v = sh >= 63 ? 0 : (u32)(((((u64)m * t) >> sh) + 26568) >> 16);
			if (v > AC_MAX_Q)
				return -1;
			if (v)
				last = b + 1;
			q[i] = x[i] & 0x80000000u ? -(s16)v : (s16)v;
		}
	}
	return last;
}

static unsigned int ac_abs(int v)
{
	return v < 0 ? -v : v;
}

static unsigned int ac_esc_bits(unsigned int a)
{
	return a < 16 ? 0 : 2 * ac_fls(a) - 3;
}

/* bits of n values of a band in codebook cb (1..11), without the scalefactor */
static unsigned int ac_cb_bits(const s16 *q, unsigned int n, unsigned int cb)
{
	const u8 *bits = ac_spec_bits[cb - 1];
	unsigned int i, t = 0, a, b, c, d;

	switch (cb) {
	case 1:
	case 2:
		for (i = 0; i < n; i += 4)
			t += bits[27 * (q[i] + 1) + 9 * (q[i + 1] + 1) + 3 * (q[i + 2] + 1) + q[i + 3] + 1];
		break;
	case 3:
	case 4:
		for (i = 0; i < n; i += 4) {
			a = ac_abs(q[i]);
			b = ac_abs(q[i + 1]);
			c = ac_abs(q[i + 2]);
			d = ac_abs(q[i + 3]);
			t += bits[27 * a + 9 * b + 3 * c + d] + !!a + !!b + !!c + !!d;
		}
		break;
	case 5:
	case 6:
		for (i = 0; i < n; i += 2)
			t += bits[9 * (q[i] + 4) + q[i + 1] + 4];
		break;
	case 7:
	case 8:
		for (i = 0; i < n; i += 2) {
			a = ac_abs(q[i]);
			b = ac_abs(q[i + 1]);
			t += bits[8 * a + b] + !!a + !!b;
		}
		break;
	case 9:
	case 10:
		for (i = 0; i < n; i += 2) {
			a = ac_abs(q[i]);
			b = ac_abs(q[i + 1]);
			t += bits[13 * a + b] + !!a + !!b;
		}
		break;
	default:
		for (i = 0; i < n; i += 2) {
			a = ac_abs(q[i]);
			b = ac_abs(q[i + 1]);
			t += bits[17 * (a < 16 ? a : 16) + (b < 16 ? b : 16)] + !!a + !!b +
			     ac_esc_bits(a) + ac_esc_bits(b);
		}
		break;
	}
	return t;
}

static const u16 ac_cb_lav[12] = { 0, 1, 1, 2, 2, 4, 4, 7, 7, 12, 12, AC_MAX_Q };

static unsigned int ac_sect_len_bits(unsigned int len)
{
	return 4 + 5 * (len / 31 + 1);
}

/*
 * Choose the codebook of each band of channel ch (bands < max_sfb) into
 * sect_cb[ch]; returns the bits of section data, scalefactors and spectrum.
 */
static unsigned int ac_section(struct ac_aacenc *e, unsigned int ch, unsigned int max_sfb)
{
	u32 cost[12], prev[12] = { 0 }, best_prev = 0, total = 0;
	unsigned int b, cb, best_cb = 0, start, len;
	const s16 *q = e->q[ch];
	u8 *sect = e->sect_cb[ch];

	for (b = 0; b < max_sfb; b++) {
		unsigned int s = e->swb[b], n = e->swb[b + 1] - s, mx = 0, i, c0;

		for (i = s; i < s + n; i++)
			if (ac_abs(q[i]) > mx)
				mx = ac_abs(q[i]);
		for (cb = 0; cb < 12; cb++)
			e->band_bits[b][cb] = AC_NO_BITS;
		if (!mx) {
			e->band_bits[b][0] = 0;
			c0 = 1;
		} else {
			for (c0 = 1; c0 < 11 && ac_cb_lav[c0] < mx; c0++)
				;
		}
		/* the smallest codebook pair that fits, the next pair and ESC */
		for (cb = c0; cb < 12; cb++) {
			if (cb >= ((c0 + 1) & ~1u) + 3 && cb != 11)
				continue;
			e->band_bits[b][cb] = ac_cb_bits(q + s, n, cb) + ac_sf_bits[60];
		}
	}
	/* dynamic programming over the bands: a new section costs its header */
	for (b = 0; b < max_sfb; b++) {
		for (cb = 0; cb < 12; cb++) {
			u32 bb = e->band_bits[b][cb], cont, fresh;

			if (bb == AC_NO_BITS) {
				cost[cb] = 0xffffffff;
				continue;
			}
			fresh = best_prev + 9;
			cont = b && prev[cb] != 0xffffffff ? prev[cb] : 0xffffffff;
			if (cont <= fresh) {
				cost[cb] = cont + bb;
				e->dp_from[b][cb] = cb;
			} else {
				cost[cb] = fresh + bb;
				e->dp_from[b][cb] = best_cb;
			}
		}
		best_prev = 0xffffffff;
		for (cb = 0; cb < 12; cb++) {
			prev[cb] = cost[cb];
			if (cost[cb] < best_prev) {
				best_prev = cost[cb];
				best_cb = cb;
			}
		}
	}
	if (!max_sfb)
		return 0;
	cb = best_cb;
	for (b = max_sfb; b-- > 0;) {
		sect[b] = cb;
		cb = e->dp_from[b][cb];
	}
	/* exact count, with the section length escapes */
	for (start = 0; start < max_sfb; start += len) {
		for (len = 1; start + len < max_sfb && sect[start + len] == sect[start]; len++)
			;
		total += ac_sect_len_bits(len);
		for (b = start; b < start + len; b++)
			total += e->band_bits[b][sect[b]];
	}
	return total;
}

#ifdef AC_ENC_TEST_PULSE
/*
 * Host tests of the decoder's pulse_data: move up to 4 amplitudes of the
 * first band with |q| >= 2 into pulses (lossless; the band stays non-zero).
 */
static unsigned int ac_pulse_pick(struct ac_aacenc *e, unsigned int ch)
{
	s16 *q = e->q[ch];
	unsigned int b, k, prev, n = 0;

	for (b = 0; b < e->bw_sfb; b++)
		for (k = e->swb[b]; k < e->swb[b + 1]; k++)
			if (ac_abs(q[k]) >= 2)
				goto found;
	e->pulse_n[ch] = 0;
	return 0;
found:
	e->pulse_start[ch] = b;
	prev = e->swb[b];
	for (k = prev; k < AC_AAC_FRAME_LEN && k - prev <= 31 && n < 4; k++) {
		unsigned int a = ac_abs(q[k]), amp;

		if (a < 2)
			continue;
		amp = a - 1 < 15 ? a - 1 : 15;
		q[k] = q[k] < 0 ? q[k] + (s16)amp : q[k] - (s16)amp;
		e->pulse_off[ch][n] = k - prev;
		e->pulse_amp[ch][n++] = amp;
		prev = k;
	}
	e->pulse_n[ch] = n;
	return n ? 2 + 6 + 9 * n : 0;
}
#endif

/* bits of the raw_data_block with the scalefactor g, <0 if g is too small */
static int ac_count(struct ac_aacenc *e, int g)
{
	unsigned int ch, max_sfb = 0, bits;
	int last;

	for (ch = 0; ch < e->channels; ch++) {
		last = ac_quantize(e, ch, g);
		if (last < 0)
			return -1;
		e->max_sfb[ch] = last;
		if ((unsigned int)last > max_sfb)
			max_sfb = last;
	}
	bits = e->channels == 1 ? 3 + 4 + 8 + 11 + 3 : 3 + 4 + 1 + 11 + 2 + 2 * (8 + 3);
	bits += 3;	/* END */
	for (ch = 0; ch < e->channels; ch++) {
#ifdef AC_ENC_TEST_PULSE
		bits += ac_pulse_pick(e, ch);
#endif
		e->max_sfb[ch] = max_sfb;
		bits += ac_section(e, ch, max_sfb);
	}
	return bits;
}

static int ac_fits(struct ac_aacenc *e, int g, unsigned int budget)
{
	int bits = ac_count(e, g);

	return bits >= 0 && (unsigned int)bits <= budget;
}

static void ac_put_ics_info(struct ac_bw *w, unsigned int max_sfb)
{
	ac_bw_put(w, 0, 1);		/* ics_reserved_bit */
	ac_bw_put(w, AC_ONLY_LONG, 2);
	ac_bw_put(w, 0, 1);		/* window_shape: sine */
	ac_bw_put(w, max_sfb, 6);
	ac_bw_put(w, 0, 1);		/* predictor_data_present */
}

static void ac_put_esc(struct ac_bw *w, unsigned int a)
{
	int n;

	if (a < 16)
		return;
	n = ac_fls(a);
	ac_bw_put(w, ((1u << (n - 4)) - 1) << 1, n - 3);
	ac_bw_put(w, a - (1u << n), n);
}

static void ac_put_band(struct ac_bw *w, const s16 *q, unsigned int n, unsigned int cb)
{
	const u16 *code = ac_spec_code[cb - 1];
	const u8 *bits = ac_spec_bits[cb - 1];
	unsigned int i, j, idx, a[4], dim = cb < 5 ? 4 : 2;
	int sgn = !(cb == 1 || cb == 2 || cb == 5 || cb == 6);

	for (i = 0; i < n; i += dim) {
		for (j = 0; j < dim; j++)
			a[j] = ac_abs(q[i + j]);
		switch (cb) {
		case 1:
		case 2:
			idx = 27 * (q[i] + 1) + 9 * (q[i + 1] + 1) + 3 * (q[i + 2] + 1) + q[i + 3] + 1;
			break;
		case 3:
		case 4:
			idx = 27 * a[0] + 9 * a[1] + 3 * a[2] + a[3];
			break;
		case 5:
		case 6:
			idx = 9 * (q[i] + 4) + q[i + 1] + 4;
			break;
		case 7:
		case 8:
			idx = 8 * a[0] + a[1];
			break;
		case 9:
		case 10:
			idx = 13 * a[0] + a[1];
			break;
		default:
			idx = 17 * (a[0] < 16 ? a[0] : 16) + (a[1] < 16 ? a[1] : 16);
			break;
		}
		ac_bw_put(w, code[idx], bits[idx]);
		if (sgn)
			for (j = 0; j < dim; j++)
				if (a[j])
					ac_bw_put(w, q[i + j] < 0, 1);
		if (cb == AC_ESC_HCB) {
			ac_put_esc(w, a[0]);
			ac_put_esc(w, a[1]);
		}
	}
}

static void ac_put_ics(struct ac_aacenc *e, struct ac_bw *w, unsigned int ch, int g, int info)
{
	unsigned int max_sfb = e->max_sfb[ch], b, start, len;
	const u8 *sect = e->sect_cb[ch];

	ac_bw_put(w, g, 8);
	if (info)
		ac_put_ics_info(w, max_sfb);
	for (start = 0; start < max_sfb; start += len) {
		for (len = 1; start + len < max_sfb && sect[start + len] == sect[start]; len++)
			;
		ac_bw_put(w, sect[start], 4);
		for (b = len; b >= 31; b -= 31)
			ac_bw_put(w, 31, 5);
		ac_bw_put(w, b, 5);
	}
	for (b = 0; b < max_sfb; b++)		/* every scalefactor equals the global gain */
		if (sect[b])
			ac_bw_put(w, ac_sf_code[60], ac_sf_bits[60]);
	if (e->pulse_n[ch]) {
		ac_bw_put(w, 1, 1);
		ac_bw_put(w, e->pulse_n[ch] - 1, 2);
		ac_bw_put(w, e->pulse_start[ch], 6);
		for (b = 0; b < e->pulse_n[ch]; b++) {
			ac_bw_put(w, e->pulse_off[ch][b], 5);
			ac_bw_put(w, e->pulse_amp[ch][b], 4);
		}
	} else {
		ac_bw_put(w, 0, 1);
	}
	ac_bw_put(w, 0, 2);	/* no TNS, gain control */
	for (b = 0; b < max_sfb; b++)
		if (sect[b])
			ac_put_band(w, e->q[ch] + e->swb[b], e->swb[b + 1] - e->swb[b], sect[b]);
}

int ac_aacenc_frame(struct ac_aacenc *e, const s16 *pcm, u8 *out, unsigned int out_max)
{
	unsigned int ch, acc, avg, budget, bytes, i, nch = e->channels;
	int lo = 0, hi = 255, g, bits, used, step;
	struct ac_bw w = { out, 0 };

	for (ch = 0; ch < nch; ch++)
		ac_enc_mdct(e, ch, pcm);
	acc = e->bits_acc + e->bitrate * 1024;
	avg = acc / e->rate;
	budget = avg + (e->reservoir > 0 ? e->reservoir / 2 : 0);
	if (budget > AC_RAW_MAX * nch + 56)
		budget = AC_RAW_MAX * nch + 56;
	budget = budget > 56 + 7 ? budget - 56 - 7 : 0;	/* header, byte alignment */

	/*
	 * the smallest g whose frame fits: bracket it from the last frame's
	 * gain in growing steps, then bisect (bits fall as g grows)
	 */
	g = e->last_gain;
	if (ac_fits(e, g, budget)) {
		hi = g;
		for (step = 2; hi > 0; step *= 2) {
			int t = hi - step > 0 ? hi - step : 0;

			if (!ac_fits(e, t, budget)) {
				lo = t + 1;
				break;
			}
			hi = t;
		}
	} else {
		lo = g + 1;
		for (step = 2; ; step *= 2) {
			int t = lo + step - 1 < 255 ? lo + step - 1 : 255;

			if (t == 255 || ac_fits(e, t, budget)) {
				hi = t;
				break;
			}
			lo = t + 1;
		}
	}
	while (lo < hi) {
		int mid = (lo + hi) / 2;

		if (ac_fits(e, mid, budget))
			hi = mid;
		else
			lo = mid + 1;
	}
	g = hi;
	bits = ac_count(e, g);
	if (bits < 0)
		return -EIO;
	bytes = 7 + (bits + 7) / 8;
	if (bytes > out_max)
		return -ENOSPC;

	ac_bw_put(&w, 0xfff, 12);
	ac_bw_put(&w, 0, 3);		/* MPEG-4, layer 0 */
	ac_bw_put(&w, 1, 1);		/* protection_absent */
	ac_bw_put(&w, 1, 2);		/* profile: LC */
	ac_bw_put(&w, e->sf_index, 4);
	ac_bw_put(&w, 0, 1);
	ac_bw_put(&w, nch, 3);
	ac_bw_put(&w, 0, 4);
	ac_bw_put(&w, bytes, 13);
	ac_bw_put(&w, 0x7ff, 11);	/* buffer_fullness: VBR */
	ac_bw_put(&w, 0, 2);
	if (nch == 1) {
		ac_bw_put(&w, 0, 3 + 4);	/* SCE, tag 0 */
		ac_put_ics(e, &w, 0, g, 1);
	} else {
		ac_bw_put(&w, 1 << 5 | 1, 3 + 4 + 1);	/* CPE, tag 0, common_window */
		ac_put_ics_info(&w, e->max_sfb[0]);
		ac_bw_put(&w, 0, 2);			/* ms_mask_present */
		ac_put_ics(e, &w, 0, g, 0);
		ac_put_ics(e, &w, 1, g, 0);
	}
	ac_bw_put(&w, 7, 3);		/* END */
	if (w.pos & 7)
		ac_bw_put(&w, 0, 8 - (w.pos & 7));
	if (w.pos != bytes * 8)
		return -EIO;		/* bit count mismatch: a bug */

	for (ch = 0; ch < nch; ch++)
		for (i = 0; i < AC_AAC_FRAME_LEN; i++)
			e->prev[ch][i] = pcm[i * nch + ch];
	e->bits_acc = acc % e->rate;
	used = e->reservoir + (int)avg - (int)bytes * 8;
	e->reservoir = used < 0 ? 0 : used > e->res_max ? e->res_max : used;
	e->last_gain = g;
	return bytes;
}
