// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Open HDAL: hd_audiocap, audio capture.
 *
 * Device n is the platform's audio record device n (NA51103: kflow_audioio
 * RX devices and their TX loopbacks); an output is one of its channels (a
 * TDM device has as many as it has slots, a plain one one). The first path
 * opened opens the device in the kernel and takes its format from it
 * (PARAM_IN: rate, bits, mono / stereo, samples a frame). A recording is
 * a bound line audiocap -> audioenc (hd_audioenc_pull_out_buf / recv_list
 * give the frames); audiocap -> audioout plays the input live.
 *
 * hd_audiocap_pull_out_buf records one frame of an output that is not
 * bound (a user trigger into a buffer of the audio record pool, or of the
 * common pool, or the frame's own buffer when phy_addr[0] and size name
 * one); release_out_buf gives the buffer back. Novatek's NA51103 library
 * has no pull here (HD_ERR_NOT_SUPPORT). AEC and ANR are refused when
 * enabled, as Novatek's (NA51103 has neither); VOLUME is kept.
 */
#include <stdlib.h>
#include <string.h>

#include "hdal_int.h"

static struct hd_acap_cfg *acap;	/* [dev] */
static unsigned char dev_set[HD_AUDIOCAP_DEVS];	/* DEV_CONFIG given before the device was opened */

/* the buffers pull_out_buf took, until release_out_buf */
#define TAKEN_MAX	64
static struct {
	UINTPTR pa;
	unsigned int ddr;
	int resv;		/* kept for a pull in progress */
} taken[TAKEN_MAX];
static pthread_mutex_t taken_lock = PTHREAD_MUTEX_INITIALIZER;

struct hd_acap_cfg *hd_acap_cfg(unsigned int dev)
{
	static struct hd_acap_cfg none;

	if (!acap || dev >= HD_AUDIOCAP_DEVS)
		return &none;
	return &acap[dev];
}

/* path -> device, output (out = ~0u: the control path) */
static int acap_path(HD_PATH_ID path, unsigned int *dev, unsigned int *out)
{
	enum hd_unit u;
	unsigned int in;

	if (!acap || hd_path_split(path, &u, dev, &in, out) < 0 || u != HD_UNIT_AUDIOCAP)
		return -1;
	return 0;
}

static unsigned int max_out(const struct hd_au_hw *hw)
{
	return hw->tdm && hw->chnum ? hw->chnum : 1;
}

HD_RESULT hd_audiocap_init(VOID)
{
	HD_RESULT r;

	if (!hd_common_ready())
		return HD_ERR_UNINIT;
	r = hd_bind_init(HD_UNIT_AUDIOCAP);
	if (r != HD_OK)
		return r == HD_ERR_INIT ? HD_ERR_NG : r;
	acap = calloc(HD_AUDIOCAP_DEVS, sizeof(*acap));
	if (!acap) {
		hd_bind_uninit(HD_UNIT_AUDIOCAP);
		return HD_ERR_NOMEM;
	}
	memset(dev_set, 0, sizeof(dev_set));
	if (hd_chip_au_init() != HD_OK) {
		free(acap);
		acap = NULL;
		hd_bind_uninit(HD_UNIT_AUDIOCAP);
		return HD_ERR_SYS;
	}
	return HD_OK;
}

HD_RESULT hd_audiocap_uninit(VOID)
{
	HD_RESULT r;
	unsigned int d;

	if (!acap)
		return HD_ERR_UNINIT;
	for (d = 0; d < HD_AUDIOCAP_DEVS; d++)
		if (acap[d].nopen)
			hd_chip_au_close(acap[d].fd, acap[d].queue);
	r = hd_bind_uninit(HD_UNIT_AUDIOCAP);
	free(acap);
	acap = NULL;
	hd_chip_au_uninit();
	return r;
}

/*
 * A device's settings when it is opened, as Novatek's library: the input
 * format the kernel has (else 8 kHz 16-bit mono), 1024 samples a frame,
 * every output at the input's rate, AEC / ANR off with its other values,
 * the data pool automatic (640 bytes a frame, 20 frames).
 */
static void acap_defaults(struct hd_acap_cfg *c)
{
	UINT32 rate, bits, mode;
	unsigned int k;

	if (hd_chip_au_get_basic(0, &c->hw, &rate, &bits, &mode) == HD_OK) {
		c->in.sample_rate = rate;
		c->in.sample_bit = bits;
		c->in.mode = mode;
	} else {
		c->in.sample_rate = HD_AUDIO_SR_8000;
		c->in.sample_bit = HD_AUDIO_BIT_WIDTH_16;
		c->in.mode = HD_AUDIO_SOUND_MODE_MONO;
	}
	c->in.frame_sample = 1024;
	for (k = 0; k < HD_AUDIOCAP_PORTS; k++) {
		HD_AUDIOCAP_AEC *a = &c->aec[k];

		c->out[k].sample_rate = c->in.sample_rate;
		a->enabled = FALSE;
		a->leak_estimate_enabled = FALSE;
		a->leak_estimate_value = 62;
		a->noise_cancel_level = -22;
		a->echo_cancel_level = -45;
		a->filter_length = 1;
		a->frame_size = 128;
		a->notch_radius = 500;
		a->lb_channel = HD_AUDIOCAP_LB_CH_LEFT;
		c->anr[k].enabled = FALSE;
		c->anr[k].suppress_level = 1;
		c->anr[k].hpf_cut_off_freq = 1;
		c->anr[k].bias_sensitive = 1;
	}
	if (!dev_set[c - acap]) {
		memset(&c->dev, 0, sizeof(c->dev));
		c->dev.data_pool[0].frame_sample_size = 640;
		c->dev.data_pool[0].counts = HD_AUDIOCAP_SET_COUNT(20, 0);
		c->dev.data_pool[0].max_counts = HD_AUDIOCAP_SET_COUNT(20, 0);
		c->dev.data_pool[0].mode = HD_AUDIOCAP_POOL_AUTO;
	}
	c->volume.volume = 50;
}

HD_RESULT hd_audiocap_open(HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *p_path_id)
{
	unsigned int dev;
	struct hd_acap_cfg *c;
	struct hd_au_hw hw;
	HD_RESULT r;

	if (!p_path_id)
		return HD_ERR_PARAM;
	if (!acap)
		return HD_ERR_UNINIT;
	if (hd_unit_dev(HD_UNIT_AUDIOCAP, HD_GET_DEV(out_id), &dev) < 0)
		return HD_ERR_DEV;
	if (HD_GET_CTRL(out_id) == HD_CTRL)
		return hd_bind_open(HD_UNIT_AUDIOCAP, in_id, out_id, p_path_id);
	if (hd_chip_au_hw(0, dev, &hw) < 0) {
		HDAL_ERR("no audio record device %u", dev);
		return HD_ERR_NG;
	}
	if (HD_GET_DEV(in_id) != HD_GET_DEV(out_id) || !HD_GET_OUT(out_id) ||
	    HD_GET_OUT(out_id) > max_out(&hw))
		return HD_ERR_IO;
	r = hd_bind_open(HD_UNIT_AUDIOCAP, in_id, out_id, p_path_id);
	if (r != HD_OK)
		return r;
	c = &acap[dev];
	if (!c->nopen) {
		HD_AUDIOCAP_DEV_CONFIG dc = c->dev;
		HD_AUDIOCAP_DRV_CONFIG drv = c->drv;

		memset(c, 0, sizeof(*c));
		c->dev = dc;
		c->drv = drv;
		c->hw = hw;
		r = hd_chip_au_open(0, &hw, &c->fd, &c->queue);
		if (r != HD_OK) {
			hd_bind_close(*p_path_id);
			return r;
		}
		acap_defaults(c);
	}
	c->nopen++;
	return HD_OK;
}

HD_RESULT hd_audiocap_close(HD_PATH_ID path_id)
{
	unsigned int dev, out;
	HD_RESULT r;

	if (!acap)
		return HD_ERR_UNINIT;
	if (acap_path(path_id, &dev, &out) < 0)
		return HD_ERR_PATH;
	r = hd_bind_close(path_id);
	if (r == HD_OK && out != ~0u && acap[dev].nopen && !--acap[dev].nopen) {
		hd_chip_au_close(acap[dev].fd, acap[dev].queue);
		acap[dev].fd = 0;
		acap[dev].queue = 0;
		dev_set[dev] = 0;
	}
	return r;
}

HD_RESULT hd_audiocap_bind(HD_OUT_ID out_id, HD_IN_ID dest_in_id)
{
	return hd_bind_bind(HD_UNIT_AUDIOCAP, out_id, dest_in_id);
}

HD_RESULT hd_audiocap_unbind(HD_OUT_ID out_id)
{
	return hd_bind_unbind(HD_UNIT_AUDIOCAP, out_id);
}

HD_RESULT hd_audiocap_start_list(HD_PATH_ID *path_id, UINT num)
{
	return hd_bind_start(HD_UNIT_AUDIOCAP, path_id, num);
}

HD_RESULT hd_audiocap_stop_list(HD_PATH_ID *path_id, UINT num)
{
	return hd_bind_stop(HD_UNIT_AUDIOCAP, path_id, num);
}

HD_RESULT hd_audiocap_start(HD_PATH_ID path_id)
{
	return hd_audiocap_start_list(&path_id, 1);
}

HD_RESULT hd_audiocap_stop(HD_PATH_ID path_id)
{
	return hd_audiocap_stop_list(&path_id, 1);
}

static void syscaps(unsigned int dev, HD_AUDIOCAP_SYSCAPS *s)
{
	struct hd_au_hw hw;
	unsigned int i, n = 1;

	memset(s, 0, sizeof(*s));
	s->dev_id = dev;
	if (hd_chip_au_hw(0, dev, &hw) == 0) {
		s->chip_id = hw.chip;
		n = max_out(&hw);
	}
	s->max_in_count = HD_AUDIOCAP_MAX_IN;
	s->max_out_count = n;
	s->dev_caps = HD_CAPS_DRVCONFIG | HD_AUDIOCAP_DEVCAPS_LINEIN | HD_AUDIOCAP_DEVCAPS_SSP_CONFIG;
	s->in_caps[0] = HD_AUDIO_CAPS_BITS_16 | HD_AUDIO_CAPS_CH_MONO;
	s->support_in_sr[0] = HD_AUDIOCAP_SRCAPS_8000 | HD_AUDIOCAP_SRCAPS_16000 | HD_AUDIOCAP_SRCAPS_32000 |
			      HD_AUDIOCAP_SRCAPS_48000;
	for (i = 0; i < n && i < HD_AUDIOCAP_MAX_OUT; i++) {
		s->out_caps[i] = s->in_caps[0];
		s->support_out_sr[i] = s->support_in_sr[0];
	}
}

HD_RESULT hd_audiocap_set(HD_PATH_ID path_id, HD_AUDIOCAP_PARAM_ID id, VOID *p)
{
	unsigned int dev, out, k;
	struct hd_acap_cfg *c;

	if (!acap)
		return HD_ERR_UNINIT;
	if (acap_path(path_id, &dev, &out) < 0)
		return HD_ERR_NG;
	c = &acap[dev];
	k = out == ~0u ? 0 : out;
	if (id == HD_AUDIOCAP_PARAM_CLEAR_BUF) {
		if (c->nopen)
			hd_chip_usr_stop(c->fd, 1);
		return HD_OK;
	}
	if (!p)
		return HD_ERR_NG;
	switch (id) {
	case HD_AUDIOCAP_PARAM_DEV_CONFIG: {
		const HD_AUDIOCAP_DEV_CONFIG *d = p;
		unsigned int i;

		if (d->data_pool[0].frame_sample_size & 3)
			return HD_ERR_PARAM;
		c->dev = *d;
		/* as the vendor's: a pool's maximum is its count, no minimum */
		for (i = 0; i < HD_AUDIOCAP_MAX_DATA_TYPE; i++) {
			c->dev.data_pool[i].max_counts = c->dev.data_pool[i].counts;
			c->dev.data_pool[i].min_counts = 0;
		}
		if (!c->nopen)
			dev_set[dev] = 1;
		return HD_OK;
	}
	case HD_AUDIOCAP_PARAM_DRV_CONFIG:
		/* NA51103's audio ports come from the device tree: kept only; NA51068 sets the engine up */
		memcpy(&c->drv, p, sizeof(c->drv));
		return hd_chip_au_drv_config(0, p);
	case HD_AUDIOCAP_PARAM_IN: {
		const HD_AUDIOCAP_IN *i = p;
		UINT32 rate, bits, mode;

		if (!i->sample_rate || !i->sample_bit ||
		    (i->mode != HD_AUDIO_SOUND_MODE_MONO && i->mode != HD_AUDIO_SOUND_MODE_STEREO))
			return HD_ERR_PARAM;
		c->in = *i;
		if (c->nopen &&
		    hd_chip_au_set_basic(0, &c->hw, i->sample_rate, i->sample_bit,
					 i->mode == HD_AUDIO_SOUND_MODE_MONO ? 1 : 2, k, 0) != HD_OK &&
		    hd_chip_au_get_basic(0, &c->hw, &rate, &bits, &mode) == HD_OK) {
			c->in.sample_rate = rate;
			c->in.sample_bit = bits;
			c->in.mode = mode;
		}
		return HD_OK;
	}
	case HD_AUDIOCAP_PARAM_OUT: {
		const HD_AUDIOCAP_OUT *o = p;

		if (!o->sample_rate)
			return HD_ERR_PARAM;
		c->out[k] = *o;
		if (c->nopen)
			hd_chip_au_set_basic(0, &c->hw, 0, 0, 0, k, o->sample_rate);
		return HD_OK;
	}
	case HD_AUDIOCAP_PARAM_OUT_AEC:
		if (((const HD_AUDIOCAP_AEC *)p)->enabled)
			return HD_ERR_PARAM;
		c->aec[k] = *(const HD_AUDIOCAP_AEC *)p;
		return HD_OK;
	case HD_AUDIOCAP_PARAM_OUT_ANR:
		if (((const HD_AUDIOCAP_ANR *)p)->enabled)
			return HD_ERR_PARAM;
		c->anr[k] = *(const HD_AUDIOCAP_ANR *)p;
		return HD_OK;
	case HD_AUDIOCAP_PARAM_VOLUME:
		c->volume = *(const HD_AUDIOCAP_VOLUME *)p;
		return HD_OK;
	default:
		return HD_ERR_PARAM;
	}
}

HD_RESULT hd_audiocap_get(HD_PATH_ID path_id, HD_AUDIOCAP_PARAM_ID id, VOID *p)
{
	unsigned int dev, out, k;
	struct hd_acap_cfg *c;

	if (!acap)
		return HD_ERR_UNINIT;
	if (acap_path(path_id, &dev, &out) < 0 || !p)
		return HD_ERR_NG;
	c = &acap[dev];
	k = out == ~0u ? 0 : out;
	switch (id) {
	case HD_AUDIOCAP_PARAM_DEVCOUNT:
		((HD_DEVCOUNT *)p)->max_dev_count = hd_chip_au_count(0);
		return HD_OK;
	case HD_AUDIOCAP_PARAM_SYSCAPS:
		syscaps(dev, p);
		return HD_OK;
	case HD_AUDIOCAP_PARAM_SYSINFO: {
		/* (the vendor's leaves it as it was; filled here) */
		HD_AUDIOCAP_SYSINFO *s = p;
		unsigned int i;

		memset(s, 0, sizeof(*s));
		s->dev_id = dev;
		s->cur_in_sample_rate = c->in.sample_rate;
		s->cur_sample_bit = c->in.sample_bit;
		s->cur_mode = c->in.mode;
		for (i = 0; i < HD_AUDIOCAP_MAX_OUT; i++)
			s->cur_out_sample_rate[i] = c->out[i].sample_rate;
		return HD_OK;
	}
	case HD_AUDIOCAP_PARAM_DEV_CONFIG:
		memcpy(p, &c->dev, sizeof(c->dev));
		return HD_OK;
	case HD_AUDIOCAP_PARAM_DRV_CONFIG:
		memcpy(p, &c->drv, sizeof(c->drv));
		return HD_OK;
	case HD_AUDIOCAP_PARAM_IN:
		memcpy(p, &c->in, sizeof(c->in));
		return HD_OK;
	case HD_AUDIOCAP_PARAM_OUT:
		memcpy(p, &c->out[k], sizeof(c->out[0]));
		return HD_OK;
	case HD_AUDIOCAP_PARAM_OUT_AEC:
		memcpy(p, &c->aec[k], sizeof(c->aec[0]));
		return HD_OK;
	case HD_AUDIOCAP_PARAM_OUT_ANR:
		memcpy(p, &c->anr[k], sizeof(c->anr[0]));
		return HD_OK;
	case HD_AUDIOCAP_PARAM_VOLUME:
		memcpy(p, &c->volume, sizeof(c->volume));
		return HD_OK;
	case HD_AUDIOCAP_PARAM_BUFINFO: {
		/* (the vendor's leaves it as it was) the audio record pool */
		HD_AUDIOCAP_BUFINFO *b = p;
		HD_COMMON_MEM_POOL_INFO pi;

		memset(b, 0, sizeof(*b));
		memset(&pi, 0, sizeof(pi));
		pi.type = HD_COMMON_MEM_AU_ENC_AU_GRAB_OUT_POOL;
		if (hd_chip_pool_info(&pi) == HD_OK) {
			b->buf_info.phy_addr = pi.start_addr;
			b->buf_info.buf_size = pi.blk_size * pi.blk_cnt;
		}
		return HD_OK;
	}
	default:
		return HD_ERR_PARAM;
	}
}

/*
 * One frame of an output that is not bound and running, recorded now (an
 * addition: the vendor's NA51103 library answers HD_ERR_NOT_SUPPORT). The
 * frame: PARAM_IN's samples, bits and mode; its buffer the caller's
 * (phy_addr[0], size) or one taken from the audio record pool (else the
 * common pool) until release_out_buf.
 */
HD_RESULT hd_audiocap_pull_out_buf(HD_PATH_ID path_id, HD_AUDIO_FRAME *f, INT32 wait_ms)
{
	unsigned int dev, out;
	struct hd_acap_cfg *c;
	unsigned int slot = 0;
	HD_RESULT r;
	int own;

	if (!acap)
		return HD_ERR_UNINIT;
	if (acap_path(path_id, &dev, &out) < 0 || out == ~0u)
		return HD_ERR_PATH;
	if (!f)
		return HD_ERR_NULL_PTR;
	c = &acap[dev];
	if (!c->nopen)
		return HD_ERR_NOT_OPEN;
	if (hd_bind_is_running(HD_UNIT_AUDIOCAP, dev, out))
		return HD_ERR_NOT_SUPPORT;
	if (c->pull_busy)
		return HD_ERR_STATE;
	own = f->phy_addr[0] != 0;
	if (!own) {
		/* a buffer taken here must be found by release_out_buf: its entry first */
		pthread_mutex_lock(&taken_lock);
		for (slot = 0; slot < TAKEN_MAX && (taken[slot].pa || taken[slot].resv); slot++)
			;
		if (slot < TAKEN_MAX)
			taken[slot].resv = 1;
		pthread_mutex_unlock(&taken_lock);
		if (slot == TAKEN_MAX) {
			HDAL_ERR("%u buffers pulled and not released", TAKEN_MAX);
			return HD_ERR_NOBUF;
		}
	}
	c->pull_busy = 1;
	r = hd_chip_au_grab(c->fd, c->queue, &c->hw, out, &c->in, f, wait_ms);
	c->pull_busy = 0;
	if (!own) {
		pthread_mutex_lock(&taken_lock);
		taken[slot].resv = 0;
		if (r == HD_OK) {
			taken[slot].pa = f->phy_addr[0];
			taken[slot].ddr = f->ddr_id;
		}
		pthread_mutex_unlock(&taken_lock);
	}
	return r;
}

HD_RESULT hd_audiocap_release_out_buf(HD_PATH_ID path_id, HD_AUDIO_FRAME *f)
{
	unsigned int dev, out, i;
	HD_RESULT r = HD_OK;

	if (!acap)
		return HD_ERR_UNINIT;
	if (acap_path(path_id, &dev, &out) < 0 || out == ~0u)
		return HD_ERR_PATH;
	if (!f)
		return HD_ERR_NULL_PTR;
	if (f->sign != MAKEFOURCC('A', 'F', 'R', 'M'))
		return HD_ERR_SIGN;
	/* a buffer this library took goes back to its pool; the caller's stays the caller's */
	pthread_mutex_lock(&taken_lock);
	for (i = 0; i < TAKEN_MAX; i++) {
		if (taken[i].pa && taken[i].pa == f->phy_addr[0] && taken[i].ddr == f->ddr_id) {
			if (hd_mem_free_blk(taken[i].pa, taken[i].ddr) < 0)
				r = HD_ERR_NG;
			taken[i].pa = 0;
			break;
		}
	}
	pthread_mutex_unlock(&taken_lock);
	return r;
}
