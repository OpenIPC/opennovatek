/* SPDX-License-Identifier: GPL-2.0 */
/*
 * /dev/kflow_audioio (vendor kflow_audioio/kflow_audio.ko; open_kflow_audio.ko
 * here): the ioctl interface the HDAL library (statically linked into
 * Xiongmai's App) uses to configure the audio devices behind the em
 * entities "acap" (record, TYPE_AU_GRAB 0x81) and "aout" (playback,
 * TYPE_AU_RENDER 0x80). Numbers and layouts are those of the NA51103
 * build (magic 'a', every command _IOWR); the NA51068 SDK's
 * kflow_audio_ioctl.h describes an older, different interface.
 *
 * Every structure starts with { is_tx, chip, dev }: is_tx 0 for record,
 * 1 for playback; chip 0. Devices: record 0..3 the DAIs' RX (dev = DAI),
 * 4..7 their TX loopback (dev = 4 + DAI); playback 0..4 the DAIs' TX1
 * (dev = DAI), 5..9 their TX2 (dev = 5 + DAI). The vendor numbers its
 * record devices densely instead (each enabled DAI's RX, then its
 * loopback) and has no TX2 devices; the dev numbers of the DAIs' own
 * devices are the same on both.
 */
#ifndef _AUDIOIO_KFLOW_AUDIOIO_H_
#define _AUDIOIO_KFLOW_AUDIOIO_H_

#ifdef __KERNEL__
#include <linux/ioctl.h>
#else
#include <sys/ioctl.h>
#endif

#define KFLOW_AUDIOIO_DEV_NAME	"kflow_audioio"
#define KFLOW_AUDIOIO_MAGIC	'a'

#define KFLOW_AUDIOIO_RX_DEVS	4	/* RX of DAI 0..3 */
#define KFLOW_AUDIOIO_TX_DEVS	5	/* TX1 of DAI 0..4 (4: HDMI) */
#define KFLOW_AUDIOIO_LB_DEV0	4	/* record dev 4 + DAI: the TX loopback of DAI 0..3 */
#define KFLOW_AUDIOIO_LB_DEVS	4
#define KFLOW_AUDIOIO_TX2_DEV0	5	/* playback dev 5 + DAI: TX2 of DAI 0..4 */
#define KFLOW_AUDIOIO_TX2_DEVS	5

/* KFLOW_AUDIOIO_IOC_FD_OPEN / _FD_CLOSE: an em fd (type 0x80 aout, 0x81 acap) */
struct kflow_audioio_fd {
	unsigned int fd;
};

struct kflow_audioio_hw_spec {		/* 8 bytes */
	unsigned int in_align;		/* bytes: 4 */
	unsigned int out_align;		/* bytes: 4 */
};

struct kflow_audioio_dev_param {	/* 32 bytes */
	unsigned int is_tx;
	unsigned int chip;
	unsigned int dev;
	unsigned int sample_rate;	/* out */
	unsigned int sample_size;	/* out: bits */
	unsigned int channel_type;	/* out: 1 mono, 2 stereo */
	unsigned int channel_num;	/* out: TDM channels */
	unsigned int is_master;		/* out */
};

struct kflow_audioio_dev_status {	/* 24 bytes */
	unsigned int is_tx;
	unsigned int chip;
	unsigned int dev;
	unsigned int job_count;		/* out: jobs queued in the flow */
	unsigned int xrun;		/* out: record overruns / playback underruns */
	unsigned int queued;		/* out: buffers in the engine */
};

struct kflow_audioio_volume {		/* 16 bytes, playback only */
	unsigned int is_tx;
	unsigned int chip;
	unsigned int dev;
	unsigned int volume;		/* 0..100, 50 plays unchanged */
};

struct kflow_audioio_livesound {	/* 24 bytes */
	unsigned int rx_chip;
	unsigned int rx_dev;		/* a record device: RX or TX loopback */
	unsigned int rx_ch;		/* the recorded channel to play (loopback: 0, or 1 of stereo) */
	unsigned int tx_chip;
	unsigned int tx_dev;
	unsigned int enable;		/* 1 start, 0 stop */
};

struct kflow_audioio_basic_param {	/* 32 bytes */
	unsigned int is_tx;
	unsigned int chip;
	unsigned int dev;
	unsigned int sample_rate;	/* 0: unchanged */
	unsigned int sample_size;	/* 0: unchanged */
	unsigned int channel_type;	/* 1 mono, 2 stereo, 0: unchanged */
	unsigned int minor;		/* channel (record) or minor whose target rate follows */
	unsigned int target_rate;	/* the rate that channel wants (resampling), 0: unchanged */
};

/* ids of the one-parameter commands */
#define KFLOW_AUDIOIO_PARAM_CHANNEL_NUM	2	/* TDM channels */
#define KFLOW_AUDIOIO_PARAM_OPMODE	3	/* 1 master, 0 slave */
#define KFLOW_AUDIOIO_PARAM_BITCLK	4	/* bit clock / sample rate */

struct kflow_audioio_one_param {	/* 20 bytes */
	unsigned int is_tx;
	unsigned int chip;
	unsigned int dev;
	unsigned int id;		/* KFLOW_AUDIOIO_PARAM_* */
	unsigned int value;
};

struct kflow_audioio_kdrv_status {	/* 16 bytes */
	unsigned int is_tx;
	unsigned int chip;
	unsigned int dev;
	unsigned int ready;		/* out: 1 the engine can run */
};

#define KFLOW_AUDIOIO_IOC_FD_OPEN	_IOWR(KFLOW_AUDIOIO_MAGIC, 0x01, struct kflow_audioio_fd)
#define KFLOW_AUDIOIO_IOC_FD_CLOSE	_IOWR(KFLOW_AUDIOIO_MAGIC, 0x02, struct kflow_audioio_fd)
#define KFLOW_AUDIOIO_IOC_HW_SPEC_INFO	_IOWR(KFLOW_AUDIOIO_MAGIC, 0x03, struct kflow_audioio_hw_spec)
#define KFLOW_AUDIOIO_IOC_GET_DEV_PARAM	_IOWR(KFLOW_AUDIOIO_MAGIC, 0x04, struct kflow_audioio_dev_param)
#define KFLOW_AUDIOIO_IOC_SET_DEV_PARAM	_IOWR(KFLOW_AUDIOIO_MAGIC, 0x05, struct kflow_audioio_dev_param)
#define KFLOW_AUDIOIO_IOC_DEV_STATUS	_IOWR(KFLOW_AUDIOIO_MAGIC, 0x06, struct kflow_audioio_dev_status)
#define KFLOW_AUDIOIO_IOC_VOLUME	_IOWR(KFLOW_AUDIOIO_MAGIC, 0x14, struct kflow_audioio_volume)
#define KFLOW_AUDIOIO_IOC_LIVESOUND	_IOWR(KFLOW_AUDIOIO_MAGIC, 0x15, struct kflow_audioio_livesound)
#define KFLOW_AUDIOIO_IOC_GET_BASIC	_IOWR(KFLOW_AUDIOIO_MAGIC, 0x16, struct kflow_audioio_basic_param)
#define KFLOW_AUDIOIO_IOC_SET_BASIC	_IOWR(KFLOW_AUDIOIO_MAGIC, 0x17, struct kflow_audioio_basic_param)
#define KFLOW_AUDIOIO_IOC_GET_ONE_PARAM	_IOWR(KFLOW_AUDIOIO_MAGIC, 0x18, struct kflow_audioio_one_param)
#define KFLOW_AUDIOIO_IOC_SET_ONE_PARAM	_IOWR(KFLOW_AUDIOIO_MAGIC, 0x19, struct kflow_audioio_one_param)
#define KFLOW_AUDIOIO_IOC_GET_INIT_PARAM _IOWR(KFLOW_AUDIOIO_MAGIC, 0x1a, struct kflow_audioio_one_param)
#define KFLOW_AUDIOIO_IOC_SET_INIT_PARAM _IOWR(KFLOW_AUDIOIO_MAGIC, 0x1b, struct kflow_audioio_one_param)
#define KFLOW_AUDIOIO_IOC_KDRV_STATUS	_IOWR(KFLOW_AUDIOIO_MAGIC, 0x1c, struct kflow_audioio_kdrv_status)

#endif /* _AUDIOIO_KFLOW_AUDIOIO_H_ */
