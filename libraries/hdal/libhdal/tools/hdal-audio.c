// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * hdal-audio: audio through the HDAL API: playback by user push
 * (hd_audioout_push_in_buf), capture by user pull (hd_audiocap_pull_out_buf),
 * live sound (audiocap -> audioout bound), recording (audiocap -> audioenc
 * bound: pull_out_buf or poll_list / recv_list) and bitstream playback
 * (audiodec -> audioout bound: push_in_buf or send_list).
 *
 * A test program for libhdal: it uses only the public API, so the same
 * source builds against this library or any API-compatible HDAL.
 *
 * What is played is a sine tone (-f HZ) made here; the host checks what
 * the emulated DAI played (qemu-bench nvt-dai's audio-out= files). What is
 * captured is checked here: qemu-bench's nvt-dai records a tone of F Hz
 * x (slot + 1) (-global nvt-dai.tone-hz=F), so channel k of a recording
 * should hold F x (k + 1) Hz; the tool prints each channel's strongest
 * frequency and level and, with -B, the samples base64 for the host.
 *
 *   hdal-audio -i -m out -d 4 -r 48000 -k 2 -f 1000 -t 5
 *
 *   -i         first lay the memory pools as a board's "module_init" does
 *              (AU_ENC_AU_GRAB_OUT, AU_DEC_AU_RENDER_IN, USER_BLK)
 *   -D         set DRV_CONFIG of the capture and output devices (as the
 *              NA51068 SDK samples' module_init)
 *   -m MODE    out (user push of a tone to audioout -d), cap (user pull from
 *              audiocap -c), live (audiocap -c -> audioout -d bound), rec
 *              (audiocap -c -> audioenc bound, -n channels), play (audiodec
 *              -> audioout -d bound, the tone encoded here), info (every
 *              get and set of the four units, results printed), none
 *   -d DEV     audioout device (default 0), -c DEV audiocap device (0)
 *   -n N       rec: capture channels (out ports 0..N-1 -> audioenc 0..N-1)
 *   -r RATE    playback rate (8000), -k 1|2 mono / stereo (1)
 *   -R RATE    capture rate (8000), -K 1|2 its mode (1)
 *   -s N       samples a frame (out/play 1024, cap/rec 320)
 *   -f HZ      the tone played (1000)
 *   -v VOL     audioout volume 0..100 (HD_AUDIOOUT_PARAM_VOLUME)
 *   -O         set HD_AUDIOOUT_PARAM_OUT (rate, 16 bit, mode) before playing
 *   -I RATE    set HD_AUDIOOUT_PARAM_IN (the input rate, for resampling)
 *   -e CODEC   pcm (default), aac, adpcm, ulaw, alaw (rec / play)
 *   -L         rec: poll_list + recv_list; play: send_list (else pull/push)
 *   -N COUNT   frames (out / cap / rec / play), else -t SECS (5)
 *   -A MS      out / play: keep at most MS of sound queued (default 300)
 *   -M         rec: map each bitstream on its own, not the pool (BUFINFO)
 *   -P SLOTS   cap / rec / live: the record pool's frames sized for SLOTS
 *              channels (a TDM device's record buffer holds every slot)
 *   -B NAME    print what was captured / recorded between "=== BS begin
 *              NAME[.k]" and "=== BS end" (base64); rec with a codec: the
 *              bitstream as it came, NAME.k.bs (AAC: ADTS frames, or raw
 *              access units without -e aac's ADTS when -T)
 *   -F FILE    play: the bitstream of FILE (AAC: ADTS frames, one a push;
 *              G.711 / PCM: -s samples a push), round and round, instead of
 *              the tone made here
 *   -T         rec -e aac: HD_AUDIOENC_OUT aac_adts FALSE (raw access units)
 */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "hdal.h"
#include "hdal-base.h"

#define MAX_CH		16
#define KB		1024u

enum { M_NONE, M_OUT, M_CAP, M_LIVE, M_REC, M_PLAY, M_INFO };

static struct {
	int init, drv, mode, set_out, poll, count;
	unsigned int out_dev, cap_dev, nch, rate, ch, cap_rate, cap_ch, samples, tone, secs, in_rate;
	int volume;
	unsigned int ahead, slots, no_pool_map;
	HD_AUDIO_CODEC codec;
	const char *bs_name, *file;
	int raw_aac;
} opt = {
	.mode = M_OUT, .nch = 1, .rate = 8000, .ch = 1, .cap_rate = 8000, .cap_ch = 1, .tone = 1000,
	.secs = 5, .volume = -1, .ahead = 300, .slots = 1, .codec = HD_AUDIO_CODEC_PCM,
};

static volatile int stop_flag;
static unsigned int failures;

#define LOG(fmt, ...)	printf("hdal-audio: " fmt "\n", ##__VA_ARGS__)
#define FAIL(what, r)	do { printf("hdal-audio: %s failed: %d\n", what, (int)(r)); return -1; } while (0)

static void on_signal(int sig)
{
	(void)sig;
	stop_flag = 1;
}

static unsigned long long now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000ull + ts.tv_nsec / 1000000;
}

/* ---- "module_init": pools ---- */

static const struct {
	HD_COMMON_MEM_POOL_TYPE type;
	UINT32 kb, cnt;
} pools[] = {
	{ HD_COMMON_MEM_COMMON_POOL, 1024, 1 },
	{ HD_COMMON_MEM_AU_ENC_AU_GRAB_OUT_POOL, 1024, 1 },	/* what audiocap gives audioenc */
	{ HD_COMMON_MEM_AU_DEC_AU_RENDER_IN_POOL, 1024, 1 },	/* what audiodec gives audioout */
	{ HD_COMMON_MEM_USER_BLK, 2048, 1 },			/* the tool's pushes and pulls */
};


static int init_pools(void)
{
	HD_COMMON_MEM_INIT_CONFIG cfg;
	struct nvtmem_hdal_base hb;
	UINTPTR next;
	HD_RESULT r;
	unsigned int i;
	int fd;

	memset(&hb, 0, sizeof(hb));
	fd = open("/dev/nvtmem0", O_RDWR);
	if (fd < 0 || hdal_base_ioctl(fd, &hb) < 0) {
		printf("hdal-audio: no HDAL memory base (/dev/nvtmem0): %s\n", strerror(errno));
		if (fd >= 0)
			close(fd);
		return -1;
	}
	close(fd);
	next = hb.base[0];
	memset(&cfg, 0, sizeof(cfg));
	for (i = 0; i < sizeof(pools) / sizeof(pools[0]); i++) {
		cfg.pool_info[i].type = pools[i].type;
		cfg.pool_info[i].blk_size = pools[i].kb * KB;
		cfg.pool_info[i].blk_cnt = pools[i].cnt;
		cfg.pool_info[i].ddr_id = DDR_ID0;
		cfg.pool_info[i].start_addr = next;
		next += pools[i].kb * KB * pools[i].cnt;
	}
	r = hd_common_mem_init(&cfg);
	if (r != HD_OK)
		FAIL("hd_common_mem_init", r);
	return 0;
}

/* ---- tone, G.711, frequency check ---- */

static double phase;

static void make_tone(short *p, unsigned int samples, unsigned int ch, unsigned int rate, unsigned int hz)
{
	unsigned int i, c;

	for (i = 0; i < samples; i++) {
		short v = (short)(8000.0 * sin(phase));

		for (c = 0; c < ch; c++)
			p[i * ch + c] = v;
		phase += 2 * M_PI * hz / rate;
		if (phase > 2 * M_PI)
			phase -= 2 * M_PI;
	}
}

static unsigned char lin2alaw(short pcm)
{
	int sign = (~pcm >> 8) & 0x80, v = pcm, seg = 0;
	unsigned char a;

	if (!sign)
		v = -v - 1;
	if (v > 32635)
		v = 32635;
	if (v >= 256) {
		for (seg = 1; seg < 8 && v >= (256 << seg); seg++)
			;
		a = (unsigned char)(seg << 4 | ((v >> (seg + 3)) & 0x0f));
	} else {
		a = (unsigned char)(v >> 4);
	}
	return a ^ (sign ? 0xd5 : 0x55);
}

static short alaw2lin(unsigned char a)
{
	int t, seg;

	a ^= 0x55;
	t = (a & 0x0f) << 4;
	seg = (a & 0x70) >> 4;
	if (seg == 0)
		t += 8;
	else
		t = (t + 0x108) << (seg - 1);
	return (short)((a & 0x80) ? t : -t);
}

static unsigned char lin2ulaw(short pcm)
{
	int v = pcm, sign = 0, seg;

	if (v < 0) {
		v = -v;
		sign = 0x80;
	}
	if (v > 32635)
		v = 32635;
	v += 0x84;
	for (seg = 0; seg < 7 && v >= (0x100 << seg); seg++)
		;
	return (unsigned char)~(sign | seg << 4 | ((v >> (seg + 3)) & 0x0f));
}

static short ulaw2lin(unsigned char u)
{
	int t;

	u = ~u;
	t = ((u & 0x0f) << 3) + 0x84;
	t <<= (u & 0x70) >> 4;
	return (short)((u & 0x80) ? 0x84 - t : t - 0x84);
}

static double goertzel(const short *x, unsigned int n, unsigned int step, double f, double rate)
{
	double w = 2 * M_PI * f / rate, c = 2 * cos(w), s1 = 0, s2 = 0, s;
	unsigned int i;

	for (i = 0; i < n; i++) {
		s = x[i * step] + c * s1 - s2;
		s2 = s1;
		s1 = s;
	}
	return s1 * s1 + s2 * s2 - c * s1 * s2;
}

/* the strongest frequency (10 Hz steps) and the RMS level of n samples */
static void analyse(const char *what, const short *x, unsigned int n, unsigned int step,
		    unsigned int rate, unsigned int want)
{
	double best = 0, p, rms = 0;
	unsigned int f, bf = 0, i, m = n > 4096 ? 4096 : n;

	for (i = 0; i < n; i++)
		rms += (double)x[i * step] * x[i * step];
	rms = n ? sqrt(rms / n) : 0;
	for (f = 50; f < rate / 2 && m; f += 10) {
		p = goertzel(x, m, step, f, rate);
		if (p > best) {
			best = p;
			bf = f;
		}
	}
	printf("=== check %s: %u samples at %u Hz, strongest %u Hz, rms %.0f, want %u: %s\n", what, n,
	       rate, bf, rms, want, want && rms > 100 && (bf > want ? bf - want : want - bf) <= want / 20 + 10 ?
	       "ok" : (want ? "FAIL" : "-"));
	if (want && !(rms > 100 && (bf > want ? bf - want : want - bf) <= want / 20 + 10))
		failures++;
	fflush(stdout);
}

/* ---- captured samples, kept per channel for the check and -B ---- */

static short *cap_buf[MAX_CH];
static size_t cap_len[MAX_CH];	/* samples */

/* rec: the bitstream bytes as they came */
static unsigned char *raw_buf[MAX_CH];
static size_t raw_len[MAX_CH];

static void raw_add(unsigned int k, const unsigned char *p, size_t n)
{
	unsigned char *b;

	if (k >= MAX_CH || raw_len[k] + n > 4u * 1024 * 1024)
		return;
	b = realloc(raw_buf[k], raw_len[k] + n);
	if (!b) {
		LOG("ch %u: no memory for the bitstream dump (%zu bytes kept)", k, raw_len[k]);
		return;
	}
	raw_buf[k] = b;
	memcpy(raw_buf[k] + raw_len[k], p, n);
	raw_len[k] += n;
}

static void cap_add(unsigned int k, const short *p, size_t n)
{
	short *b;

	if (k >= MAX_CH || cap_len[k] + n > 4u * 1024 * 1024)
		return;
	b = realloc(cap_buf[k], (cap_len[k] + n) * sizeof(short));
	if (!b) {
		LOG("ch %u: no memory for the samples (%zu kept)", k, cap_len[k]);
		return;
	}
	cap_buf[k] = b;
	memcpy(cap_buf[k] + cap_len[k], p, n * sizeof(short));
	cap_len[k] += n;
}

static void b64_dump(const char *name, const unsigned char *p, size_t n)
{
	static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	char line[80];
	size_t i, k = 0;

	printf("=== BS begin %s %zu\n", name, n);
	for (i = 0; i < n; i += 3) {
		unsigned int v = p[i] << 16 | (i + 1 < n ? p[i + 1] << 8 : 0) | (i + 2 < n ? p[i + 2] : 0);

		line[k++] = t[(v >> 18) & 63];
		line[k++] = t[(v >> 12) & 63];
		line[k++] = i + 1 < n ? t[(v >> 6) & 63] : '=';
		line[k++] = i + 2 < n ? t[v & 63] : '=';
		if (k >= 76) {
			line[k] = 0;
			puts(line);
			k = 0;
		}
	}
	if (k) {
		line[k] = 0;
		puts(line);
	}
	printf("=== BS end %s\n", name);
	fflush(stdout);
}

static void cap_report(unsigned int nch, unsigned int rate, unsigned int skip)
{
	unsigned int k;
	char what[48];

	for (k = 0; k < nch; k++) {
		size_t s = 0;

		/* the silence before the recording starts is left out */
		(void)skip;
		while (s < cap_len[k] && !cap_buf[k][s])
			s++;
		snprintf(what, sizeof(what), "channel %u", k);
		/* qemu-bench's tone: F x (slot + 1); the tool cannot know the slot, -f gives F x (k + 1) */
		analyse(what, cap_buf[k] + s, (unsigned int)(cap_len[k] - s), 1, rate, opt.tone * (k + 1));
		if (opt.bs_name) {
			snprintf(what, sizeof(what), "%s.%u", opt.bs_name, k);
			b64_dump(what, (const unsigned char *)cap_buf[k], cap_len[k] * sizeof(short));
		}
	}
}

/* ---- memory ---- */

struct ublk {
	HD_COMMON_MEM_VB_BLK blk;
	UINTPTR pa;
	void *va;
	UINT32 size;
};

static int ublk_get(struct ublk *b, UINT32 size)
{
	b->size = size;
	b->blk = hd_common_mem_get_block(HD_COMMON_MEM_USER_BLK, size, DDR_ID0);
	if (b->blk == HD_COMMON_MEM_VB_INVALID_BLK)
		FAIL("hd_common_mem_get_block", -1);
	b->pa = hd_common_mem_blk2pa(b->blk);
	b->va = hd_common_mem_mmap(HD_COMMON_MEM_MEM_TYPE_NONCACHE, b->pa, size);
	if (!b->pa || !b->va) {
		hd_common_mem_release_block(b->blk);
		FAIL("hd_common_mem_mmap", -1);
	}
	return 0;
}

static void ublk_put(struct ublk *b)
{
	hd_common_mem_munmap(b->va, b->size);
	hd_common_mem_release_block(b->blk);
}

/* ---- unit set-up ---- */

static int set_out(HD_PATH_ID p)
{
	HD_AUDIOOUT_OUT o;
	HD_AUDIOOUT_IN in;
	HD_AUDIOOUT_VOLUME vol;
	HD_RESULT r;

	memset(&o, 0, sizeof(o));
	r = hd_audioout_get(p, HD_AUDIOOUT_PARAM_OUT, &o);
	LOG("audioout get OUT: %d rate %u bit %u mode %u", r, o.sample_rate, o.sample_bit, o.mode);
	if (opt.set_out) {
		o.sample_rate = opt.rate;
		o.sample_bit = HD_AUDIO_BIT_WIDTH_16;
		o.mode = opt.ch == 2 ? HD_AUDIO_SOUND_MODE_STEREO : HD_AUDIO_SOUND_MODE_MONO;
		r = hd_audioout_set(p, HD_AUDIOOUT_PARAM_OUT, &o);
		LOG("audioout set OUT %u/%u: %d", opt.rate, opt.ch, r);
	}
	if (opt.in_rate) {
		in.sample_rate = opt.in_rate;
		r = hd_audioout_set(p, HD_AUDIOOUT_PARAM_IN, &in);
		LOG("audioout set IN %u: %d", opt.in_rate, r);
	}
	if (opt.volume >= 0) {
		vol.volume = (UINT32)opt.volume;
		r = hd_audioout_set(p, HD_AUDIOOUT_PARAM_VOLUME, &vol);
		LOG("audioout set VOLUME %d: %d", opt.volume, r);
	}
	return 0;
}

static int set_cap(HD_PATH_ID p, unsigned int samples)
{
	HD_AUDIOCAP_DEV_CONFIG dc;
	HD_AUDIOCAP_IN in;
	HD_RESULT r;

	memset(&dc, 0, sizeof(dc));
	dc.data_pool[0].mode = HD_AUDIOCAP_POOL_ENABLE;
	dc.data_pool[0].ddr_id = 0;
	dc.data_pool[0].frame_sample_size = samples * 2 * opt.slots;
	dc.data_pool[0].counts = HD_AUDIOCAP_SET_COUNT(20, 0);
	r = hd_audiocap_set(p, HD_AUDIOCAP_PARAM_DEV_CONFIG, &dc);
	if (r != HD_OK)
		LOG("audiocap set DEV_CONFIG: %d", r);
	memset(&in, 0, sizeof(in));
	r = hd_audiocap_get(p, HD_AUDIOCAP_PARAM_IN, &in);
	LOG("audiocap get IN: %d rate %u bit %u mode %u samples %u", r, in.sample_rate, in.sample_bit,
	    in.mode, in.frame_sample);
	in.sample_rate = opt.cap_rate;
	in.sample_bit = HD_AUDIO_BIT_WIDTH_16;
	in.mode = opt.cap_ch == 2 ? HD_AUDIO_SOUND_MODE_STEREO : HD_AUDIO_SOUND_MODE_MONO;
	in.frame_sample = samples;
	r = hd_audiocap_set(p, HD_AUDIOCAP_PARAM_IN, &in);
	if (r != HD_OK)
		FAIL("hd_audiocap_set(IN)", r);
	return 0;
}

static int drv_config(void)
{
	HD_AUDIOCAP_DRV_CONFIG cd;
	HD_AUDIOOUT_DRV_CONFIG od;
	HD_PATH_ID c;
	HD_RESULT r;

	memset(&cd, 0, sizeof(cd));
	cd.mono = HD_AUDIO_MONO_RIGHT;
	r = hd_audiocap_open(0, HD_AUDIOCAP_CTRL(opt.cap_dev), &c);
	if (r == HD_OK) {
		r = hd_audiocap_set(c, HD_AUDIOCAP_PARAM_DRV_CONFIG, &cd);
		LOG("audiocap DRV_CONFIG: %d", r);
		hd_audiocap_close(c);
	} else {
		LOG("audiocap open(ctrl): %d", r);
	}
	memset(&od, 0, sizeof(od));
	od.mono = HD_AUDIO_MONO_LEFT;
	od.output = HD_AUDIOOUT_OUTPUT_LINE;
	r = hd_audioout_open(0, HD_AUDIOOUT_CTRL(opt.out_dev), &c);
	if (r == HD_OK) {
		r = hd_audioout_set(c, HD_AUDIOOUT_PARAM_DRV_CONFIG, &od);
		LOG("audioout DRV_CONFIG: %d", r);
		hd_audioout_close(c);
	} else {
		LOG("audioout open(ctrl): %d", r);
	}
	return 0;
}

static int frames_done(unsigned int n, unsigned long long t0)
{
	if (stop_flag)
		return 1;
	/* -N: that many, or 20 s at most */
	if (opt.count)
		return n >= (unsigned int)opt.count || now_ms() - t0 >= 20000;
	return now_ms() - t0 >= opt.secs * 1000ull;
}

/* ---- out: user pushes of the tone ---- */

static int run_out(void)
{
	HD_PATH_ID p;
	HD_RESULT r;
	unsigned int samples = opt.samples ? opt.samples : 1024, n = 0;
	unsigned long long t0, data_ms = 0;
	struct ublk b;

	r = hd_audioout_open(HD_AUDIOOUT_IN(opt.out_dev, 0), HD_AUDIOOUT_OUT(opt.out_dev, 0), &p);
	if (r != HD_OK)
		FAIL("hd_audioout_open", r);
	set_out(p);
	r = hd_audioout_start(p);
	LOG("audioout start: %d", r);
	printf("=== audio-out %u %u %u %u\n", opt.out_dev, opt.rate, opt.ch, opt.tone);
	t0 = now_ms();
	while (!frames_done(n, t0)) {
		HD_AUDIO_FRAME f;

		/* keep at most -A ms queued */
		if (data_ms > now_ms() - t0 + opt.ahead) {
			usleep(10000);
			continue;
		}
		if (ublk_get(&b, samples * 2 * opt.ch) < 0)
			return -1;
		make_tone(b.va, samples, opt.ch, opt.rate, opt.tone);
		memset(&f, 0, sizeof(f));
		f.sign = MAKEFOURCC('A', 'F', 'R', 'M');
		f.ddr_id = DDR_ID0;
		f.size = b.size;
		f.phy_addr[0] = b.pa;
		f.bit_width = HD_AUDIO_BIT_WIDTH_16;
		f.sound_mode = opt.ch == 2 ? HD_AUDIO_SOUND_MODE_STEREO : HD_AUDIO_SOUND_MODE_MONO;
		f.sample_rate = opt.rate;
		f.blk = b.blk;
		r = hd_audioout_push_in_buf(p, &f, 500);
		ublk_put(&b);
		if (r != HD_OK) {
			LOG("push_in_buf %u: %d", n, r);
			failures++;
			if (n == 0)
				break;
		}
		data_ms += samples * 1000ull / opt.rate;
		n++;
	}
	LOG("pushed %u frames of %u samples in %llu ms", n, samples, now_ms() - t0);
	usleep(500000);
	r = hd_audioout_stop(p);
	LOG("audioout stop: %d", r);
	r = hd_audioout_close(p);
	LOG("audioout close: %d", r);
	return 0;
}

/* ---- cap: user pulls ---- */

static void take_frame(const HD_AUDIO_FRAME *f, unsigned int k0, unsigned int nch_frame)
{
	short *va;
	unsigned int c;

	va = hd_common_mem_mmap(HD_COMMON_MEM_MEM_TYPE_NONCACHE, f->phy_addr[0], f->size);
	if (!va) {
		LOG("mmap %#lx failed", (unsigned long)f->phy_addr[0]);
		return;
	}
	if (nch_frame == 2) {	/* stereo interleaved: channel k0, k0 + 1 */
		for (c = 0; c < 2; c++) {
			unsigned int i, n = f->size / 4;
			short *t = malloc(n * sizeof(short));

			for (i = 0; i < n; i++)
				t[i] = va[i * 2 + c];
			cap_add(k0 + c, t, n);
			free(t);
		}
	} else {
		cap_add(k0, va, f->size / 2);
	}
	hd_common_mem_munmap(va, f->size);
}

static int run_cap(void)
{
	HD_PATH_ID p;
	HD_RESULT r;
	unsigned int samples = opt.samples ? opt.samples : 320, n = 0;
	unsigned long long t0;

	r = hd_audiocap_open(HD_AUDIOCAP_IN(opt.cap_dev, 0), HD_AUDIOCAP_OUT(opt.cap_dev, 0), &p);
	if (r != HD_OK)
		FAIL("hd_audiocap_open", r);
	if (set_cap(p, samples) < 0)
		return -1;
	t0 = now_ms();
	while (!frames_done(n, t0)) {
		HD_AUDIO_FRAME f;

		memset(&f, 0, sizeof(f));
		r = hd_audiocap_pull_out_buf(p, &f, 500);
		if (r != HD_OK) {
			LOG("pull_out_buf %u: %d", n, r);
			failures++;
			if (n == 0 || r == HD_ERR_NOT_SUPPORT)
				break;
			continue;
		}
		if (n < 3)
			LOG("frame %u: pa %#lx size %u rate %u bit %u mode %u ts %llu", n,
			    (unsigned long)f.phy_addr[0], f.size, f.sample_rate, f.bit_width, f.sound_mode,
			    (unsigned long long)f.timestamp);
		take_frame(&f, 0, f.sound_mode == HD_AUDIO_SOUND_MODE_STEREO ? 2 : 1);
		r = hd_audiocap_release_out_buf(p, &f);
		if (r != HD_OK)
			LOG("release_out_buf %u: %d", n, r);
		n++;
	}
	LOG("pulled %u frames in %llu ms", n, now_ms() - t0);
	cap_report(opt.cap_ch, opt.cap_rate, samples);
	r = hd_audiocap_close(p);
	LOG("audiocap close: %d", r);
	return 0;
}

/* ---- live: audiocap -> audioout ---- */

static int run_live(void)
{
	HD_PATH_ID cp, op;
	HD_RESULT r;
	unsigned long long t0;

	r = hd_audiocap_open(HD_AUDIOCAP_IN(opt.cap_dev, 0), HD_AUDIOCAP_OUT(opt.cap_dev, 0), &cp);
	if (r != HD_OK)
		FAIL("hd_audiocap_open", r);
	r = hd_audioout_open(HD_AUDIOOUT_IN(opt.out_dev, 0), HD_AUDIOOUT_OUT(opt.out_dev, 0), &op);
	if (r != HD_OK)
		FAIL("hd_audioout_open", r);
	if (set_cap(cp, opt.samples ? opt.samples : 320) < 0)
		return -1;
	set_out(op);
	r = hd_audiocap_bind(HD_AUDIOCAP_OUT(opt.cap_dev, 0), HD_AUDIOOUT_IN(opt.out_dev, 0));
	if (r != HD_OK)
		FAIL("hd_audiocap_bind", r);
	r = hd_audiocap_start(cp);
	LOG("audiocap start: %d", r);
	r = hd_audioout_start(op);
	LOG("audioout start: %d", r);
	printf("=== audio-out %u %u %u %u\n", opt.out_dev, opt.rate, opt.ch, opt.tone);
	t0 = now_ms();
	while (!frames_done(0, t0))
		usleep(100000);
	r = hd_audiocap_stop(cp);
	LOG("audiocap stop: %d", r);
	r = hd_audioout_stop(op);
	LOG("audioout stop: %d", r);
	r = hd_audiocap_unbind(HD_AUDIOCAP_OUT(opt.cap_dev, 0));
	LOG("audiocap unbind: %d", r);
	hd_audiocap_close(cp);
	hd_audioout_close(op);
	return 0;
}

/* ---- rec: audiocap -> audioenc ---- */

static unsigned int decode_bs(unsigned int k, const unsigned char *p, unsigned int n)
{
	unsigned int i;
	short *t;

	if (opt.bs_name && opt.codec != HD_AUDIO_CODEC_PCM)	/* -B: the bitstream dumped */
		raw_add(k, p, n);
	switch (opt.codec) {
	case HD_AUDIO_CODEC_PCM:
		cap_add(k, (const short *)p, n / 2);
		return n / 2;
	case HD_AUDIO_CODEC_ALAW:
	case HD_AUDIO_CODEC_ULAW:
		t = malloc(n * sizeof(short));
		for (i = 0; i < n; i++)
			t[i] = opt.codec == HD_AUDIO_CODEC_ALAW ? alaw2lin(p[i]) : ulaw2lin(p[i]);
		cap_add(k, t, n);
		free(t);
		return n;
	default:	/* AAC / ADPCM: the bytes for the host (raw_add) */
		return 0;
	}
}

static int run_rec(void)
{
	HD_PATH_ID cp[MAX_CH], ep[MAX_CH];
	HD_AUDIOENC_PATH_CONFIG pc;
	HD_AUDIOENC_OUT eo;
	HD_AUDIOENC_BUFINFO bi;
	HD_RESULT r;
	unsigned int k, n = 0, samples = opt.samples ? opt.samples : 320;
	unsigned long long t0;
	void *bs_va = NULL;

	for (k = 0; k < opt.nch; k++) {
		r = hd_audiocap_open(HD_AUDIOCAP_IN(opt.cap_dev, 0), HD_AUDIOCAP_OUT(opt.cap_dev, k), &cp[k]);
		if (r != HD_OK)
			FAIL("hd_audiocap_open", r);
		r = hd_audioenc_open(HD_AUDIOENC_IN(0, k), HD_AUDIOENC_OUT(0, k), &ep[k]);
		if (r != HD_OK)
			FAIL("hd_audioenc_open", r);
		if (set_cap(cp[k], samples) < 0)
			return -1;
		memset(&pc, 0, sizeof(pc));
		pc.max_mem.codec_type = opt.codec;
		pc.max_mem.sample_rate = opt.cap_rate;
		pc.max_mem.sample_bit = HD_AUDIO_BIT_WIDTH_16;
		pc.max_mem.mode = opt.cap_ch == 2 ? HD_AUDIO_SOUND_MODE_STEREO : HD_AUDIO_SOUND_MODE_MONO;
		r = hd_audioenc_set(ep[k], HD_AUDIOENC_PARAM_PATH_CONFIG, &pc);
		LOG("audioenc set PATH_CONFIG: %d", r);
		memset(&eo, 0, sizeof(eo));
		r = hd_audioenc_get(ep[k], HD_AUDIOENC_PARAM_OUT, &eo);
		LOG("audioenc get OUT: %d codec %u adts %u", r, eo.codec_type, eo.aac_adts);
		eo.codec_type = opt.codec;
		eo.aac_adts = opt.codec == HD_AUDIO_CODEC_AAC && !opt.raw_aac;
		r = hd_audioenc_set(ep[k], HD_AUDIOENC_PARAM_OUT, &eo);
		if (r != HD_OK)
			FAIL("hd_audioenc_set(OUT)", r);
		r = hd_audiocap_bind(HD_AUDIOCAP_OUT(opt.cap_dev, k), HD_AUDIOENC_IN(0, k));
		if (r != HD_OK)
			FAIL("hd_audiocap_bind", r);
	}
	for (k = 0; k < opt.nch; k++) {
		r = hd_audiocap_start(cp[k]);
		LOG("audiocap start %u: %d", k, r);
		r = hd_audioenc_start(ep[k]);
		LOG("audioenc start %u: %d", k, r);
	}
	memset(&bi, 0, sizeof(bi));
	r = hd_audioenc_get(ep[0], HD_AUDIOENC_PARAM_BUFINFO, &bi);
	LOG("audioenc BUFINFO: %d pa %#lx size %u", r, (unsigned long)bi.buf_info.phy_addr, bi.buf_info.buf_size);
	if (r == HD_OK && bi.buf_info.buf_size && !opt.no_pool_map)
		bs_va = hd_common_mem_mmap(HD_COMMON_MEM_MEM_TYPE_NONCACHE, bi.buf_info.phy_addr,
					   bi.buf_info.buf_size);
	t0 = now_ms();
	while (!frames_done(n, t0)) {
		if (opt.poll) {
			HD_AUDIOENC_POLL_LIST pl[MAX_CH];
			HD_AUDIOENC_RECV_LIST rl[MAX_CH];
			static unsigned char ub[MAX_CH][16384];

			memset(pl, 0, sizeof(pl));
			for (k = 0; k < opt.nch; k++)
				pl[k].path_id = ep[k];
			r = hd_audioenc_poll_list(pl, opt.nch, 1000);
			if (r != HD_OK) {
				LOG("poll_list: %d", r);
				failures++;
				if (r != HD_ERR_TIMEDOUT)
					break;
				continue;
			}
			memset(rl, 0, sizeof(rl));
			for (k = 0; k < opt.nch; k++) {
				rl[k].path_id = pl[k].revent.event ? ep[k] : 0;
				rl[k].user_bs.p_user_buf = (CHAR *)ub[k];
				rl[k].user_bs.user_buf_size = sizeof(ub[k]);
			}
			r = hd_audioenc_recv_list(rl, opt.nch);
			if (r < 0) {
				LOG("recv_list: %d", r);
				failures++;
				break;
			}
			for (k = 0; k < opt.nch; k++) {
				if (!pl[k].revent.event)
					continue;
				if (n < 3 * opt.nch)
					LOG("recv %u ch %u: ret %d size %u codec %u ts %llu", n, k, rl[k].retval,
					    rl[k].user_bs.size, rl[k].user_bs.acodec_format,
					    (unsigned long long)rl[k].user_bs.timestamp);
				if (rl[k].retval >= 0)
					decode_bs(k, ub[k], rl[k].user_bs.size);
				n++;
			}
		} else {
			for (k = 0; k < opt.nch; k++) {
				HD_AUDIO_BS bs;
				void *va;

				memset(&bs, 0, sizeof(bs));
				r = hd_audioenc_pull_out_buf(ep[k], &bs, 500);
				if (r != HD_OK) {
					LOG("pull_out_buf %u ch %u: %d", n, k, r);
					failures++;
					continue;
				}
				if (n < 3 * opt.nch)
					LOG("pull %u ch %u: pa %#lx size %u codec %u ts %llu", n, k,
					    (unsigned long)bs.phy_addr, bs.size, bs.acodec_format,
					    (unsigned long long)bs.timestamp);
				if (bs_va && bs.phy_addr >= bi.buf_info.phy_addr &&
				    bs.phy_addr + bs.size <= bi.buf_info.phy_addr + bi.buf_info.buf_size) {
					va = (char *)bs_va + (bs.phy_addr - bi.buf_info.phy_addr);
					if (n < 2) {	/* the same bytes as a mapping of the bitstream alone */
						void *v1 = hd_common_mem_mmap(HD_COMMON_MEM_MEM_TYPE_NONCACHE,
									      bs.phy_addr, bs.size);

						LOG("mapcheck: pool view %s the bitstream's own",
						    v1 && !memcmp(v1, va, bs.size) ? "equals" : "DIFFERS from");
						if (v1)
							hd_common_mem_munmap(v1, bs.size);
					}
					decode_bs(k, va, bs.size);
				} else if ((va = hd_common_mem_mmap(HD_COMMON_MEM_MEM_TYPE_NONCACHE, bs.phy_addr,
								  bs.size)) != NULL) {
					decode_bs(k, va, bs.size);
					hd_common_mem_munmap(va, bs.size);
				}
				r = hd_audioenc_release_out_buf(ep[k], &bs);
				if (r != HD_OK)
					LOG("release_out_buf %u ch %u: %d", n, k, r);
				n++;
			}
		}
	}
	LOG("received %u bitstreams in %llu ms", n, now_ms() - t0);
	if (opt.codec == HD_AUDIO_CODEC_PCM || opt.codec == HD_AUDIO_CODEC_ALAW || opt.codec == HD_AUDIO_CODEC_ULAW)
		cap_report(opt.nch, opt.cap_rate, samples);
	if (opt.bs_name && opt.codec != HD_AUDIO_CODEC_PCM)
		for (k = 0; k < opt.nch; k++) {
			char nm[48];

			snprintf(nm, sizeof(nm), "%s.%u.bs", opt.bs_name, k);
			LOG("ch %u: %zu bytes of bitstream", k, raw_len[k]);
			b64_dump(nm, raw_buf[k], raw_len[k]);
		}
	for (k = 0; k < opt.nch; k++) {
		r = hd_audiocap_stop(cp[k]);
		LOG("audiocap stop %u: %d", k, r);
		r = hd_audioenc_stop(ep[k]);
		LOG("audioenc stop %u: %d", k, r);
		hd_audiocap_unbind(HD_AUDIOCAP_OUT(opt.cap_dev, k));
		hd_audiocap_close(cp[k]);
		hd_audioenc_close(ep[k]);
	}
	if (bs_va)
		hd_common_mem_munmap(bs_va, bi.buf_info.buf_size);
	return 0;
}

/* ---- play: audiodec -> audioout, the tone encoded here ---- */

static unsigned int encode_tone(unsigned char *out, unsigned int samples)
{
	short pcm[4096 * 2];
	unsigned int i, n = samples * opt.ch;

	make_tone(pcm, samples, opt.ch, opt.rate, opt.tone);
	switch (opt.codec) {
	case HD_AUDIO_CODEC_ALAW:
		for (i = 0; i < n; i++)
			out[i] = lin2alaw(pcm[i]);
		return n;
	case HD_AUDIO_CODEC_ULAW:
		for (i = 0; i < n; i++)
			out[i] = lin2ulaw(pcm[i]);
		return n;
	default:
		memcpy(out, pcm, n * 2);
		return n * 2;
	}
}

/* -F: the next push of the file's bitstream (AAC: an ADTS frame), round and round */
static unsigned char *file_bs;
static size_t file_len, file_pos;

/*
 * The file's next frame (AAC: an ADTS frame; else samples' bytes), the
 * file again from its start at its end; -1 for an AAC file that is not
 * whole ADTS frames there (a bad header, a length below the header's or
 * past the file's end): nothing to play.
 */
static int file_next(unsigned char *out, unsigned int max, unsigned int samples,
		     unsigned int *out_samples)
{
	unsigned int n;

	if (file_pos >= file_len)
		file_pos = 0;
	if (opt.codec == HD_AUDIO_CODEC_AAC) {
		const unsigned char *p = file_bs + file_pos;

		if (file_len - file_pos < 7 || p[0] != 0xff || (p[1] & 0xf6) != 0xf0)
			return -1;
		n = ((p[3] & 3u) << 11) | ((unsigned int)p[4] << 3) | (p[5] >> 5);
		if (n < 7 || n > file_len - file_pos || n > max)
			return -1;
		*out_samples = 1024;
	} else {
		unsigned int bps = opt.codec == HD_AUDIO_CODEC_PCM ? 2 : 1;

		n = samples * opt.ch * bps;
		*out_samples = samples;
	}
	if (n > file_len - file_pos)
		n = (unsigned int)(file_len - file_pos);
	if (n > max)
		n = max;
	memcpy(out, file_bs + file_pos, n);
	file_pos += n;
	return (int)n;
}

static int load_file(void)
{
	FILE *f = fopen(opt.file, "rb");
	long n;

	if (!f)
		return -1;
	fseek(f, 0, SEEK_END);
	n = ftell(f);
	fseek(f, 0, SEEK_SET);
	file_bs = n > 0 ? malloc(n) : NULL;
	if (!file_bs || fread(file_bs, 1, n, f) != (size_t)n) {
		fclose(f);
		return -1;
	}
	fclose(f);
	file_len = n;
	LOG("%s: %ld bytes", opt.file, n);
	return 0;
}

static int run_play(void)
{
	HD_PATH_ID dp, op;
	HD_AUDIODEC_PATH_CONFIG pc;
	HD_AUDIODEC_IN in;
	HD_RESULT r;
	unsigned int samples = opt.samples ? opt.samples : 1024, n = 0;
	unsigned long long t0, data_ms = 0;
	static unsigned char bs[4096 * 4];

	if (samples > 4096)
		samples = 4096;
	if (opt.file && load_file() < 0) {
		LOG("%s: cannot read", opt.file);
		return -1;
	}
	r = hd_audiodec_open(HD_AUDIODEC_IN(0, 0), HD_AUDIODEC_OUT(0, 0), &dp);
	if (r != HD_OK)
		FAIL("hd_audiodec_open", r);
	r = hd_audioout_open(HD_AUDIOOUT_IN(opt.out_dev, 0), HD_AUDIOOUT_OUT(opt.out_dev, 0), &op);
	if (r != HD_OK)
		FAIL("hd_audioout_open", r);
	memset(&pc, 0, sizeof(pc));
	pc.max_mem.codec_type = opt.codec;
	pc.max_mem.sample_rate = opt.rate;
	pc.max_mem.sample_bit = HD_AUDIO_BIT_WIDTH_16;
	pc.max_mem.mode = opt.ch == 2 ? HD_AUDIO_SOUND_MODE_STEREO : HD_AUDIO_SOUND_MODE_MONO;
	pc.data_pool[0].mode = HD_AUDIODEC_POOL_ENABLE;
	pc.data_pool[0].ddr_id = 0;
	pc.data_pool[0].frame_sample_size = samples * 2 * opt.ch;
	pc.data_pool[0].counts = HD_AUDIODEC_SET_COUNT(10, 0);
	r = hd_audiodec_set(dp, HD_AUDIODEC_PARAM_PATH_CONFIG, &pc);
	LOG("audiodec set PATH_CONFIG: %d", r);
	memset(&in, 0, sizeof(in));
	r = hd_audiodec_get(dp, HD_AUDIODEC_PARAM_IN, &in);
	LOG("audiodec get IN: %d codec %u rate %u bit %u mode %u", r, in.codec_type, in.sample_rate,
	    in.sample_bit, in.mode);
	in.codec_type = opt.codec;
	in.sample_rate = opt.rate;
	in.sample_bit = HD_AUDIO_BIT_WIDTH_16;
	in.mode = pc.max_mem.mode;
	r = hd_audiodec_set(dp, HD_AUDIODEC_PARAM_IN, &in);
	if (r != HD_OK)
		FAIL("hd_audiodec_set(IN)", r);
	set_out(op);
	r = hd_audiodec_bind(HD_AUDIODEC_OUT(0, 0), HD_AUDIOOUT_IN(opt.out_dev, 0));
	if (r != HD_OK)
		FAIL("hd_audiodec_bind", r);
	r = hd_audiodec_start(dp);
	LOG("audiodec start: %d", r);
	r = hd_audioout_start(op);
	LOG("audioout start: %d", r);
	printf("=== audio-out %u %u %u %u\n", opt.out_dev, opt.rate, opt.ch, opt.tone);
	t0 = now_ms();
	while (!frames_done(n, t0)) {
		unsigned int len;

		if (data_ms > now_ms() - t0 + opt.ahead) {
			usleep(10000);
			continue;
		}
		if (opt.file) {
			unsigned int fs = samples;
			int fl = file_next(bs, sizeof(bs), samples, &fs);

			if (fl < 0) {
				LOG("%s: not whole ADTS frames at byte %zu", opt.file, file_pos);
				failures++;
				break;
			}
			if (!fl)
				continue;
			len = (unsigned int)fl;
			data_ms += fs * 1000ull / opt.rate;
		} else {
			len = encode_tone(bs, samples);
			data_ms += samples * 1000ull / opt.rate;
		}
		if (opt.poll) {
			HD_AUDIODEC_SEND_LIST sl;

			memset(&sl, 0, sizeof(sl));
			sl.path_id = dp;
			sl.user_bs.sign = MAKEFOURCC('A', 'S', 'T', 'M');
			sl.user_bs.acodec_format = opt.codec;
			sl.user_bs.p_user_buf = (CHAR *)bs;
			sl.user_bs.user_buf_size = len;
			r = hd_audiodec_send_list(&sl, 1, 500);
			if (r < 0 || sl.retval < 0) {
				LOG("send_list %u: %d (%d)", n, r, sl.retval);
				failures++;
				if (n == 0)
					break;
			}
		} else {
			struct ublk b;
			HD_AUDIO_BS abs;

			if (ublk_get(&b, len) < 0)
				return -1;
			memcpy(b.va, bs, len);
			memset(&abs, 0, sizeof(abs));
			abs.sign = MAKEFOURCC('A', 'S', 'T', 'M');
			abs.acodec_format = opt.codec;
			abs.size = len;
			abs.ddr_id = DDR_ID0;
			abs.phy_addr = b.pa;
			abs.blk = b.blk;
			r = hd_audiodec_push_in_buf(dp, &abs, NULL, 500);
			ublk_put(&b);
			if (r != HD_OK) {
				LOG("push_in_buf %u: %d", n, r);
				failures++;
				if (n == 0)
					break;
			}
		}
		n++;
	}
	LOG("sent %u bitstreams in %llu ms", n, now_ms() - t0);
	usleep(500000);
	r = hd_audiodec_stop(dp);
	LOG("audiodec stop: %d", r);
	r = hd_audioout_stop(op);
	LOG("audioout stop: %d", r);
	hd_audiodec_unbind(HD_AUDIODEC_OUT(0, 0));
	hd_audiodec_close(dp);
	hd_audioout_close(op);
	return 0;
}

/* ---- info: every get and set, results printed ---- */

static void dump_words(const char *what, int r, const void *p, size_t n)
{
	const UINT32 *w = p;
	size_t i;

	printf("info %s: %d:", what, r);
	for (i = 0; i < n / 4 && i < 48; i++)
		printf(" %x", w[i]);
	printf("\n");
}

#define GET(unit, path, id, T) do { T v_; HD_RESULT r_; memset(&v_, 0xa5, sizeof(v_)); \
	r_ = hd_##unit##_get(path, id, &v_); dump_words(#unit " get " #id, r_, &v_, sizeof(v_)); } while (0)
#define SET(unit, path, id, T, ...) do { T v_ = __VA_ARGS__; HD_RESULT r_; \
	r_ = hd_##unit##_set(path, id, &v_); printf("info %s set %s %s: %d\n", #unit, #id, #__VA_ARGS__, r_); } while (0)

static int run_info(void)
{
	HD_PATH_ID cc, cp, oc, op, ep, dp;
	HD_RESULT r;

	r = hd_audiocap_open(0, HD_AUDIOCAP_CTRL(opt.cap_dev), &cc);
	printf("info audiocap open ctrl: %d %#x\n", r, (unsigned int)cc);
	GET(audiocap, cc, HD_AUDIOCAP_PARAM_DEVCOUNT, HD_DEVCOUNT);
	GET(audiocap, cc, HD_AUDIOCAP_PARAM_SYSCAPS, HD_AUDIOCAP_SYSCAPS);
	GET(audiocap, cc, HD_AUDIOCAP_PARAM_SYSINFO, HD_AUDIOCAP_SYSINFO);
	GET(audiocap, cc, HD_AUDIOCAP_PARAM_DEV_CONFIG, HD_AUDIOCAP_DEV_CONFIG);
	GET(audiocap, cc, HD_AUDIOCAP_PARAM_DRV_CONFIG, HD_AUDIOCAP_DRV_CONFIG);
	GET(audiocap, cc, HD_AUDIOCAP_PARAM_VOLUME, HD_AUDIOCAP_VOLUME);
	r = hd_audiocap_open(HD_AUDIOCAP_IN(opt.cap_dev, 0), HD_AUDIOCAP_OUT(opt.cap_dev, 0), &cp);
	printf("info audiocap open: %d %#x\n", r, (unsigned int)cp);
	GET(audiocap, cp, HD_AUDIOCAP_PARAM_IN, HD_AUDIOCAP_IN);
	GET(audiocap, cp, HD_AUDIOCAP_PARAM_OUT, HD_AUDIOCAP_OUT);
	GET(audiocap, cp, HD_AUDIOCAP_PARAM_OUT_AEC, HD_AUDIOCAP_AEC);
	GET(audiocap, cp, HD_AUDIOCAP_PARAM_OUT_ANR, HD_AUDIOCAP_ANR);
	GET(audiocap, cp, HD_AUDIOCAP_PARAM_BUFINFO, HD_AUDIOCAP_BUFINFO);
	GET(audiocap, cp, HD_AUDIOCAP_PARAM_SYSINFO, HD_AUDIOCAP_SYSINFO);
	SET(audiocap, cp, HD_AUDIOCAP_PARAM_IN, HD_AUDIOCAP_IN, { 16000, 16, 1, 320 });
	GET(audiocap, cp, HD_AUDIOCAP_PARAM_IN, HD_AUDIOCAP_IN);
	SET(audiocap, cp, HD_AUDIOCAP_PARAM_IN, HD_AUDIOCAP_IN, { 0, 16, 1, 320 });
	SET(audiocap, cp, HD_AUDIOCAP_PARAM_IN, HD_AUDIOCAP_IN, { 8000, 16, 3, 320 });
	SET(audiocap, cp, HD_AUDIOCAP_PARAM_IN, HD_AUDIOCAP_IN, { 8000, 16, 1, 320 });
	SET(audiocap, cp, HD_AUDIOCAP_PARAM_OUT, HD_AUDIOCAP_OUT, { 16000 });
	GET(audiocap, cp, HD_AUDIOCAP_PARAM_OUT, HD_AUDIOCAP_OUT);
	SET(audiocap, cp, HD_AUDIOCAP_PARAM_OUT, HD_AUDIOCAP_OUT, { 8000 });
	SET(audiocap, cp, HD_AUDIOCAP_PARAM_OUT_AEC, HD_AUDIOCAP_AEC, { 1, 0, 0, 0, 0, 0, 0, 0, 0 });
	SET(audiocap, cp, HD_AUDIOCAP_PARAM_OUT_AEC, HD_AUDIOCAP_AEC, { 0, 0, 0, 0, 0, 0, 0, 0, 0 });
	SET(audiocap, cp, HD_AUDIOCAP_PARAM_OUT_ANR, HD_AUDIOCAP_ANR, { 1, 0, 0, 0 });
	SET(audiocap, cp, HD_AUDIOCAP_PARAM_OUT_ANR, HD_AUDIOCAP_ANR, { 0, 0, 0, 0 });
	SET(audiocap, cp, HD_AUDIOCAP_PARAM_VOLUME, HD_AUDIOCAP_VOLUME, { 50 });
	SET(audiocap, cc, HD_AUDIOCAP_PARAM_VOLUME, HD_AUDIOCAP_VOLUME, { 50 });
	GET(audiocap, cc, HD_AUDIOCAP_PARAM_VOLUME, HD_AUDIOCAP_VOLUME);
	r = hd_audiocap_set(cp, HD_AUDIOCAP_PARAM_CLEAR_BUF, NULL);
	printf("info audiocap set CLEAR_BUF: %d\n", r);
	{
		HD_AUDIO_FRAME f;

		memset(&f, 0, sizeof(f));
		r = hd_audiocap_pull_out_buf(cp, &f, 0);
		printf("info audiocap pull_out_buf (not started): %d\n", r);
	}

	r = hd_audioout_open(0, HD_AUDIOOUT_CTRL(opt.out_dev), &oc);
	printf("info audioout open ctrl: %d %#x\n", r, (unsigned int)oc);
	GET(audioout, oc, HD_AUDIOOUT_PARAM_DEVCOUNT, HD_DEVCOUNT);
	GET(audioout, oc, HD_AUDIOOUT_PARAM_SYSCAPS, HD_AUDIOOUT_SYSCAPS);
	GET(audioout, oc, HD_AUDIOOUT_PARAM_SYSINFO, HD_AUDIOOUT_SYSINFO);
	GET(audioout, oc, HD_AUDIOOUT_PARAM_DEV_CONFIG, HD_AUDIOOUT_DEV_CONFIG);
	GET(audioout, oc, HD_AUDIOOUT_PARAM_DRV_CONFIG, HD_AUDIOOUT_DRV_CONFIG);
	GET(audioout, oc, HD_AUDIOOUT_PARAM_VOLUME, HD_AUDIOOUT_VOLUME);
	r = hd_audioout_open(HD_AUDIOOUT_IN(opt.out_dev, 0), HD_AUDIOOUT_OUT(opt.out_dev, 0), &op);
	printf("info audioout open: %d %#x\n", r, (unsigned int)op);
	GET(audioout, op, HD_AUDIOOUT_PARAM_OUT, HD_AUDIOOUT_OUT);
	GET(audioout, op, HD_AUDIOOUT_PARAM_IN, HD_AUDIOOUT_IN);
	GET(audioout, op, HD_AUDIOOUT_PARAM_VOLUME, HD_AUDIOOUT_VOLUME);
	GET(audioout, op, HD_AUDIOOUT_PARAM_SYSINFO, HD_AUDIOOUT_SYSINFO);
	SET(audioout, op, HD_AUDIOOUT_PARAM_OUT, HD_AUDIOOUT_OUT, { 16000, 16, 2 });
	GET(audioout, op, HD_AUDIOOUT_PARAM_OUT, HD_AUDIOOUT_OUT);
	SET(audioout, op, HD_AUDIOOUT_PARAM_OUT, HD_AUDIOOUT_OUT, { 0, 16, 1 });
	SET(audioout, op, HD_AUDIOOUT_PARAM_OUT, HD_AUDIOOUT_OUT, { 8000, 16, 3 });
	SET(audioout, op, HD_AUDIOOUT_PARAM_IN, HD_AUDIOOUT_IN, { 16000 });
	GET(audioout, op, HD_AUDIOOUT_PARAM_IN, HD_AUDIOOUT_IN);
	SET(audioout, op, HD_AUDIOOUT_PARAM_VOLUME, HD_AUDIOOUT_VOLUME, { 70 });
	GET(audioout, op, HD_AUDIOOUT_PARAM_VOLUME, HD_AUDIOOUT_VOLUME);
	SET(audioout, op, HD_AUDIOOUT_PARAM_VOLUME, HD_AUDIOOUT_VOLUME, { 101 });
	SET(audioout, oc, HD_AUDIOOUT_PARAM_VOLUME, HD_AUDIOOUT_VOLUME, { 60 });
	GET(audioout, oc, HD_AUDIOOUT_PARAM_VOLUME, HD_AUDIOOUT_VOLUME);
	GET(audioout, op, HD_AUDIOOUT_PARAM_SYSINFO, HD_AUDIOOUT_SYSINFO);
	SET(audioout, oc, HD_AUDIOOUT_PARAM_DEV_CONFIG, HD_AUDIOOUT_DEV_CONFIG, { { 48000, 16, 2 }, 1024, 10, { 48000 } });
	GET(audioout, oc, HD_AUDIOOUT_PARAM_DEV_CONFIG, HD_AUDIOOUT_DEV_CONFIG);
	r = hd_audioout_set(op, HD_AUDIOOUT_PARAM_CLEAR_BUF, NULL);
	printf("info audioout set CLEAR_BUF: %d\n", r);

	r = hd_audioenc_open(HD_AUDIOENC_IN(0, 0), HD_AUDIOENC_OUT(0, 0), &ep);
	printf("info audioenc open: %d %#x\n", r, (unsigned int)ep);
	GET(audioenc, HD_AUDIOENC_CTRL(0), HD_AUDIOENC_PARAM_DEVCOUNT, HD_DEVCOUNT);
	GET(audioenc, HD_AUDIOENC_CTRL(0), HD_AUDIOENC_PARAM_SYSCAPS, HD_AUDIOENC_SYSCAPS);
	GET(audioenc, ep, HD_AUDIOENC_PARAM_PATH_CONFIG, HD_AUDIOENC_PATH_CONFIG);
	GET(audioenc, ep, HD_AUDIOENC_PARAM_IN, HD_AUDIOENC_IN);
	GET(audioenc, ep, HD_AUDIOENC_PARAM_OUT, HD_AUDIOENC_OUT);
	GET(audioenc, ep, HD_AUDIOENC_PARAM_BUFINFO, HD_AUDIOENC_BUFINFO);
	GET(audioenc, ep, HD_AUDIOENC_PARAM_PATH_CONFIG2, HD_AUDIOENC_PATH_CONFIG2);
	SET(audioenc, ep, HD_AUDIOENC_PARAM_PATH_CONFIG, HD_AUDIOENC_PATH_CONFIG, { { 2, 16000, 16, 2 } });
	GET(audioenc, ep, HD_AUDIOENC_PARAM_PATH_CONFIG, HD_AUDIOENC_PATH_CONFIG);
	SET(audioenc, ep, HD_AUDIOENC_PARAM_PATH_CONFIG2, HD_AUDIOENC_PATH_CONFIG2, { { 2, 16000, 16, 2, 500 } });
	GET(audioenc, ep, HD_AUDIOENC_PARAM_PATH_CONFIG2, HD_AUDIOENC_PATH_CONFIG2);
	SET(audioenc, ep, HD_AUDIOENC_PARAM_IN, HD_AUDIOENC_IN, { 16000, 16, 2 });
	GET(audioenc, ep, HD_AUDIOENC_PARAM_IN, HD_AUDIOENC_IN);
	SET(audioenc, ep, HD_AUDIOENC_PARAM_OUT, HD_AUDIOENC_OUT, { 5, 0 });
	GET(audioenc, ep, HD_AUDIOENC_PARAM_OUT, HD_AUDIOENC_OUT);
	SET(audioenc, ep, HD_AUDIOENC_PARAM_OUT, HD_AUDIOENC_OUT, { 6, 0 });
	SET(audioenc, ep, HD_AUDIOENC_PARAM_OUT, HD_AUDIOENC_OUT, { 2, 1 });
	{
		HD_AUDIO_FRAME f;
		HD_AUDIO_BS bs;

		memset(&f, 0, sizeof(f));
		memset(&bs, 0, sizeof(bs));
		r = hd_audioenc_push_in_buf(ep, &f, &bs, 0);
		printf("info audioenc push_in_buf: %d\n", r);
		r = hd_audioenc_pull_out_buf(ep, &bs, 0);
		printf("info audioenc pull_out_buf (not started): %d\n", r);
	}

	r = hd_audiodec_open(HD_AUDIODEC_IN(0, 0), HD_AUDIODEC_OUT(0, 0), &dp);
	printf("info audiodec open: %d %#x\n", r, (unsigned int)dp);
	GET(audiodec, HD_AUDIODEC_CTRL(0), HD_AUDIODEC_PARAM_DEVCOUNT, HD_DEVCOUNT);
	GET(audiodec, HD_AUDIODEC_CTRL(0), HD_AUDIODEC_PARAM_SYSCAPS, HD_AUDIODEC_SYSCAPS);
	GET(audiodec, dp, HD_AUDIODEC_PARAM_PATH_CONFIG, HD_AUDIODEC_PATH_CONFIG);
	GET(audiodec, dp, HD_AUDIODEC_PARAM_IN, HD_AUDIODEC_IN);
	GET(audiodec, dp, HD_AUDIODEC_PARAM_BUFINFO, HD_AUDIODEC_BUFINFO);
	SET(audiodec, dp, HD_AUDIODEC_PARAM_IN, HD_AUDIODEC_IN, { 5, 8000, 16, 1 });
	GET(audiodec, dp, HD_AUDIODEC_PARAM_IN, HD_AUDIODEC_IN);
	SET(audiodec, dp, HD_AUDIODEC_PARAM_IN, HD_AUDIODEC_IN, { 6, 8000, 16, 1 });
	SET(audiodec, dp, HD_AUDIODEC_PARAM_IN, HD_AUDIODEC_IN, { 1, 0, 16, 1 });
	SET(audiodec, dp, HD_AUDIODEC_PARAM_IN, HD_AUDIODEC_IN, { 1, 8000, 0, 1 });
	SET(audiodec, dp, HD_AUDIODEC_PARAM_IN, HD_AUDIODEC_IN, { 1, 8000, 16, 3 });
	{
		HD_AUDIO_FRAME f;
		HD_AUDIO_BS bs;

		memset(&f, 0, sizeof(f));
		memset(&bs, 0, sizeof(bs));
		r = hd_audiodec_pull_out_buf(dp, &f, 0);
		printf("info audiodec pull_out_buf: %d\n", r);
		r = hd_audiodec_push_in_buf(dp, &bs, &f, 0);
		printf("info audiodec push_in_buf (not started): %d\n", r);
	}
	printf("info closes: %d %d %d %d %d %d\n", hd_audiocap_close(cp), hd_audiocap_close(cc),
	       hd_audioout_close(op), hd_audioout_close(oc), hd_audioenc_close(ep), hd_audiodec_close(dp));
	return 0;
}

static HD_AUDIO_CODEC parse_codec(const char *s)
{
	if (!strcmp(s, "aac"))
		return HD_AUDIO_CODEC_AAC;
	if (!strcmp(s, "adpcm"))
		return HD_AUDIO_CODEC_ADPCM;
	if (!strcmp(s, "ulaw"))
		return HD_AUDIO_CODEC_ULAW;
	if (!strcmp(s, "alaw"))
		return HD_AUDIO_CODEC_ALAW;
	return HD_AUDIO_CODEC_PCM;
}

static void usage(void)
{
	printf("usage: hdal-audio [-i] [-D] [-m out|cap|live|rec|play|info|none] [-d DEV] [-c DEV] [-n N]\n"
	       "       [-r RATE] [-k 1|2] [-R RATE] [-K 1|2] [-s SAMPLES] [-f HZ] [-v VOL] [-O] [-I RATE]\n"
	       "       [-e pcm|aac|adpcm|ulaw|alaw] [-L] [-N COUNT] [-t SECS] [-B NAME]\n");
}

int main(int argc, char **argv)
{
	HD_RESULT r;
	int c, ret = 0;

	setvbuf(stdout, NULL, _IOLBF, 0);
	while ((c = getopt(argc, argv, "iDm:d:c:n:r:k:R:K:s:f:v:OI:e:LN:t:B:A:P:MhF:T")) != -1) {
		switch (c) {
		case 'i': opt.init = 1; break;
		case 'D': opt.drv = 1; break;
		case 'm':
			opt.mode = !strcmp(optarg, "out") ? M_OUT : !strcmp(optarg, "cap") ? M_CAP :
				   !strcmp(optarg, "live") ? M_LIVE : !strcmp(optarg, "rec") ? M_REC :
				   !strcmp(optarg, "play") ? M_PLAY : !strcmp(optarg, "info") ? M_INFO : M_NONE;
			break;
		case 'd': opt.out_dev = atoi(optarg); break;
		case 'c': opt.cap_dev = atoi(optarg); break;
		case 'n': opt.nch = atoi(optarg); if (opt.nch < 1 || opt.nch > MAX_CH) opt.nch = 1; break;
		case 'r': opt.rate = atoi(optarg); break;
		case 'k': opt.ch = atoi(optarg) == 2 ? 2 : 1; break;
		case 'R': opt.cap_rate = atoi(optarg); break;
		case 'K': opt.cap_ch = atoi(optarg) == 2 ? 2 : 1; break;
		case 's': opt.samples = atoi(optarg); break;
		case 'f': opt.tone = atoi(optarg); break;
		case 'v': opt.volume = atoi(optarg); break;
		case 'O': opt.set_out = 1; break;
		case 'I': opt.in_rate = atoi(optarg); break;
		case 'e': opt.codec = parse_codec(optarg); break;
		case 'L': opt.poll = 1; break;
		case 'N': opt.count = atoi(optarg); break;
		case 't': opt.secs = atoi(optarg); break;
		case 'B': opt.bs_name = optarg; break;
		case 'F': opt.file = optarg; break;
		case 'T': opt.raw_aac = 1; break;
		case 'A': opt.ahead = atoi(optarg); break;
		case 'M': opt.no_pool_map = 1; break;
		case 'P': opt.slots = atoi(optarg) > 0 ? atoi(optarg) : 1; break;
		default: usage(); return 2;
		}
	}
	signal(SIGINT, on_signal);
	signal(SIGTERM, on_signal);

	r = hd_common_init(0);
	if (r != HD_OK)
		FAIL("hd_common_init", r);
	if (opt.init && init_pools() < 0)
		return 1;
	if ((r = hd_audiocap_init()) != HD_OK)
		LOG("hd_audiocap_init: %d", r);
	if ((r = hd_audioout_init()) != HD_OK)
		LOG("hd_audioout_init: %d", r);
	if ((r = hd_audioenc_init()) != HD_OK)
		LOG("hd_audioenc_init: %d", r);
	if ((r = hd_audiodec_init()) != HD_OK)
		LOG("hd_audiodec_init: %d", r);
	if (opt.drv)
		drv_config();
	switch (opt.mode) {
	case M_OUT: ret = run_out(); break;
	case M_CAP: ret = run_cap(); break;
	case M_LIVE: ret = run_live(); break;
	case M_REC: ret = run_rec(); break;
	case M_PLAY: ret = run_play(); break;
	case M_INFO: ret = run_info(); break;
	default: break;
	}
	LOG("uninit: %d %d %d %d", hd_audiocap_uninit(), hd_audioout_uninit(), hd_audioenc_uninit(),
	    hd_audiodec_uninit());
	if (opt.init)
		hd_common_mem_uninit();
	hd_common_uninit();
	printf("=== hdal-audio %s: %u failure(s)\n", ret < 0 || failures ? "FAIL" : "PASS", failures);
	return ret < 0 || failures ? 1 : 0;
}
