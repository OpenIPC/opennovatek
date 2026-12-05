// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Open HDAL: hd_videoout. Control paths set up the display and its planes
 * (chip layer); input paths are windows of the video plane. Window
 * attributes are only stored: they become the bound videoproc output's
 * destination rectangle when the line's graph is built. Stamp and mask
 * paths (a window's HD_STAMP_EX / HD_MASK_EX outputs) are hd_osg.c's.
 */
#include <stdlib.h>
#include <string.h>

#include "hdal_int.h"

static struct hd_out_win *wins;
static struct hd_out_win ctrl_slot[HD_VIDEOOUT_DEVS];	/* user-trigger slot of the control paths */

struct hd_out_win *hd_out_win(unsigned int dev, unsigned int in)
{
	return &wins[(dev < HD_VIDEOOUT_DEVS ? dev : 0) * HD_VIDEOOUT_PORTS + (in < HD_VIDEOOUT_PORTS ? in : 0)];
}

static int out_path(HD_PATH_ID path, unsigned int *dev, unsigned int *in)
{
	enum hd_unit u;
	unsigned int out;

	if (hd_path_split(path, &u, dev, in, &out) < 0 || u != HD_UNIT_VIDEOOUT)
		return -1;
	return 0;
}

HD_RESULT hd_videoout_init(VOID)
{
	HD_RESULT r;

	if (!hd_common_ready())
		return HD_ERR_UNINIT;
	r = hd_bind_init(HD_UNIT_VIDEOOUT);
	if (r != HD_OK)
		return r == HD_ERR_INIT ? HD_ERR_NG : r;
	wins = calloc(HD_VIDEOOUT_DEVS * HD_VIDEOOUT_PORTS, sizeof(*wins));
	if (!wins) {
		hd_bind_uninit(HD_UNIT_VIDEOOUT);
		return HD_ERR_NOMEM;
	}
	return hd_chip_vout_init();
}

HD_RESULT hd_videoout_uninit(VOID)
{
	HD_RESULT r;

	if (wins)
		hd_osg_vout_uninit();
	r = hd_bind_uninit(HD_UNIT_VIDEOOUT);

	free(wins);
	wins = NULL;
	return r;
}

HD_RESULT hd_videoout_open(HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *p_path_id)
{
	HD_RESULT r;
	unsigned int dev, in;

	if (HD_GET_CTRL(out_id) != HD_CTRL && HD_GET_OUT(out_id) > 0x80) {
		if (!wins)
			return HD_ERR_UNINIT;
		return hd_osg_vout_open(in_id, out_id, p_path_id);
	}
	r = hd_bind_open(HD_UNIT_VIDEOOUT, in_id, out_id, p_path_id);

	if (r == HD_OK && out_path(*p_path_id, &dev, &in) == 0 && in == ~0u && dev < HD_VIDEOOUT_DEVS &&
	    !ctrl_slot[dev].usr_queue && hd_sys_access(dev ? "/dev/fb3" : "/dev/fb0") == 0) {
		/* the control path has a slot of its own, once the display exists (as the vendor's) */
		hd_chip_usr_queue(&ctrl_slot[dev].usr_queue);
		if (dev < 2)
			ctrl_slot[dev].usr_fd = hd_chip_usr_fd(dev ? 0x62 : 0x60, 0, 0, 0);
	}
	if (r == HD_OK && out_path(*p_path_id, &dev, &in) == 0 && in != ~0u) {
		struct hd_out_win *w = hd_out_win(dev, in);

		memset(w, 0, sizeof(*w));
		/* user triggers: a result queue, and the display's em fd (LCD 0: 0x60, LCD 1: 0x62) */
		hd_chip_usr_queue(&w->usr_queue);
		if (dev < 2)
			w->usr_fd = hd_chip_usr_fd(dev ? 0x62 : 0x60, 0, 0, 0);
	}
	return r;
}

HD_RESULT hd_videoout_close(HD_PATH_ID path_id)
{
	HD_RESULT r;
	unsigned int dev, in;

	if (hd_osg_is_path(path_id))
		return wins ? hd_osg_vout_close(path_id) : HD_ERR_UNINIT;
	r = hd_bind_close(path_id);

	if (r == HD_OK && out_path(path_id, &dev, &in) == 0 && in == ~0u && dev < HD_VIDEOOUT_DEVS) {
		hd_chip_usr_stop(ctrl_slot[dev].usr_fd, 0);
		hd_chip_usr_queue_free(ctrl_slot[dev].usr_queue);
		memset(&ctrl_slot[dev], 0, sizeof(ctrl_slot[dev]));
	}
	if (r == HD_OK && out_path(path_id, &dev, &in) == 0 && in != ~0u) {
		struct hd_out_win *w = hd_out_win(dev, in);

		hd_chip_usr_stop(w->usr_fd, 0);
		hd_chip_usr_queue_free(w->usr_queue);
		w->usr_fd = 0;
		w->usr_queue = 0;
	}
	return r;
}

/* a display is the end of a line: nothing binds from it (NA51103 has no write-back output) */
HD_RESULT hd_videoout_bind(HD_OUT_ID out_id, HD_IN_ID dest_in_id)
{
	return HD_ERR_NG;
}

HD_RESULT hd_videoout_unbind(HD_OUT_ID out_id)
{
	return HD_ERR_NG;
}

/* the windows' paths through the graph, then the stamps and masks (as the vendor's) */
static HD_RESULT start_stop(HD_PATH_ID *path_id, UINT num, int start)
{
	HD_PATH_ID *lines;
	UINT i, n = 0;
	HD_RESULT r = HD_OK, ro;

	if (!path_id)
		return HD_ERR_NULL_PTR;
	lines = malloc((num ? num : 1) * sizeof(*lines));
	if (!lines)
		return HD_ERR_NOMEM;
	for (i = 0; i < num; i++)
		if (!hd_osg_is_path(path_id[i]))
			lines[n++] = path_id[i];
	if (n || !num)
		r = start ? hd_bind_start(HD_UNIT_VIDEOOUT, lines, n) : hd_bind_stop(HD_UNIT_VIDEOOUT, lines, n);
	free(lines);
	for (i = 0; i < num && r == HD_OK; i++)
		if (hd_osg_is_path(path_id[i]) && (ro = hd_osg_vout_start(path_id[i], start)) != HD_OK)
			r = ro;
	return r;
}

HD_RESULT hd_videoout_start_list(HD_PATH_ID *path_id, UINT num)
{
	return start_stop(path_id, num, 1);
}

HD_RESULT hd_videoout_stop_list(HD_PATH_ID *path_id, UINT num)
{
	return start_stop(path_id, num, 0);
}

HD_RESULT hd_videoout_start(HD_PATH_ID path_id)
{
	return hd_videoout_start_list(&path_id, 1);
}

HD_RESULT hd_videoout_stop(HD_PATH_ID path_id)
{
	return hd_videoout_stop_list(&path_id, 1);
}

HD_RESULT hd_videoout_set(HD_PATH_ID path_id, HD_VIDEOOUT_PARAM_ID id, VOID *p)
{
	unsigned int dev, in;

	if (!p)
		return HD_ERR_NULL_PTR;
	if (!wins)
		return HD_ERR_UNINIT;
	if (hd_osg_is_path(path_id))
		return hd_osg_vout_set(path_id, id, p);
	if (out_path(path_id, &dev, &in) < 0)
		return HD_ERR_PATH;
	if (id == HD_VIDEOOUT_PARAM_DEV_CONFIG)
		return hd_chip_vout_set_dev_config(dev, p);
	if (!hd_chip_vout_exists(dev))
		return HD_ERR_NG;	/* the display is not set up yet (as the vendor) */
	switch (id) {
	case HD_VIDEOOUT_PARAM_MODE:
		if (in != ~0u)
			return HD_ERR_NOT_SUPPORT;
		return hd_chip_vout_set_mode(dev, p);
	case HD_VIDEOOUT_PARAM_FB_FMT:
		return hd_chip_vout_fb_fmt(dev, p, 1);
	case HD_VIDEOOUT_PARAM_FB_ENABLE:
		return hd_chip_vout_fb_enable(dev, p, 1);
	case HD_VIDEOOUT_PARAM_FB_ATTR:
		return hd_chip_vout_fb_attr(dev, p, 1);
	case HD_VIDEOOUT_PARAM_FB_DIM:
		return hd_chip_vout_fb_dim(dev, p, 1);
	case HD_VIDEOOUT_PARAM_IN_WIN_ATTR: {
		HD_VIDEOOUT_WIN_ATTR *w = p;
		UINT32 pw, ph;

		if (in == ~0u)
			return HD_ERR_NG;
		hd_chip_vout_plane_dim(dev, &pw, &ph);
		if (pw && (w->rect.x + w->rect.w > pw || w->rect.y + w->rect.h > ph))
			return HD_ERR_LIMIT;
		if (w->visible && (!w->rect.w || !w->rect.h))
			return HD_ERR_LIMIT;
		hd_out_win(dev, in)->win = *w;
		if (hd_out_win(dev, in)->win.layer >= HD_WIN_LAYER_MAX)
			hd_out_win(dev, in)->win.layer = HD_LAYER1;
		hd_out_win(dev, in)->win_set = 1;
		return HD_OK;
	}
	case HD_VIDEOOUT_PARAM_IN_WIN_PSR_ATTR:
		if (in == ~0u)
			return HD_ERR_NG;
		hd_out_win(dev, in)->psr = *(HD_VIDEOOUT_WIN_PSR_ATTR *)p;
		hd_out_win(dev, in)->psr_set = 1;
		return HD_OK;
	case HD_VIDEOOUT_PARAM_CLEAR_WIN:
		return hd_chip_vout_clear_win(dev, p);
	case HD_VIDEOOUT_PARAM_IN:
	case HD_VIDEOOUT_PARAM_FB_PALETTE_TABLE:
		return HD_OK;	/* accepted with no effect, as the vendor's */
	case HD_VIDEOOUT_PARAM_DEVCOUNT:
	case HD_VIDEOOUT_PARAM_SYSCAPS:
	case HD_VIDEOOUT_PARAM_WRITEBACK_BUF:
	case HD_VIDEOOUT_PARAM_FB_LAYER_ORDER:
	case HD_VIDEOOUT_PARAM_HDMI_ABILITY:
	case HD_VIDEOOUT_PARAM_OUT_STAMP_BUF:
	case HD_VIDEOOUT_PARAM_FUNC_CONFIG:
	case HD_VIDEOOUT_PARAM_EDID_DATA:
	case HD_VIDEOOUT_PARAM_OUT_STAMP_IMG:	/* the OSG ones: on their own paths */
	case HD_VIDEOOUT_PARAM_OUT_STAMP_ATTR:
	case HD_VIDEOOUT_PARAM_OUT_MASK_ATTR:
	case HD_VIDEOOUT_PARAM_OUT_MOSAIC_ATTR:
	case HD_VIDEOOUT_PARAM_OUT_PALETTE_TABLE:
		return HD_ERR_NG;	/* none on NA51103 (the vendor's answer) */
	default:
		return HD_ERR_NOT_SUPPORT;
	}
}

HD_RESULT hd_videoout_get(HD_PATH_ID path_id, HD_VIDEOOUT_PARAM_ID id, VOID *p)
{
	unsigned int dev, in;

	if (!p)
		return HD_ERR_NULL_PTR;
	if (id == HD_VIDEOOUT_PARAM_DEVCOUNT) {
		((HD_DEVCOUNT *)p)->max_dev_count = HD_VIDEOOUT_DEVS;
		return HD_OK;
	}
	if (!wins)
		return HD_ERR_UNINIT;
	if (hd_osg_is_path(path_id))
		return hd_osg_vout_get(path_id, id, p);
	if (out_path(path_id, &dev, &in) < 0)
		return HD_ERR_PATH;
	if (id == HD_VIDEOOUT_PARAM_DEV_CONFIG)
		return hd_chip_vout_get_dev_config(dev, p);
	switch (id) {
	case HD_VIDEOOUT_PARAM_SYSCAPS:
		if (in != ~0u)
			return HD_ERR_NG;
		return hd_chip_vout_syscaps(dev, p);
	case HD_VIDEOOUT_PARAM_MODE:
		if (in != ~0u)
			return HD_ERR_NOT_SUPPORT;
		return hd_chip_vout_get_mode(dev, p);
	case HD_VIDEOOUT_PARAM_FB_DIM:
		return hd_chip_vout_fb_dim(dev, p, 0);
	case HD_VIDEOOUT_PARAM_EDID_DATA:
		if (in != ~0u)
			return HD_ERR_NG;
		return hd_chip_vout_edid(dev, p);
	case HD_VIDEOOUT_PARAM_FB_FMT:
		return hd_chip_vout_fb_fmt(dev, p, 0);
	case HD_VIDEOOUT_PARAM_FB_ENABLE:
		if (!hd_chip_vout_exists(dev))
			return HD_ERR_NG;	/* (the vendor checks here, not for the other gets) */
		return hd_chip_vout_fb_enable(dev, p, 0);
	case HD_VIDEOOUT_PARAM_FB_ATTR:
		return hd_chip_vout_fb_attr(dev, p, 0);
	case HD_VIDEOOUT_PARAM_IN_WIN_ATTR:
		if (in == ~0u)
			return HD_ERR_NG;
		*(HD_VIDEOOUT_WIN_ATTR *)p = hd_out_win(dev, in)->win;
		return HD_OK;
	case HD_VIDEOOUT_PARAM_IN_WIN_PSR_ATTR:
		if (in == ~0u)
			return HD_ERR_NG;
		*(HD_VIDEOOUT_WIN_PSR_ATTR *)p = hd_out_win(dev, in)->psr;
		return HD_OK;
	case HD_VIDEOOUT_PARAM_IN:
		return HD_OK;
	case HD_VIDEOOUT_PARAM_WRITEBACK_BUF:
		/* the display's picture into the caller's frame (the vendor's NA51103 library: -10) */
		if (in != ~0u)
			return HD_ERR_NG;
		return hd_chip_vout_writeback(dev, p, 2000);
	case HD_VIDEOOUT_PARAM_FB_PALETTE_TABLE:
	case HD_VIDEOOUT_PARAM_CLEAR_WIN:
	case HD_VIDEOOUT_PARAM_FB_LAYER_ORDER:
	case HD_VIDEOOUT_PARAM_HDMI_ABILITY:
	case HD_VIDEOOUT_PARAM_OUT_STAMP_BUF:
	case HD_VIDEOOUT_PARAM_FUNC_CONFIG:
		return HD_ERR_NG;	/* none on NA51103 (the vendor's answer) */
	default:
		return HD_ERR_NOT_SUPPORT;
	}
}

static int out_running(unsigned int dev, unsigned int in, struct hd_line *l, int *gid)
{
	int r;

	hd_bind_lock();
	r = hd_bind_running_line(HD_UNIT_VIDEOOUT, dev, in, l, gid) == 0;
	hd_bind_unlock();
	return r;
}

/*
 * Unbound: shows one picture on the display (a user trigger replacing what
 * the display reads; the window rectangle plays no part). The frame must be
 * the display input's size and format. Asynchronous; nothing to pull.
 */
HD_RESULT hd_videoout_push_in_buf(HD_PATH_ID path_id, HD_VIDEO_FRAME *in, HD_VIDEO_FRAME *outf, INT32 wait_ms)
{
	unsigned int dev, port;
	struct hd_port *pi;
	struct hd_out_win *w;
	UINT32 lw, lh;
	HD_RESULT r;

	if (!wins)
		return HD_ERR_UNINIT;
	if (out_path(path_id, &dev, &port) < 0 || port == ~0u)
		return HD_ERR_PATH;
	if (!in)
		return HD_ERR_PARAM;
	if (dev >= 2) {
		/* a virtual display: the frame drawn into by the OSG with the display's stamps and masks */
		if (wait_ms > 10000)
			return HD_ERR_NOT_SUPPORT;
		in->reserved[0] = path_id;
		return hd_osg_vout_push(dev, port, hd_out_win(dev, port)->usr_queue, in, outf);
	}
	hd_chip_lcd_dim(dev, &lw, &lh);
	if (in->dim.w != lw || in->dim.h != lh)
		return HD_ERR_NOT_SUPPORT;
	pi = hd_port_in(HD_UNIT_VIDEOOUT, dev, port);
	if (!pi || !pi->opened)
		return HD_ERR_NG;
	w = hd_out_win(dev, port);
	if (!w->usr_fd)
		return HD_ERR_NOT_OPEN;
	if (w->push_busy || pi->bound_from || wait_ms > 10000 || !in->phy_addr[0])
		return HD_ERR_NOT_SUPPORT;
	w->push_busy = 1;
	in->reserved[2] = 0;
	in->reserved[0] = path_id;
	r = hd_chip_lcd_push(dev, w->usr_fd, w->usr_queue, in);
	w->push_busy = 0;
	return r;
}

/* bound and running: the next picture the display reads, held until release_out_buf */
HD_RESULT hd_videoout_pull_out_buf(HD_PATH_ID path_id, HD_VIDEO_FRAME *f, INT32 wait_ms)
{
	unsigned int dev, port;
	struct hd_line l;
	struct hd_line_buf lb;
	int gid;

	if (!wins)
		return HD_ERR_UNINIT;
	if (out_path(path_id, &dev, &port) < 0 || port == ~0u)
		return HD_ERR_PATH;
	if (!f)
		return HD_ERR_PARAM;
	if (dev >= 2)
		return hd_osg_vout_pull(dev, hd_out_win(dev, port)->usr_queue, f, wait_ms);
	if (!out_running(dev, port, &l, &gid))
		return HD_ERR_NOT_SUPPORT;	/* the vendor's "need bind" */
	if (hd_chip_line_buf(&l, gid, HD_UNIT_VIDEOOUT, &lb) < 0)
		return HD_ERR_NG;
	return hd_chip_line_pull(&lb, f, wait_ms);
}

HD_RESULT hd_videoout_release_out_buf(HD_PATH_ID path_id, HD_VIDEO_FRAME *f)
{
	unsigned int dev, port;
	struct hd_line l;
	struct hd_line_buf lb;
	int gid;
	HD_RESULT r;

	if (!wins)
		return HD_ERR_UNINIT;
	if (out_path(path_id, &dev, &port) < 0 || port == ~0u)
		return HD_ERR_PATH;
	if (!f)
		return HD_ERR_PARAM;
	if (out_running(dev, port, &l, &gid)) {
		if (hd_chip_line_buf(&l, gid, HD_UNIT_VIDEOOUT, &lb) < 0)
			return HD_ERR_NG;
		r = hd_chip_line_release(&lb, f);
		if (r == HD_OK)
			f->phy_addr[0] = 0;
		return r;
	}
	return hd_chip_usr_free(f->phy_addr[0], f->ddr_id) == HD_OK ? HD_OK : HD_ERR_NG;
}
