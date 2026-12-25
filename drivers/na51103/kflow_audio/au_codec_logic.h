/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_kflow_audio: the codecs of the HDAL audio flow (ours: the vendor's
 * NA51103 kflow_audio has none and records PCM whatever the graph says;
 * NA51068's runs codec modules in the kernel, the split followed here).
 * Hardware-independent: builds in the kernel (au_codec.c) and on the host
 * (tests/kflow_audio_codec_test.c), over drivers/common/audcodec.
 *
 * Codec types are the HDAL graph's (vpd_au_grab_entity_t enc_type,
 * vpd_au_render_entity_t encode_type; the NA51068 SDK's audio codec
 * numbers): 1 PCM, 2 AAC, 3 ADPCM, 4 G.711 A-law, 5 G.711 mu-law. A record
 * job names each channel's type in ID_AU_TYPE_BUFLEN (pch = the audioenc
 * output; value: type [3:0], record channel [15:4], buffer length
 * [31:16]); a playback job its type in ID_AU_DEC_TYPE ([3:0]) and its
 * bitstream's length in ID_BITSTREAM_SIZE (the datain's, upstream).
 *
 * Recording: a channel's 16-bit PCM is encoded in place in the job's
 * buffer; G.711 one byte a sample; AAC-LC as ADTS frames of 1024 samples
 * (the default bit rate of audcodec: 64 kbit/s per channel at most),
 * samples carried over to the next job when a job's are not a whole
 * frame, and frames that do not fit (yet) carried too. Playback: G.711 and
 * AAC (ADTS, or one raw access unit of the stream's IN) are decoded to the
 * device's channels. ADPCM: left as PCM / played as it is (not done).
 */
#ifndef _KFLOW_AUDIO_CODEC_LOGIC_H_
#define _KFLOW_AUDIO_CODEC_LOGIC_H_

#include <kflow_common/em.h>
#include "../../common/audcodec/audcodec.h"

#define AU_CT_PCM	1
#define AU_CT_AAC	2
#define AU_CT_ADPCM	3
#define AU_CT_ALAW	4
#define AU_CT_ULAW	5

#define AU_PROP_TYPE_BUFLEN	0xc0e	/* in of a record job: type, channel, length */
#define AU_PROP_DEC_TYPE	0xc0f	/* in of a playback job */

static inline int au_ct_coded(unsigned int t)
{
	return t == AU_CT_AAC || t == AU_CT_ALAW || t == AU_CT_ULAW;
}

/* the codec type of record channel ch in a job's input properties (PCM if not named) */
static inline unsigned int au_rx_ch_type(const struct video_property_t *p, unsigned int max,
					 unsigned int ch)
{
	unsigned int i;

	for (i = 0; p && i < max && p[i].id; i++)
		if (p[i].id == AU_PROP_TYPE_BUFLEN && ((p[i].value >> 4) & 0xfff) == ch)
			return p[i].value & 0xf;
	return AU_CT_PCM;
}

/* does a record job want any channel coded */
static inline int au_rx_job_coded(const struct video_property_t *p, unsigned int max)
{
	unsigned int i;

	for (i = 0; p && i < max && p[i].id; i++)
		if (p[i].id == AU_PROP_TYPE_BUFLEN && au_ct_coded(p[i].value & 0xf))
			return 1;
	return 0;
}

/* ---- recording ---- */

#define AU_ENC_ACC	(2 * AC_AAC_FRAME_LEN * AC_AAC_MAX_CH)	/* samples */
#define AU_ENC_PEND	(8 * AC_AACENC_MAX_FRAME(AC_AAC_MAX_CH))	/* bytes */

struct au_enc_state {
	unsigned int type, rate, nch;	/* nch: interleaved channels of the plane */
	unsigned int gen;		/* the recording it codes (au_codec.c) */
	struct ac_aacenc aac;
	s16 acc[AU_ENC_ACC];		/* AAC: samples not encoded yet */
	unsigned int acc_n;
	u8 pend[AU_ENC_PEND];		/* AAC: frames not handed out yet */
	unsigned int pend_n;
};

/* a new recording: nothing of the last one (samples, frames, AAC history) is kept */
static inline void au_enc_reset(struct au_enc_state *s)
{
	s->type = 0;
	s->acc_n = s->pend_n = 0;
}

/* (re)start s for type at rate; 0, or <0 for a rate AAC does not have */
static inline int au_enc_setup(struct au_enc_state *s, unsigned int type, unsigned int rate,
			       unsigned int nch)
{
	if (s->type == type && s->rate == rate && s->nch == nch)
		return 0;
	s->type = type;
	s->rate = rate;
	s->nch = nch;
	s->acc_n = s->pend_n = 0;
	if (type == AU_CT_AAC && ac_aacenc_init(&s->aac, rate, nch, 0) < 0) {
		s->type = 0;
		return -1;
	}
	return 0;
}

/*
 * Encodes the 16-bit PCM bytes at p (bytes long) in place; returns the
 * bytes of bitstream now at p (at most bytes).
 */
static inline unsigned int au_enc_plane(struct au_enc_state *s, u8 *p, unsigned int bytes)
{
	unsigned int n = bytes / 2, r = 0, w = 0, k, frame = AC_AAC_FRAME_LEN * s->nch;
	int len;

	if (s->type == AU_CT_ALAW || s->type == AU_CT_ULAW) {
		/* byte i comes from sample i (bytes 2i, 2i+1): in place going up */
		for (k = 0; k < n; k++) {
			s16 v;

			memcpy(&v, p + 2 * k, 2);
			ac_g711_encode(s->type == AU_CT_ALAW, &v, 1, p + k);
		}
		return n;
	}
	if (s->type != AU_CT_AAC)
		return bytes;
	for (;;) {
		unsigned int r0 = r, a0 = s->acc_n, p0 = s->pend_n, w0 = w;

		/* samples in, while there is room; frames out to pend */
		while (r < n && s->acc_n < AU_ENC_ACC) {
			k = n - r < AU_ENC_ACC - s->acc_n ? n - r : AU_ENC_ACC - s->acc_n;
			memcpy(&s->acc[s->acc_n], p + 2 * r, 2 * k);
			s->acc_n += k;
			r += k;
		}
		while (s->acc_n >= frame &&
		       AU_ENC_PEND - s->pend_n >= AC_AACENC_MAX_FRAME(s->nch)) {
			len = ac_aacenc_frame(&s->aac, s->acc, s->pend + s->pend_n,
					      AU_ENC_PEND - s->pend_n);
			if (len < 0)
				break;
			s->pend_n += len;
			s->acc_n -= frame;
			memmove(s->acc, s->acc + frame, 2 * s->acc_n);
		}
		/* whole frames out to p, never past what has been read */
		k = 0;
		while (k + 7 <= s->pend_n) {
			unsigned int fl = ((s->pend[k + 3] & 3) << 11) | (s->pend[k + 4] << 3) |
					  (s->pend[k + 5] >> 5);

			if (fl < 7 || k + fl > s->pend_n || w + fl > 2 * r)
				break;
			memmove(p + w, s->pend + k, fl);
			w += fl;
			k += fl;
		}
		s->pend_n -= k;
		memmove(s->pend, s->pend + k, s->pend_n);
		if (r == r0 && s->acc_n == a0 && s->pend_n == p0 && w == w0)
			break;	/* nothing moved: done (input left over is dropped) */
	}
	return w;
}

/* ---- playback ---- */

struct au_dec_state {
	unsigned int rate, nch;		/* raw AAC access units: the stream's */
	struct ac_aacdec aac;
	s16 pcm[AC_AAC_FRAME_LEN * AC_AAC_MAX_CH];
	int ready;
};

/* bytes of PCM (out_ch channels) a bitstream decodes to, at most */
static inline unsigned int au_dec_bound(unsigned int type, const u8 *in, unsigned int len,
					unsigned int out_ch)
{
	unsigned int frames = 0, k = 0;

	if (type == AU_CT_ALAW || type == AU_CT_ULAW)
		return 2 * len * out_ch;
	if (type != AU_CT_AAC)
		return 0;
	while (k + 7 <= len) {
		unsigned int fl;

		if (in[k] != 0xff || (in[k + 1] & 0xf6) != 0xf0) {
			k++;
			continue;
		}
		fl = ((in[k + 3] & 3) << 11) | (in[k + 4] << 3) | (in[k + 5] >> 5);
		frames++;
		k += fl > 7 ? fl : 1;
	}
	if (!frames)
		frames = 1;	/* one raw access unit */
	return frames * AC_AAC_FRAME_LEN * 2 * out_ch;
}

/*
 * Decodes in (len bytes) to 16-bit PCM of out_ch (1 or 2) channels at out
 * (cap bytes, e.g. au_dec_bound()'s); returns the bytes written. A mono
 * stream to two channels is doubled, a stereo one to one averaged. What
 * does not fit in cap is dropped (several raw access units in one job, or
 * frames the bound's ADTS scan did not count).
 */
static inline unsigned int au_dec_run(struct au_dec_state *s, unsigned int type, const u8 *in,
				      unsigned int len, s16 *out, unsigned int out_ch,
				      unsigned int cap)
{
	unsigned int used, k = 0, w = 0, i, ch, room = cap / 2;
	int n;

	if (type == AU_CT_ALAW || type == AU_CT_ULAW) {
		for (i = 0; i < len && w + out_ch <= room; i++) {
			s16 v;

			ac_g711_decode(type == AU_CT_ALAW, in + i, 1, &v);
			out[w++] = v;
			if (out_ch == 2)
				out[w++] = v;
		}
		return 2 * w;
	}
	if (type != AU_CT_AAC)
		return 0;
	if (!s->ready) {
		ac_aacdec_init(&s->aac, s->rate, s->nch);
		s->ready = 1;
	}
	while (k < len) {
		n = ac_aacdec_frame(&s->aac, in + k, len - k, &used, s->pcm);
		if (!used)
			break;
		k += used;
		if (n <= 0)
			continue;	/* more input needed, or a bad frame skipped */
		if ((unsigned int)n * out_ch > room - w)
			break;		/* no room for this frame */
		ch = ac_aacdec_channels(&s->aac);
		for (i = 0; i < (unsigned int)n; i++) {
			if (ch == out_ch) {
				out[w++] = s->pcm[ch * i];
				if (ch == 2)
					out[w++] = s->pcm[ch * i + 1];
			} else if (ch == 1) {
				out[w++] = s->pcm[i];
				out[w++] = s->pcm[i];
			} else {
				out[w++] = (s16)(((s32)s->pcm[2 * i] + s->pcm[2 * i + 1]) / 2);
			}
		}
	}
	return 2 * w;
}

#endif /* _KFLOW_AUDIO_CODEC_LOGIC_H_ */
