/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The audio device commands shared by /dev/gm_audev (open_nvt_audio,
 * magic 'd') and /dev/nvt_audev (open_kflow_audio, magic 'f'): each maps
 * onto kdrv_audioio_get/set as the vendor's handlers do. Included by both
 * modules (each keeps its own state).
 */
#ifndef _AU68_IOCTL_H_
#define _AU68_IOCTL_H_

#include <linux/errno.h>
#include <linux/uaccess.h>
#include <audioio/audio68.h>

/* /dev/gm_audev's GETMAXLIVE_CH: a constant in the vendor's dsp_miscdev_ioctl */
#define AU68_GM_MAXLIVE		17

struct au68_dev_state {
	int inited;		/* INIT_DSP done (the engine is open) */
	int rec_ch;		/* read(): this record channel */
	int pb_ch;		/* write(): this playback device */
};

static inline int au68_get(int param)
{
	struct au68_cfg c = { .param = param };

	return kdrv_audioio_get(AU68_CFG_NORMAL, &c);
}

static inline void au68_set(int param, int value)
{
	struct au68_cfg c = { .param = param, .value = value };

	kdrv_audioio_set(AU68_CFG_NORMAL, &c);
}

static inline void au68_get_arr(int id, int *v)
{
	struct au68_cfg c = { .param_array = id, .len = AU68_SSP_PORTS * sizeof(int) };

	kdrv_audioio_get(AU68_CFG_ARRAY, &c);
	if (c.p_array)
		memcpy(v, c.p_array, AU68_SSP_PORTS * sizeof(int));
}

static inline void au68_set_arr(int id, int *v)
{
	struct au68_cfg c = { .param_array = id, .p_array = v,
			      .len = AU68_SSP_PORTS * sizeof(int) };

	kdrv_audioio_set(AU68_CFG_ARRAY, &c);
}

/* the HDAL record <-> the configuration arrays, in the vendor's order */
#define AU68_INIT_FIELDS(X, p) \
	X(AU68_ARR_SSP_IDX, (p)->audio_ssp_num) \
	X(AU68_ARR_REC_EN, (p)->audio_in_enable) \
	X(AU68_ARR_PB_EN, (p)->audio_out_enable) \
	X(AU68_ARR_SSP_CHAN, (p)->audio_ssp_chan) \
	X(AU68_ARR_SAMPLE_SZ, (p)->sample_size) \
	X(AU68_ARR_SAMPLE_RATE, (p)->sample_rate) \
	X(AU68_ARR_SSP_CLK, (p)->ssp_clock) \
	X(AU68_ARR_BIT_CLK, (p)->bit_clock) \
	X(AU68_ARR_IS_MASTER, (p)->audio_ssp_master) \
	X(AU68_ARR_RESAMPLE_RATIO, (p)->resample_ratio) \
	X(AU68_ARR_LV_SND_CH, (p)->live_sound_ch) \
	X(AU68_ARR_PB_CHMAP, (p)->playback_chmap) \
	X(AU68_ARR_IS_STEREO, (p)->audio_is_stereo)

/*
 * One command. The vendor's quirks kept: before INIT_DSP every command but
 * INIT_DSP, UNINIT_DSP and GET_DRV_CONFIG fails with -ENOIOCTLCMD (-515);
 * a channel out of range is -EFAULT; unknown numbers of the right magic
 * return 0. SET_RUNMODE (0 live sound, 1 playback) and SET_LVSND_OUT_CH
 * (the live sound source) apply to the device SET_PLAYBACK_CH selected.
 */
static inline long au68_dev_ioctl(struct au68_dev_state *st, int magic, unsigned int cmd,
				  void __user *up)
{
	struct au68_init init;
	int v, ret;

	if (_IOC_TYPE(cmd) != magic)
		return -ENOIOCTLCMD;

	if (cmd == AU68_INIT_DSP(magic)) {
		if (copy_from_user(&init, up, sizeof(init)))
			return -EFAULT;
		if (st->inited)
			return 0;
#define AU68_SET(id, a) au68_set_arr(id, a);
		AU68_INIT_FIELDS(AU68_SET, &init)
#undef AU68_SET
		ret = kdrv_audioio_open();
		if (ret)
			return ret;
		st->inited = 1;
		return 0;
	}
	if (cmd == AU68_UNINIT_DSP(magic)) {
		if (copy_from_user(&init, up, sizeof(init)))
			return -EFAULT;
		if (st->inited)
			kdrv_audioio_close();
		st->inited = 0;
		return 0;
	}
	if (magic == AU68_FLOW_MAGIC && cmd == AU68_GET_DRV_CONFIG) {
		memset(&init, 0, sizeof(init));
#define AU68_GET(id, a) au68_get_arr(id, a);
		AU68_INIT_FIELDS(AU68_GET, &init)
#undef AU68_GET
		return copy_to_user(up, &init, sizeof(init)) ? -EINVAL : 0;
	}
	if (_IOC_NR(cmd) < 1 || _IOC_NR(cmd) > (magic == AU68_FLOW_MAGIC ? 18 : 14) ||
	    _IOC_SIZE(cmd) != (_IOC_NR(cmd) == 15 ? sizeof(struct au68_hw_info) :
			       _IOC_NR(cmd) == 17 ? sizeof(struct au68_volume) : sizeof(int)))
		return 0;		/* not a command: 0, as the vendor's */
	if (!st->inited)
		return -ENOIOCTLCMD;

	if (cmd == AU68_GET_IS_PLAYBACK(magic) || cmd == AU68_GET_IS_RECORD(magic) ||
	    cmd == AU68_GETBLKSIZE(magic) || cmd == AU68_GETMAXRECORD_CH(magic) ||
	    cmd == AU68_GETMAXPLAYBACK_CH(magic) || cmd == AU68_GETMAXLIVE_CH(magic) ||
	    (magic == AU68_FLOW_MAGIC && cmd == AU68_GETUNDERRUN_CNT)) {
		int p = cmd == AU68_GET_IS_PLAYBACK(magic) ? AU68_PARM_PB_OWNER :
			cmd == AU68_GET_IS_RECORD(magic) ? AU68_PARM_REC_OWNER :
			cmd == AU68_GETBLKSIZE(magic) ? AU68_PARM_BUF_SZ :
			cmd == AU68_GETMAXPLAYBACK_CH(magic) ? AU68_PARM_MAXPB_CH :
			cmd == AU68_GETUNDERRUN_CNT ? AU68_PARM_PB_UNDERCNT : AU68_PARM_MAXREC_CH;

		/* GETMAXLIVE_CH: nvt_audev's is MAXREC_CH, gm_audev's the constant 17 */
		v = magic == AU68_GM_MAGIC && cmd == AU68_GETMAXLIVE_CH(magic) ? AU68_GM_MAXLIVE :
		    au68_get(p);
		return copy_to_user(up, &v, sizeof(v)) ? -EFAULT : 0;
	}
	if (magic == AU68_FLOW_MAGIC && cmd == AU68_GET_HW_SPEC_INFO) {
		struct au68_hw_info hw = { .in_align = 4, .out_align = 4 };

		if (copy_from_user(&hw, up, sizeof(hw)))
			return -EFAULT;
		hw.in_align = 4;
		hw.out_align = 4;
		return copy_to_user(up, &hw, sizeof(hw)) ? -EINVAL : 0;
	}
	if (magic == AU68_FLOW_MAGIC && cmd == AU68_SET_PLAYBACK_VOLUME) {
		struct au68_volume vol;

		if (copy_from_user(&vol, up, sizeof(vol)))
			return -EFAULT;
		au68_set_arr(AU68_ARR_PB_VOLUME, (int *)vol.audioout_volume);
		return 0;
	}
	if (copy_from_user(&v, up, sizeof(v)))
		return -EFAULT;
	if (cmd == AU68_SET_IS_PLAYBACK(magic)) {
		au68_set(AU68_PARM_PB_OWNER, v);
	} else if (cmd == AU68_SET_IS_RECORD(magic)) {
		au68_set(AU68_PARM_REC_OWNER, v);
	} else if (cmd == AU68_SET_RUNMODE(magic)) {
		au68_set(AU68_PARM_PLAY_MODE, v);
	} else if (cmd == AU68_SET_RECORD_CH(magic)) {
		if (v < 0 || v >= au68_get(AU68_PARM_MAXREC_CH))
			return -EFAULT;
		au68_set(AU68_PARM_REC_CH, v);
		st->rec_ch = v;
	} else if (cmd == AU68_SET_PLAYBACK_CH(magic)) {
		if (v < 0 || v >= au68_get(AU68_PARM_MAXPB_CH))
			return -EFAULT;
		au68_set(AU68_PARM_PLAY_SSP, v);
		st->pb_ch = v;
	} else if (cmd == AU68_SET_LVSND_OUT_CH(magic)) {
		if (v < 0 || v >= au68_get(AU68_PARM_MAXREC_CH))
			return -EFAULT;
		au68_set(AU68_PARM_PLAYOUT_CH, v);
	}
	return 0;
}

#endif /* _AU68_IOCTL_H_ */
