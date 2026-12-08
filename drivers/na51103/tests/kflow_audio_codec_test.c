// SPDX-License-Identifier: GPL-2.0
/*
 * Host test of open_kflow_audio's codec glue (kflow_audio/au_codec_logic.h)
 * over drivers/common/audcodec: record jobs' channels encoded in place
 * (G.711, AAC-LC across jobs of any size), the channel types in a job's
 * properties, playback streams decoded (G.711, ADTS AAC) to 1 or 2
 * channels.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "host.h"
#include "../../common/audcodec/g711.c"
#include "../../common/audcodec/ac_dct.c"
#include "../../common/audcodec/ac_tables.c"
#include "../../common/audcodec/ac_aactab.c"
#include "../../common/audcodec/aacenc.c"
#include "../../common/audcodec/aacdec.c"
#include "../kflow_audio/au_codec_logic.h"

#define RATE	8000
#define HZ	500

/* sin / cos of HZ / RATE turns (1/16: pi / 8) at sample i, by rotation (no libm) */
static void phasor(unsigned int i, double *sn, double *cs)
{
	static const double C = 0.92387953251128674, S = 0.38268343236508978;
	double c = 1, s = 0, t;

	for (i %= 16; i; i--) {
		t = c * C - s * S;
		s = s * C + c * S;
		c = t;
	}
	*sn = s;
	*cs = c;
}

static s16 tone(unsigned int i)
{
	double s, c;

	phasor(i, &s, &c);
	return (s16)(8000 * s);
}

/* signal / error power of x against the best sine at HZ (with DC), samples [from, n) */
static double snr(const s16 *x, unsigned int from, unsigned int n)
{
	double ss = 0, sc = 0, cc = 0, xs = 0, xc = 0, a, b, sig = 0, err = 0;
	unsigned int i;

	for (i = from; i < n; i++) {
		double s, c;

		phasor(i, &s, &c);
		ss += s * s;
		sc += s * c;
		cc += c * c;
		xs += x[i] * s;
		xc += x[i] * c;
	}
	b = (xc * ss - xs * sc) / (ss * cc - sc * sc);
	a = (xs - b * sc) / ss;
	for (i = from; i < n; i++) {
		double s, c, f;

		phasor(i, &s, &c);
		f = a * s + b * c;
		sig += f * f;
		err += (x[i] - f) * (x[i] - f);
	}
	return sig / (err > 1e-9 ? err : 1e-9);
}

static void test_props(void)
{
	struct video_property_t p[4] = {
		{ .pch = 0, .id = AU_PROP_TYPE_BUFLEN, .value = AU_CT_AAC | 3 << 4 | 640 << 16 },
		{ .pch = 1, .id = AU_PROP_TYPE_BUFLEN, .value = AU_CT_PCM | 1 << 4 | 640 << 16 },
		{ .pch = 0, .id = 0xc02, .value = 1024 },
		{ .id = 0 },
	};

	CHECK_EQ(au_rx_ch_type(p, 4, 3), AU_CT_AAC);
	CHECK_EQ(au_rx_ch_type(p, 4, 1), AU_CT_PCM);
	CHECK_EQ(au_rx_ch_type(p, 4, 7), AU_CT_PCM);	/* not named: PCM */
	CHECK_EQ(au_rx_job_coded(p, 4), 1);
	p[0].value = AU_CT_PCM | 3 << 4;
	CHECK_EQ(au_rx_job_coded(p, 4), 0);
	p[0].value = AU_CT_ADPCM | 3 << 4;
	CHECK_EQ(au_rx_job_coded(p, 4), 0);		/* ADPCM: not coded here */
}

static void test_g711(void)
{
	static struct au_enc_state s;
	static struct au_dec_state d;
	s16 pcm[320], back[640];
	u8 job[640], want[320];
	unsigned int i, n, alaw;

	for (alaw = 0; alaw < 2; alaw++) {
		memset(&s, 0, sizeof(s));
		for (i = 0; i < 320; i++)
			pcm[i] = tone(i);
		memcpy(job, pcm, sizeof(pcm));
		ac_g711_encode(alaw, pcm, 320, want);
		CHECK_EQ(au_enc_setup(&s, alaw ? AU_CT_ALAW : AU_CT_ULAW, RATE, 1), 0);
		CHECK_EQ(au_enc_plane(&s, job, sizeof(job)), 320);
		CHECK(!memcmp(job, want, 320));		/* in place = out of place */
		CHECK_EQ(au_dec_bound(alaw ? AU_CT_ALAW : AU_CT_ULAW, job, 320, 2), 1280);
		n = au_dec_run(&d, alaw ? AU_CT_ALAW : AU_CT_ULAW, job, 320, back, 2, sizeof(back));
		CHECK_EQ(n, 1280);
		for (i = 0; i < 320; i++)
			CHECK(back[2 * i] == back[2 * i + 1]);	/* mono doubled */
		{
			s16 mono[320];

			for (i = 0; i < 320; i++)
				mono[i] = back[2 * i];
			CHECK(snr(mono, 0, 320) > 1000);	/* 30 dB */
		}
	}
}

/* AAC: jobs of 'per' samples encoded in place, their bytes joined, decoded */
static void test_aac(unsigned int per)
{
	static struct au_enc_state s;
	static struct au_dec_state d;
	static u8 stream[64 * 1024], job[8192];
	static s16 out[64 * 1024];
	unsigned int jobs = 24 * 1024 / per, i, k, len = 0, frames = 0, got;

	memset(&s, 0, sizeof(s));
	memset(&d, 0, sizeof(d));
	CHECK_EQ(au_enc_setup(&s, AU_CT_AAC, RATE, 1), 0);
	for (k = 0; k < jobs; k++) {
		s16 *p = (s16 *)job;
		unsigned int w;

		for (i = 0; i < per; i++)
			p[i] = tone(k * per + i);
		w = au_enc_plane(&s, job, 2 * per);
		CHECK(w <= 2 * per);
		memcpy(stream + len, job, w);
		len += w;
	}
	/* every job's bytes are whole ADTS frames */
	for (i = 0; i + 7 <= len; i += ((stream[i + 3] & 3) << 11) | (stream[i + 4] << 3) |
					(stream[i + 5] >> 5)) {
		CHECK_EQ(stream[i], 0xff);
		frames++;
	}
	CHECK(frames >= jobs * per / 1024 - 2);
	CHECK(au_dec_bound(AU_CT_AAC, stream, len, 1) >= frames * 2048);
	got = au_dec_run(&d, AU_CT_AAC, stream, len, out, 1, sizeof(out)) / 2;
	CHECK_EQ(got, frames * 1024);
	printf("  aac %u-sample jobs: %u bytes, %u frames, signal / error %.0f\n", per, len, frames,
	       snr(out, 2048, got - 2048));
	CHECK(snr(out, 2048, got - 2048) > 1000);	/* 30 dB */
	/* to stereo: doubled */
	memset(&d, 0, sizeof(d));
	got = au_dec_run(&d, AU_CT_AAC, stream, len, out, 2, sizeof(out)) / 4;
	CHECK_EQ(got, frames * 1024);
	CHECK(out[4096 * 2] == out[4096 * 2 + 1]);
}

/* a stop after a partial AAC frame, then a recording of the same format: nothing carried */
static void test_reset(void)
{
	static struct au_enc_state s;
	static u8 job[2048];
	unsigned int i;

	memset(&s, 0, sizeof(s));
	CHECK_EQ(au_enc_setup(&s, AU_CT_AAC, RATE, 1), 0);
	for (i = 0; i < 500; i++)
		((s16 *)job)[i] = tone(i);
	CHECK_EQ(au_enc_plane(&s, job, 1000), 0);	/* less than a frame: held */
	CHECK_EQ(s.acc_n, 500);
	au_enc_reset(&s);
	CHECK_EQ(au_enc_setup(&s, AU_CT_AAC, RATE, 1), 0);
	CHECK_EQ(s.acc_n, 0);
	CHECK_EQ(s.pend_n, 0);
	for (i = 0; i < 1024; i++)
		((s16 *)job)[i] = tone(i);
	/* the first frame of the new recording is its own 1024 samples, held as one */
	au_enc_plane(&s, job, 2048);
	CHECK(s.acc_n == 0 || s.acc_n == 1024);
}

/*
 * Playback into a buffer of cap bytes: several raw access units (ADTS
 * headers stripped) in one job, sized by the bound as one unit, and
 * G.711 into less than it needs; nothing past cap is written.
 */
static void test_dec_cap(void)
{
	static struct au_enc_state s;
	static struct au_dec_state d;
	static u8 stream[16 * 1024], raw[16 * 1024], job[2048];
	static s16 out[4 * 2048];
	unsigned int i, k, len = 0, rlen = 0, n, cap;

	memset(&s, 0, sizeof(s));
	CHECK_EQ(au_enc_setup(&s, AU_CT_AAC, RATE, 1), 0);
	for (k = 0; k < 6; k++) {
		for (i = 0; i < 1024; i++)
			((s16 *)job)[i] = tone(k * 1024 + i);
		n = au_enc_plane(&s, job, 2048);
		memcpy(stream + len, job, n);
		len += n;
	}
	for (i = 0; i + 7 <= len; i += n) {	/* protection_absent: 7-byte headers */
		n = ((stream[i + 3] & 3) << 11) | (stream[i + 4] << 3) | (stream[i + 5] >> 5);
		memcpy(raw + rlen, stream + i + 7, n - 7);
		rlen += n - 7;
	}
	cap = au_dec_bound(AU_CT_AAC, raw, rlen, 1);
	CHECK_EQ(cap, 2048);			/* no header: one unit */
	for (i = 0; i < (sizeof(out) / sizeof(out[0])); i++)
		out[i] = 0x5a5a;
	memset(&d, 0, sizeof(d));
	d.rate = RATE;
	d.nch = 1;
	n = au_dec_run(&d, AU_CT_AAC, raw, rlen, out, 1, cap);
	CHECK(n <= cap);
	for (i = cap / 2; i < (sizeof(out) / sizeof(out[0])); i++)
		CHECK_EQ((u16)out[i], 0x5a5a);
	/* G.711: 100 bytes to two channels in 100 bytes: 25 samples, doubled */
	for (i = 0; i < (sizeof(out) / sizeof(out[0])); i++)
		out[i] = 0x5a5a;
	n = au_dec_run(&d, AU_CT_ALAW, stream, 100, out, 2, 100);
	CHECK_EQ(n, 100);
	for (i = 50; i < 200; i++)
		CHECK_EQ((u16)out[i], 0x5a5a);
}

int main(void)
{
	test_props();
	test_g711();
	test_reset();
	test_dec_cap();
	test_aac(1024);
	test_aac(512);
	test_aac(320);
	test_aac(4096);
	printf("kflow_audio_codec_test: %s (%d failures)\n", test_failures ? "FAIL" : "ok",
	       test_failures);
	return test_failures != 0;
}
