// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Open HDAL: hd_audioout, audio playback.
 *
 * Device n is the platform's audio playback device n (NA51103: kflow_audioio
 * TX devices, e.g. an I2S port and the HDMI one). A path is an input of the
 * device; the first path opened opens the device in the kernel (its em fd).
 * An application plays PCM by pushing frames (hd_audioout_push_in_buf: one
 * job a frame; a push waits while AOUT_QUEUE frames are not played yet, so
 * pushing as fast as it can paces an application at the playback's rate),
 * or binds an audiodec
 * (bitstream playback) or an audiocap output (live sound) to an input.
 *
 * PARAM_OUT sets the device's format (rate, bits, mono / stereo), PARAM_IN
 * the rate its input comes at (the kernel converts), PARAM_VOLUME (0..100,
 * 50 unchanged) the playback volume; DEV_CONFIG and DRV_CONFIG are kept and
 * given back (NA51103's audio configuration is the board's device tree).
 */
#include <stdlib.h>
#include <string.h>

#include "hdal_int.h"

static struct hd_aout_cfg *aout;	/* [dev] */

struct hd_aout_cfg *hd_aout_cfg(unsigned int dev)
{
	static struct hd_aout_cfg none;

	if (!aout || dev >= HD_AUDIOOUT_DEVS)
		return &none;
	return &aout[dev];
}

/* path -> device, input (in = ~0u: the control path) */
static int aout_path(HD_PATH_ID path, unsigned int *dev, unsigned int *in)
{
	enum hd_unit u;
	unsigned int out;

	if (!aout || hd_path_split(path, &u, dev, in, &out) < 0 || u != HD_UNIT_AUDIOOUT)
		return -1;
	return 0;
}

HD_RESULT hd_audioout_init(VOID)
{
	HD_RESULT r;

	if (!hd_common_ready())
		return HD_ERR_UNINIT;
	r = hd_bind_init(HD_UNIT_AUDIOOUT);
	if (r != HD_OK)
		return r == HD_ERR_INIT ? HD_ERR_NG : r;
	aout = calloc(HD_AUDIOOUT_DEVS, sizeof(*aout));
	if (!aout) {
		hd_bind_uninit(HD_UNIT_AUDIOOUT);
		return HD_ERR_NOMEM;
	}
	if (hd_chip_au_init() != HD_OK) {
		free(aout);
		aout = NULL;
		hd_bind_uninit(HD_UNIT_AUDIOOUT);
		return HD_ERR_SYS;
	}
	return HD_OK;
}

HD_RESULT hd_audioout_uninit(VOID)
{
	HD_RESULT r;
	unsigned int d;

	if (!aout)
		return HD_ERR_UNINIT;
	for (d = 0; d < HD_AUDIOOUT_DEVS; d++)
		if (aout[d].nopen)
			hd_chip_au_close(aout[d].fd, aout[d].queue);
	r = hd_bind_uninit(HD_UNIT_AUDIOOUT);
	free(aout);
	aout = NULL;
	hd_chip_au_uninit();
	return r;
}

/* the device's defaults, as Novatek's library: 8 kHz 16-bit mono, volume 50 */
static void aout_defaults(struct hd_aout_cfg *c)
{
	unsigned int i;

	c->out.sample_rate = HD_AUDIO_SR_8000;
	c->out.sample_bit = HD_AUDIO_BIT_WIDTH_16;
	c->out.mode = HD_AUDIO_SOUND_MODE_MONO;
	for (i = 0; i < HD_AUDIOOUT_PORTS; i++)
		c->in[i].sample_rate = HD_AUDIO_SR_8000;
	c->volume.volume = 50;
}

HD_RESULT hd_audioout_open(HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *p_path_id)
{
	unsigned int dev;
	struct hd_aout_cfg *c;
	struct hd_au_hw hw;
	HD_RESULT r;

	if (!p_path_id)
		return HD_ERR_PARAM;
	if (!aout)
		return HD_ERR_UNINIT;
	if (hd_unit_dev(HD_UNIT_AUDIOOUT, HD_GET_DEV(out_id), &dev) < 0)
		return HD_ERR_DEV;
	if (HD_GET_CTRL(out_id) == HD_CTRL)
		return hd_bind_open(HD_UNIT_AUDIOOUT, in_id, out_id, p_path_id);
	if (hd_chip_au_hw(1, dev, &hw) < 0) {
		HDAL_ERR("no audio playback device %u", dev);
		return HD_ERR_NG;
	}
	if (HD_GET_DEV(in_id) != HD_GET_DEV(out_id))
		return HD_ERR_IO;
	r = hd_bind_open(HD_UNIT_AUDIOOUT, in_id, out_id, p_path_id);
	if (r != HD_OK)
		return r;
	c = &aout[dev];
	if (!c->nopen) {
		HD_AUDIOOUT_DEV_CONFIG dc = c->dev;
		HD_AUDIOOUT_DRV_CONFIG drv = c->drv;

		memset(c, 0, sizeof(*c));
		c->dev = dc;
		c->drv = drv;
		c->hw = hw;
		aout_defaults(c);
		r = hd_chip_au_open(1, &hw, &c->fd, &c->queue);
		if (r != HD_OK) {
			hd_bind_close(*p_path_id);
			return r;
		}
	}
	c->nopen++;
	return HD_OK;
}

HD_RESULT hd_audioout_close(HD_PATH_ID path_id)
{
	unsigned int dev, in;
	HD_RESULT r;

	if (!aout)
		return HD_ERR_UNINIT;
	if (aout_path(path_id, &dev, &in) < 0)
		return HD_ERR_PATH;
	r = hd_bind_close(path_id);
	if (r == HD_OK && in != ~0u && aout[dev].nopen && !--aout[dev].nopen) {
		hd_chip_au_close(aout[dev].fd, aout[dev].queue);
		aout[dev].fd = 0;
		aout[dev].queue = 0;
	}
	return r;
}

HD_RESULT hd_audioout_start_list(HD_PATH_ID *path_id, UINT num)
{
	return hd_bind_start(HD_UNIT_AUDIOOUT, path_id, num);
}

HD_RESULT hd_audioout_stop_list(HD_PATH_ID *path_id, UINT num)
{
	return hd_bind_stop(HD_UNIT_AUDIOOUT, path_id, num);
}

HD_RESULT hd_audioout_start(HD_PATH_ID path_id)
{
	return hd_audioout_start_list(&path_id, 1);
}

HD_RESULT hd_audioout_stop(HD_PATH_ID path_id)
{
	return hd_audioout_stop_list(&path_id, 1);
}

static void syscaps(unsigned int dev, HD_AUDIOOUT_SYSCAPS *s)
{
	struct hd_au_hw hw;
	unsigned int i;

	memset(s, 0, sizeof(*s));
	s->dev_id = dev;
	if (hd_chip_au_hw(1, dev, &hw) == 0)
		s->chip_id = hw.chip;
	s->max_in_count = HD_AUDIOOUT_MAX_IN;
	s->max_out_count = HD_AUDIOOUT_MAX_OUT;
	s->dev_caps = HD_CAPS_DRVCONFIG | HD_AUDIOOUT_DEVCAPS_LINEOUT | HD_AUDIOOUT_DEVCAPS_VOLUME |
		      HD_AUDIOOUT_DEVCAPS_SSP_CONFIG | HD_AUDIOOUT_DEVCAPS_CLEAR_BUF;
	for (i = 0; i < HD_AUDIOOUT_MAX_IN; i++) {
		s->in_caps[i] = HD_AUDIO_CAPS_BITS_16 | HD_AUDIO_CAPS_CH_MONO;
		s->support_in_sr[i] = HD_AUDIOOUT_SRCAPS_8000 | HD_AUDIOOUT_SRCAPS_16000 |
				      HD_AUDIOOUT_SRCAPS_32000 | HD_AUDIOOUT_SRCAPS_48000;
	}
	s->out_caps[0] = HD_AUDIO_CAPS_BITS_16 | HD_AUDIO_CAPS_CH_MONO;
	s->support_out_sr[0] = s->support_in_sr[0];
}

/*
 * The vendor's answers: a value it refuses is HD_ERR_PARAM; a kernel that
 * refuses a format leaves the path with what the kernel has.
 */
HD_RESULT hd_audioout_set(HD_PATH_ID path_id, HD_AUDIOOUT_PARAM_ID id, VOID *p)
{
	unsigned int dev, in;
	struct hd_aout_cfg *c;

	if (!aout)
		return HD_ERR_UNINIT;
	if (aout_path(path_id, &dev, &in) < 0)
		return HD_ERR_NG;
	c = &aout[dev];
	if (id == HD_AUDIOOUT_PARAM_CLEAR_BUF) {
		if (!c->nopen)
			return HD_ERR_NG;
		hd_chip_usr_stop(c->fd, 1);
		return HD_OK;
	}
	if (!p)
		return HD_ERR_NG;
	switch (id) {
	case HD_AUDIOOUT_PARAM_DEV_CONFIG:
		memcpy(&c->dev, p, sizeof(c->dev));
		return HD_OK;
	case HD_AUDIOOUT_PARAM_DRV_CONFIG:
		memcpy(&c->drv, p, sizeof(c->drv));
		return hd_chip_au_drv_config(1, p);
	case HD_AUDIOOUT_PARAM_OUT: {
		const HD_AUDIOOUT_OUT *o = p;
		UINT32 rate, bits, mode, target;

		if (!o->sample_rate || !o->sample_bit ||
		    (o->mode != HD_AUDIO_SOUND_MODE_MONO && o->mode != HD_AUDIO_SOUND_MODE_STEREO))
			return HD_ERR_PARAM;
		c->out = *o;
		if (!c->nopen)
			return HD_OK;
		/* the input's rate is the conversion's source: the output's when not set */
		if (!c->in[in == ~0u ? 0 : in].sample_rate)
			c->in[in == ~0u ? 0 : in].sample_rate = o->sample_rate;
		target = c->in[in == ~0u ? 0 : in].sample_rate;
		if (hd_chip_au_set_basic(1, &c->hw, o->sample_rate, o->sample_bit,
					 o->mode == HD_AUDIO_SOUND_MODE_MONO ? 1 : 2, 0, target) != HD_OK &&
		    hd_chip_au_get_basic(1, &c->hw, &rate, &bits, &mode) == HD_OK) {
			c->out.sample_rate = rate;
			c->out.sample_bit = bits;
			c->out.mode = mode;
		}
		return HD_OK;
	}
	case HD_AUDIOOUT_PARAM_IN: {
		const HD_AUDIOOUT_IN *i = p;

		if (!i->sample_rate)
			return HD_ERR_PARAM;
		c->in[in == ~0u ? 0 : in] = *i;
		if (c->nopen)
			hd_chip_au_set_basic(1, &c->hw, 0, 0, 0, 0, i->sample_rate);
		return HD_OK;
	}
	case HD_AUDIOOUT_PARAM_VOLUME: {
		const HD_AUDIOOUT_VOLUME *v = p;

		if (v->volume > 100)
			return HD_ERR_PARAM;
		c->volume = *v;
		if (c->nopen || hd_chip_au_hw(1, dev, &c->hw) == 0)
			hd_chip_au_volume(&c->hw, v->volume);
		return HD_OK;
	}
	case HD_AUDIOOUT_PARAM_DEVCOUNT:
	case HD_AUDIOOUT_PARAM_SYSCAPS:
	case HD_AUDIOOUT_PARAM_SYSINFO:
	default:
		return HD_ERR_PARAM;
	}
}

HD_RESULT hd_audioout_get(HD_PATH_ID path_id, HD_AUDIOOUT_PARAM_ID id, VOID *p)
{
	unsigned int dev, in;
	struct hd_aout_cfg *c;

	if (!aout)
		return HD_ERR_UNINIT;
	if (aout_path(path_id, &dev, &in) < 0 || !p)
		return HD_ERR_NG;
	c = &aout[dev];
	switch (id) {
	case HD_AUDIOOUT_PARAM_DEVCOUNT:
		((HD_DEVCOUNT *)p)->max_dev_count = hd_chip_au_count(1);
		return HD_OK;
	case HD_AUDIOOUT_PARAM_SYSCAPS:
		syscaps(dev, p);
		return HD_OK;
	case HD_AUDIOOUT_PARAM_SYSINFO: {
		/* (the vendor's leaves it as it was; filled here) */
		HD_AUDIOOUT_SYSINFO *s = p;
		unsigned int i;

		memset(s, 0, sizeof(*s));
		s->dev_id = dev;
		s->cur_out_sample_rate = c->out.sample_rate;
		s->cur_sample_bit = c->out.sample_bit;
		s->cur_mode = c->out.mode;
		for (i = 0; i < HD_AUDIOOUT_MAX_IN; i++)
			s->cur_in_sample_rate[i] = c->in[i].sample_rate;
		return HD_OK;
	}
	case HD_AUDIOOUT_PARAM_DEV_CONFIG:
		memcpy(p, &c->dev, sizeof(c->dev));
		return HD_OK;
	case HD_AUDIOOUT_PARAM_DRV_CONFIG:
		memcpy(p, &c->drv, sizeof(c->drv));
		return HD_OK;
	case HD_AUDIOOUT_PARAM_OUT:
		memcpy(p, &c->out, sizeof(c->out));
		return HD_OK;
	case HD_AUDIOOUT_PARAM_IN:
		memcpy(p, &c->in[in == ~0u ? 0 : in], sizeof(c->in[0]));
		return HD_OK;
	case HD_AUDIOOUT_PARAM_VOLUME:
		memcpy(p, &c->volume, sizeof(c->volume));
		return HD_OK;
	case HD_AUDIOOUT_PARAM_CLEAR_BUF:
		return HD_ERR_NULL_PTR;
	default:
		return HD_OK;
	}
}

/*
 * One frame of PCM played: a job of the device. As many as AOUT_QUEUE
 * frames may wait to be played; a push past that waits up to wait_ms (< 0:
 * as long as it takes) for one of them to finish, else HD_ERR_TIMEDOUT
 * (Novatek's library never waits: wait_ms up to 10000 is accepted and not
 * used, and pushes the kernel cannot queue are lost). The frame's buffer
 * is the kernel's until it is played: a block can be released at once
 * (the kernel holds it), a buffer of the caller's must not be written
 * meanwhile.
 */
#define AOUT_QUEUE	4

/* frames played since the last look: their results taken; then room for one more, waiting up to wait_ms */
static HD_RESULT aout_room(struct hd_aout_cfg *c, INT32 wait_ms)
{
	int r;

	while (c->inflight && (r = hd_chip_au_render_done(c->queue, 0)) > 0)
		c->inflight--;
	while (c->inflight >= AOUT_QUEUE) {
		r = hd_chip_au_render_done(c->queue, wait_ms < 0 || wait_ms > 1000 ? 1000 : wait_ms);
		if (r > 0) {
			c->inflight--;
			continue;
		}
		if (r < 0)
			return HD_ERR_SYS;
		if (wait_ms >= 0 && (wait_ms -= 1000) < 0)
			return HD_ERR_TIMEDOUT;
	}
	return HD_OK;
}
HD_RESULT hd_audioout_push_in_buf(HD_PATH_ID path_id, HD_AUDIO_FRAME *f, INT32 wait_ms)
{
	unsigned int dev, in;
	struct hd_aout_cfg *c;
	UINT32 align = hd_chip_au_align();
	HD_RESULT r;

	if (!aout)
		return HD_ERR_UNINIT;
	if (aout_path(path_id, &dev, &in) < 0 || in == ~0u)
		return HD_ERR_NG;
	c = &aout[dev];
	if (!c->nopen)
		return HD_ERR_NOT_OPEN;
	if (!f)
		return HD_ERR_NULL_PTR;
	if (!f->size || wait_ms > 10000 || !f->phy_addr[0] || f->phy_addr[0] % align)
		return HD_ERR_NOT_SUPPORT;
	if (f->sound_mode != HD_AUDIO_SOUND_MODE_MONO && f->sound_mode != HD_AUDIO_SOUND_MODE_STEREO)
		return HD_ERR_PARAM;
	r = aout_room(c, wait_ms);
	if (r != HD_OK)
		return r;
	r = hd_chip_au_render(c->fd, c->queue, dev, f);
	if (r == HD_OK)
		c->inflight++;
	return r;
}
