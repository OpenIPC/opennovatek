/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51068 audio codec registry (open_kflow_audio's gm_codec_register /
 * gm_codec_deregister, the vendor's names; the SDK's codec_if.h): an
 * encoder/decoder module (AAC, ADPCM, G.711) hands kflow_audio its
 * functions per codec type. No such module ships on the Xiongmai boards.
 */
#ifndef _AUDIOIO_AU68_CODEC_H_
#define _AUDIOIO_AU68_CODEC_H_

enum au68_codec_type {
	AU_TYPE_NONE = 0,
	AU_TYPE_PCM,
	AU_TYPE_AAC,
	AU_TYPE_ADPCM,
	AU_TYPE_ALAW,
	AU_TYPE_ULAW,
	AU_TYPE_MAX,
};

/* the SDK's codec_funs_t (20 bytes); the setting is its audio_codec_setting_t */
struct au68_codec_funs {
	int (*encode)(void *setting, unsigned int in_len, unsigned int *in,
		      unsigned int *out, unsigned int *out_len);
	int (*decode)(void *setting, unsigned int in_len, unsigned int *in,
		      unsigned int *out, unsigned int *out_len);
	int (*init)(unsigned int max_channel_in, unsigned int max_channel_out);
	int (*enc_destory)(unsigned int channel_index);
	int (*dec_destory)(unsigned int channel_index);
};

void gm_codec_register(int codec_type, struct au68_codec_funs *funs);
void gm_codec_deregister(int codec_type);
int au_audio_vg_init(void);
void au_audio_vg_exit(void);

#endif /* _AUDIOIO_AU68_CODEC_H_ */
