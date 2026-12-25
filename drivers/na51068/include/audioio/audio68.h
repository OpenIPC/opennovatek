/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51068 audio (vendor nvt_audio.ko 1.00.14 and kflow_audio.ko 1.00.08):
 * the interface between the two modules and the user ABI of their
 * devices. Restated from the NT9832x SDK v1.02.024 headers
 * (kdrv_audioio/kdrv_audio.h, kdrv_audio_ioctrl.h,
 * kflow_audioio/kflow_audio_ioctl.h); numbers and sizes checked against
 * the vendor modules' handlers (tests/audio68_test.c). Plain C types:
 * tools include it too.
 *
 * Not NA51103's: there the DAI driver has its own kdrv_audioio_*
 * (<audioio/kdrv_audioio.h>), here they take the SDK's config records.
 */
#ifndef _AUDIOIO_AUDIO68_H_
#define _AUDIOIO_AUDIO68_H_

#ifdef __KERNEL__
#include <linux/ioctl.h>
#include <linux/types.h>
#else
#include <stddef.h>
#include <sys/ioctl.h>
#endif

#define AU68_SSP_PORTS		4	/* configuration slots (audio_in_part rows) */
#define AU68_SSP_MAX		7	/* SSP ids 0..6 */
#define AU68_CHAN_MAX		32	/* channels a transfer record names */
#define AU68_TDM_MAX		16	/* record channels on one SSP */
#define AU68_PERIODS		16	/* periods in a channel's ring */

/* scalar parameters: kdrv_audioio_set/get(AU68_CFG_NORMAL) */
enum au68_param {
	AU68_PARM_BUF_NUM = 0,		/* get: periods in a ring (16) */
	AU68_PARM_BUF_SZ,		/* get: bytes in a period */
	AU68_PARM_DMA_ROUTE_SEL,
	AU68_PARM_SSP_USED,		/* configured SSPs */
	AU68_PARM_MAXREC_CH,		/* record channels over all SSPs */
	AU68_PARM_REC_OWNER,		/* the current record channel's owner bit */
	AU68_PARM_MAXPB_CH,		/* playback SSPs */
	AU68_PARM_PB_OWNER,
	AU68_PARM_PLAY_MODE,		/* 0 live sound, 1 playback */
	AU68_PARM_REC_CH,		/* set: the "current" record channel */
	AU68_PARM_PLAY_SSP,		/* set: the "current" playback device */
	AU68_PARM_PLAYOUT_CH,		/* live sound source channel */
	AU68_PARM_ADC_CH,
	AU68_PARM_DAC_CH,
	AU68_PARM_REC_OVERCNT,
	AU68_PARM_PB_UNDERCNT,
	AU68_PARM_DRV_DBG,
	AU68_PARM_SSP_DUMP,		/* get: print the configuration */
	AU68_PARM_PB_VOLUME_ACTIVE,
	AU68_PARM_MAX,
};

/* per-slot arrays: kdrv_audioio_set/get(AU68_CFG_ARRAY), 4 ints each */
enum au68_param_array {
	AU68_ARR_SSP_IDX = 0,		/* audio_ssp_num: SSP id, -1 unused */
	AU68_ARR_REC_EN,		/* audio_in_enable */
	AU68_ARR_PB_EN,			/* audio_out_enable */
	AU68_ARR_SSP_CHAN,		/* audio_ssp_chan: TDM channels */
	AU68_ARR_SAMPLE_SZ,		/* sample_size: 8, 16, 32 */
	AU68_ARR_SAMPLE_RATE,		/* sample_rate */
	AU68_ARR_SSP_CLK,		/* ssp_clock (Hz) */
	AU68_ARR_BIT_CLK,		/* bit_clock (Hz) */
	AU68_ARR_IS_MASTER,		/* audio_ssp_master */
	AU68_ARR_NR_EN,			/* audio_nr_enable */
	AU68_ARR_IS_STEREO,		/* audio_is_stereo */
	AU68_ARR_RESAMPLE_RATIO,	/* resample_ratio: playback rate / record rate */
	AU68_ARR_LV_SND_CH,		/* live sound source channel, -1 none */
	AU68_ARR_PB_CHMAP,		/* playback device -> slot */
	AU68_ARR_PB_MODE,
	AU68_ARR_GM_LOG_BASE,
	AU68_ARR_PB_VOLUME,		/* 0..100 */
	AU68_ARR_MAX,
};

enum au68_cfg_type {
	AU68_CFG_NORMAL = 0,
	AU68_CFG_ARRAY,
};

/* the SDK's KDRV_AUDIO_CONFIG_INFO (20 bytes) */
struct au68_cfg {
	int param;			/* enum au68_param */
	int value;
	int param_array;		/* enum au68_param_array */
	int *p_array;
	int len;			/* bytes */
};

enum au68_trigger_type {
	AU68_TRIGGER_RX = 0,		/* record: copy recorded PCM out */
	AU68_TRIGGER_TX,		/* playback: queue PCM */
};

/*
 * A transfer (the SDK's ssp_buf_t, 412 bytes): channel bitmap, per channel
 * bytes requested, offset and position in the caller's buffer at
 * kbuf_ptr (a user pointer when below PAGE_OFFSET).
 */
struct au68_xfer {
	unsigned int ssp_idx;
	unsigned int bitmap;
	unsigned int length[AU68_CHAN_MAX];
	unsigned int offset[AU68_CHAN_MAX];
	unsigned int buf_pos[AU68_CHAN_MAX];
	unsigned int buf_size;
	int channel_type;		/* 1 mono, 2 stereo */
	unsigned int buf_ptr;		/* dma_addr_t on the 32-bit chip */
	unsigned int kbuf_ptr;		/* void * */
	unsigned int time_stamp;
};

/* the SDK's KDRV_AUDIO_TRIGGER_INFO */
struct au68_trigger {
	struct au68_xfer *ctrl;
	size_t *count;			/* per channel bytes (RX), total (TX) */
	int timeout_ms;
	unsigned int f_flags;		/* O_NONBLOCK: do not wait */
};

#ifdef __KERNEL__
/* open_nvt_audio's exports, as the vendor's names and arguments */
int kdrv_audioio_open(void);
void kdrv_audioio_close(void);
int kdrv_audioio_set(int config_type, struct au68_cfg *cfg);
int kdrv_audioio_get(int config_type, struct au68_cfg *cfg);
int kdrv_audioio_trigger(int trigger_type, struct au68_trigger *t);
/* open_kflow_audio's entities: record device dev's channels (count, or -ENODEV) */
int nvt_audio68_rec_dev(int dev, int *first);
/* the SSP ports in use, 0 while the engine is not open (no lock: callable from em's putjob) */
int nvt_audio68_ssp_used(void);
#endif

/* the HDAL's device set-up (dsp_init_parm_t / au_flow_parm_t, 212 bytes) */
struct au68_init {
	int audio_ssp_num[AU68_SSP_PORTS];
	int audio_in_enable[AU68_SSP_PORTS];
	int audio_out_enable[AU68_SSP_PORTS];
	int audio_ssp_chan[AU68_SSP_PORTS];
	int sample_size[AU68_SSP_PORTS];
	int sample_rate[AU68_SSP_PORTS];
	int ssp_clock[AU68_SSP_PORTS];
	int bit_clock[AU68_SSP_PORTS];
	int audio_ssp_master[AU68_SSP_PORTS];
	int resample_ratio[AU68_SSP_PORTS];
	int live_sound_ch[AU68_SSP_PORTS];
	int playback_chmap[AU68_SSP_PORTS];
	int audio_is_stereo[AU68_SSP_PORTS];
	int param_len;
};

struct au68_hw_info {
	unsigned int in_align;
	unsigned int out_align;
};

struct au68_volume {
	unsigned int audioout_volume[AU68_SSP_PORTS];
};

/*
 * The same commands on two devices: /dev/gm_audev (open_nvt_audio, magic
 * 'd', 1..14) and /dev/nvt_audev (open_kflow_audio, magic 'f', 1..18).
 */
#define AU68_IOC(m, nr, dir, t)	_IOC(dir, m, nr, sizeof(t))
#define AU68_GET_IS_PLAYBACK(m)		AU68_IOC(m, 1, _IOC_READ, int)
#define AU68_SET_IS_PLAYBACK(m)		AU68_IOC(m, 2, _IOC_READ | _IOC_WRITE, int)
#define AU68_GET_IS_RECORD(m)		AU68_IOC(m, 3, _IOC_READ, int)
#define AU68_SET_IS_RECORD(m)		AU68_IOC(m, 4, _IOC_READ | _IOC_WRITE, int)
#define AU68_GETBLKSIZE(m)		AU68_IOC(m, 5, _IOC_READ, int)
#define AU68_SET_RECORD_CH(m)		AU68_IOC(m, 6, _IOC_READ | _IOC_WRITE, int)
#define AU68_GETMAXRECORD_CH(m)		AU68_IOC(m, 7, _IOC_READ, int)
#define AU68_SET_RUNMODE(m)		AU68_IOC(m, 8, _IOC_READ | _IOC_WRITE, int)
#define AU68_GETMAXPLAYBACK_CH(m)	AU68_IOC(m, 9, _IOC_READ | _IOC_WRITE, int)
#define AU68_SET_PLAYBACK_CH(m)		AU68_IOC(m, 10, _IOC_READ | _IOC_WRITE, int)
#define AU68_SET_LVSND_OUT_CH(m)	AU68_IOC(m, 11, _IOC_READ | _IOC_WRITE, int)
#define AU68_GETMAXLIVE_CH(m)		AU68_IOC(m, 12, _IOC_READ, int)
#define AU68_INIT_DSP(m)		AU68_IOC(m, 13, _IOC_READ | _IOC_WRITE, struct au68_init)
#define AU68_UNINIT_DSP(m)		AU68_IOC(m, 14, _IOC_READ | _IOC_WRITE, struct au68_init)
/* /dev/nvt_audev only */
#define AU68_GET_HW_SPEC_INFO		AU68_IOC('f', 15, _IOC_READ | _IOC_WRITE, struct au68_hw_info)
#define AU68_GET_DRV_CONFIG		AU68_IOC('f', 16, _IOC_READ | _IOC_WRITE, struct au68_init)
#define AU68_SET_PLAYBACK_VOLUME	AU68_IOC('f', 17, _IOC_READ | _IOC_WRITE, struct au68_volume)
#define AU68_GETUNDERRUN_CNT		AU68_IOC('f', 18, _IOC_READ, int)

#define AU68_GM_MAGIC	'd'
#define AU68_FLOW_MAGIC	'f'

#endif /* _AUDIOIO_AUDIO68_H_ */
