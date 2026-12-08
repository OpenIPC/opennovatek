/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51068 audio codec registry (open_kflow_audio's gm_codec_register /
 * gm_codec_deregister, the vendor's names; the SDK's codec_if.h): an
 * encoder/decoder module (AAC, ADPCM, G.711) hands kflow_audio its
 * functions per codec type. No such module ships on the Xiongmai boards;
 * open_audcodec68 (drivers/na51068/audcodec68) registers AAC and G.711.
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

/*
 * The codec setting the flow hands encode() / decode() (the vendor's
 * kflow_audio 1.00.08 fills one static block for each direction; these
 * are the words it writes, by offset; the others it leaves zero):
 *   0x00 result (the flow's)          0x08 encode: codec type - 2
 *   0x14 the channel (record channel / playback device)
 *   AAC encode: 0x18 sample rate, 0x1c the job's sample size field,
 *     0x20 the channel's bit rate, 0x24 channels (1)
 *   ADPCM: 0x28 sample rate (encode) / 0x2c block size (256 default)
 *   G.711: 0x34 the law (encode: 1 A-law, 3 mu-law; decode: 2 A-law,
 *     4 mu-law), 0x38 1
 * Ours (open_kflow_audio and its codec modules): 0x0c the bytes the
 * output may take (the vendor's decode buffer is a fixed 32 KiB), 0x10
 * the playback device's sample rate for a raw AAC stream.
 * encode / decode return 0, or non-zero for an error; *out_len is the
 * output's bytes.
 */
struct au68_codec_setting {
	int result;			/* 0x00 */
	unsigned int rsvd04;
	unsigned int enc_type;		/* 0x08 codec type - 2 */
	unsigned int out_max;		/* 0x0c ours */
	unsigned int rate;		/* 0x10 ours */
	unsigned int ch;		/* 0x14 */
	unsigned int aac_rate;		/* 0x18 */
	unsigned int aac_sample_size;	/* 0x1c */
	unsigned int aac_bitrate;	/* 0x20 */
	unsigned int aac_channels;	/* 0x24 */
	unsigned int adpcm_rate;	/* 0x28 */
	unsigned int adpcm_block;	/* 0x2c */
	unsigned int rsvd30;
	unsigned int g711_law;		/* 0x34 */
	unsigned int g711_on;		/* 0x38 */
	unsigned int rsvd3c[5];
};

#define AU68_G711_ENC_ALAW	1
#define AU68_G711_ENC_ULAW	3
#define AU68_G711_DEC_ALAW	2
#define AU68_G711_DEC_ULAW	4

void gm_codec_register(int codec_type, struct au68_codec_funs *funs);
void gm_codec_deregister(int codec_type);
/*
 * open_kflow_audio: a copy of the registered functions of a codec type and
 * the module they are in, held until au68_codec_put(owner) (so that the
 * codec module cannot go while they run); false: none registered, or its
 * module is going
 */
struct module;
bool au68_codec_get(int codec_type, struct au68_codec_funs *f, struct module **owner);
void au68_codec_put(struct module *owner);
int au_audio_vg_init(void);
void au_audio_vg_exit(void);

#endif /* _AUDIOIO_AU68_CODEC_H_ */
