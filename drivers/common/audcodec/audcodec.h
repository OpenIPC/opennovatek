/* SPDX-License-Identifier: GPL-2.0 */
/*
 * audcodec: integer-only audio codec core (G.711 A-law / mu-law, AAC-LC
 * encoder and decoder with ADTS) for kernel modules and host tests.
 *
 * No allocation: the caller provides the state (sizeof(struct ac_aacenc),
 * sizeof(struct ac_aacdec)); one state per stream, calls on one state are
 * not reentrant. Stack use per call stays well under 1 KiB.
 *
 * AAC encoder: each ac_aacenc_frame() takes 1024 samples per channel
 * (interleaved s16) and returns one ADTS frame (7-byte header,
 * protection_absent, buffer_fullness 0x7ff) of at most
 * AC_AACENC_MAX_FRAME(channels) bytes. A decoder's output lags the input by
 * AC_AAC_DELAY samples (the first decoded frame is silence): to get the last
 * input frame back, encode one more frame of silence at the end. -ENOSPC
 * when out_max is too small (the frame is not consumed: call again).
 *
 * AAC decoder: ac_aacdec_frame() writes AC_AAC_FRAME_LEN samples per channel
 * (interleaved s16, 1 or 2 channels, ac_aacdec_channels()) into pcm, which
 * must hold AC_AAC_FRAME_LEN * 2 samples. A frame starting with the ADTS
 * syncword is ADTS (and from then on only ADTS is accepted); otherwise, if
 * ac_aacdec_init() got a rate, in is one raw access unit and *used the bytes
 * up to its END element. Errors: -EBADMSG for a corrupt frame, -EOPNOTSUPP
 * for what the decoder refuses (profile other than LC, CCE, more than two
 * channels, several raw_data_blocks in one ADTS frame, Main prediction,
 * gain control); *used then skips the ADTS frame, the raw access unit, or
 * garbage up to the next 0xff byte. A frame that fails leaves the decoder's
 * signal state as it was (no output for it). The first frame after a change
 * of rate or channel count starts from silence.
 */
#ifndef _AUDCODEC_H_
#define _AUDCODEC_H_

#include "ac_types.h"

#define AC_AAC_FRAME_LEN	1024
#define AC_AAC_DELAY		1024
#define AC_AAC_MAX_CH		2
#define AC_AACENC_MAX_FRAME(ch)	(7 + 768 * (ch))

/* ---------------------------------------------------------------- G.711 */
/*
 * stateless; n samples; return bytes / samples written (n). Compression as
 * the ITU-T G.191 reference (G.711 decision levels), expansion as G.711.
 */
unsigned int ac_g711_encode(int alaw, const s16 *pcm, unsigned int n, u8 *out);
unsigned int ac_g711_decode(int alaw, const u8 *in, unsigned int n, s16 *pcm);

/* ---------------------------------------------------------- AAC encoder */
struct ac_aacenc {
	u32 rate;
	u32 bitrate;		/* bits/s, all channels */
	u8 channels;
	u8 sf_index;
	u8 num_swb;
	u8 bw_sfb;		/* bands below the cutoff */
	const u16 *swb;		/* scalefactor band offsets (long window) */
	u32 bits_acc;		/* exact frame budget: remainder of bitrate * 1024 / rate */
	s32 reservoir;		/* bits saved by earlier frames */
	s32 res_max;
	u8 last_gain;
	u8 max_sfb[AC_AAC_MAX_CH];
	u8 sect_cb[AC_AAC_MAX_CH][64];	/* codebook per band */
	u8 pulse_n[AC_AAC_MAX_CH];	/* pulse data: only in AC_ENC_TEST_PULSE builds */
	u8 pulse_start[AC_AAC_MAX_CH];
	u8 pulse_off[AC_AAC_MAX_CH][4];
	u8 pulse_amp[AC_AAC_MAX_CH][4];
	s16 prev[AC_AAC_MAX_CH][AC_AAC_FRAME_LEN];	/* previous input frame */
	u32 x34[AC_AAC_MAX_CH][AC_AAC_FRAME_LEN];	/* |X|^(3/4) Q8, bit 31: sign */
	s16 q[AC_AAC_MAX_CH][AC_AAC_FRAME_LEN];		/* quantized spectrum */
	s32 work[2][AC_AAC_FRAME_LEN];			/* MDCT */
	u16 band_bits[64][12];	/* sectioning: bits of band b in codebook c */
	u8 dp_from[64][12];
};

int ac_aacenc_init(struct ac_aacenc *e, unsigned int rate, unsigned int channels,
		   unsigned int bitrate);
int ac_aacenc_frame(struct ac_aacenc *e, const s16 *pcm, u8 *out, unsigned int out_max);

/* ---------------------------------------------------------- AAC decoder */
struct ac_aacdec_ch {
	s32 spec[AC_AAC_FRAME_LEN];	/* quantized, then dequantized spectrum (Q3) */
	s32 overlap[AC_AAC_FRAME_LEN];	/* second half of the last frame (Q8) */
	u8 window_sequence;
	u8 window_shape;
	u8 prev_shape;
	u8 max_sfb;
	u8 num_windows;
	u8 num_groups;
	u8 group_len[8];
	u8 band_type[128];		/* [group * 16 + sfb] */
	s16 sf[128];			/* scalefactor, IS position or noise energy */
	u8 tns_nfilt[8];
	u8 tns_res[8];
	u8 tns_len[8][3];
	u8 tns_order[8][3];
	u8 tns_dir[8][3];
	s8 tns_coef[8][3][12];
};

struct ac_aacdec {
	u32 cfg_rate;		/* raw access units: from ac_aacdec_init(), 0: ADTS only */
	u8 cfg_sf_index;
	u8 cfg_channels;
	u8 adts_seen;
	u8 sf_index;		/* of the last decoded frame */
	u8 channels;
	u8 cur_sf;		/* of the frame being decoded */
	u32 rate;
	u32 rng;		/* PNS noise */
	u8 ms_used[128];
	s32 tns_lpc[2][13];	/* TNS: the LPC and the step-up recursion */
	struct ac_aacdec_ch ch[AC_AAC_MAX_CH];
	s32 work[3 * AC_AAC_FRAME_LEN];	/* IMDCT: FFT buffer + windowed output */
};

int ac_aacdec_init(struct ac_aacdec *d, unsigned int rate, unsigned int channels);
int ac_aacdec_frame(struct ac_aacdec *d, const u8 *in, unsigned int len, unsigned int *used,
		    s16 *pcm);
unsigned int ac_aacdec_channels(const struct ac_aacdec *d);
unsigned int ac_aacdec_rate(const struct ac_aacdec *d);

#endif /* _AUDCODEC_H_ */
