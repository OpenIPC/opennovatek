// SPDX-License-Identifier: GPL-2.0
/*
 * open_audcodec68: AAC-LC and G.711 for NA51068's HDAL audio flow, as the
 * vendor's design has them: a codec module that hands open_kflow_audio its
 * functions per codec type (gm_codec_register(): AAC 2, A-law 4, mu-law
 * 5) and is called with the flow's setting for every coded channel of a
 * job (au_codec68_logic.h). State per record channel / playback device,
 * allocated at first use, freed by enc_destory / dec_destory (the flow
 * calls them when a record or playback stops) and at unload.
 *
 *   insmod open_audcodec68.ko		# after open_kflow_audio
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/vmalloc.h>
#include "au_codec68_logic.h"

#define AC68_CH		32	/* record channels / playback devices */

static struct au_enc_state *enc[AC68_CH];
static struct au_dec_state *dec[AC68_CH];
static DEFINE_MUTEX(ac68_lock);

static void *state(void **slot, size_t size)
{
	void *s;

	mutex_lock(&ac68_lock);
	s = *slot;
	if (!s)
		s = *slot = vzalloc(size);
	mutex_unlock(&ac68_lock);
	return s;
}

static int encode(unsigned int type, void *setting, unsigned int in_len, unsigned int *in,
		  unsigned int *out, unsigned int *out_len)
{
	const struct au68_codec_setting *s = setting;
	struct au_enc_state *st;

	if (!s || s->ch >= AC68_CH || !in || !out || !out_len)
		return 1;
	st = state((void **)&enc[s->ch], sizeof(*st));
	if (!st)
		return 1;
	return ac68_encode(st, ac68_type(type, s, 0), s, in_len, in, out, out_len);
}

static int decode(unsigned int type, void *setting, unsigned int in_len, unsigned int *in,
		  unsigned int *out, unsigned int *out_len)
{
	const struct au68_codec_setting *s = setting;
	struct au_dec_state *st;

	if (!s || s->ch >= AC68_CH || !out || !out_len)
		return 1;
	st = state((void **)&dec[s->ch], sizeof(*st));
	if (!st)
		return 1;
	return ac68_decode(st, ac68_type(type, s, 1), s, in_len, in, out, out_len);
}

#define FUNS(name, type)								\
static int name##_enc(void *s, unsigned int n, unsigned int *in, unsigned int *out,	\
		      unsigned int *len)							\
{											\
	return encode(type, s, n, in, out, len);					\
}											\
static int name##_dec(void *s, unsigned int n, unsigned int *in, unsigned int *out,	\
		      unsigned int *len)							\
{											\
	return decode(type, s, n, in, out, len);					\
}
FUNS(aac, AU_CT_AAC)
FUNS(alaw, AU_CT_ALAW)
FUNS(ulaw, AU_CT_ULAW)

static int ac68_init(unsigned int max_in, unsigned int max_out)
{
	(void)max_in;
	(void)max_out;
	return 0;
}

/* a channel's coding ends: its carried samples and frames go */
static int enc_destroy(unsigned int ch)
{
	if (ch >= AC68_CH)
		return -1;
	mutex_lock(&ac68_lock);
	vfree(enc[ch]);
	enc[ch] = NULL;
	mutex_unlock(&ac68_lock);
	return 0;
}

static int dec_destroy(unsigned int ch)
{
	if (ch >= AC68_CH)
		return -1;
	mutex_lock(&ac68_lock);
	vfree(dec[ch]);
	dec[ch] = NULL;
	mutex_unlock(&ac68_lock);
	return 0;
}

static struct au68_codec_funs aac_funs = {
	.encode = aac_enc, .decode = aac_dec, .init = ac68_init,
	.enc_destory = enc_destroy, .dec_destory = dec_destroy,
};
static struct au68_codec_funs alaw_funs = {
	.encode = alaw_enc, .decode = alaw_dec, .init = ac68_init,
	.enc_destory = enc_destroy, .dec_destory = dec_destroy,
};
static struct au68_codec_funs ulaw_funs = {
	.encode = ulaw_enc, .decode = ulaw_dec, .init = ac68_init,
	.enc_destory = enc_destroy, .dec_destory = dec_destroy,
};

static int __init ac68_mod_init(void)
{
	gm_codec_register(AU_TYPE_AAC, &aac_funs);
	gm_codec_register(AU_TYPE_ALAW, &alaw_funs);
	gm_codec_register(AU_TYPE_ULAW, &ulaw_funs);
	pr_info("open_audcodec68: AAC-LC, G.711 A-law and mu-law registered\n");
	return 0;
}

static void __exit ac68_mod_exit(void)
{
	unsigned int i;

	gm_codec_deregister(AU_TYPE_AAC);
	gm_codec_deregister(AU_TYPE_ALAW);
	gm_codec_deregister(AU_TYPE_ULAW);
	for (i = 0; i < AC68_CH; i++) {
		enc_destroy(i);
		dec_destroy(i);
	}
}

module_init(ac68_mod_init);
module_exit(ac68_mod_exit);
MODULE_DESCRIPTION("NA51068 HDAL audio codecs: AAC-LC, G.711 (open)");
MODULE_LICENSE("GPL");
