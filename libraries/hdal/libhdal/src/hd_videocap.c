// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Open HDAL: hd_videocap, the video capture of a DVR (NA51103: the VCAP316
 * block, its AHD inputs behind the board's decoder chip).
 *
 * The capture host is set up through hd_videocap_drv_set (a board's
 * module_init does it: the host's VI modes, each VI's interface, each
 * channel's norm and VCH id); its channels then appear in the platform
 * information, and videocap device n is the channel whose VCH id is n, with
 * as many output paths as the channel has scalers (4). An output path's
 * settings (PATH_CONFIG, OUT, IN_CROP) take effect when its bound line
 * (videocap -> videoproc -> videoout / videoenc, or videocap -> videoenc)
 * is (re)started, as in Novatek's library. pull_out_buf gives the picture a
 * running path made (the capture entity's next output, until
 * release_out_buf), or, on a path that is not running, captures one picture
 * into the frame's buffer (a user trigger).
 */
#include <stdlib.h>
#include <string.h>

#include "hdal_int.h"

static struct hd_cap_path *cap_paths;	/* [dev][out] */
static HD_VIDEOCAP_MD_STATUS md_status[HD_VIDEOCAP_DEVS];

struct hd_cap_path *hd_cap_path(unsigned int dev, unsigned int out)
{
	static struct hd_cap_path none;

	if (!cap_paths || dev >= HD_VIDEOCAP_DEVS || out >= HD_VIDEOCAP_PORTS)
		return &none;
	return &cap_paths[dev * HD_VIDEOCAP_PORTS + out];
}

int hd_cap_lv_line(const struct hd_line *l)
{
	return l->nr == 3 && l->m[0].unit == HD_UNIT_VIDEOCAP && l->m[2].unit == HD_UNIT_VIDEOOUT;
}

int hd_cap_lv_changed(const struct hd_line *l)
{
	const struct hd_cap_path *c;

	if (!hd_cap_lv_line(l))
		return 0;
	c = hd_cap_path(l->m[0].dev, l->m[0].out);
	return c->applied.w && (c->applied.w != c->out.dim.w || c->applied.h != c->out.dim.h);
}

void hd_cap_lv_applied(const struct hd_line *l)
{
	struct hd_cap_path *c;

	if (!hd_cap_lv_line(l))
		return;
	c = hd_cap_path(l->m[0].dev, l->m[0].out);
	c->applied = c->out.dim;
}

/*
 * Privacy masks: a channel's mask paths HD_VIDEOCAP_OUT(dev, HD_MASK(i))
 * (output bytes 0xc2.. on NA51103, 0xe2.. on NA51068: hd_chip.h), VCAP316's
 * mask windows. A mask shows as soon as its attributes are set (as the
 * vendor's); stop / start turn it off and on, close off.
 */
#define CAP_MASKS	HD_MASK_NUM
#define CAP_MASK_PORT0	(HD_MASK_BASE + 1)

static struct {
	unsigned char opened;
	HD_OSG_MASK_ATTR attr;
} cap_mask[HD_VIDEOCAP_DEVS][CAP_MASKS];

/* a mask path: device and window */
static int cap_mask_of(HD_PATH_ID path, unsigned int *dev, unsigned int *win)
{
	unsigned int out = HD_GET_OUT(path);

	if (HD_GET_CTRL(path) == HD_CTRL || out < CAP_MASK_PORT0 || out >= CAP_MASK_PORT0 + CAP_MASKS ||
	    hd_unit_dev(HD_UNIT_VIDEOCAP, HD_GET_DEV(path), dev) < 0 || *dev >= HD_VIDEOCAP_DEVS)
		return -1;
	*win = out - CAP_MASK_PORT0;
	return 0;
}

static HD_RESULT cap_mask_start(HD_PATH_ID path, int start)
{
	unsigned int dev, win;

	if (cap_mask_of(path, &dev, &win) < 0 || !cap_mask[dev][win].opened)
		return HD_ERR_PATH;
	return hd_chip_cap_mask_enable(dev, win, start);
}

/* path -> device, output (out = ~0u: the control path) */
static int cap_path_of(HD_PATH_ID path, unsigned int *dev, unsigned int *out)
{
	enum hd_unit u;
	unsigned int in;

	if (hd_path_split(path, &u, dev, &in, out) < 0 || u != HD_UNIT_VIDEOCAP)
		return -1;
	return 0;
}

/* is the path (or the device, for a control path) open */
static int cap_opened(unsigned int dev, unsigned int out)
{
	struct hd_port *p;
	unsigned int o;

	if (out != ~0u)
		return (p = hd_port_out(HD_UNIT_VIDEOCAP, dev, out)) && p->opened;
	for (o = 0; o < HD_VIDEOCAP_PORTS; o++)
		if ((p = hd_port_out(HD_UNIT_VIDEOCAP, dev, o)) && p->opened)
			return 1;
	return 0;
}

HD_RESULT hd_videocap_init(VOID)
{
	HD_RESULT r;

	if (!hd_common_ready())
		return HD_ERR_UNINIT;
	r = hd_bind_init(HD_UNIT_VIDEOCAP);
	if (r != HD_OK)
		return r == HD_ERR_INIT ? HD_ERR_NG : r;
	cap_paths = calloc(HD_VIDEOCAP_DEVS * HD_VIDEOCAP_PORTS, sizeof(*cap_paths));
	if (!cap_paths) {
		hd_bind_uninit(HD_UNIT_VIDEOCAP);
		return HD_ERR_NOMEM;
	}
	memset(md_status, 0, sizeof(md_status));
	/* the capture host's limits (HW_LIMIT, HW_ABILITY) */
	if (hd_chip_cap_open() != HD_OK) {
		hd_videocap_uninit();
		return HD_ERR_NG;
	}
	return HD_OK;
}

HD_RESULT hd_videocap_uninit(VOID)
{
	HD_RESULT r = hd_bind_uninit(HD_UNIT_VIDEOCAP);

	free(cap_paths);
	cap_paths = NULL;
	hd_chip_cap_close();
	return r;
}

/* the capture host and its VIs (no hd_videocap_init needed, as the vendor's) */
HD_RESULT hd_videocap_drv_set(HD_VIDEOCAP_DRV_PARAM_ID id, VOID *p)
{
	if (!p)
		return HD_ERR_NULL_PTR;
	switch (id) {
	case HD_VIDEOCAP_DRV_PARAM_INIT_HOST:
	case HD_VIDEOCAP_DRV_PARAM_UNINIT_HOST:
	case HD_VIDEOCAP_DRV_PARAM_REGISTER_VI:
	case HD_VIDEOCAP_DRV_PARAM_DEREGISTER_VI:
	case HD_VIDEOCAP_DRV_PARAM_VI_VPORT:
	case HD_VIDEOCAP_DRV_PARAM_VI_CH_PARAM:
	case HD_VIDEOCAP_DRV_PARAM_VI_CH_NORM:
	case HD_VIDEOCAP_DRV_PARAM_VI_CH_NORM3:
		return hd_chip_cap_drv(id, p, 1);
	default:
		return HD_ERR_NOT_SUPPORT;
	}
}

HD_RESULT hd_videocap_drv_get(HD_VIDEOCAP_DRV_PARAM_ID id, VOID *p)
{
	if (!p)
		return HD_ERR_NULL_PTR;
	switch (id) {
	case HD_VIDEOCAP_DRV_PARAM_GET_VI:
	case HD_VIDEOCAP_DRV_PARAM_VI_VPORT:
	case HD_VIDEOCAP_DRV_PARAM_VI_CH_PARAM:
	case HD_VIDEOCAP_DRV_PARAM_VI_CH_NORM:
		return hd_chip_cap_drv(id, p, 0);
	default:
		return HD_ERR_NOT_SUPPORT;
	}
}

/*
 * A device is a capture channel of the platform (HD_ERR_NOT_AVAIL if not,
 * or if the output is past its paths). Each output path gets the capture's
 * em fd for its user triggers and a result queue, as with the vendor
 * library.
 */
HD_RESULT hd_videocap_open(HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *p_path_id)
{
	struct hd_cap_info ci;
	unsigned int dev, out;
	HD_RESULT r;

	if (!p_path_id)
		return HD_ERR_NULL_PTR;
	if (!cap_paths)
		return HD_ERR_UNINIT;
	if (hd_unit_dev(HD_UNIT_VIDEOCAP, HD_GET_DEV(out_id), &dev) < 0)
		return HD_ERR_DEV;
	if (cap_mask_of(out_id, &dev, &out) == 0) {
		if (hd_chip_cap_info(dev, &ci, 1) < 0)
			return HD_ERR_NOT_AVAIL;
		*p_path_id = (HD_GET_DEV(out_id) << 16) | (HD_GET_IN(in_id) << 8) | HD_GET_OUT(out_id);
		if (cap_mask[dev][out].opened)
			return HD_ERR_ALREADY_OPEN;
		cap_mask[dev][out].opened = 1;
		return HD_OK;
	}
	memset(&ci, 0, sizeof(ci));
	if (HD_GET_CTRL(out_id) != HD_CTRL) {
		if (hd_chip_cap_info(dev, &ci, 1) < 0)
			return HD_ERR_NOT_AVAIL;
		if (!HD_GET_OUT(out_id) || HD_GET_OUT(out_id) - 1 >= ci.paths)
			return HD_ERR_NOT_AVAIL;
	}
	r = hd_bind_open(HD_UNIT_VIDEOCAP, in_id, out_id, p_path_id);
	if (r == HD_OK && cap_path_of(*p_path_id, &dev, &out) == 0 && out != ~0u) {
		struct hd_cap_path *c = hd_cap_path(dev, out);

		memset(c, 0, sizeof(*c));
		c->usr_fd = hd_chip_usr_fd(0x10, ci.chip, ci.engine, ci.minor + out);
		hd_chip_usr_queue(&c->usr_queue);
		if (!c->usr_fd || !c->usr_queue)
			HDAL_ERR("videocap %u out %u: no user-trigger fd or queue", dev, out);
	}
	return r;
}

HD_RESULT hd_videocap_close(HD_PATH_ID path_id)
{
	unsigned int dev, out;
	HD_RESULT r;

	if (!cap_paths)
		return HD_ERR_UNINIT;
	if (cap_mask_of(path_id, &dev, &out) == 0) {
		if (!cap_mask[dev][out].opened)
			return HD_ERR_NOT_OPEN;
		hd_chip_cap_mask_enable(dev, out, 0);
		memset(&cap_mask[dev][out], 0, sizeof(cap_mask[dev][out]));
		return HD_OK;
	}
	if (cap_path_of(path_id, &dev, &out) < 0)
		return HD_ERR_PATH;
	if (out != ~0u && hd_cap_path(dev, out)->pull_busy)
		return HD_ERR_STATE;
	r = hd_bind_close(path_id);
	if (r == HD_OK && out != ~0u) {
		struct hd_cap_path *c = hd_cap_path(dev, out);

		hd_chip_usr_stop(c->usr_fd, 0);
		hd_chip_usr_queue_free(c->usr_queue);
		memset(c, 0, sizeof(*c));
	}
	return r;
}

HD_RESULT hd_videocap_bind(HD_OUT_ID out_id, HD_IN_ID dest_in_id)
{
	return hd_bind_bind(HD_UNIT_VIDEOCAP, out_id, dest_in_id);
}

HD_RESULT hd_videocap_unbind(HD_OUT_ID out_id)
{
	return hd_bind_unbind(HD_UNIT_VIDEOCAP, out_id);
}

/* the channels' paths through the graph, the mask paths straight to the capture */
static HD_RESULT start_stop(HD_PATH_ID *path_id, UINT num, int start)
{
	HD_PATH_ID *lines;
	unsigned int dev, win;
	UINT i, n = 0;
	HD_RESULT r = HD_OK, rm;

	if (!path_id)
		return HD_ERR_NULL_PTR;
	lines = malloc((num ? num : 1) * sizeof(*lines));
	if (!lines)
		return HD_ERR_NOMEM;
	for (i = 0; i < num; i++)
		if (cap_mask_of(path_id[i], &dev, &win) < 0)
			lines[n++] = path_id[i];
	if (n || !num)
		r = start ? hd_bind_start(HD_UNIT_VIDEOCAP, lines, n) : hd_bind_stop(HD_UNIT_VIDEOCAP, lines, n);
	free(lines);
	for (i = 0; i < num && r == HD_OK; i++)
		if (cap_mask_of(path_id[i], &dev, &win) == 0 && (rm = cap_mask_start(path_id[i], start)) != HD_OK)
			r = rm;
	return r;
}

HD_RESULT hd_videocap_start_list(HD_PATH_ID *path_id, UINT num)
{
	return start_stop(path_id, num, 1);
}

HD_RESULT hd_videocap_stop_list(HD_PATH_ID *path_id, UINT num)
{
	return start_stop(path_id, num, 0);
}

HD_RESULT hd_videocap_start(HD_PATH_ID path_id)
{
	return hd_videocap_start_list(&path_id, 1);
}

HD_RESULT hd_videocap_stop(HD_PATH_ID path_id)
{
	return hd_videocap_stop_list(&path_id, 1);
}

/* the output's size: its scaler shrinks at most ratio_h x ratio_v (vendor: HD_ERR_NG) */
static HD_RESULT check_out(unsigned int dev, const HD_VIDEOCAP_OUT *o)
{
	struct hd_cap_limits lim;
	struct hd_cap_info ci;

	hd_chip_cap_limits(&lim);
	if (hd_chip_cap_info(dev, &ci, 0) == 0 &&
	    (ci.w > lim.ratio_h * o->dim.w || ci.h > lim.ratio_v * o->dim.h)) {
		HDAL_ERR("videocap %u: %ux%u from %ux%u is past the scaler (1/%u, 1/%u)", dev,
			 (unsigned)o->dim.w, (unsigned)o->dim.h, ci.w, ci.h, lim.ratio_h, lim.ratio_v);
		return HD_ERR_NG;
	}
	if (!o->dim.w || !o->dim.h || !hd_chip_cap_fmt_ok(o->pxlfmt) || (ci.max_w && o->dim.w > ci.max_w)) {
		HDAL_ERR("videocap %u: output %ux%u format %#x refused", dev, (unsigned)o->dim.w,
			 (unsigned)o->dim.h, (unsigned)o->pxlfmt);
		return HD_ERR_NG;
	}
	return HD_OK;
}

HD_RESULT hd_videocap_set(HD_PATH_ID path_id, HD_VIDEOCAP_PARAM_ID id, VOID *p)
{
	unsigned int dev, out, k;
	struct hd_cap_path *c;

	if (!p)
		return HD_ERR_NULL_PTR;
	if (!cap_paths)
		return HD_ERR_UNINIT;
	if (cap_mask_of(path_id, &dev, &out) == 0) {
		HD_RESULT r;

		if (!cap_mask[dev][out].opened || id != HD_VIDEOCAP_PARAM_OUT_MASK_ATTR)
			return HD_ERR_NG;
		r = hd_chip_cap_mask_set(dev, out, p);
		if (r == HD_OK)
			cap_mask[dev][out].attr = *(HD_OSG_MASK_ATTR *)p;
		return r;
	}
	if (cap_path_of(path_id, &dev, &out) < 0)
		return HD_ERR_NG;
	if (!cap_opened(dev, out))
		return HD_ERR_NG;
	c = hd_cap_path(dev, out);
	switch (id) {
	case HD_VIDEOCAP_PARAM_PATH_CONFIG: {
		const HD_VIDEOCAP_PATH_CONFIG *pc = p;

		if (out == ~0u)
			return HD_ERR_NG;
		/* the pools' DDR, counts and mode (the vendor library keeps no more of them) */
		for (k = 0; k < HD_VIDEOCAP_MAX_DATA_TYPE; k++) {
			memset(&c->pool[k], 0, sizeof(c->pool[k]));
			c->pool[k].ddr_id = pc->data_pool[k].ddr_id;
			c->pool[k].counts = pc->data_pool[k].counts;
			c->pool[k].max_counts = pc->data_pool[k].max_counts;
			c->pool[k].min_counts = pc->data_pool[k].min_counts;
			c->pool[k].mode = pc->data_pool[k].mode;
		}
		c->pool_set = 1;
		return HD_OK;
	}
	case HD_VIDEOCAP_PARAM_IN_CROP: {
		const HD_VIDEOCAP_CROP *cr = p;
		struct hd_cap_limits lim;

		if (out == ~0u)
			return HD_ERR_NG;
		if ((UINT32)cr->mode > HD_CROP_ON)
			return HD_ERR_NOT_SUPPORT;
		c->crop.mode = cr->mode;
		c->crop.win = cr->win;
		hd_chip_cap_limits(&lim);
		if (cr->mode == HD_CROP_ON &&
		    ((UINT32)cr->win.rect.w < lim.crop_wmin || (UINT32)cr->win.rect.w > lim.crop_wmax ||
		     (UINT32)cr->win.rect.h < lim.crop_hmin || (UINT32)cr->win.rect.h > lim.crop_hmax)) {
			HDAL_ERR("videocap %u: crop %ux%u out of %u..%u x %u..%u", dev, (unsigned)cr->win.rect.w,
				 (unsigned)cr->win.rect.h, lim.crop_wmin, lim.crop_wmax, lim.crop_hmin, lim.crop_hmax);
			return HD_ERR_NG;
		}
		return HD_OK;
	}
	case HD_VIDEOCAP_PARAM_OUT: {
		const HD_VIDEOCAP_OUT *o = p;
		HD_VIDEOCAP_OUT n = c->out;

		if (out == ~0u)
			return HD_ERR_NG;
		/* a zero size keeps the one set before */
		if (o->dim.w && o->dim.h)
			n.dim = o->dim;
		n.pxlfmt = o->pxlfmt;
		n.dir = o->dir;
		n.frc = o->frc;
		n.depth = o->depth;
		if (check_out(dev, &n) != HD_OK)
			return HD_ERR_NG;
		c->out = n;
		c->out_set = 1;
		return HD_OK;
	}
	case HD_VIDEOCAP_PARAM_IN:
		/* the input's size is the output's (as the vendor library) */
		if (out == ~0u)
			return HD_ERR_NG;
		c->out.dim = ((const HD_VIDEOCAP_IN *)p)->dim;
		return HD_OK;
	case HD_VIDEOCAP_PARAM_OUT_MD_STATUS:
		if (out != ~0u)
			return HD_ERR_NG;
		md_status[dev] = *(const HD_VIDEOCAP_MD_STATUS *)p;
		return HD_OK;
	case HD_VIDEOCAP_PARAM_IN_PALETTE_TABLE:	/* the channel's mask palette */
		return hd_chip_cap_palette(dev, p, 1);
	case HD_VIDEOCAP_PARAM_OUT_MASK_ATTR:
		return HD_ERR_NG;	/* on a mask path */
	case HD_VIDEOCAP_PARAM_OUT_CROP:
		HDAL_ERR("videocap: HD_VIDEOCAP_PARAM_OUT_CROP: use HD_VIDEOCAP_PARAM_IN_CROP");
		return HD_ERR_NG;
	default:
		return HD_ERR_NG;
	}
}

HD_RESULT hd_videocap_get(HD_PATH_ID path_id, HD_VIDEOCAP_PARAM_ID id, VOID *p)
{
	unsigned int dev, out, k;
	struct hd_cap_path *c;
	struct hd_cap_info ci;

	if (!p)
		return HD_ERR_NULL_PTR;
	if (!cap_paths)
		return HD_ERR_UNINIT;
	if (cap_mask_of(path_id, &dev, &out) == 0) {
		if (!cap_mask[dev][out].opened || id != HD_VIDEOCAP_PARAM_OUT_MASK_ATTR)
			return HD_ERR_NG;
		*(HD_OSG_MASK_ATTR *)p = cap_mask[dev][out].attr;
		return HD_OK;
	}
	if (cap_path_of(path_id, &dev, &out) < 0)
		return HD_ERR_NG;
	if (!cap_opened(dev, out))
		return HD_ERR_NG;
	c = hd_cap_path(dev, out);
	switch (id) {
	case HD_VIDEOCAP_PARAM_DEVCOUNT:
		/* as the vendor library: the highest capture channel index */
		*(UINT32 *)p = hd_chip_cap_last(1);
		return HD_OK;
	case HD_VIDEOCAP_PARAM_SYSCAPS: {
		HD_VIDEOCAP_SYSCAPS *s = p;

		if (hd_chip_cap_info(dev, &ci, 1) < 0)
			return HD_ERR_NOT_AVAIL;
		s->dev_id = HD_DAL_VIDEOCAP(dev);
		s->chip_id = ci.chip;
		s->max_in_count = HD_VIDEOCAP_MAX_IN;
		s->max_out_count = ci.paths;
		s->dev_caps = 0;
		s->in_caps[0] = 0;
		for (k = 0; k < ci.paths && k < HD_VIDEOCAP_MAX_OUT; k++)
			s->out_caps[k] = 0xb160;	/* the vendor library's */
		s->max_dim.w = ci.w;
		s->max_dim.h = ci.h;
		s->max_frame_rate = ci.fps;
		s->max_w_scaleup = ci.max_w;
		return HD_OK;
	}
	case HD_VIDEOCAP_PARAM_SYSINFO: {
		HD_VIDEOCAP_SYSINFO *s = p;

		if (hd_chip_cap_info(dev, &ci, 1) < 0)
			return HD_ERR_NOT_AVAIL;
		s->dev_id = HD_DAL_VIDEOCAP(dev);
		for (k = 0; k < ci.paths && k < HD_VIDEOCAP_MAX_OUT; k++)
			s->cur_fps[k] = ci.fps;
		return HD_OK;
	}
	case HD_VIDEOCAP_PARAM_PATH_CONFIG: {
		HD_VIDEOCAP_PATH_CONFIG *pc = p;

		if (out == ~0u)
			return HD_ERR_NG;
		memset(pc, 0, sizeof(*pc));
		for (k = 0; k < HD_VIDEOCAP_MAX_DATA_TYPE; k++)
			pc->data_pool[k] = c->pool[k];
		return HD_OK;
	}
	case HD_VIDEOCAP_PARAM_IN_CROP: {
		HD_VIDEOCAP_CROP *cr = p;

		if (out == ~0u)
			return HD_ERR_NG;
		cr->mode = c->crop.mode;
		cr->win = c->crop.win;
		return HD_OK;
	}
	case HD_VIDEOCAP_PARAM_OUT:
		if (out == ~0u)
			return HD_ERR_NG;
		*(HD_VIDEOCAP_OUT *)p = c->out;
		return HD_OK;
	case HD_VIDEOCAP_PARAM_IN_PALETTE_TABLE:
		return hd_chip_cap_palette(dev, p, 0);
	case HD_VIDEOCAP_PARAM_OUT_MASK_ATTR:
		return HD_ERR_NG;	/* on a mask path */
	default:
		return HD_ERR_PARAM;
	}
}

/* is the path on a running line (its graph id and line) */
static int cap_running(unsigned int dev, unsigned int out, struct hd_line *l, int *gid)
{
	int r;

	hd_bind_lock();
	r = hd_bind_running_line(HD_UNIT_VIDEOCAP, dev, out, l, gid) == 0;
	hd_bind_unlock();
	return r;
}

/*
 * The buffer the next pull_out_buf captures into, when its own frame names
 * none (the vendor library keeps one such buffer for all paths and refuses
 * a pull whose frame has none; this one keeps it per path and takes it).
 */
static struct {
	UINTPTR pa;
	unsigned int ddr;
} pushed[HD_VIDEOCAP_DEVS][HD_VIDEOCAP_PORTS];

HD_RESULT hd_videocap_push_in_buf(HD_PATH_ID path_id, HD_VIDEO_FRAME *f, INT32 wait_ms)
{
	unsigned int dev, out;
	struct hd_port *po;

	if (!cap_paths)
		return HD_ERR_UNINIT;
	if (cap_path_of(path_id, &dev, &out) < 0 || out == ~0u)
		return HD_ERR_PARAM;
	if (!f)
		return HD_ERR_PARAM;
	po = hd_port_out(HD_UNIT_VIDEOCAP, dev, out);
	if (!po || !po->opened)
		return HD_ERR_NG;
	/* a bound path's pictures go down its line (the vendor's -1) */
	if (po->bound_to)
		return HD_ERR_NOT_SUPPORT;
	if (!f->phy_addr[0])
		return HD_ERR_PARAM;
	pushed[dev][out].pa = f->phy_addr[0];
	pushed[dev][out].ddr = f->ddr_id;
	return HD_OK;
}

HD_RESULT hd_videocap_pull_out_buf(HD_PATH_ID path_id, HD_VIDEO_FRAME *f, INT32 wait_ms)
{
	unsigned int dev, out;
	struct hd_cap_path *c;
	struct hd_line l;
	struct hd_line_buf lb;
	int gid;
	HD_RESULT r;

	if (!cap_paths)
		return HD_ERR_UNINIT;
	if (cap_path_of(path_id, &dev, &out) < 0 || out == ~0u)
		return HD_ERR_PARAM;
	if (!f)
		return HD_ERR_PARAM;
	if (!cap_opened(dev, out))
		return HD_ERR_NOT_OPEN;
	c = hd_cap_path(dev, out);
	if (c->pull_busy)
		return HD_ERR_STATE;
	c->pull_busy = 1;
	if (cap_running(dev, out, &l, &gid)) {
		r = hd_chip_line_buf(&l, gid, HD_UNIT_VIDEOCAP, &lb) < 0 ? HD_ERR_NG :
		    hd_chip_line_pull(&lb, f, wait_ms);
	} else {
		struct hd_trig_cap t = { c->usr_fd, c->usr_queue, dev, out, c, path_id };

		if (!f->phy_addr[0] && pushed[dev][out].pa) {
			f->phy_addr[0] = pushed[dev][out].pa;
			f->ddr_id = pushed[dev][out].ddr;
		}
		if (!c->usr_fd || !c->usr_queue)
			r = HD_ERR_NOT_OPEN;
		else if (!f->phy_addr[0])
			r = HD_ERR_PARAM;
		else if ((r = hd_chip_cap_push(&t, f)) == HD_OK)
			r = hd_chip_cap_pull(&t, f, wait_ms);
	}
	c->pull_busy = 0;
	return r;
}

/*
 * Bound: the held buffer goes back to the line. Unbound: the picture is in
 * the caller's own buffer, which stays the caller's (the vendor library
 * frees it with the user trigger's tag, which ms refuses for a pool block,
 * and returns HD_ERR_NG).
 */
HD_RESULT hd_videocap_release_out_buf(HD_PATH_ID path_id, HD_VIDEO_FRAME *f)
{
	unsigned int dev, out;
	struct hd_line l;
	struct hd_line_buf lb;
	int gid;
	HD_RESULT r;

	if (!cap_paths)
		return HD_ERR_UNINIT;
	if (cap_path_of(path_id, &dev, &out) < 0 || out == ~0u || !f)
		return HD_ERR_PARAM;
	if (cap_running(dev, out, &l, &gid)) {
		if (hd_chip_line_buf(&l, gid, HD_UNIT_VIDEOCAP, &lb) < 0)
			return HD_ERR_NG;
		r = hd_chip_line_release(&lb, f);
		if (r == HD_OK)
			f->phy_addr[0] = 0;
		return r;
	}
	return HD_OK;
}
