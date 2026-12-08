/* SPDX-License-Identifier: GPL-2.0 */
/* open_kflow_audio: the codecs of the audio flow (au_codec.c, au_codec_logic.h) */
#ifndef _KFLOW_AUDIO_CODEC_H_
#define _KFLOW_AUDIO_CODEC_H_

#include <kflow_common/em.h>

#define AU_CODEC_RX_DEVS	8	/* record devices (RX_DEVS) */
#define AU_CODEC_TX_DEVS	10	/* playback devices (TX_DEVS) */

int au_codec_init(void);
void au_codec_exit(void);
/* does a finished record job want a channel coded */
int au_codec_rx_coded(struct video_entity_job_t *job);
/* encode its channels and finish it from the codec work queue; -1: not queued */
/*
 * gen: the recording the job belongs to (au_rx's codec_gen, taken under
 * its lock when the job was filled); a new one starts the encoders afresh
 */
int au_codec_rx_finish(struct video_entity_job_t *job, unsigned int dev, unsigned int rate,
		       unsigned int nch, unsigned int gen);
/*
 * a playback job's coded stream (in, len) decoded to 16-bit PCM of out_ch
 * channels: a kmalloc'ed buffer (kfree) of *out_len bytes; NULL for a PCM
 * job, an ERR_PTR on failure
 */
void *au_codec_tx_decode(struct video_entity_job_t *job, unsigned int dev, const void *in,
			 unsigned int len, unsigned int out_ch, unsigned int rate,
			 unsigned int *out_len);

#endif /* _KFLOW_AUDIO_CODEC_H_ */
