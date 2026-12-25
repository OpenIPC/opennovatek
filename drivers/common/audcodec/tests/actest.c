// SPDX-License-Identifier: GPL-2.0
/*
 * Host test tool of the audcodec core (run_tests.py drives it):
 *
 *   actest g711enc a|u in.s16 out          G.711 encode raw s16le
 *   actest g711dec a|u in out.s16          G.711 decode
 *   actest aacenc RATE CH BITRATE in.s16 out.aac
 *                                          ADTS, the input padded to whole frames
 *                                          plus one frame of silence (flush)
 *   actest aacdec in.aac out.s16           ADTS (or raw with -r RATE CH before in)
 *   actest fuzz in.aac [ITER]              corrupted / truncated frames; every call
 *                                          gets an exactly sized heap copy (ASan)
 *   actest selftest                        API, G.711 and AAC round trips
 *   actest speed                           frames per second, state sizes
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>
#include "../audcodec.h"

unsigned long ac_dec_stats[10];
static const char *const stat_names[10] = {
	"short", "start/stop", "kbd", "ms_bands", "is_bands", "pns_bands", "tns_filters",
	"pulses", "esc_values", "skipped_elements",
};

static int fails;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "%s:%d: CHECK failed: %s\n", \
					  __FILE__, __LINE__, #c); fails++; } } while (0)

static unsigned char *load(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	unsigned char *b;
	long n;

	if (!f) {
		perror(path);
		exit(2);
	}
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	b = malloc(n ? n : 1);
	if (fread(b, 1, n, f) != (size_t)n) {
		perror(path);
		exit(2);
	}
	fclose(f);
	*len = n;
	return b;
}

static FILE *create(const char *path)
{
	FILE *f = fopen(path, "wb");

	if (!f) {
		perror(path);
		exit(2);
	}
	return f;
}

static int g711(int enc, const char *law, const char *in, const char *out)
{
	size_t len, n;
	unsigned char *b = load(in, &len);
	FILE *f = create(out);
	int alaw = law[0] == 'a';

	if (enc) {
		n = len / 2;
		unsigned char *o = malloc(n + 1);

		ac_g711_encode(alaw, (const s16 *)b, n, o);
		fwrite(o, 1, n, f);
		free(o);
	} else {
		s16 *o = malloc(len * 2 + 2);

		ac_g711_decode(alaw, b, len, o);
		fwrite(o, 2, len, f);
		free(o);
	}
	fclose(f);
	free(b);
	return 0;
}

static int aacenc(unsigned int rate, unsigned int ch, unsigned int br, const char *in,
		  const char *out)
{
	static struct ac_aacenc e;
	size_t len, pos, ns;
	s16 *b = (s16 *)load(in, &len);
	s16 frame[2048];
	u8 o[AC_AACENC_MAX_FRAME(2)];
	FILE *f = create(out);
	int r, frames = 0;
	unsigned long bytes = 0;

	r = ac_aacenc_init(&e, rate, ch, br);
	if (r) {
		fprintf(stderr, "init: %d\n", r);
		return 1;
	}
	ns = len / 2 / ch;
	for (pos = 0; pos < ns + 1024; pos += 1024) {
		size_t k = pos < ns ? (ns - pos < 1024 ? ns - pos : 1024) : 0;

		memset(frame, 0, sizeof(frame));
		memcpy(frame, b + pos * ch, k * ch * 2);
		r = ac_aacenc_frame(&e, frame, o, sizeof(o));
		if (r < 0) {
			fprintf(stderr, "frame %d: %d\n", frames, r);
			return 1;
		}
		fwrite(o, 1, r, f);
		bytes += r;
		frames++;
	}
	fclose(f);
	printf("frames %d bytes %lu kbps %.1f bitrate %u\n", frames, bytes,
	       bytes * 8.0 * rate / 1024 / frames / 1000, e.bitrate);
	free(b);
	return 0;
}

static int aacdec(int argc, char **argv)
{
	static struct ac_aacdec d;
	unsigned int rate = 0, ch = 0, used;
	size_t len, pos = 0;
	unsigned char *b;
	s16 pcm[2048];
	FILE *f;
	int r, frames = 0, errs = 0, i;

	if (argc > 2 && !strcmp(argv[0], "-r")) {
		rate = atoi(argv[1]);
		ch = atoi(argv[2]);
		argv += 3;
	}
	b = load(argv[0], &len);
	f = create(argv[1]);
	if (ac_aacdec_init(&d, rate, ch))
		return 1;
	while (pos < len) {
		r = ac_aacdec_frame(&d, b + pos, len - pos, &used, pcm);
		if (r == 0)
			break;
		if (r < 0) {
			if (errs++ < 5)
				fprintf(stderr, "error %d at %zu, skip %u\n", r, pos, used);
			if (!used) {
				fprintf(stderr, "error without progress\n");
				return 1;
			}
		} else {
			fwrite(pcm, 2, r * ac_aacdec_channels(&d), f);
			frames++;
		}
		pos += used;
	}
	fclose(f);
	free(b);
	printf("frames %d errors %d channels %u rate %u", frames, errs, ac_aacdec_channels(&d),
	       ac_aacdec_rate(&d));
	for (i = 0; i < 10; i++)
		if (ac_dec_stats[i])
			printf(" %s=%lu", stat_names[i], ac_dec_stats[i]);
	printf("\n");
	return 0;
}

static u32 rnd_state = 12345;
static u32 rnd(void)
{
	rnd_state = rnd_state * 1103515245u + 12345u;
	return rnd_state >> 8;
}

/* decode from an exactly sized heap copy of in[0..len) */
static int dec_exact(struct ac_aacdec *d, const u8 *in, unsigned int len, unsigned int *used,
		     s16 *pcm)
{
	u8 *c = malloc(len ? len : 1);
	int r;

	memcpy(c, in, len);
	r = ac_aacdec_frame(d, c, len, used, pcm);
	free(c);
	return r;
}

static int fuzz(const char *in, int iter)
{
	static struct ac_aacdec d;
	size_t len;
	unsigned char *b = load(in, &len), *m = malloc(len + 16);
	s16 pcm[2048];
	unsigned int used, pos, cnt[4] = { 0 };
	int it, r, k;

	for (it = 0; it < iter; it++) {
		size_t mlen = len;

		memcpy(m, b, len);
		/* flip bits, zero or randomise bytes, truncate */
		for (k = rnd() % 8; k >= 0; k--) {
			size_t p = rnd() % len;

			switch (rnd() % 4) {
			case 0:
				m[p] ^= 1 << (rnd() % 8);
				break;
			case 1:
				m[p] = rnd();
				break;
			case 2:
				m[p] = 0;
				break;
			default:	/* drop a chunk: frames cut short */
				k = 1 + rnd() % 64;
				if (p + k < mlen) {
					memmove(m + p, m + p + k, mlen - p - k);
					mlen -= k;
				}
				break;
			}
		}
		ac_aacdec_init(&d, it & 1 ? 48000 : 0, 2);
		for (pos = 0; pos < mlen;) {
			r = dec_exact(&d, m + pos, mlen - pos, &used, pcm);
			if (r == 0) {
				cnt[0]++;
				break;
			}
			if (r < 0)
				cnt[1]++;
			else
				cnt[2]++;
			if (r < 0 && used == 0) {
				fprintf(stderr, "no progress\n");
				return 1;
			}
			if (used > mlen - pos) {
				fprintf(stderr, "used past len\n");
				return 1;
			}
			pos += used;
		}
		/* each frame alone, cut at every length */
		if (it < 4) {
			ac_aacdec_init(&d, 0, 0);
			for (pos = 0; pos + 7 < len && pos < 4096;) {
				unsigned int fl = (b[pos + 3] & 3) << 11 | b[pos + 4] << 3 | b[pos + 5] >> 5, l;

				for (l = 0; l < fl; l++) {
					r = dec_exact(&d, b + pos, l, &used, pcm);
					if (r != 0)
						cnt[3]++;
				}
				pos += fl ? fl : 1;
			}
		}
	}
	free(b);
	free(m);
	printf("fuzz %d iterations: need-more %u errors %u frames %u short-input-nonzero %u\n",
	       iter, cnt[0], cnt[1], cnt[2], cnt[3]);
	return cnt[3] != 0;
}

/* ------------------------------------------------------------- selftest */
static void tone(s16 *p, unsigned int n, unsigned int ch, unsigned int rate, unsigned int hz,
		 unsigned int amp)
{
	unsigned int i, c;

	for (i = 0; i < n; i++)
		for (c = 0; c < ch; c++)
			p[i * ch + c] = (s16)lrint(amp * sin(2 * M_PI * hz * i / rate + c));
}

static int selftest(void)
{
	static struct ac_aacenc e;
	static struct ac_aacdec d;
	static s16 in[48000 * 2], out[48000 * 2 + 4096];
	u8 buf[AC_AACENC_MAX_FRAME(2)];
	unsigned int i, used, rates[] = { 8000, 16000, 22050, 32000, 44100, 48000, 96000 };
	unsigned int ri, ch;
	int r;

	/* G.711: every code decodes and re-encodes to itself (except -0 / +0 for mu-law) */
	for (i = 0; i < 256; i++) {
		u8 c = i, c2;
		s16 v;

		ac_g711_decode(1, &c, 1, &v);
		ac_g711_encode(1, &v, 1, &c2);
		CHECK(c2 == c);
		ac_g711_decode(0, &c, 1, &v);
		ac_g711_encode(0, &v, 1, &c2);
		CHECK(c2 == c || (c == 0x7f && c2 == 0xff));
	}
	/* bad arguments */
	CHECK(ac_aacenc_init(&e, 12345, 1, 0) < 0);
	CHECK(ac_aacenc_init(&e, 48000, 3, 0) < 0);
	CHECK(ac_aacenc_init(&e, 48000, 0, 0) < 0);
	CHECK(ac_aacdec_init(&d, 47000, 1) < 0);
	CHECK(ac_aacdec_init(&d, 48000, 3) < 0);
	CHECK(ac_aacdec_init(&d, 0, 0) == 0);
	/* out_max too small: an error, and the state does not advance */
	CHECK(ac_aacenc_init(&e, 48000, 1, 64000) == 0);
	tone(in, 1024, 1, 48000, 1000, 20000);
	CHECK(ac_aacenc_frame(&e, in, buf, 10) < 0);
	CHECK(ac_aacenc_frame(&e, in, buf, sizeof(buf)) > 7);
	/* round trips with our decoder, ADTS and raw */
	for (ri = 0; ri < sizeof(rates) / sizeof(rates[0]); ri++) {
		for (ch = 1; ch <= 2; ch++) {
			unsigned int rate = rates[ri], nf = 20, f, err = 0;
			long long sig = 0, noise = 0;

			CHECK(ac_aacenc_init(&e, rate, ch, 48000 * ch) == 0);
			CHECK(ac_aacdec_init(&d, 0, 0) == 0);
			tone(in, 1024 * nf, ch, rate, rate / 20 + 17, 16000);
			for (f = 0; f < nf; f++) {
				r = ac_aacenc_frame(&e, in + f * 1024 * ch, buf, sizeof(buf));
				CHECK(r > 7 && r <= (int)AC_AACENC_MAX_FRAME(ch));
				CHECK(ac_aacdec_frame(&d, buf, r, &used, out + f * 1024 * ch) == 1024);
				CHECK(used == (unsigned int)r);
				CHECK(ac_aacdec_channels(&d) == ch && ac_aacdec_rate(&d) == rate);
				/* raw: the same access unit without the header */
			}
			for (i = 2048 * ch; i < (nf - 1) * 1024 * ch; i++) {
				long long dlt = out[i] - in[i - 1024 * ch];

				sig += (long long)in[i - 1024 * ch] * in[i - 1024 * ch];
				noise += dlt * dlt;
			}
			if (noise * 1000 > sig) {	/* below 30 dB */
				fprintf(stderr, "round trip %u Hz %u ch: sig %lld noise %lld\n", rate, ch,
					sig, noise);
				err = 1;
			}
			CHECK(!err);
			/* raw access units */
			CHECK(ac_aacenc_init(&e, rate, ch, 48000 * ch) == 0);
			CHECK(ac_aacdec_init(&d, rate, ch) == 0);
			for (f = 0; f < 4; f++) {
				r = ac_aacenc_frame(&e, in + f * 1024 * ch, buf, sizeof(buf));
				CHECK(ac_aacdec_frame(&d, buf + 7, r - 7, &used, out) == 1024);
				CHECK(used == (unsigned int)r - 7);
			}
		}
	}
	/*
	 * the header's channel_configuration: a mono frame said to be stereo
	 * is refused (nothing written, state kept), more than two channels
	 * not supported, configuration 0 takes the payload's
	 */
	CHECK(ac_aacenc_init(&e, 16000, 1, 0) == 0);
	CHECK(ac_aacdec_init(&d, 0, 0) == 0);
	r = ac_aacenc_frame(&e, in, buf, sizeof(buf));
	CHECK(r > 7 && ((buf[2] & 1) << 2 | buf[3] >> 6) == 1);
	CHECK(ac_aacdec_frame(&d, buf, r, &used, out) == 1024 && ac_aacdec_channels(&d) == 1);
	buf[3] = (buf[3] & 0x3f) | 2 << 6;		/* 2: stereo */
	out[0] = 0x1234;
	CHECK(ac_aacdec_frame(&d, buf, r, &used, out) < 0 && used == (unsigned int)r);
	CHECK(out[0] == 0x1234 && ac_aacdec_channels(&d) == 1);
	buf[2] |= 1;					/* 6: 5.1 */
	CHECK(ac_aacdec_frame(&d, buf, r, &used, out) == -EOPNOTSUPP);
	buf[2] &= ~1;
	buf[3] &= 0x3f;					/* 0: from the payload */
	CHECK(ac_aacdec_frame(&d, buf, r, &used, out) == 1024 && ac_aacdec_channels(&d) == 1);
	/* partial ADTS input: need more */
	CHECK(ac_aacenc_init(&e, 16000, 1, 0) == 0);
	CHECK(ac_aacdec_init(&d, 0, 0) == 0);
	r = ac_aacenc_frame(&e, in, buf, sizeof(buf));
	for (i = 0; i < (unsigned int)r; i++)
		CHECK(ac_aacdec_frame(&d, buf, i, &used, out) == 0 && used == 0);
	/* garbage: errors that always advance */
	memset(buf, 0x55, sizeof(buf));
	CHECK(ac_aacdec_frame(&d, buf, 100, &used, out) < 0 && used >= 1);
	printf("selftest: %s\n", fails ? "FAIL" : "ok");
	return fails != 0;
}

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec * 1e-9;
}

static int speed(void)
{
	static struct ac_aacenc e;
	static struct ac_aacdec d;
	static s16 in[1024 * 2 * 200], out[2048];
	static u8 bs[200][AC_AACENC_MAX_FRAME(2)];
	static int bl[200];
	unsigned int ch, f, used, n = 200, rep;
	double t;

	printf("sizeof(struct ac_aacenc) %zu, sizeof(struct ac_aacdec) %zu\n",
	       sizeof(struct ac_aacenc), sizeof(struct ac_aacdec));
	for (ch = 1; ch <= 2; ch++) {
		/* a sweep-like signal: several tones */
		tone(in, 1024 * n, ch, 48000, 997, 9000);
		for (f = 0; f < 1024 * n * ch; f++)
			in[f] += (s16)((f * 7919u % 2001) - 1000);
		ac_aacenc_init(&e, 48000, ch, 64000 * ch);
		t = now();
		for (f = 0; f < n; f++)
			bl[f] = ac_aacenc_frame(&e, in + f * 1024 * ch, bs[f], sizeof(bs[f]));
		t = now() - t;
		printf("encode 48 kHz %u ch %u kbit/s: %.0f frames/s (%.1fx real time)\n", ch, 64 * ch,
		       n / t, n / t * 1024 / 48000);
		t = now();
		for (rep = 0; rep < 5; rep++) {
			ac_aacdec_init(&d, 0, 0);
			for (f = 0; f < n; f++)
				ac_aacdec_frame(&d, bs[f], bl[f], &used, out);
		}
		t = now() - t;
		printf("decode 48 kHz %u ch: %.0f frames/s (%.1fx real time)\n", ch, 5 * n / t,
		       5 * n / t * 1024 / 48000);
	}
	return 0;
}

int main(int argc, char **argv)
{
	if (argc >= 5 && !strcmp(argv[1], "g711enc"))
		return g711(1, argv[2], argv[3], argv[4]);
	if (argc >= 5 && !strcmp(argv[1], "g711dec"))
		return g711(0, argv[2], argv[3], argv[4]);
	if (argc >= 7 && !strcmp(argv[1], "aacenc"))
		return aacenc(atoi(argv[2]), atoi(argv[3]), atoi(argv[4]), argv[5], argv[6]);
	if (argc >= 4 && !strcmp(argv[1], "aacdec"))
		return aacdec(argc - 2, argv + 2);
	if (argc >= 3 && !strcmp(argv[1], "fuzz"))
		return fuzz(argv[2], argc > 3 ? atoi(argv[3]) : 2000);
	if (argc >= 2 && !strcmp(argv[1], "selftest"))
		return selftest();
	if (argc >= 2 && !strcmp(argv[1], "speed"))
		return speed();
	fprintf(stderr, "usage: see the head of actest.c\n");
	return 2;
}
