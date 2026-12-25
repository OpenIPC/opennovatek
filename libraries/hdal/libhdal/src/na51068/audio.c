// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * NA51068: the audio devices. The user triggers, graphs and the dataout of
 * a recording are NA51103's (../na51103/audio.c, built here; the trigger
 * layouts are abi68.c's); the devices and their set-up are NA51068's own:
 *
 * - /dev/nvt_audev configures the engine: AU_DEV_INIT_DSP takes the four
 *   SSP slots' settings (k68_au_init_t), the audiocap and audioout
 *   DRV_CONFIG of the NT9832x SDK. A DRV_CONFIG whose SSP part is all zero
 *   takes the kernel's (the board's tree, GET_DRV_CONFIG); a set-up that
 *   is already running is taken down first (UNINIT_DSP), as the SDK's
 *   library does; then GET_HW_SPEC_INFO (the alignment) and the platform
 *   information is read again (the engine's record channels and playback
 *   devices appear there only once it runs). Unlike the SDK's library (no
 *   device before a DRV_CONFIG), the first use of a device sets the engine
 *   up with the kernel's settings when nothing has.
 * - The devices are the platform information's NA51068 audio entries (84
 *   bytes): a record entry per channel (vch, its SSP and group), a
 *   playback entry per device. Audiocap device n is record group n, its
 *   outputs the group's channels in order; audioout device n is playback
 *   entry n.
 * - The em fds, as the SDK's library allocates them: a record device n is
 *   engine 0 minor n (0x81), a playback device n engine 1 minor n (0x80).
 * - Live sound: SET_PLAYBACK_CH (the device), SET_LVSND_OUT_CH (the record
 *   channel), SET_RUNMODE 0 (1 ends it), as the SDK's pif_au_bypass_command.
 * - Volume: SET_PLAYBACK_VOLUME with every playback device's volume.
 * - IN / OUT sample settings take no kernel call (the SDK's neither): the
 *   rates are the engine's set-up.
 */
#define HDAL_AU_DEVICE_OWN
#include "../na51103/audio.c"
#include "kapi68.h"

static struct {
	int fd;				/* /dev/nvt_audev */
	int users;
	int up;				/* INIT_DSP done by this process */
	k68_au_init_t prm;
	int have_prm;
	k68_au_hw_t hw;
	k68_au_volume_t vol;
} au68 = { .fd = -1, .hw = { 4, 4 }, .vol = { { 50, 50, 50, 50 } } };

static uint32_t rd32(const unsigned char *p, unsigned int word)
{
	p += word * 4;
	return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static const unsigned char *au_entry(int tx, unsigned int n)
{
	const unsigned char *s = k68_sys_info();

	if (n >= (tx ? K68_AU_RENDER_NUM : K68_AU_GRAB_NUM))
		return NULL;
	return s + (tx ? K68_AU_RENDER_OFF : K68_AU_GRAB_OFF) + n * K68_AU_ENTRY;
}

static int au_valid(const unsigned char *e)
{
	return e && (rd32(e, K68_AU_E_ID) & 0x3ff) != 0x3ff;
}

static unsigned int bitmap_rate(uint32_t m)
{
	static const unsigned int r[] = { 8000, 16000, 22050, 32000, 44100, 48000 };
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(r); i++)
		if (m & 1u << i)
			return r[i];
	return 8000;
}

/* the engine set up (with the kernel's settings unless a DRV_CONFIG gave some) */
static HD_RESULT au_setup(int again)
{
	if (au68.fd < 0)
		return HD_ERR_UNINIT;
	if (au68.up && !again)
		return HD_OK;
	if (!au68.have_prm) {
		memset(&au68.prm, 0, sizeof(au68.prm));
		au68.prm.param_len = sizeof(au68.prm);
		if (hd_sys_ioctl(au68.fd, K68_AU_GET_DRV_CONFIG, &au68.prm, 0) < 0) {
			HDAL_ERR("AU_DEV_GET_DRV_CONFIG: %s", strerror(errno));
			return HD_ERR_SYS;
		}
		au68.have_prm = 1;
	}
	au68.prm.param_len = sizeof(au68.prm);
	if (au68.up)
		hd_sys_ioctl(au68.fd, K68_AU_UNINIT_DSP, &au68.prm, 0);
	au68.up = 0;
	if (hd_sys_ioctl(au68.fd, K68_AU_INIT_DSP, &au68.prm, 0) < 0) {
		HDAL_ERR("AU_DEV_INIT_DSP: %s", strerror(errno));
		return HD_ERR_SYS;
	}
	au68.up = 1;
	if (hd_sys_ioctl(au68.fd, K68_AU_GET_HW_SPEC_INFO, &au68.hw, 0) < 0 || !au68.hw.in_align)
		au68.hw.in_align = au68.hw.out_align = 4;
	nvt_env_update();
	return HD_OK;
}

HD_RESULT hd_chip_au_drv_config(int tx, const void *cfg)
{
	k68_au_init_t k;
	unsigned int i, any = 0;

	if (au68.fd < 0)
		return HD_ERR_UNINIT;
	memset(&k, 0, sizeof(k));
	k.param_len = sizeof(k);
	if (hd_sys_ioctl(au68.fd, K68_AU_GET_DRV_CONFIG, &k, 0) < 0)
		return HD_ERR_SYS;
	if (!au68.have_prm)
		au68.prm = k;
	au68.have_prm = 1;
	if (!tx) {
		const HD_AUDIOCAP_SSP_CONFIG *c = &((const HD_AUDIOCAP_DRV_CONFIG *)cfg)->ssp_config;

		/* every field it sets: one non-zero is a configuration of the caller's */
		for (i = 0; i < K68_AU_SLOTS; i++)
			any |= c->ssp_num[i] | c->enable[i] | c->ssp_chan[i] | c->sample_size[i] |
			       c->sample_rate[i] | c->ssp_clock[i] | c->bit_clock[i] |
			       c->ssp_master[i] | c->live_sound_ch[i];
		for (i = 0; any && i < K68_AU_SLOTS; i++) {
			au68.prm.ssp_num[i] = c->ssp_num[i];
			au68.prm.in_enable[i] = c->enable[i];
			au68.prm.ssp_chan[i] = c->ssp_chan[i];
			au68.prm.sample_size[i] = c->sample_size[i];
			au68.prm.sample_rate[i] = c->sample_rate[i];
			au68.prm.ssp_clock[i] = c->ssp_clock[i];
			au68.prm.bit_clock[i] = c->bit_clock[i];
			au68.prm.master[i] = c->ssp_master[i];
			au68.prm.live_sound_ch[i] = c->live_sound_ch[i];
		}
	} else {
		const HD_AUDIOOUT_SSP_CONFIG *c = &((const HD_AUDIOOUT_DRV_CONFIG *)cfg)->ssp_config;

		for (i = 0; i < K68_AU_SLOTS; i++)
			any |= c->enable[i] | c->resample_ratio[i] | c->playback_chmap[i];
		for (i = 0; any && i < K68_AU_SLOTS; i++) {
			au68.prm.out_enable[i] = c->enable[i];
			au68.prm.resample_ratio[i] = c->resample_ratio[i];
			au68.prm.playback_chmap[i] = c->playback_chmap[i];
		}
	}
	/* all zero: the kernel's settings for this side */
	if (!any) {
		for (i = 0; i < K68_AU_SLOTS; i++) {
			if (!tx) {
				au68.prm.ssp_num[i] = k.ssp_num[i];
				au68.prm.in_enable[i] = k.in_enable[i];
				au68.prm.ssp_chan[i] = k.ssp_chan[i];
				au68.prm.sample_size[i] = k.sample_size[i];
				au68.prm.sample_rate[i] = k.sample_rate[i];
				au68.prm.ssp_clock[i] = k.ssp_clock[i];
				au68.prm.bit_clock[i] = k.bit_clock[i];
				au68.prm.master[i] = k.master[i];
				au68.prm.live_sound_ch[i] = k.live_sound_ch[i];
			} else {
				au68.prm.out_enable[i] = k.out_enable[i];
				au68.prm.resample_ratio[i] = k.resample_ratio[i];
				au68.prm.playback_chmap[i] = k.playback_chmap[i];
			}
		}
	}
	return au_setup(1);
}

int hd_chip_au_hw(int tx, unsigned int n, struct hd_au_hw *hw)
{
	const unsigned char *e;
	unsigned int i, chans = 0, first = 0;
	int found = 0;

	if (au68.fd >= 0 && au_setup(0) != HD_OK)
		return -1;
	memset(hw, 0, sizeof(*hw));
	if (tx) {
		e = au_entry(1, n);
		if (!au_valid(e))
			return -1;
		hw->chip = (rd32(e, K68_AU_E_ID) >> 10) & 3;
		hw->dev = n;
		hw->engine = 1;
		hw->rate = bitmap_rate(rd32(e, K68_AU_E_RATES));
		hw->bits = rd32(e, K68_AU_E_SIZES) & 2 ? 16 : 8;
		hw->channels = rd32(e, K68_AU_E_CHANS) & 1 ? 1 : 2;
		hw->chnum = 1;
		return 0;
	}
	/* record device n: the channels of group n */
	for (i = 0; i < K68_AU_GRAB_NUM; i++) {
		e = au_entry(0, i);
		if (!au_valid(e) || rd32(e, K68_AU_E_GROUP) != n)
			continue;
		if (!found) {
			first = rd32(e, K68_AU_E_ID) & 0x3ff;
			hw->chip = (rd32(e, K68_AU_E_ID) >> 10) & 3;
			hw->rate = bitmap_rate(rd32(e, K68_AU_E_RATES));
			hw->bits = rd32(e, K68_AU_E_SIZES) & 2 ? 16 : 8;
			hw->channels = rd32(e, K68_AU_E_CHANS) & 1 ? 1 : 2;
			found = 1;
		}
		chans++;
	}
	if (!found)
		return -1;
	hw->dev = n;
	hw->engine = 0;
	hw->base = first;
	hw->chnum = chans;
	hw->tdm = chans > 1;
	return 0;
}

unsigned int hd_chip_au_count(int tx)
{
	struct hd_au_hw hw;
	unsigned int n, c = 0;

	for (n = 0; n < (tx ? K68_AU_RENDER_NUM : K68_AU_GRAB_NUM); n++)
		if (hd_chip_au_hw(tx, n, &hw) == 0)
			c++;
	return c;
}

HD_RESULT hd_chip_au_init(void)
{
	if (au68.users++)
		return HD_OK;
	au68.fd = hd_sys_open("/dev/nvt_audev", O_RDWR);
	if (au68.fd < 0) {
		HDAL_ERR("open /dev/nvt_audev: %s", strerror(errno));
		au68.users = 0;
		return HD_ERR_SYS;
	}
	return HD_OK;
}

/* as the SDK's library: the engine is left as it is, the device closed */
void hd_chip_au_uninit(void)
{
	if (!au68.users || --au68.users)
		return;
	hd_sys_close(au68.fd);
	au68.fd = -1;
	au68.up = 0;
	au68.have_prm = 0;
}

UINT32 hd_chip_au_align(void)
{
	return au68.hw.in_align ? au68.hw.in_align : 4;
}

HD_RESULT hd_chip_au_open(int tx, const struct hd_au_hw *hw, int *fd, unsigned long *queue)
{
	HD_RESULT r = au_setup(0);

	if (r != HD_OK)
		return r;
	*fd = hd_chip_usr_fd(tx ? 0x80 : 0x81, hw->chip, AU_EM_ENGINE(tx, hw->dev), AU_EM_MINOR(tx, hw->dev));
	if (!*fd) {
		HDAL_ERR("no em fd for audio %s device %u", tx ? "playback" : "record", hw->dev);
		return HD_ERR_NG;
	}
	if (hd_chip_usr_queue(queue) < 0) {
		HDAL_ERR("no result queue");
		return HD_ERR_SYS;
	}
	return HD_OK;
}

void hd_chip_au_close(int fd, unsigned long queue)
{
	(void)fd;
	hd_chip_usr_queue_free(queue);
}

HD_RESULT hd_chip_au_get_basic(int tx, const struct hd_au_hw *hw, UINT32 *rate, UINT32 *bits, UINT32 *mode)
{
	(void)tx;
	*rate = hw->rate;
	*bits = hw->bits;
	*mode = hw->channels;
	return HD_OK;
}

HD_RESULT hd_chip_au_set_basic(int tx, const struct hd_au_hw *hw, UINT32 rate, UINT32 bits, UINT32 mode,
			       UINT32 minor, UINT32 target_rate)
{
	(void)tx;
	(void)hw;
	(void)rate;
	(void)bits;
	(void)mode;
	(void)minor;
	(void)target_rate;
	return HD_OK;
}

HD_RESULT hd_chip_au_volume(const struct hd_au_hw *hw, UINT32 volume)
{
	if (au68.fd < 0 || hw->dev >= K68_AU_SLOTS)
		return HD_ERR_SYS;
	au68.vol.volume[hw->dev] = volume;
	if (hd_sys_ioctl(au68.fd, K68_AU_SET_PLAYBACK_VOLUME, &au68.vol, 0) < 0) {
		HDAL_ERR("AU_DEV_SET_PLAYBACK_VOLUME: %s", strerror(errno));
		return HD_ERR_SYS;
	}
	return HD_OK;
}

HD_RESULT hd_chip_au_livesound(const struct hd_au_hw *rx, unsigned int rx_ch, const struct hd_au_hw *tx, int on)
{
	int dev = (int)tx->dev, ch = (int)(rx->base + rx_ch), mode = on ? 0 : 1;

	if (au68.fd < 0 || au_setup(0) != HD_OK ||
	    hd_sys_ioctl(au68.fd, K68_AU_SET_PLAYBACK_CH, &dev, 0) < 0 ||
	    hd_sys_ioctl(au68.fd, K68_AU_SET_LVSND_OUT_CH, &ch, 0) < 0 ||
	    hd_sys_ioctl(au68.fd, K68_AU_SET_RUNMODE, &mode, 0) < 0) {
		HDAL_ERR("live sound %s: %s", on ? "on" : "off", strerror(errno));
		return HD_ERR_NG;
	}
	return HD_OK;
}
