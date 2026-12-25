// SPDX-License-Identifier: GPL-2.0
/*
 * audcodec: AAC-LC decoder (ISO/IEC 14496-3), integer only.
 *
 * ADTS or raw access units; SCE, CPE (common window, M/S, intensity), LFE
 * (as an SCE); DSE, PCE and FIL are skipped (SBR/PS extensions are
 * ignored: the output is the AAC-LC core); CCE, Main/SSR/LTP tools and
 * more than two channels are refused. All window sequences, sine and KBD
 * shapes, escape codebook, pulse data, TNS and PNS.
 *
 * Fixed point: the spectrum is in Q3 (1.0 = one 16-bit PCM unit of the
 * spectral domain), saturated to 2^30; the IMDCT normalises each block to
 * 20 (long) or 23 (short) bits before the DCT-IV; the time signal is in Q8.
 */
#include "ac_priv.h"

#define AC_SPEC_MAX	((1 << 30) - 1)

/* host tests count which coding tools a stream used */
#ifdef AC_DEC_STATS
extern unsigned long ac_dec_stats[10];
#define AC_STAT(i)	(ac_dec_stats[i]++)
#else
#define AC_STAT(i)	do { } while (0)
#endif
enum {
	AC_ST_SHORT, AC_ST_STARTSTOP, AC_ST_KBD, AC_ST_MS, AC_ST_IS, AC_ST_PNS, AC_ST_TNS,
	AC_ST_PULSE, AC_ST_ESC, AC_ST_SKIPPED,
};

enum { AC_ID_SCE, AC_ID_CPE, AC_ID_CCE, AC_ID_LFE, AC_ID_DSE, AC_ID_PCE, AC_ID_FIL, AC_ID_END };

struct ac_pulse {
	unsigned int n;
	u16 pos[4];
	u8 amp[4];
};

int ac_aacdec_init(struct ac_aacdec *d, unsigned int rate, unsigned int channels)
{
	int sfi = -1;

	if (rate) {
		sfi = ac_rate_index(rate);
		if (sfi < 0 || channels < 1 || channels > AC_AAC_MAX_CH)
			return -EINVAL;
	}
	memset(d, 0, sizeof(*d));
	d->cfg_rate = rate;
	d->cfg_sf_index = sfi < 0 ? 0xff : sfi;
	d->cfg_channels = channels;
	d->sf_index = 0xff;
	d->rng = 0x2545f491;
	return 0;
}

unsigned int ac_aacdec_channels(const struct ac_aacdec *d)
{
	return d->channels;
}

unsigned int ac_aacdec_rate(const struct ac_aacdec *d)
{
	return d->rate ? d->rate : d->cfg_rate;
}

/* a Huffman symbol of codebook cb (0: scalefactors), <0 if invalid */
static int ac_huff(struct ac_br *br, unsigned int cb)
{
	const u16 *t = ac_huff_tab[cb];
	unsigned int bits = ac_huff_root[cb], e;

	e = t[ac_br_show(br, bits)];
	while (e & 0x8000) {
		ac_br_skip(br, bits);
		bits = (e >> 11) & 15;
		e = t[(e & 0x7ff) + ac_br_show(br, bits)];
	}
	if (!(e >> 10))
		return -1;
	ac_br_skip(br, e >> 10);
	return e & 0x3ff;
}

static int ac_is_short(const struct ac_aacdec_ch *c)
{
	return c->window_sequence == AC_EIGHT_SHORT;
}

static const u16 *ac_swb(const struct ac_aacdec *d, const struct ac_aacdec_ch *c)
{
	return ac_is_short(c) ? ac_swb_offset_128[d->cur_sf] : ac_swb_offset_1024[d->cur_sf];
}

static unsigned int ac_num_swb(const struct ac_aacdec *d, const struct ac_aacdec_ch *c)
{
	return ac_is_short(c) ? ac_num_swb_128[d->cur_sf] : ac_num_swb_1024[d->cur_sf];
}

static int ac_dec_ics_info(struct ac_aacdec *d, struct ac_aacdec_ch *c, struct ac_br *br)
{
	unsigned int i, grp;

	if (ac_br_get1(br))	/* ics_reserved_bit */
		return -EBADMSG;
	c->window_sequence = ac_br_get(br, 2);
	c->window_shape = ac_br_get1(br);
	c->num_groups = 1;
	c->group_len[0] = 1;
	if (ac_is_short(c)) {
		c->max_sfb = ac_br_get(br, 4);
		grp = ac_br_get(br, 7);
		c->num_windows = 8;
		for (i = 0; i < 7; i++) {
			if (grp & (0x40 >> i))
				c->group_len[c->num_groups - 1]++;
			else
				c->group_len[c->num_groups++] = 1;
		}
	} else {
		c->max_sfb = ac_br_get(br, 6);
		c->num_windows = 1;
		if (ac_br_get1(br))	/* predictor_data_present: not in LC */
			return -EOPNOTSUPP;
	}
	if (c->max_sfb > ac_num_swb(d, c))
		return -EBADMSG;
	return 0;
}

static int ac_dec_section(struct ac_aacdec_ch *c, struct ac_br *br, int allow_is)
{
	unsigned int bits = ac_is_short(c) ? 3 : 5, esc = (1u << bits) - 1;
	unsigned int g, k, len, inc, cb, i;

	for (g = 0; g < c->num_groups; g++) {
		k = 0;
		while (k < c->max_sfb) {
			cb = ac_br_get(br, 4);
			if (cb == 12 || (!allow_is && cb >= AC_INTENSITY_HCB2))
				return -EBADMSG;
			len = 0;
			do {
				inc = ac_br_get(br, bits);
				len += inc;
				if (ac_br_over(br))
					return -EBADMSG;
			} while (inc == esc);
			if (k + len > c->max_sfb)
				return -EBADMSG;
			for (i = 0; i < len; i++)
				c->band_type[g * 16 + k + i] = cb;
			k += len;
		}
	}
	return 0;
}

static int ac_dec_scalefactors(struct ac_aacdec_ch *c, struct ac_br *br, int global_gain)
{
	int sf = global_gain, is = 0, noise = global_gain - 90, first_noise = 1, v;
	unsigned int g, b;

	for (g = 0; g < c->num_groups; g++) {
		for (b = 0; b < c->max_sfb; b++) {
			unsigned int i = g * 16 + b, cb = c->band_type[i];

			if (cb == AC_ZERO_HCB) {
				c->sf[i] = 0;
				continue;
			}
			if (cb == AC_NOISE_HCB && first_noise) {
				first_noise = 0;
				v = (int)ac_br_get(br, 9) - 256;
			} else {
				v = ac_huff(br, 0);
				if (v < 0)
					return -EBADMSG;
				v -= 60;
			}
			if (cb == AC_NOISE_HCB) {
				noise += v;
				c->sf[i] = ac_clamp(noise, -100, 155);
			} else if (cb >= AC_INTENSITY_HCB2) {
				is += v;
				c->sf[i] = ac_clamp(is, -155, 100);
			} else {
				sf += v;
				if (sf < 0 || sf > 255)
					return -EBADMSG;
				c->sf[i] = sf;
			}
		}
	}
	return 0;
}

static int ac_dec_pulse(struct ac_aacdec *d, struct ac_aacdec_ch *c, struct ac_br *br,
			struct ac_pulse *p)
{
	unsigned int i, start, pos;

	if (ac_is_short(c))
		return -EBADMSG;
	p->n = ac_br_get(br, 2) + 1;
	start = ac_br_get(br, 6);
	if (start >= ac_num_swb(d, c))
		return -EBADMSG;
	pos = ac_swb(d, c)[start];
	for (i = 0; i < p->n; i++) {
		pos += ac_br_get(br, 5);
		if (pos >= AC_AAC_FRAME_LEN)
			return -EBADMSG;
		p->pos[i] = pos;
		p->amp[i] = ac_br_get(br, 4);
	}
	return 0;
}

static int ac_dec_tns(struct ac_aacdec_ch *c, struct ac_br *br)
{
	int sh = ac_is_short(c);
	unsigned int w, f, i, len, nbits;

	for (w = 0; w < c->num_windows; w++) {
		c->tns_nfilt[w] = ac_br_get(br, sh ? 1 : 2);
		if (c->tns_nfilt[w])
			c->tns_res[w] = ac_br_get1(br);
		for (f = 0; f < c->tns_nfilt[w]; f++) {
			c->tns_len[w][f] = ac_br_get(br, sh ? 4 : 6);
			c->tns_order[w][f] = ac_br_get(br, sh ? 3 : 5);
			if (c->tns_order[w][f] > (sh ? 7 : 12))
				return -EBADMSG;
			if (!c->tns_order[w][f])
				continue;
			c->tns_dir[w][f] = ac_br_get1(br);
			nbits = c->tns_res[w] + 3 - ac_br_get1(br);	/* coef_compress */
			for (i = 0; i < c->tns_order[w][f]; i++) {
				len = ac_br_get(br, nbits);
				/* sign extension of an nbits value */
				c->tns_coef[w][f][i] = (s8)((int)len - (int)((len >> (nbits - 1)) << nbits));
			}
		}
	}
	return 0;
}

/* one codeword of codebook cb (1..11): 4 or 2 values into v */
static int ac_dec_cw(struct ac_br *br, unsigned int cb, int *v)
{
	int sym = ac_huff(br, cb), n, i, dim = cb < 5 ? 4 : 2;

	if (sym < 0)
		return -1;
	switch (cb) {
	case 1:
	case 2:
		v[0] = sym / 27 - 1;
		v[1] = sym / 9 % 3 - 1;
		v[2] = sym / 3 % 3 - 1;
		v[3] = sym % 3 - 1;
		return 0;
	case 3:
	case 4:
		v[0] = sym / 27;
		v[1] = sym / 9 % 3;
		v[2] = sym / 3 % 3;
		v[3] = sym % 3;
		break;
	case 5:
	case 6:
		v[0] = sym / 9 - 4;
		v[1] = sym % 9 - 4;
		return 0;
	case 7:
	case 8:
		v[0] = sym >> 3;
		v[1] = sym & 7;
		break;
	case 9:
	case 10:
		v[0] = sym / 13;
		v[1] = sym % 13;
		break;
	default:
		v[0] = sym / 17;
		v[1] = sym % 17;
		break;
	}
	for (i = 0; i < dim; i++)
		if (v[i] && ac_br_get1(br))
			v[i] = -v[i];
	if (cb != AC_ESC_HCB)
		return 0;
	for (i = 0; i < 2; i++) {
		if (v[i] != 16 && v[i] != -16)
			continue;
		for (n = 4; ac_br_get1(br); n++)
			if (n >= 12 || ac_br_over(br))
				return -1;
		n = (1 << n) + (int)ac_br_get(br, n);
		v[i] = v[i] < 0 ? -n : n;
		AC_STAT(AC_ST_ESC);
	}
	return 0;
}

static int ac_dec_spectral(struct ac_aacdec *d, struct ac_aacdec_ch *c, struct ac_br *br)
{
	const u16 *swb = ac_swb(d, c);
	unsigned int g, b, w, win = 0, k, j, cb, dim;
	int v[4];

	memset(c->spec, 0, sizeof(c->spec));
	for (g = 0; g < c->num_groups; g++) {
		for (b = 0; b < c->max_sfb; b++) {
			cb = c->band_type[g * 16 + b];
			if (cb == AC_ZERO_HCB || cb >= AC_NOISE_HCB)
				continue;
			dim = cb < 5 ? 4 : 2;
			for (w = 0; w < c->group_len[g]; w++) {
				s32 *p = c->spec + (win + w) * 128;

				for (k = swb[b]; k < swb[b + 1]; k += dim) {
					if (ac_dec_cw(br, cb, v))
						return -EBADMSG;
					for (j = 0; j < dim; j++)
						p[k + j] = v[j];
				}
				if (ac_br_over(br))
					return -EBADMSG;
			}
		}
		win += c->group_len[g];
	}
	return 0;
}

/* x * 2^(q / 4), saturated to the spectrum range */
static s32 ac_mul_pow2q(s32 x, int q)
{
	int sh = 30 - (q >> 2);
	s64 v;

	if (!x)
		return 0;
	if (sh <= 0)
		return x > 0 ? AC_SPEC_MAX : -AC_SPEC_MAX;
	if (sh >= 62)
		return 0;
	v = (s64)x * ac_pow2_q4[q & 3];
	return ac_clip(ac_sat32((v + (1LL << (sh - 1))) >> sh), AC_SPEC_MAX);
}

/* sign(q) |q|^(4/3) 2^((sf - 100) / 4) in Q3 */
static s32 ac_dequant(s32 q, int sf)
{
	u32 a = q < 0 ? -q : q, i, fr;
	int e = sf - 100, sh = 41 - (e >> 2);
	u64 m;

	if (!a)
		return 0;
	if (a < 1024) {
		m = ac_pow43[a];
	} else {
		if (a > 8247)
			a = 8247;
		i = a >> 3;
		fr = a & 7;
		/* 16 (a / 8)^(4/3), linear between the table entries */
		m = ((u64)ac_pow43[i] * (8 - fr) + (u64)ac_pow43[i + 1] * fr) * 2;
	}
	if (sh >= 64)
		return 0;
	m = (m * (ac_pow2_q4[e & 3] >> 2) + (1ULL << (sh - 1))) >> sh;
	if (m > AC_SPEC_MAX)
		m = AC_SPEC_MAX;
	return q < 0 ? -(s32)m : (s32)m;
}

static u32 ac_isqrt64(u64 v)
{
	u64 r = 0, b = 1ULL << 62;

	while (b > v)
		b >>= 2;
	while (b) {
		if (v >= r + b) {
			v -= r + b;
			r = (r >> 1) + b;
		} else {
			r >>= 1;
		}
		b >>= 2;
	}
	return (u32)r;
}

/* PNS: n random values with the energy 2^(nrg / 2) */
static void ac_noise(struct ac_aacdec *d, s32 *p, unsigned int n, int nrg)
{
	unsigned int i;
	u64 e = 0;
	u32 s, inv;

	for (i = 0; i < n; i++) {
		s32 r;

		d->rng = d->rng * 1664525u + 1013904223u;
		r = (s32)(d->rng >> 16) - 32768;
		p[i] = r;
		e += (u64)((s64)r * r);
	}
	s = ac_isqrt64(e);
	if (!s) {
		memset(p, 0, n * sizeof(*p));
		return;
	}
	inv = 0x7fffffffu / s;
	for (i = 0; i < n; i++)		/* r / s in Q15, then * 2^(nrg / 4) into Q3 (12 bits) */
		p[i] = ac_mul_pow2q((s32)(((s64)p[i] * inv) >> 16), nrg - 48);
}

static void ac_dequant_ch(struct ac_aacdec *d, struct ac_aacdec_ch *c)
{
	const u16 *swb = ac_swb(d, c);
	unsigned int g, b, w, win = 0, k;

	for (g = 0; g < c->num_groups; g++) {
		for (b = 0; b < c->max_sfb; b++) {
			unsigned int i = g * 16 + b, cb = c->band_type[i];

			for (w = 0; w < c->group_len[g]; w++) {
				s32 *p = c->spec + (win + w) * 128;

				if (cb == AC_NOISE_HCB) {
					AC_STAT(AC_ST_PNS);
					ac_noise(d, p + swb[b], swb[b + 1] - swb[b], c->sf[i]);
				} else if (cb && cb < AC_NOISE_HCB) {
					for (k = swb[b]; k < swb[b + 1]; k++)
						p[k] = ac_dequant(p[k], c->sf[i]);
				}
			}
		}
		win += c->group_len[g];
	}
}

/* M/S, intensity and correlated noise of a CPE with a common window */
static void ac_stereo(struct ac_aacdec *d)
{
	struct ac_aacdec_ch *l = &d->ch[0], *r = &d->ch[1];
	const u16 *swb = ac_swb(d, l);
	unsigned int g, b, w, win = 0, k;

	for (g = 0; g < l->num_groups; g++) {
		for (b = 0; b < l->max_sfb; b++) {
			unsigned int i = g * 16 + b, bl = l->band_type[i], bt = r->band_type[i];
			int ms = d->ms_used[i];

			if (bt >= AC_INTENSITY_HCB2)
				AC_STAT(AC_ST_IS);
			else if (ms && bl < AC_NOISE_HCB && bt < AC_NOISE_HCB)
				AC_STAT(AC_ST_MS);

			for (w = 0; w < l->group_len[g]; w++) {
				s32 *pl = l->spec + (win + w) * 128, *pr = r->spec + (win + w) * 128;

				if (bt >= AC_INTENSITY_HCB2) {
					int neg = (bt == AC_INTENSITY_HCB2) ^ ms;

					for (k = swb[b]; k < swb[b + 1]; k++) {
						s32 v = ac_mul_pow2q(pl[k], -r->sf[i]);

						pr[k] = neg ? -v : v;
					}
				} else if (ms && bl < AC_NOISE_HCB && bt < AC_NOISE_HCB) {
					for (k = swb[b]; k < swb[b + 1]; k++) {
						s32 m = pl[k], s = pr[k];

						pl[k] = ac_clip(ac_sat32((s64)m + s), AC_SPEC_MAX);
						pr[k] = ac_clip(ac_sat32((s64)m - s), AC_SPEC_MAX);
					}
				} else if (ms && bl == AC_NOISE_HCB && bt == AC_NOISE_HCB) {
					for (k = swb[b]; k < swb[b + 1]; k++)
						pr[k] = ac_mul_pow2q(pl[k], r->sf[i] - l->sf[i]);
				}
			}
		}
		win += l->group_len[g];
	}
}

static void ac_tns_apply(struct ac_aacdec *d, struct ac_aacdec_ch *c)
{
	const u16 *swb = ac_swb(d, c);
	unsigned int nswb = ac_num_swb(d, c), w, f, m, i;
	unsigned int mmm = ac_is_short(c) ? ac_tns_max_bands_128[d->cur_sf] :
					    ac_tns_max_bands_1024[d->cur_sf];
	s32 *a = d->tns_lpc[0], *t = d->tns_lpc[1];

	if (mmm > c->max_sfb)
		mmm = c->max_sfb;
	for (w = 0; w < c->num_windows; w++) {
		unsigned int top, bottom = nswb;
		s32 *p = c->spec + w * 128;

		for (f = 0; f < c->tns_nfilt[w]; f++) {
			unsigned int order = c->tns_order[w][f], start, end, size;
			int pos, inc;

			top = bottom;
			bottom = top > c->tns_len[w][f] ? top - c->tns_len[w][f] : 0;
			if (!order)
				continue;
			/* reflection coefficients (Q31) to the LPC, Q19 */
			for (m = 1; m <= order; m++) {
				s64 k = ac_tns_coef[c->tns_res[w]][c->tns_coef[w][f][m - 1] + 8];

				for (i = 1; i < m; i++)
					t[i] = a[i] + (s32)((k * a[m - i] + (1LL << 30)) >> 31);
				for (i = 1; i < m; i++)
					a[i] = t[i];
				a[m] = (s32)((k + (1 << 11)) >> 12);
			}
			start = swb[bottom < mmm ? bottom : mmm];
			end = swb[top < mmm ? top : mmm];
			if (end <= start)
				continue;
			AC_STAT(AC_ST_TNS);
			size = end - start;
			pos = c->tns_dir[w][f] ? (int)end - 1 : (int)start;
			inc = c->tns_dir[w][f] ? -1 : 1;
			/* all-pole: y[n] = x[n] - sum a[i] y[n - i] */
			for (m = 0; m < size; m++, pos += inc) {
				s64 acc = (s64)p[pos] * (1 << 19);

				for (i = 1; i <= order && i <= m; i++)
					acc -= (s64)a[i] * p[pos - (int)i * inc];
				p[pos] = ac_clip(ac_sat32((acc + (1 << 18)) >> 19), AC_SPEC_MAX);
			}
		}
	}
}

/*
 * scale a DCT-IV output by 2^sh into a Q8 time sample, saturated to 2^29
 * (16384 times full scale) so that windows add without overflow
 */
#define AC_T_MAX	(1 << 29)

static inline s32 ac_tscale(s32 v, int sh)
{
	s64 t;

	if (sh >= 0)
		t = (s64)v * ((s64)1 << sh);
	else
		t = ((s64)v + (1LL << (-sh - 1))) >> -sh;
	return t > AC_T_MAX ? AC_T_MAX : t < -AC_T_MAX ? -AC_T_MAX : (s32)t;
}

static inline s32 ac_win(s32 v, s32 w)
{
	return (s32)(((s64)v * w + (1LL << 30)) >> 31);
}

/*
 * IMDCT of n (1024 or 128) coefficients into 2n time samples (Q8, not
 * windowed). spec is overwritten; tmp holds n values.
 */
static void ac_imdct(s32 *spec, s32 *tmp, unsigned int n, s32 *out)
{
	unsigned int i, h = n / 2;
	int lim = n == 1024 ? 20 : 23, s, sh;
	u32 mx = 0;

	for (i = 0; i < n; i++) {
		u32 a = spec[i] < 0 ? -(u32)spec[i] : (u32)spec[i];

		if (a > mx)
			mx = a;
	}
	if (!mx) {
		memset(out, 0, 2 * n * sizeof(*out));
		return;
	}
	s = ac_fls(mx) + 1 - lim;
	if (s > 0) {
		for (i = 0; i < n; i++)
			spec[i] = (s32)(((s64)spec[i] + (1 << (s - 1))) >> s);
	} else if (s < 0) {
		for (i = 0; i < n; i++)
			spec[i] *= 1 << -s;
	}
	ac_dct4(spec, tmp, n);
	sh = s + (n == 1024 ? -5 : -2);
	for (i = 0; i < h; i++) {
		out[i] = ac_tscale(spec[h + i], sh);
		out[h + i] = -ac_tscale(spec[n - 1 - i], sh);
		out[2 * h + i] = -ac_tscale(spec[h - 1 - i], sh);
		out[3 * h + i] = -ac_tscale(spec[i], sh);
	}
}

static void ac_synth(struct ac_aacdec *d, struct ac_aacdec_ch *c, s16 *pcm, unsigned int stride)
{
	s32 *tmp = d->work, *buf = d->work + 1024;
	unsigned int n, w;
	const s32 *rise, *fall;

	if (c->window_shape)
		AC_STAT(AC_ST_KBD);
	if (c->window_sequence == AC_LONG_START || c->window_sequence == AC_LONG_STOP)
		AC_STAT(AC_ST_STARTSTOP);
	if (c->window_sequence == AC_EIGHT_SHORT) {
		s32 *y = tmp + 256;

		AC_STAT(AC_ST_SHORT);
		memset(buf, 0, 2048 * sizeof(*buf));
		for (w = 0; w < 8; w++) {
			s32 *o = buf + 448 + 128 * w;

			ac_imdct(c->spec + 128 * w, tmp, 128, y);
			rise = ac_win_short[w ? c->window_shape : c->prev_shape];
			fall = ac_win_short[c->window_shape];
			for (n = 0; n < 128; n++) {
				o[n] += ac_win(y[n], rise[n]);
				o[128 + n] += ac_win(y[128 + n], fall[127 - n]);
			}
		}
	} else {
		ac_imdct(c->spec, tmp, 1024, buf);
		if (c->window_sequence == AC_LONG_STOP) {
			rise = ac_win_short[c->prev_shape];
			for (n = 0; n < 448; n++)
				buf[n] = 0;
			for (n = 0; n < 128; n++)
				buf[448 + n] = ac_win(buf[448 + n], rise[n]);
		} else {
			rise = ac_win_long[c->prev_shape];
			for (n = 0; n < 1024; n++)
				buf[n] = ac_win(buf[n], rise[n]);
		}
		if (c->window_sequence == AC_LONG_START) {
			fall = ac_win_short[c->window_shape];
			for (n = 0; n < 128; n++)
				buf[1472 + n] = ac_win(buf[1472 + n], fall[127 - n]);
			for (n = 1600; n < 2048; n++)
				buf[n] = 0;
		} else {
			fall = ac_win_long[c->window_shape];
			for (n = 0; n < 1024; n++)
				buf[1024 + n] = ac_win(buf[1024 + n], fall[1023 - n]);
		}
	}
	for (n = 0; n < 1024; n++) {
		s64 v = ((s64)buf[n] + c->overlap[n] + 128) >> 8;

		pcm[n * stride] = v > 32767 ? 32767 : v < -32768 ? -32768 : (s16)v;
		c->overlap[n] = buf[1024 + n];
	}
	c->prev_shape = c->window_shape;
}

static int ac_dec_ics(struct ac_aacdec *d, struct ac_aacdec_ch *c, struct ac_br *br,
		      int common, int allow_is)
{
	struct ac_pulse pulse = { 0 };
	unsigned int i, b;
	int gg, ret;

	gg = ac_br_get(br, 8);
	if (!common) {
		ret = ac_dec_ics_info(d, c, br);
		if (ret)
			return ret;
	}
	ret = ac_dec_section(c, br, allow_is);
	if (!ret)
		ret = ac_dec_scalefactors(c, br, gg);
	if (!ret && ac_br_get1(br))
		ret = ac_dec_pulse(d, c, br, &pulse);
	if (ret)
		return ret;
	memset(c->tns_nfilt, 0, sizeof(c->tns_nfilt));
	if (ac_br_get1(br)) {
		ret = ac_dec_tns(c, br);
		if (ret)
			return ret;
	}
	if (ac_br_get1(br))	/* gain_control_data_present: SSR only */
		return -EOPNOTSUPP;
	if (ac_br_over(br))
		return -EBADMSG;
	ret = ac_dec_spectral(d, c, br);
	if (ret)
		return ret;
	for (i = 0; i < pulse.n; i++) {
		s32 *p = &c->spec[pulse.pos[i]];

		for (b = 0; ac_swb(d, c)[b + 1] <= pulse.pos[i]; b++)
			;
		if (b >= c->max_sfb || !c->band_type[b] || c->band_type[b] >= AC_NOISE_HCB)
			continue;
		*p = *p > 0 ? *p + pulse.amp[i] : *p - pulse.amp[i];
		AC_STAT(AC_ST_PULSE);
	}
	ac_dequant_ch(d, c);
	return 0;
}

static void ac_align(struct ac_br *br)
{
	br->pos = (br->pos + 7) & ~7u;
}

static void ac_skip_pce(struct ac_br *br)
{
	unsigned int nf, ns, nb, nl, na, nc;

	ac_br_skip(br, 4 + 2 + 4);
	nf = ac_br_get(br, 4);
	ns = ac_br_get(br, 4);
	nb = ac_br_get(br, 4);
	nl = ac_br_get(br, 2);
	na = ac_br_get(br, 3);
	nc = ac_br_get(br, 4);
	if (ac_br_get1(br))
		ac_br_skip(br, 4);
	if (ac_br_get1(br))
		ac_br_skip(br, 4);
	if (ac_br_get1(br))
		ac_br_skip(br, 3);
	ac_br_skip(br, (nf + ns + nb) * 5 + (nl + na) * 4 + nc * 5);
	ac_align(br);
	ac_br_skip(br, ac_br_get(br, 8) * 8);
}

/* one raw_data_block; returns the channel count */
static int ac_dec_raw(struct ac_aacdec *d, struct ac_br *br)
{
	struct ac_aacdec_ch *l = &d->ch[0], *r = &d->ch[1];
	unsigned int nch = 0, id, n, i;
	int ret, ms;

	for (;;) {
		id = ac_br_get(br, 3);
		if (ac_br_over(br))
			return -EBADMSG;
		switch (id) {
		case AC_ID_SCE:
		case AC_ID_LFE:
			if (nch >= AC_AAC_MAX_CH)
				return -EOPNOTSUPP;
			ac_br_skip(br, 4);
			ret = ac_dec_ics(d, &d->ch[nch], br, 0, 0);
			if (ret)
				return ret;
			nch++;
			break;
		case AC_ID_CPE:
			if (nch)
				return -EOPNOTSUPP;
			ac_br_skip(br, 4);
			memset(d->ms_used, 0, sizeof(d->ms_used));
			if (ac_br_get1(br)) {	/* common_window */
				ret = ac_dec_ics_info(d, l, br);
				if (ret)
					return ret;
				r->window_sequence = l->window_sequence;
				r->window_shape = l->window_shape;
				r->max_sfb = l->max_sfb;
				r->num_windows = l->num_windows;
				r->num_groups = l->num_groups;
				memcpy(r->group_len, l->group_len, sizeof(r->group_len));
				ms = ac_br_get(br, 2);
				if (ms == 3)
					return -EBADMSG;
				for (n = 0; n < l->num_groups; n++)
					for (i = 0; i < l->max_sfb; i++)
						d->ms_used[n * 16 + i] = ms == 2 ? 1 : ms ? ac_br_get1(br) : 0;
				ret = ac_dec_ics(d, l, br, 1, 0);
				if (!ret)
					ret = ac_dec_ics(d, r, br, 1, 1);
				if (ret)
					return ret;
				ac_stereo(d);
			} else {
				ret = ac_dec_ics(d, l, br, 0, 0);
				if (!ret)
					ret = ac_dec_ics(d, r, br, 0, 0);
				if (ret)
					return ret;
			}
			nch = 2;
			break;
		case AC_ID_CCE:
			return -EOPNOTSUPP;
		case AC_ID_DSE:
			AC_STAT(AC_ST_SKIPPED);
			ac_br_skip(br, 4);
			i = ac_br_get1(br);
			n = ac_br_get(br, 8);
			if (n == 255)
				n += ac_br_get(br, 8);
			if (i)
				ac_align(br);
			ac_br_skip(br, n * 8);
			break;
		case AC_ID_PCE:
			AC_STAT(AC_ST_SKIPPED);
			ac_skip_pce(br);
			break;
		case AC_ID_FIL:
			AC_STAT(AC_ST_SKIPPED);
			n = ac_br_get(br, 4);
			if (n == 15)
				n += ac_br_get(br, 8) - 1;
			ac_br_skip(br, n * 8);
			break;
		default:	/* END */
			if (ac_br_over(br))
				return -EBADMSG;
			return nch ? (int)nch : -EBADMSG;
		}
		if (ac_br_over(br))
			return -EBADMSG;
	}
}

/* want: the channels the ADTS header names (1 or 2), 0 for any (raw, or configuration 0) */
static int ac_dec_frame(struct ac_aacdec *d, const u8 *p, unsigned int len, unsigned int sfi,
			unsigned int want, unsigned int *used, s16 *pcm)
{
	struct ac_br br;
	int nch, c;

	ac_br_init(&br, p, len);
	d->cur_sf = sfi;
	nch = ac_dec_raw(d, &br);
	*used = (br.pos + 7) / 8;
	if (nch < 0)
		return nch;
	if (want && (unsigned int)nch != want)
		return -EBADMSG;	/* the payload is not the layout the header says */
	if ((unsigned int)nch != d->channels || sfi != d->sf_index) {
		for (c = 0; c < AC_AAC_MAX_CH; c++) {
			memset(d->ch[c].overlap, 0, sizeof(d->ch[c].overlap));
			d->ch[c].prev_shape = 0;
		}
	}
	d->channels = nch;
	d->sf_index = sfi;
	d->rate = ac_aac_rates[sfi];
	for (c = 0; c < nch; c++) {
		ac_tns_apply(d, &d->ch[c]);
		ac_synth(d, &d->ch[c], pcm + c, nch);
	}
	return AC_AAC_FRAME_LEN;
}

/* bytes to skip to the next possible syncword */
static unsigned int ac_resync(const u8 *in, unsigned int len)
{
	unsigned int i;

	for (i = 1; i < len; i++)
		if (in[i] == 0xff)
			return i;
	return len;
}

int ac_aacdec_frame(struct ac_aacdec *d, const u8 *in, unsigned int len, unsigned int *used,
		    s16 *pcm)
{
	unsigned int sfi, flen, hlen, n, cfg;
	int ret;

	*used = 0;
	if (!len)
		return 0;
	if (in[0] == 0xff && (len < 2 || (in[1] & 0xf6) == 0xf0)) {
		if (len < 7)
			return 0;
		hlen = in[1] & 1 ? 7 : 9;
		sfi = (in[2] >> 2) & 15;
		flen = (in[3] & 3) << 11 | in[4] << 3 | in[5] >> 5;
		if (sfi > 12 || flen < hlen) {
			*used = ac_resync(in, len);
			return -EBADMSG;
		}
		if (flen > len)
			return 0;
		d->adts_seen = 1;
		*used = flen;
		if ((in[2] >> 6) != 1)		/* profile: LC only */
			return -EOPNOTSUPP;
		if (in[6] & 3)			/* several raw_data_blocks */
			return -EOPNOTSUPP;
		cfg = (in[2] & 1) << 2 | in[3] >> 6;	/* channel_configuration */
		if (cfg > 2)			/* more than two channels */
			return -EOPNOTSUPP;
		ret = ac_dec_frame(d, in + hlen, flen - hlen, sfi, cfg, &n, pcm);
		return ret;
	}
	if (d->cfg_rate && !d->adts_seen) {
		ret = ac_dec_frame(d, in, len, d->cfg_sf_index, 0, &n, pcm);
		*used = ret < 0 || n > len ? len : n;
		return ret;
	}
	*used = ac_resync(in, len);
	return -EBADMSG;
}
