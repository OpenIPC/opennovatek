// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Open HDAL: hd_videoproc. Device n, input 0, outputs 0..15. Settings are
 * kept per device and output and take effect when the bound line is
 * (re)started, as in Novatek's library; unbound, push_in_buf scales one
 * frame into the caller's frame (a user trigger).
 */
#include <stdlib.h>
#include <string.h>

#include "hdal_int.h"

static struct hd_proc_cfg *proc_cfg;

struct hd_proc_cfg *hd_proc_cfg(unsigned int dev)
{
	return &proc_cfg[dev < HD_VIDEOPROC_DEVS ? dev : 0];
}

static int proc_path(HD_PATH_ID path, unsigned int *dev, unsigned int *out)
{
	enum hd_unit u;
	unsigned int in;

	if (hd_path_split(path, &u, dev, &in, out) < 0 || u != HD_UNIT_VIDEOPROC)
		return -1;
	return 0;
}

HD_RESULT hd_videoproc_init(VOID)
{
	HD_RESULT r;

	if (!hd_common_ready())
		return HD_ERR_UNINIT;
	r = hd_bind_init(HD_UNIT_VIDEOPROC);
	if (r != HD_OK)
		return r == HD_ERR_INIT ? HD_ERR_NG : r;
	proc_cfg = calloc(HD_VIDEOPROC_DEVS, sizeof(*proc_cfg));
	if (!proc_cfg) {
		hd_bind_uninit(HD_UNIT_VIDEOPROC);
		return HD_ERR_NOMEM;
	}
	return HD_OK;
}

HD_RESULT hd_videoproc_uninit(VOID)
{
	HD_RESULT r = hd_bind_uninit(HD_UNIT_VIDEOPROC);

	free(proc_cfg);
	proc_cfg = NULL;
	return r;
}

HD_RESULT hd_videoproc_open(HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *p_path_id)
{
	return hd_bind_open(HD_UNIT_VIDEOPROC, in_id, out_id, p_path_id);
}

HD_RESULT hd_videoproc_close(HD_PATH_ID path_id)
{
	unsigned int dev, out;
	HD_RESULT r = hd_bind_close(path_id);

	if (r == HD_OK && proc_path(path_id, &dev, &out) == 0 && out != ~0u)
		proc_cfg[dev].out_set[out] = 0;
	return r;
}

HD_RESULT hd_videoproc_bind(HD_OUT_ID out_id, HD_IN_ID dest_in_id)
{
	return hd_bind_bind(HD_UNIT_VIDEOPROC, out_id, dest_in_id);
}

HD_RESULT hd_videoproc_unbind(HD_OUT_ID out_id)
{
	return hd_bind_unbind(HD_UNIT_VIDEOPROC, out_id);
}

HD_RESULT hd_videoproc_start_list(HD_PATH_ID *path_id, UINT num)
{
	return hd_bind_start(HD_UNIT_VIDEOPROC, path_id, num);
}

HD_RESULT hd_videoproc_stop_list(HD_PATH_ID *path_id, UINT num)
{
	return hd_bind_stop(HD_UNIT_VIDEOPROC, path_id, num);
}

HD_RESULT hd_videoproc_start(HD_PATH_ID path_id)
{
	return hd_videoproc_start_list(&path_id, 1);
}

HD_RESULT hd_videoproc_stop(HD_PATH_ID path_id)
{
	return hd_videoproc_stop_list(&path_id, 1);
}

HD_RESULT hd_videoproc_set(HD_PATH_ID path_id, HD_VIDEOPROC_PARAM_ID id, VOID *p)
{
	unsigned int dev, out;
	struct hd_proc_cfg *c;

	if (!p)
		return HD_ERR_NULL_PTR;
	if (!proc_cfg)
		return HD_ERR_UNINIT;
	if (proc_path(path_id, &dev, &out) < 0)
		return HD_ERR_PATH;
	c = &proc_cfg[dev];
	switch (id) {
	case HD_VIDEOPROC_PARAM_DEV_CONFIG:
		c->dev = *(HD_VIDEOPROC_DEV_CONFIG *)p;
		c->dev_set = 1;
		return HD_OK;
	case HD_VIDEOPROC_PARAM_IN:
		c->in = *(HD_VIDEOPROC_IN *)p;
		c->in_set = 1;
		return HD_OK;
	case HD_VIDEOPROC_PARAM_OUT: {
		HD_VIDEOPROC_OUT *o = p;

		if (out == ~0u)
			return HD_ERR_PATH;
		if (o->rect.w && (o->rect.x + o->rect.w > o->bg.w || o->rect.y + o->rect.h > o->bg.h))
			return HD_ERR_PARAM;
		c->out[out] = *o;
		c->out_set[out] = 1;
		return HD_OK;
	}
	case HD_VIDEOPROC_PARAM_IN_CROP:
		c->in_crop = *(HD_VIDEOPROC_CROP *)p;
		return HD_OK;
	case HD_VIDEOPROC_PARAM_IN_CROP_PSR:
		c->in_crop_psr = *(HD_VIDEOPROC_CROP *)p;
		return HD_OK;
	case HD_VIDEOPROC_PARAM_CTRL:
	case HD_VIDEOPROC_PARAM_IN_FRC:
	case HD_VIDEOPROC_PARAM_OUT_FRC:
	case HD_VIDEOPROC_PARAM_FUNC_CONFIG:
		return HD_OK;	/* accepted; no effect in this library yet */
	default:
		return HD_ERR_NOT_SUPPORT;
	}
}

HD_RESULT hd_videoproc_get(HD_PATH_ID path_id, HD_VIDEOPROC_PARAM_ID id, VOID *p)
{
	unsigned int dev, out;
	struct hd_proc_cfg *c;

	if (!p)
		return HD_ERR_NULL_PTR;
	if (id == HD_VIDEOPROC_PARAM_DEVCOUNT) {
		((HD_DEVCOUNT *)p)->max_dev_count = HD_VIDEOPROC_DEVS;
		return HD_OK;
	}
	if (!proc_cfg)
		return HD_ERR_UNINIT;
	if (proc_path(path_id, &dev, &out) < 0)
		return HD_ERR_PATH;
	c = &proc_cfg[dev];
	switch (id) {
	case HD_VIDEOPROC_PARAM_SYSCAPS: {
		HD_VIDEOPROC_SYSCAPS *s = p;

		memset(s, 0, sizeof(*s));
		s->dev_id = HD_DAL_VIDEOPROC(dev);
		s->max_in_count = 1;
		s->max_out_count = HD_VP_MAX_OUT;
		s->in_caps[0] = HD_VIDEO_CAPS_YUV420 | HD_VIDEO_CAPS_YUV422 | HD_VIDEO_CAPS_CROP_WIN;
		for (out = 0; out < HD_VP_MAX_OUT; out++)
			s->out_caps[out] = HD_VIDEO_CAPS_YUV420 | HD_VIDEO_CAPS_YUV422 |
					   HD_VIDEO_CAPS_SCALE_UP | HD_VIDEO_CAPS_SCALE_DOWN;
		s->max_w_scaleup_ratio = s->max_h_scaleup_ratio = 32;
		s->max_w_scaledown_ratio = s->max_h_scaledown_ratio = 32;
		return HD_OK;
	}
	case HD_VIDEOPROC_PARAM_DEV_CONFIG:
		*(HD_VIDEOPROC_DEV_CONFIG *)p = c->dev;
		return HD_OK;
	case HD_VIDEOPROC_PARAM_IN:
		*(HD_VIDEOPROC_IN *)p = c->in;
		return HD_OK;
	case HD_VIDEOPROC_PARAM_OUT:
		if (out == ~0u)
			return HD_ERR_PATH;
		*(HD_VIDEOPROC_OUT *)p = c->out[out];
		return HD_OK;
	case HD_VIDEOPROC_PARAM_IN_CROP:
		*(HD_VIDEOPROC_CROP *)p = c->in_crop;
		return HD_OK;
	case HD_VIDEOPROC_PARAM_IN_CROP_PSR:
		*(HD_VIDEOPROC_CROP *)p = c->in_crop_psr;
		return HD_OK;
	default:
		return HD_ERR_NOT_SUPPORT;
	}
}

HD_RESULT hd_videoproc_push_in_buf(HD_PATH_ID path_id, HD_VIDEO_FRAME *in, HD_VIDEO_FRAME *outf, INT32 wait_ms)
{
	unsigned int dev, out;

	if (!in || !outf)
		return HD_ERR_NULL_PTR;
	if (proc_path(path_id, &dev, &out) < 0 || out == ~0u)
		return HD_ERR_PATH;
	return hd_chip_trigger_vpe(dev, out, in, outf, wait_ms);
}

HD_RESULT hd_videoproc_pull_out_buf(HD_PATH_ID path_id, HD_VIDEO_FRAME *f, INT32 wait_ms)
{
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videoproc_release_out_buf(HD_PATH_ID path_id, HD_VIDEO_FRAME *f)
{
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videoproc_poll_list(HD_VIDEOPROC_POLL_LIST *p, UINT32 num, INT32 wait_ms)
{
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videoproc_send_list(HD_VIDEOPROC_SEND_LIST *l, UINT32 num, INT32 wait_ms)
{
	return HD_ERR_NOT_SUPPORT;
}
