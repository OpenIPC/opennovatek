/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_kflow_audio: hardware-independent parts (em properties of audio
 * jobs, record job filling, playback volume). Builds in the kernel and on
 * the host (tests/kflow_audio_test.c).
 */
#ifndef _KFLOW_AUDIO_LOGIC_H_
#define _KFLOW_AUDIO_LOGIC_H_

#include <kflow_common/em.h>

#define AU_PROP_FRAME_SAMPLES	0xc02	/* in: samples a record job holds per channel */
#define AU_PROP_CH_BMP		0xc03	/* in: channels a record job wants */
#define AU_PROP_BUF_OFFSET	0xc05	/* out (pch 0): distance between channel planes */
#define AU_PROP_BUF_LENGTH	0xc06	/* out (pch = channel): bytes of that channel */
#define AU_PROP_BS_LENGTH	0x700	/* out of a playback job: bytes played */
#define AU_PROP_BS_OFFSET	0x701

#define AU_DEFAULT_FRAME_SAMPLES	0x400
#define AU_DEFAULT_VOLUME		50	/* plays unchanged */
#define AU_MAX_CH			32

static inline unsigned int au_prop_word(unsigned int id, unsigned int pch)
{
	return id << 8 | (pch & 0xff);
}

/* the value of property id in an em list ending at id 0; returns 1 if found */
static inline int au_prop_find(const struct video_property_t *p, unsigned int max,
			       unsigned int id, unsigned int *value)
{
	unsigned int i;

	for (i = 0; p && i < max && p[i].id; i++) {
		if (p[i].id == id) {
			*value = p[i].value;
			return 1;
		}
	}
	return 0;
}

static inline void au_prop_set(struct video_property_t *p, unsigned int id, unsigned int pch,
			       unsigned int value)
{
	p->id = id;
	p->pch = pch;
	p->value = value;
}

static inline int au_tx_out_props(struct video_property_t *p, unsigned int max,
				  unsigned int played)
{
	if (max < 3)
		return -1;
	au_prop_set(&p[0], AU_PROP_BS_LENGTH, 0, played);
	au_prop_set(&p[1], AU_PROP_BS_OFFSET, 0, 0);
	au_prop_set(&p[2], 0, 0, 0);
	return 2;
}

/*
 * A record job's layout. The vendor's: nch planes of stride = size / nch
 * bytes, channel k at k * stride (the TDM slots as the DMA writes them).
 * When the job names a buffer offset (0xc05) for its channels, as
 * open_usr_proc's au grab trigger does, those offsets are used instead.
 * Each filled channel gets len = frame_samples * frame_bytes bytes.
 */
struct au_rx_fill {
	unsigned char *va;	/* job buffer */
	unsigned int size;
	unsigned int nch;	/* channels in the layout */
	unsigned int mask;	/* channels filled (and reported) */
	unsigned int stride;	/* vendor layout: the plane distance */
	int explicit_off;	/* offsets came with the job */
	unsigned int off[AU_MAX_CH];
	unsigned int len;
	unsigned int filled;	/* bytes of each channel done */
};

/*
 * NA51103: the planes of a record job on a DAI recording `planes` slots:
 * one per slot up to the highest channel the job asks for (ch_bmp, 0: all),
 * as the vendor's: a job for channel 0 of a two-slot DAI is one plane, the
 * whole buffer (the stock NBD80N36RA-KL-V3 App's 160-sample jobs, 8 kHz,
 * channel 0 of DAI 0's two slots, come back 50 times a second from the
 * vendor's stack). Bits past the slots leave them all.
 */
static inline unsigned int au_rx_job_planes(unsigned int planes, unsigned int ch_bmp)
{
	unsigned int n = planes;

	while (ch_bmp && n > 1 && !(ch_bmp & (1u << (n - 1))) && !(ch_bmp >> n))
		n--;
	return n;
}

/*
 * in/max: the job's input properties; ch_bmp: channels wanted (0: all nch).
 * Returns 0, or -1 when the buffer cannot hold the job.
 */
static inline int au_rx_fill_init(struct au_rx_fill *f, void *va, unsigned int size,
				  unsigned int nch, unsigned int ch_bmp,
				  const struct video_property_t *in, unsigned int max,
				  unsigned int frame_samples, unsigned int frame_bytes)
{
	unsigned int ch, i;

	if (!va || !nch || !size || nch > AU_MAX_CH)
		return -1;
	memset(f, 0, sizeof(*f));
	f->va = va;
	f->size = size;
	f->nch = nch;
	f->mask = ch_bmp ? ch_bmp : (nch >= 32 ? ~0u : (1u << nch) - 1);
	f->len = frame_samples * frame_bytes;
	for (i = 0; in && i < max && in[i].id; i++) {
		if (in[i].id != AU_PROP_BUF_OFFSET || in[i].pch >= AU_MAX_CH)
			continue;
		f->off[in[i].pch] = in[i].value;
		f->explicit_off = 1;
	}
	if (!f->explicit_off) {
		f->mask &= nch >= 32 ? ~0u : (1u << nch) - 1;
		f->stride = (size / nch) & ~3u;
		for (ch = 0; ch < nch; ch++)
			f->off[ch] = ch * f->stride;
		if (!f->len || f->len > f->stride)
			f->len = f->stride;
	}
	if (!f->len || !f->mask)
		return -1;
	for (ch = 0; ch < AU_MAX_CH; ch++)
		if ((f->mask & (1u << ch)) && (f->off[ch] > size || f->len > size - f->off[ch]))
			return -1;
	return 0;
}

/*
 * Copy a recorded block (planes of blk bytes, planes channels, at src)
 * into the job from block offset *pos on; returns 1 when the job is full.
 * *pos moves past what was taken. Channels the block lacks get silence.
 */
static inline int au_rx_fill_from(struct au_rx_fill *f, const unsigned char *src,
				  unsigned int planes, unsigned int blk, unsigned int *pos)
{
	unsigned int n = blk - *pos, ch;

	if (n > f->len - f->filled)
		n = f->len - f->filled;
	for (ch = 0; ch < AU_MAX_CH; ch++) {
		unsigned char *dst;

		if (!(f->mask & (1u << ch)))
			continue;
		dst = f->va + f->off[ch] + f->filled;
		if (ch < planes)
			memcpy(dst, src + ch * blk + *pos, n);
		else
			memset(dst, 0, n);
	}
	f->filled += n;
	*pos += n;
	return f->filled >= f->len;
}

/*
 * The output properties of a finished record job, then the end marker.
 * The vendor's layout: the plane distance (0xc05, pch 0) and each
 * channel's length (0xc06); with offsets from the job: each channel's
 * offset and length. Returns the entries written (without the marker), or
 * -1 when they do not fit in max.
 */
static inline int au_rx_out_props(struct video_property_t *p, unsigned int max,
				  const struct au_rx_fill *f)
{
	unsigned int ch, n = 0;

	if (!f->explicit_off) {
		if (max < 2)
			return -1;
		au_prop_set(&p[n++], AU_PROP_BUF_OFFSET, 0, f->stride);
	}
	for (ch = 0; ch < AU_MAX_CH; ch++) {
		if (!(f->mask & (1u << ch)))
			continue;
		if (n + (f->explicit_off ? 2 : 1) >= max)
			return -1;
		if (f->explicit_off)
			au_prop_set(&p[n++], AU_PROP_BUF_OFFSET, ch, f->off[ch]);
		au_prop_set(&p[n++], AU_PROP_BUF_LENGTH, ch, f->len);
	}
	au_prop_set(&p[n], 0, 0, 0);
	return n;
}

/* volume 0..100 on 16-bit PCM, 50 unchanged, saturating */
static inline void au_volume_s16(short *s, unsigned int count, unsigned int volume)
{
	int gain = (int)(volume > 100 ? 100 : volume) * 256 / AU_DEFAULT_VOLUME;
	unsigned int i;

	if (gain == 256)
		return;
	for (i = 0; i < count; i++) {
		int v = (s[i] * gain) >> 8;

		s[i] = v > 32767 ? 32767 : v < -32768 ? -32768 : v;
	}
}

/* one channel (plane) of 16-bit mono to an interleaved stereo or mono out */
static inline void au_mono_to_out(short *dst, const short *src, unsigned int samples, int stereo)
{
	unsigned int i;

	for (i = 0; i < samples; i++) {
		if (stereo) {
			dst[2 * i] = src[i];
			dst[2 * i + 1] = src[i];
		} else {
			dst[i] = src[i];
		}
	}
}

/*
 * The HDMI audio port (DAI 4: playback device 4, and 9 its TX2) runs stereo
 * frames whatever the application plays: mono PCM is played with the same
 * sample left and right, so a TV's two speakers both sound (the DAI's mono
 * modes put a mono stream in one slot of the I2S frame, and the vendor's
 * driver refuses its dual mono mode for TX).
 */
static inline int au_tx_dev_hdmi(unsigned int dev)
{
	return dev == 4 || dev == 5 + 4;
}

/* the channels a playback device reports: an HDMI device the application's, else the wire's */
static inline unsigned int au_tx_report_ch(unsigned int dev, unsigned int wire_stereo,
					   unsigned int user_ch)
{
	if (au_tx_dev_hdmi(dev) && user_ch)
		return user_ch;
	return wire_stereo ? 2 : 1;
}

/* mono PCM (16- or 32-bit samples, bytes of it) as stereo frames, each sample left and right */
static inline void au_widen(void *dst, const void *src, unsigned int bytes, unsigned int width)
{
	unsigned int n = width == 32 ? 4 : 2, i, k;
	unsigned char *d = dst;
	const unsigned char *p = src;

	for (i = 0; i + n <= bytes; i += n)
		for (k = 0; k < n; k++)
			d[2 * i + k] = d[2 * i + n + k] = p[i + k];
}

/* the bytes of a sample frame the application plays: mono when it widens */
static inline unsigned int au_tx_in_frame_bytes(unsigned int width, unsigned int stereo,
						 int widen)
{
	return (width / 8) * (stereo && !widen ? 2 : 1);
}

/* every step-th sample of src, from the first: one channel of interleaved PCM */
static inline void au_ch_extract(short *dst, const short *src, unsigned int samples,
				 unsigned int step)
{
	unsigned int i;

	for (i = 0; i < samples; i++)
		dst[i] = src[i * step];
}

/*
 * Live sound's rate conversion of 16-bit mono, integer ratios only: up by
 * k with linear interpolation from the previous input sample to the
 * current one (so the output runs one input sample behind), down by k
 * averaging each k samples. A ratio of 1 copies.
 */
struct au_rs {
	unsigned int up, down;	/* one of them is 1 */
	int last;		/* up: the previous input sample */
};

/* 0, or -1 when the rates are not an integer ratio of each other */
static inline int au_rs_init(struct au_rs *r, unsigned int in_rate, unsigned int out_rate)
{
	r->up = r->down = 1;
	r->last = 0;
	if (!in_rate || !out_rate)
		return -1;
	if (out_rate >= in_rate) {
		if (out_rate % in_rate)
			return -1;
		r->up = out_rate / in_rate;
	} else {
		if (in_rate % out_rate)
			return -1;
		r->down = in_rate / out_rate;
	}
	return 0;
}

/* output samples for n input samples */
static inline unsigned int au_rs_out_len(const struct au_rs *r, unsigned int n)
{
	return n / r->down * r->up;
}

/* convert n samples (down: whole groups of down only); returns the output samples */
static inline unsigned int au_rs_run(struct au_rs *r, short *dst, const short *src,
				     unsigned int n)
{
	unsigned int i, k, o = 0;

	if (r->down > 1) {
		for (i = 0; i + r->down <= n; i += r->down) {
			int sum = 0;

			for (k = 0; k < r->down; k++)
				sum += src[i + k];
			dst[o++] = sum / (int)r->down;
		}
		return o;
	}
	for (i = 0; i < n; i++) {
		for (k = 1; k <= r->up; k++)
			dst[o++] = r->last + (src[i] - r->last) * (int)k / (int)r->up;
		r->last = src[i];
	}
	return o;
}

/* bytes of one sample frame (all channels of one plane) */
static inline unsigned int au_frame_bytes(unsigned int width, unsigned int stereo)
{
	return (width / 8) * (stereo ? 2 : 1);
}

/* ms of PCM in bytes at a rate and frame size */
static inline unsigned int au_bytes_to_ms(unsigned int bytes, unsigned int rate,
					  unsigned int frame_bytes)
{
	if (!rate || !frame_bytes)
		return 0;
	return bytes / frame_bytes * 1000 / rate;	/* 32-bit: up to 4M samples */
}

#endif /* _KFLOW_AUDIO_LOGIC_H_ */
