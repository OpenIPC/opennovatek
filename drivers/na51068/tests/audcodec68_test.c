// SPDX-License-Identifier: GPL-2.0
/*
 * Host test of open_audcodec68's codec functions (audcodec68/au_codec68_logic.h):
 * the flow's setting (au68_codec.h: its offsets, the G.711 law codes),
 * record channels encoded as the flow calls them (in place, and into
 * another buffer), AAC across jobs of 320 samples, playback streams
 * decoded to mono, the output bound refused.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include "host.h"
#include "../../common/audcodec/g711.c"
#include "../../common/audcodec/ac_dct.c"
#include "../../common/audcodec/ac_tables.c"
#include "../../common/audcodec/ac_aactab.c"
#include "../../common/audcodec/aacenc.c"
#include "../../common/audcodec/aacdec.c"
#include "../audcodec68/au_codec68_logic.h"

#define RATE	8000

/* a 500 Hz tone: 1/16 of a turn a sample, sin by rotation (no libm) */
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

/* signal / error power against the best 500 Hz sine (with phase), samples [from, n) */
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

static void test_layout(void)
{
	/* the offsets the vendor flow writes */
	CHECK_EQ(offsetof(struct au68_codec_setting, enc_type), 0x08);
	CHECK_EQ(offsetof(struct au68_codec_setting, ch), 0x14);
	CHECK_EQ(offsetof(struct au68_codec_setting, aac_rate), 0x18);
	CHECK_EQ(offsetof(struct au68_codec_setting, aac_bitrate), 0x20);
	CHECK_EQ(offsetof(struct au68_codec_setting, aac_channels), 0x24);
	CHECK_EQ(offsetof(struct au68_codec_setting, adpcm_block), 0x2c);
	CHECK_EQ(offsetof(struct au68_codec_setting, g711_law), 0x34);
	CHECK_EQ(offsetof(struct au68_codec_setting, g711_on), 0x38);
}

static void test_law(void)
{
	struct au68_codec_setting s;

	memset(&s, 0, sizeof(s));
	CHECK_EQ(ac68_type(AU_CT_ALAW, &s, 0), AU_CT_ALAW);	/* no law: the registered type */
	CHECK_EQ(ac68_type(AU_CT_ULAW, &s, 1), AU_CT_ULAW);
	s.g711_law = AU68_G711_ENC_ULAW;
	CHECK_EQ(ac68_type(AU_CT_ALAW, &s, 0), AU_CT_ULAW);	/* the setting's law */
	s.g711_law = AU68_G711_DEC_ALAW;
	CHECK_EQ(ac68_type(AU_CT_ULAW, &s, 1), AU_CT_ALAW);
	CHECK_EQ(ac68_type(AU_CT_AAC, &s, 0), AU_CT_AAC);
}

static void test_g711(void)
{
	static struct au_enc_state e;
	static struct au_dec_state d;
	struct au68_codec_setting s;
	s16 pcm[320], back[320];
	u8 job[640], other[640], want[320];
	unsigned int i, n, alaw;

	for (alaw = 0; alaw < 2; alaw++) {
		memset(&e, 0, sizeof(e));
		memset(&s, 0, sizeof(s));
		s.g711_law = alaw ? AU68_G711_ENC_ALAW : AU68_G711_ENC_ULAW;
		s.g711_on = 1;
		s.out_max = sizeof(job);
		for (i = 0; i < 320; i++)
			pcm[i] = tone(i);
		ac_g711_encode(alaw, pcm, 320, want);
		memcpy(job, pcm, sizeof(pcm));
		CHECK_EQ(ac68_encode(&e, ac68_type(AU_CT_ALAW, &s, 0), &s, sizeof(job), job, job, &n), 0);
		CHECK_EQ(n, 320);
		CHECK(!memcmp(job, want, 320));			/* in place */
		memcpy(job, pcm, sizeof(pcm));
		CHECK_EQ(ac68_encode(&e, ac68_type(AU_CT_ALAW, &s, 0), &s, sizeof(job), job, other, &n), 0);
		CHECK(n == 320 && !memcmp(other, want, 320));	/* into another buffer */
		s.g711_law = alaw ? AU68_G711_DEC_ALAW : AU68_G711_DEC_ULAW;
		s.out_max = sizeof(back);
		CHECK_EQ(ac68_decode(&d, ac68_type(AU_CT_ULAW, &s, 1), &s, 320, want, back, &n), 0);
		CHECK_EQ(n, 640);
		CHECK(snr(back, 0, 320) > 1000);		/* 30 dB */
		s.out_max = 639;				/* the output does not fit */
		CHECK_EQ(ac68_decode(&d, ac68_type(AU_CT_ULAW, &s, 1), &s, 320, want, back, &n), 1);
	}
	CHECK_EQ(ac68_encode(&e, AU_CT_PCM, &s, 640, job, job, &n), 1);	/* PCM: not a codec's */
}

/* AAC: 320-sample jobs encoded in place, their bytes joined, decoded (ADTS) */
static void test_aac(void)
{
	static struct au_enc_state e;
	static struct au_dec_state d;
	static u8 stream[64 * 1024], job[640];
	static s16 out[64 * 1024];
	struct au68_codec_setting s;
	unsigned int k, i, n, len = 0, got;

	memset(&s, 0, sizeof(s));
	s.aac_rate = RATE;
	s.aac_channels = 1;
	s.out_max = sizeof(job);
	for (k = 0; k < 96; k++) {
		s16 *p = (s16 *)job;

		for (i = 0; i < 320; i++)
			p[i] = tone(k * 320 + i);
		CHECK_EQ(ac68_encode(&e, AU_CT_AAC, &s, sizeof(job), job, job, &n), 0);
		CHECK(n <= sizeof(job));
		memcpy(stream + len, job, n);
		len += n;
	}
	CHECK(len > 7 && stream[0] == 0xff && (stream[1] & 0xf6) == 0xf0);	/* ADTS */
	memset(&s, 0, sizeof(s));
	s.rate = RATE;
	s.out_max = sizeof(out);
	CHECK_EQ(ac68_decode(&d, AU_CT_AAC, &s, len, stream, out, &got), 0);
	got /= 2;
	CHECK(got >= 28 * 1024);			/* 30720 samples in, frames out */
	printf("  aac: %u samples in, %u bytes, %u samples back, SNR %.0f (power ratio)\n", 96 * 320, len,
	       got, snr(out, 2048, got));
	CHECK(snr(out, 2048, got) > 100);		/* 20 dB */
	s.out_max = 2048;				/* bound: frames * 2048 bytes */
	CHECK_EQ(ac68_decode(&d, AU_CT_AAC, &s, len, stream, out, &got), 1);
}

int main(void)
{
	test_layout();
	test_law();
	test_g711();
	test_aac();
	printf("audcodec68_test: %s (%d failures)\n", test_failures ? "FAIL" : "ok", test_failures);
	return test_failures != 0;
}
