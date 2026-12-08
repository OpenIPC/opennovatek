// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Open HDAL: hd_videoproc. Device n, input 0, outputs 0..15. Settings are
 * kept per device and output and take effect when the bound line is
 * (re)started, as in Novatek's library; unbound, push_in_buf scales one
 * frame into the caller's frame (a user trigger).
 */
#include <stdlib.h>
#include <string.h>
#include <time.h>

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

static void polled_drop(unsigned int dev, unsigned int out);

HD_RESULT hd_videoproc_close(HD_PATH_ID path_id)
{
	unsigned int dev, out;
	int open_out = proc_cfg && proc_path(path_id, &dev, &out) == 0 && out != ~0u && proc_cfg[dev].usr_fd[out];
	HD_RESULT r;

	if (open_out)
		polled_drop(dev, out);
	/* as the vendor's: the vpe's UV swap off (while its minor is the path's) */
	if (open_out)
		hd_chip_vpe_uv_swap_off(dev, out);
	r = hd_bind_close(path_id);
	if (r == HD_OK && proc_path(path_id, &dev, &out) == 0 && out != ~0u) {
		struct hd_proc_cfg *c = &proc_cfg[dev];

		if ((hd_proc_ctrl(c, out) & HD_VIDEOPROC_FUNC_DI) && c->di_fd[out])
			hd_chip_usr_stop(c->di_fd[out], 0);
		c->ctrl[out] = 0;
		memset(&c->pat_sel[out], 0, sizeof(c->pat_sel[out]));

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
	unsigned int dev, out;
	UINT i;

	/* a picture poll_list took goes back while its line still runs */
	for (i = 0; proc_cfg && path_id && i < num; i++)
		if (proc_path(path_id[i], &dev, &out) == 0 && out != ~0u)
			polled_drop(dev, out);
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

/* HD_VIDEOPROC_PARAM_CTRL: the bits NA51103 has */
#define CTRL_BITS	(HD_VIDEOPROC_FUNC_3DNR | HD_VIDEOPROC_FUNC_DI | HD_VIDEOPROC_FUNC_SHARP)

UINT32 hd_proc_ctrl(const struct hd_proc_cfg *c, unsigned int out)
{
	return out < HD_VP_MAX_OUT && c->ctrl[out] ? c->ctrl[out] : c->dev_ctrl;
}

/*
 * The pattern images (HD_VIDEOPROC_PARAM_PATTERN_IMG 1..5): the scaler
 * flow keeps one table for every videoproc; this is what was given to it,
 * for the selections' default crop (the whole image).
 */
static struct {
	HD_DIM dim;
} pat_img[5];

static HD_RESULT pattern_select(struct hd_proc_cfg *c, unsigned int dev, unsigned int out,
				const HD_VIDEOPROC_PATTERN_SELECT *s)
{
	unsigned int idx = s->index & 0xffff;
	const HD_VIDEOPROC_OUT *o = c->out_set[out] ? &c->out[out] : NULL;
	HD_RESULT r;

	if (idx > 5)
		return HD_ERR_NG;
	if (!idx) {
		r = hd_chip_vpe_pattern_sel_set(dev, out, NULL, 0, 0, c->in.pxlfmt, o);
		memset(&c->pat_sel[out], 0, sizeof(c->pat_sel[out]));
		return r;
	}
	c->pat_sel[out] = *s;
	c->pat_sel[out].index = idx;
	/* the vendor's limit: a pattern part of an output wider than 2048 is at least 2050 pixels */
	if (o && o->rect.w > 2048 && s->rect.w && s->rect.w * o->rect.w < 205000)
		return HD_ERR_NG;
	return hd_chip_vpe_pattern_sel_set(dev, out, &c->pat_sel[out], pat_img[idx - 1].dim.w,
					   pat_img[idx - 1].dim.h, c->in.pxlfmt, o);
}

/*
 * As Novatek's NA51103 library, which keeps the settings per output path
 * (this one: IN and the crops per device): a set on the device's ctrl path
 * takes only SCA_WK_BUF there (every vpe of the chip); DEV_CONFIG, IN,
 * IN_CROP and CTRL (for the outputs that have none of their own) are
 * taken too, where the vendor's dereferences NULL. Everything NA51103 has
 * not (FRC, OSG, FUNC_CONFIG, LL_CONFIG, the palette, OUT_EX): HD_ERR_NG.
 */
HD_RESULT hd_videoproc_set(HD_PATH_ID path_id, HD_VIDEOPROC_PARAM_ID id, VOID *p)
{
	unsigned int dev, out;
	struct hd_proc_cfg *c;
	int ctrl;

	if (!p)
		return HD_ERR_NULL_PTR;
	if (!proc_cfg)
		return HD_ERR_UNINIT;
	if (proc_path(path_id, &dev, &out) < 0)
		return HD_ERR_PATH;
	c = &proc_cfg[dev];
	ctrl = out == ~0u;
	switch (id) {
	case HD_VIDEOPROC_PARAM_DEV_CONFIG:
		c->dev = *(HD_VIDEOPROC_DEV_CONFIG *)p;
		c->dev_set = 1;
		return HD_OK;
	case HD_VIDEOPROC_PARAM_CTRL: {
		UINT32 f = ((HD_VIDEOPROC_CTRL *)p)->func;

		if (f & ~CTRL_BITS)
			return HD_ERR_NG;
		if (ctrl)
			c->dev_ctrl = f;
		else
			c->ctrl[out] = f;
		return HD_OK;
	}
	case HD_VIDEOPROC_PARAM_IN:
		c->in = *(HD_VIDEOPROC_IN *)p;
		c->in_set = 1;
		return HD_OK;
	case HD_VIDEOPROC_PARAM_OUT: {
		HD_VIDEOPROC_OUT *o = p;

		if (ctrl)
			return HD_ERR_NG;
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
	case HD_VIDEOPROC_PARAM_PATTERN_IMG: {
		HD_VIDEOPROC_PATTERN_IMG *pi = p;
		unsigned int k = (pi->index - 1) & 0xffff, ddr;

		if (ctrl || k > 4)
			return HD_ERR_NG;
		if (hd_chip_ddr_of_pa(pi->image.phy_addr[0], &ddr) < 0)
			return HD_ERR_PARAM;
		pat_img[k].dim = pi->image.dim;
		return hd_chip_vpe_pattern_img(1, k, pi);
	}
	case HD_VIDEOPROC_PARAM_PATTERN_SELECT:
		if (ctrl)
			return HD_ERR_NG;
		return pattern_select(c, dev, out, p);
	case HD_VIDEOPROC_PARAM_VPEMASK_ATTR:
		/* a mask window of the output's scaler; at once */
		if (ctrl)
			return HD_ERR_NG;
		c->vpemask[out] = *(HD_VIDEOPROC_VPEMASK_ONEINFO *)p;
		return hd_chip_vpe_mask_set(dev, out, &c->vpemask[out]);
	case HD_VIDEOPROC_PARAM_SCA_WK_BUF: {
		HD_VIDEOPROC_SCA_BUF_INFO *b = p;
		unsigned int ddr;

		/* an address of -1: no buffer (not checked) */
		if ((UINT32)b->pbuf_addr != 0xffffffffu && hd_chip_ddr_of_pa(b->pbuf_addr, &ddr) < 0)
			return HD_ERR_PARAM;
		return hd_chip_vpe_sca_buf(1, dev, out, b);
	}
	default:
		/* NA51103 has none of the others (the vendor's -10) */
		return HD_ERR_NG;
	}
}

/*
 * As the vendor's, but for a ctrl path (the vendor's answers HD_ERR_NG to
 * any get there; this one gives the device's DEV_CONFIG, IN, crops, CTRL)
 * and DEVCOUNT (the number of devices; the vendor's: HD_ERR_NG).
 */
HD_RESULT hd_videoproc_get(HD_PATH_ID path_id, HD_VIDEOPROC_PARAM_ID id, VOID *p)
{
	unsigned int dev, out;
	struct hd_proc_cfg *c;
	int ctrl;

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
	ctrl = out == ~0u;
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
		/* as the vendor's: 8 times either way (further down with SCA_WK_BUF) */
		s->max_w_scaleup_ratio = s->max_h_scaleup_ratio = 8;
		s->max_w_scaledown_ratio = s->max_h_scaledown_ratio = 8;
		return HD_OK;
	}
	case HD_VIDEOPROC_PARAM_DEV_CONFIG:
		*(HD_VIDEOPROC_DEV_CONFIG *)p = c->dev;
		return HD_OK;
	case HD_VIDEOPROC_PARAM_CTRL: {
		HD_VIDEOPROC_CTRL *t = p;

		memset(t, 0, sizeof(*t));
		t->func = ctrl ? c->dev_ctrl : hd_proc_ctrl(c, out);
		return HD_OK;
	}
	case HD_VIDEOPROC_PARAM_IN:
		*(HD_VIDEOPROC_IN *)p = c->in;
		return HD_OK;
	case HD_VIDEOPROC_PARAM_OUT:
		if (ctrl)
			return HD_ERR_NG;
		*(HD_VIDEOPROC_OUT *)p = c->out[out];
		return HD_OK;
	case HD_VIDEOPROC_PARAM_IN_CROP:
		*(HD_VIDEOPROC_CROP *)p = c->in_crop;
		return HD_OK;
	case HD_VIDEOPROC_PARAM_IN_CROP_PSR:
		*(HD_VIDEOPROC_CROP *)p = c->in_crop_psr;
		return HD_OK;
	case HD_VIDEOPROC_PARAM_PATTERN_IMG: {
		HD_VIDEOPROC_PATTERN_IMG *pi = p;
		unsigned int k = (pi->index - 1) & 0xffff;

		/* as the vendor's: index comes back as the flow's (0-based) */
		if (ctrl || k > 4)
			return HD_ERR_NG;
		return hd_chip_vpe_pattern_img(0, k, pi);
	}
	case HD_VIDEOPROC_PARAM_PATTERN_SELECT: {
		HD_VIDEOPROC_PATTERN_SELECT *s = p;
		unsigned int idx = s->index & 0xffff;

		if (ctrl || idx < 1 || idx > 5)
			return HD_ERR_NG;
		s->index = idx;
		return hd_chip_vpe_pattern_sel_get(dev, out, s);
	}
	case HD_VIDEOPROC_PARAM_VPEMASK_ATTR: {
		HD_VIDEOPROC_VPEMASK_ONEINFO *m = p;

		/* the window the caller names (mask_idx), as the driver has it */
		if (ctrl || (m->mask_idx & 0xffff) >= 9)
			return HD_ERR_NG;
		return hd_chip_vpe_mask_get(dev, out, m);
	}
	case HD_VIDEOPROC_PARAM_SCA_WK_BUF:
		if (ctrl)
			return HD_ERR_NG;
		return hd_chip_vpe_sca_buf(0, dev, out, p);
	default:
		return HD_ERR_NG;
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
	/* deinterlacing jobs go to the output's di (the vendor's) */
	t->di = (hd_proc_ctrl(c, out) & HD_VIDEOPROC_FUNC_DI) && c->di_fd[out];
	t->sharp = (hd_proc_ctrl(c, out) & HD_VIDEOPROC_FUNC_SHARP) != 0;
	if (t->di)
		t->fd = c->di_fd[out];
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
static HD_RESULT proc_pull(unsigned int dev, unsigned int out, HD_VIDEO_FRAME *f, INT32 wait_ms)
{
	struct hd_trig_vpe t;
	struct hd_line l;
	struct hd_line_buf lb;
	int gid;

	if (proc_running(dev, out, &l, &gid))
		return hd_chip_line_buf(&l, gid, HD_UNIT_VIDEOPROC, &lb) < 0 ? HD_ERR_NG :
		       hd_chip_line_pull(&lb, f, wait_ms);
	trig_of(&proc_cfg[dev], out, &t);
	return hd_chip_vpe_pull(&t, f, wait_ms);
}

/* a pulled picture back: to its running line, or (unbound) its buffer to ms */
static HD_RESULT proc_release(unsigned int dev, unsigned int out, HD_VIDEO_FRAME *f)
{
	struct hd_line l;
	struct hd_line_buf lb;
	int gid;
	HD_RESULT r;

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

static void polled_drop(unsigned int dev, unsigned int out)
{
	struct hd_proc_cfg *c = &proc_cfg[dev];

	if (c->polled_held[out]) {
		c->polled_held[out] = 0;
		proc_release(dev, out, &c->polled[out]);
	}
}

HD_RESULT hd_videoproc_pull_out_buf(HD_PATH_ID path_id, HD_VIDEO_FRAME *f, INT32 wait_ms)
{
	unsigned int dev, out;
	struct hd_proc_cfg *c;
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
	if (c->polled_held[out]) {
		/* the picture poll_list found */
		*f = c->polled[out];
		c->polled_held[out] = 0;
		return HD_OK;
	}
	c->pull_busy[out] = 1;
	r = proc_pull(dev, out, f, wait_ms);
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

	if (!proc_cfg)
		return HD_ERR_UNINIT;
	if (proc_path(path_id, &dev, &out) < 0 || out == ~0u)
		return HD_ERR_PATH;
	if (!f)
		return HD_ERR_PARAM;
	return proc_release(dev, out, f);
}

static unsigned long long hd_now_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (unsigned long long)ts.tv_sec * 1000u + (unsigned long long)ts.tv_nsec / 1000000u;
}

/*
 * Waits until a pull of one of the outputs would return a picture: the
 * scaler's next output on a running line, or the result of a push on an
 * output that is not bound. The picture found is kept and is what that
 * output's next pull_out_buf returns (stop and close give it back). One
 * output: the kernel waits; several: each is tried in turn for up to
 * 20 ms. HD_ERR_TIMEDOUT when none has one within wait_ms (< 0: no limit).
 * (The vendor's NA51103 library asks VPD_POLL for the line's dataout, which
 * a videoproc's line has not: it times out, or, for an output not bound,
 * answers HD_ERR_SYS.)
 */
HD_RESULT hd_videoproc_poll_list(HD_VIDEOPROC_POLL_LIST *p, UINT32 num, INT32 wait_ms)
{
	unsigned int dev[64], out[64];
	unsigned long long end = wait_ms < 0 ? 0 : hd_now_ms() + (unsigned long long)wait_ms;
	UINT32 i;

	if (!p || !num)
		return HD_ERR_PARAM;
	if (num > 64)
		return HD_ERR_NOMEM;
	if (!proc_cfg)
		return HD_ERR_UNINIT;
	for (i = 0; i < num; i++) {
		if (proc_path(p[i].path_id, &dev[i], &out[i]) < 0 || out[i] == ~0u)
			return HD_ERR_PATH;
		if (!proc_cfg[dev[i]].usr_fd[out[i]])
			return HD_ERR_NOT_OPEN;
		p[i].revent.event = FALSE;
	}
	for (;;) {
		HD_RESULT err = HD_OK;
		int any = 0;

		for (i = 0; i < num; i++) {
			struct hd_proc_cfg *c = &proc_cfg[dev[i]];
			HD_RESULT r;
			INT32 slice;

			if (!c->polled_held[out[i]] && !c->pull_busy[out[i]]) {
				/* the time left now, for this pull: 0 once the deadline has passed */
				if (wait_ms < 0) {
					slice = num == 1 ? -1 : 20;
				} else {
					unsigned long long now = hd_now_ms();
					INT32 left = now >= end ? 0 : (INT32)(end - now);

					slice = num == 1 || left < 20 ? left : 20;
				}
				c->pull_busy[out[i]] = 1;
				r = proc_pull(dev[i], out[i], &c->polled[out[i]], slice);
				c->pull_busy[out[i]] = 0;
				if (r == HD_OK)
					c->polled_held[out[i]] = 1;
				else if (r != HD_ERR_TIMEDOUT && err == HD_OK)
					err = r;	/* not "nothing yet": reported if no output has one */
			}
			if (c->polled_held[out[i]]) {
				p[i].revent.event = TRUE;
				any = 1;
			}
		}
		if (any)
			return HD_OK;
		if (err != HD_OK)
			return err;
		if (wait_ms >= 0 && hd_now_ms() >= end)
			return HD_ERR_TIMEDOUT;
	}
}

/*
 * YUV pictures (the videoproc's HD_VIDEOPROC_PARAM_IN, in the caller's
 * memory) into running lines that start at a videoproc with nothing bound
 * into it (videoproc -> videoout: datain, vpe, osg, display, as the
 * vendor's); copied into the line's datain buffer (VPD_PUT_COPY_MULTI_DIN),
 * one call for one kernel graph.
 */
HD_RESULT hd_videoproc_send_list(HD_VIDEOPROC_SEND_LIST *l, UINT32 num, INT32 wait_ms)
{
	struct hd_chip_bs bs[64];
	unsigned int dev, out;
	int graph = -1, gid;
	HD_RESULT r;
	UINT32 i, j;

	if (!l)
		return HD_ERR_PARAM;
	if (num > 64)
		return HD_ERR_NOMEM;
	if (!proc_cfg)
		return HD_ERR_UNINIT;
	memset(bs, 0, num * sizeof(bs[0]));
	hd_bind_lock();
	for (i = 0; i < num; i++) {
		HD_VIDEOPROC_USER_BS *u = &l[i].user_bs;

		if (!l[i].path_id || !u->p_bs_buf || !u->bs_buf_size)
			continue;
		if (proc_path(l[i].path_id, &dev, &out) < 0 || out == ~0u) {
			hd_bind_unlock();
			return HD_ERR_PATH;
		}
		for (j = 0; j < i; j++)
			if (l[j].path_id == l[i].path_id) {
				hd_bind_unlock();
				return HD_ERR_NG;
			}
		if (hd_bind_proc_line(dev, out, &bs[i].line_idx, &gid) < 0) {
			hd_bind_unlock();
			return HD_ERR_PATH;
		}
		if (graph >= 0 && gid != graph) {
			hd_bind_unlock();
			return HD_ERR_NG;
		}
		graph = gid;
		bs[i].graph_id = gid;
		bs[i].buf = u->p_bs_buf;
		bs[i].len = u->bs_buf_size;
		bs[i].time_align = u->time_align;
		bs[i].time_diff = u->time_diff;
		bs[i].timestamp = u->timestamp;
		bs[i].user_flag = u->user_flag;
	}
	hd_bind_unlock();
	if (graph < 0)
		return HD_ERR_NG;
	r = hd_chip_send_bs(bs, num, wait_ms);
	for (i = 0; i < num; i++)
		l[i].retval = l[i].user_bs.retval = r == HD_OK ? 0 : r;
	return r;
}
