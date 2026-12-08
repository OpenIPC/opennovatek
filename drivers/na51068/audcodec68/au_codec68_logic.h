/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_audcodec68: the codecs of NA51068's audio flow, as codec functions
 * for open_kflow_audio's registry (gm_codec_register(); struct
 * au68_codec_funs, struct au68_codec_setting in audioio/au68_codec.h).
 * Hardware-independent: the module (au_codec68.c) and the host test
 * (tests/audcodec68_test.c) build it. The coding itself is NA51103's
 * open_kflow_audio glue (../../na51103/kflow_audio/au_codec_logic.h) over
 * drivers/common/audcodec:
 *
 * - encode: a record channel's 16-bit PCM (in_len bytes) to G.711 (one
 *   byte a sample) or AAC-LC ADTS frames of 1024 samples (samples and
 *   frames carried over to the channel's next job); out may be in;
 * - decode: a playback job's G.711 or AAC (ADTS, or one raw access unit
 *   at the setting's rate) to 16-bit mono PCM, at most out_max bytes.
 *
 * The law of a G.711 call is the setting's (the vendor flow writes 1 / 3
 * when encoding, 2 / 4 when decoding A-law / mu-law); without one, the
 * registered type's.
 */
#ifndef _AU_CODEC68_LOGIC_H_
#define _AU_CODEC68_LOGIC_H_

#include <audioio/au68_codec.h>
#include "../../na51103/kflow_audio/au_codec_logic.h"

/* the codec a call codes by: AU_CT_* */
static inline unsigned int ac68_type(unsigned int registered, const struct au68_codec_setting *s, int dec)
{
	if (registered != AU_CT_ALAW && registered != AU_CT_ULAW)
		return registered;
	switch (s->g711_law) {
	case AU68_G711_ENC_ALAW:
	case AU68_G711_DEC_ALAW:
		return AU_CT_ALAW;
	case AU68_G711_ENC_ULAW:
	case AU68_G711_DEC_ULAW:
		return AU_CT_ULAW;
	}
	(void)dec;
	return registered;
}

/* 0, or 1 (the vendor flow's error) */
static inline int ac68_encode(struct au_enc_state *st, unsigned int type, const struct au68_codec_setting *s,
			      unsigned int in_len, const void *in, void *out, unsigned int *out_len)
{
	unsigned int rate = s->aac_rate ? s->aac_rate : 8000;

	*out_len = 0;
	if (!au_ct_coded(type) || (in_len & 1) || (s->out_max && s->out_max < in_len))
		return 1;
	if (au_enc_setup(st, type, rate, 1) < 0)
		return 1;
	if (out != in)
		memmove(out, in, in_len);
	*out_len = au_enc_plane(st, out, in_len);
	return 0;
}

static inline int ac68_decode(struct au_dec_state *st, unsigned int type, const struct au68_codec_setting *s,
			      unsigned int in_len, const void *in, void *out, unsigned int *out_len)
{
	unsigned int rate = s->rate ? s->rate : 8000;

	*out_len = 0;
	if (!au_ct_coded(type) || !in)
		return 1;
	if (s->out_max && au_dec_bound(type, in, in_len, 1) > s->out_max)
		return 1;
	if (st->rate != rate || st->nch != 1) {
		st->rate = rate;
		st->nch = 1;
		st->ready = 0;
	}
	/* the bytes out may take: the caller's out_max, else what the bound counts */
	*out_len = au_dec_run(st, type, in, in_len, out, 1,
			      s->out_max ? s->out_max : au_dec_bound(type, in, in_len, 1));
	return 0;
}

#endif /* _AU_CODEC68_LOGIC_H_ */
