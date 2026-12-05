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

/*
 * An output path gets, as with the vendor library, a vpe em fd (its minor:
 * the path's vpe slot, handed out in order of first use), a di em fd and a
 * result queue for its user triggers.
 */
HD_RESULT hd_videoproc_open(HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *p_path_id)
{
	HD_RESULT r = hd_bind_open(HD_UNIT_VIDEOPROC, in_id, out_id, p_path_id);
	unsigned int dev, out;
	int minor;

	if (r == HD_OK && proc_path(*p_path_id, &dev, &out) == 0 && out != ~0u) {
		struct hd_proc_cfg *c = &proc_cfg[dev];

		minor = hd_chip_vpe_minor(dev, out);
		c->usr_fd[out] = minor < 0 ? 0 : hd_chip_usr_fd(0x40, dev >> 9, 0, minor);
		c->di_fd[out] = hd_chip_usr_fd(0x42, dev >> 9, 0, dev % HD_VIDEOPROC_DEVS);
		hd_chip_usr_queue(&c->usr_queue[out]);
		if (!c->usr_fd[out] || !c->usr_queue[out])
			HDAL_ERR("videoproc %u out %u: no user-trigger fd or queue", dev, out);
	}
	return r;
}

HD_RESULT hd_videoproc_close(HD_PATH_ID path_id)
{
	unsigned int dev, out;
	HD_RESULT r = hd_bind_close(path_id);

	if (r == HD_OK && proc_path(path_id, &dev, &out) == 0 && out != ~0u) {
		struct hd_proc_cfg *c = &proc_cfg[dev];

		/* its VPE mask off (the vendor turns off mask window 7 whatever the path's was) */
		if (c->vpemask[out].index) {
			c->vpemask[out].index = 0;
			hd_chip_vpe_mask_set(dev, out, &c->vpemask[out]);
		}
		memset(&c->vpemask[out], 0, sizeof(c->vpemask[out]));
		c->out_set[out] = 0;
		hd_chip_usr_stop(c->usr_fd[out], 0);
		hd_chip_usr_queue_free(c->usr_queue[out]);
		c->usr_fd[out] = c->di_fd[out] = 0;
		c->usr_queue[out] = 0;
	}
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
	case HD_VIDEOPROC_PARAM_IN_CROP_PSR: {
		HD_VIDEOPROC_CROP *cr = id == HD_VIDEOPROC_PARAM_IN_CROP ? &c->in_crop : &c->in_crop_psr;
		HD_VIDEOPROC_CROP n = *(HD_VIDEOPROC_CROP *)p;
		int update;

		if (n.mode != HD_CROP_OFF) {
			if (!n.win.coord.w || !n.win.coord.h)
				return HD_ERR_NG;
			/* the scaler crops on 8 x 2 steps */
			n.win.rect.w = n.win.rect.w >= 8 ? HD_ALIGN_DOWN(n.win.rect.w, 8) : 8;
			n.win.rect.h = n.win.rect.h >= 2 ? HD_ALIGN_DOWN(n.win.rect.h, 2) : 2;
		}
		/* a crop changed while its line runs goes to the kernel at once (same mode only) */
		update = n.mode != HD_CROP_OFF && n.mode == cr->mode;
		*cr = n;
		return update ? hd_bind_update_crop(dev) : HD_OK;
	}
	case HD_VIDEOPROC_PARAM_OUT_EX:
	case HD_VIDEOPROC_PARAM_OUT_EX_CROP:
		return HD_ERR_NG;	/* NA51103: no extension outputs (the vendor's -10) */
	case HD_VIDEOPROC_PARAM_VPEMASK_ATTR:
		/* a mask window of the output's scaler; at once */
		if (out == ~0u)
			return HD_ERR_NG;
		c->vpemask[out] = *(HD_VIDEOPROC_VPEMASK_ONEINFO *)p;
		return hd_chip_vpe_mask_set(dev, out, &c->vpemask[out]);
	case HD_VIDEOPROC_PARAM_IN_STAMP_BUF:
	case HD_VIDEOPROC_PARAM_IN_STAMP_IMG:
	case HD_VIDEOPROC_PARAM_IN_STAMP_ATTR:
	case HD_VIDEOPROC_PARAM_IN_MASK_ATTR:
	case HD_VIDEOPROC_PARAM_IN_MOSAIC_ATTR:
	case HD_VIDEOPROC_PARAM_IN_PALETTE_TABLE:
		return HD_ERR_NG;	/* NA51103: no OSG on a videoproc (the vendor's -10): VPEMASK_ATTR */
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
	case HD_VIDEOPROC_PARAM_OUT_EX:
	case HD_VIDEOPROC_PARAM_OUT_EX_CROP:
		return HD_ERR_NG;
	case HD_VIDEOPROC_PARAM_VPEMASK_ATTR: {
		HD_VIDEOPROC_VPEMASK_ONEINFO *m = p;

		/* the window the caller names (mask_idx), as the driver has it */
		if (out == ~0u || (m->mask_idx & 0xffff) >= 9)
			return HD_ERR_NG;
		return hd_chip_vpe_mask_get(dev, out, m);
	}
	case HD_VIDEOPROC_PARAM_IN_STAMP_BUF:
	case HD_VIDEOPROC_PARAM_IN_STAMP_IMG:
	case HD_VIDEOPROC_PARAM_IN_STAMP_ATTR:
	case HD_VIDEOPROC_PARAM_IN_MASK_ATTR:
	case HD_VIDEOPROC_PARAM_IN_MOSAIC_ATTR:
	case HD_VIDEOPROC_PARAM_IN_PALETTE_TABLE:
		return HD_ERR_NG;
	default:
		return HD_ERR_NOT_SUPPORT;
	}
}

static void trig_of(struct hd_proc_cfg *c, unsigned int out, struct hd_trig_vpe *t)
{
	const HD_VIDEOPROC_OUT *o = &c->out[out];

	memset(t, 0, sizeof(*t));
	t->fd = c->usr_fd[out];
	t->queue = c->usr_queue[out];
	t->in_dim = c->in.dim;
	if (c->in_crop.mode == HD_CROP_ON) {
		/* the crop's coordinates are the input's size */
		t->in_dim = c->in_crop.win.coord;
		t->crop.x = c->in_crop.win.rect.x;
		t->crop.y = c->in_crop.win.rect.y;
		t->crop.w = c->in_crop.win.rect.w;
		t->crop.h = c->in_crop.win.rect.h;
	}
	t->dst = o->rect;
	t->bg = o->bg;
	t->out_fmt = o->pxlfmt;
	t->dir = o->dir;
}

static int proc_running(unsigned int dev, unsigned int out, struct hd_line *l, int *gid)
{
	int r;

	hd_bind_lock();
	r = hd_bind_running_line(HD_UNIT_VIDEOPROC, dev, out, l, gid) == 0;
	hd_bind_unlock();
	return r;
}

/*
 * Unbound: one scaling job from the frame in into outf (or into a buffer
 * of the common pool when outf is NULL): HD_VIDEOPROC_PARAM_IN (or the
 * crop) is the input's size, the crop its source rectangle,
 * HD_VIDEOPROC_PARAM_OUT the destination (rect inside bg, pxlfmt, dir).
 * The result comes with pull_out_buf.
 */
HD_RESULT hd_videoproc_push_in_buf(HD_PATH_ID path_id, HD_VIDEO_FRAME *in, HD_VIDEO_FRAME *outf, INT32 wait_ms)
{
	unsigned int dev, out;
	struct hd_proc_cfg *c;
	struct hd_trig_vpe t;
	struct hd_line l;
	int gid;
	HD_RESULT r;

	if (!proc_cfg)
		return HD_ERR_UNINIT;
	if (proc_path(path_id, &dev, &out) < 0 || out == ~0u)
		return HD_ERR_PATH;
	if (!in)
		return HD_ERR_PARAM;
	c = &proc_cfg[dev];
	/* the vendor library takes the input format from the frame */
	c->in.pxlfmt = in->pxlfmt;
	if (!c->out_set[out] || !c->out[out].bg.w || !c->out[out].bg.h || !c->out[out].pxlfmt)
		return HD_ERR_NG;
	if (proc_running(dev, out, &l, &gid))
		return HD_ERR_NOT_SUPPORT;	/* frames into a running line: not done */
	if (!c->usr_fd[out])
		return HD_ERR_NOT_OPEN;
	if (c->push_busy[out])
		return HD_ERR_STATE;
	c->push_busy[out] = 1;
	in->reserved[0] = path_id;
	trig_of(c, out, &t);
	r = hd_chip_vpe_push(&t, in, outf);
	c->push_busy[out] = 0;
	return r;
}

/* unbound: the result of a push; on a running line: the scaler's next output, held */
HD_RESULT hd_videoproc_pull_out_buf(HD_PATH_ID path_id, HD_VIDEO_FRAME *f, INT32 wait_ms)
{
	unsigned int dev, out;
	struct hd_proc_cfg *c;
	struct hd_trig_vpe t;
	struct hd_line l;
	struct hd_line_buf lb;
	int gid;
	HD_RESULT r;

	if (!proc_cfg)
		return HD_ERR_UNINIT;
	if (proc_path(path_id, &dev, &out) < 0 || out == ~0u)
		return HD_ERR_PATH;
	if (!f)
		return HD_ERR_PARAM;
	c = &proc_cfg[dev];
	if (!c->usr_fd[out])
		return HD_ERR_NOT_OPEN;
	if (c->pull_busy[out])
		return HD_ERR_STATE;
	c->pull_busy[out] = 1;
	if (proc_running(dev, out, &l, &gid)) {
		r = hd_chip_line_buf(&l, gid, HD_UNIT_VIDEOPROC, &lb) < 0 ? HD_ERR_NG :
		    hd_chip_line_pull(&lb, f, wait_ms);
	} else {
		trig_of(c, out, &t);
		r = hd_chip_vpe_pull(&t, f, wait_ms);
	}
	c->pull_busy[out] = 0;
	return r;
}

/*
 * Bound: the held buffer goes back to the line. Unbound: the frame's buffer
 * goes back to ms. (The vendor library returns HD_ERR_NOT_AVAIL here even
 * when that worked; this one returns HD_OK.)
 */
HD_RESULT hd_videoproc_release_out_buf(HD_PATH_ID path_id, HD_VIDEO_FRAME *f)
{
	unsigned int dev, out;
	struct hd_line l;
	struct hd_line_buf lb;
	int gid;
	HD_RESULT r;

	if (!proc_cfg)
		return HD_ERR_UNINIT;
	if (proc_path(path_id, &dev, &out) < 0 || out == ~0u)
		return HD_ERR_PATH;
	if (!f)
		return HD_ERR_PARAM;
	if (proc_running(dev, out, &l, &gid)) {
		if (hd_chip_line_buf(&l, gid, HD_UNIT_VIDEOPROC, &lb) < 0)
			return HD_ERR_NG;
		r = hd_chip_line_release(&lb, f);
		if (r == HD_OK)
			f->phy_addr[0] = 0;
		return r;
	}
	return hd_chip_usr_free(f->phy_addr[0], f->ddr_id) == HD_OK ? HD_OK : HD_ERR_NG;
}

/*
 * YUV frames into, and events out of, lines that start or end at a
 * videoproc (datain / dataout entities). This library builds no such lines
 * (only videodec -> videoproc -> videoout), so no path qualifies.
 */
HD_RESULT hd_videoproc_poll_list(HD_VIDEOPROC_POLL_LIST *p, UINT32 num, INT32 wait_ms)
{
	if (!p)
		return HD_ERR_PARAM;
	if (num > 64)
		return HD_ERR_NOMEM;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_videoproc_send_list(HD_VIDEOPROC_SEND_LIST *l, UINT32 num, INT32 wait_ms)
{
	if (!l)
		return HD_ERR_PARAM;
	if (num > 64)
		return HD_ERR_NOMEM;
	return HD_ERR_NOT_SUPPORT;
}
