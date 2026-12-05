// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Open HDAL, NA51103: the OSG (stamps, masks, mosaics) through
 * /dev/kflow_osg. An osg entity (type 0x41; a display's in its graph, or a
 * user-trigger channel) draws the windows set for its channel into every
 * picture it gets: SET_MULTI_WINDOW / SET_MULTI_MASK replace a channel's
 * whole set. The palettes are the module's, one for graphics and one for
 * masks. A user trigger (USR_PROC_TRIGGER_OSG) draws a channel's windows
 * into a picture of the caller's.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>

#include "hdal_int.h"
#include "kapi.h"
#include "na51103.h"

static int osg_fd = -1;

static int osg_dev(void)
{
	if (osg_fd < 0)
		osg_fd = hd_sys_open("/dev/kflow_osg", O_RDWR);
	return osg_fd;
}

int hd_chip_osg_type(HD_VIDEO_PXLFMT f)
{
	switch ((UINT32)f) {
	case HD_VIDEO_PXLFMT_ARGB1555:
		return 0;
	case HD_VIDEO_PXLFMT_ARGB8888:
		return 1;
	case HD_VIDEO_PXLFMT_I1:
		return 2;
	case HD_VIDEO_PXLFMT_I2:
		return 3;
	case HD_VIDEO_PXLFMT_I4:
		return 4;
	}
	return -1;
}

/* the em fd of an osg channel */
static unsigned int osg_chan_fd(unsigned int chip, unsigned int minor)
{
	return (unsigned int)hd_chip_usr_fd(0x41, chip, 0, minor);
}

HD_RESULT hd_chip_osg_windows(unsigned int chip, unsigned int minor, const struct hd_osg_graph *g, unsigned int n)
{
	osg_window_info_t *w;
	osg_multi_window_t a;
	unsigned int i;
	HD_RESULT r = HD_OK;

	if (osg_dev() < 0)
		return HD_ERR_SYS;
	/* nothing to draw: one window, off */
	w = calloc(n ? n : 1, sizeof(*w));
	if (!w)
		return HD_ERR_NOMEM;
	for (i = 0; i < n; i++) {
		w[i].enable = 1;
		w[i].osg_idx = i;
		w[i].grap.type = (uint8_t)g[i].type;
		w[i].grap.width = g[i].w;
		w[i].grap.height = g[i].h;
		w[i].grap.pa_addr = g[i].pa;
		w[i].grap.ddr_id = g[i].ddr;
		w[i].disp.pos_x = g[i].x;
		w[i].disp.pos_y = g[i].y;
		w[i].disp.fg_alpha = (uint8_t)g[i].alpha;
		w[i].disp.align_type = g[i].align;
	}
	memset(&a, 0, sizeof(a));
	a.fd = osg_chan_fd(chip, minor);
	a.num = n ? (int)n : 1;
	a.p_win = (kulong)(uintptr_t)w;
	if (!a.fd || hd_sys_ioctl(osg_fd, IOCTL_OSG_SET_MULTI_WINDOW, &a, 0) < 0) {
		HDAL_ERR("osg %u/%u: %u windows refused: %s", chip, minor, n, strerror(errno));
		r = HD_ERR_SYS;
	}
	free(w);
	return r;
}

HD_RESULT hd_chip_osg_masks(unsigned int chip, unsigned int minor, const struct hd_osg_mwin *m, unsigned int n)
{
	osg_mask_win_t *w;
	osg_multi_mask_t a;
	unsigned int i, k;
	HD_RESULT r = HD_OK;

	if (osg_dev() < 0)
		return HD_ERR_SYS;
	w = calloc(n ? n : 1, sizeof(*w));
	if (!w)
		return HD_ERR_NOMEM;
	for (i = 0; i < n; i++) {
		w[i].enable = 1;
		w[i].mosaic_en = m[i].mosaic ? 1 : 0;
		w[i].mask_idx = i;
		for (k = 0; k < 4; k++) {
			w[i].pos[k][0] = m[i].pos[k][0];
			w[i].pos[k][1] = m[i].pos[k][1];
		}
		w[i].alpha = m[i].alpha;
		w[i].line_hit_opt = m[i].hollow ? 1 : 0;
		w[i].pal_sel = (uint8_t)m[i].pal;
		w[i].border = (uint8_t)m[i].border;
		if (m[i].mosaic)
			w[i].blk_w = w[i].blk_h = (uint8_t)m[i].blk;
	}
	memset(&a, 0, sizeof(a));
	a.fd = osg_chan_fd(chip, minor);
	a.num = n ? (int)n : 1;
	a.p_win = (kulong)(uintptr_t)w;
	if (!a.fd || hd_sys_ioctl(osg_fd, IOCTL_OSG_SET_MULTI_MASK, &a, 0) < 0) {
		HDAL_ERR("osg %u/%u: %u masks refused: %s", chip, minor, n, strerror(errno));
		r = HD_ERR_SYS;
	}
	free(w);
	return r;
}

/*
 * The module's palettes: a table's entry i is p_table[i], for graphics
 * ARGB (a << 24 | r << 16 | g << 8 | b), for masks y0 << 24 | y1 << 16 |
 * cb << 8 | cr. A set changes only the entries the table gives.
 */
HD_RESULT hd_chip_osg_palette(int mask, int set, HD_PALETTE_TBL *t)
{
	osg_table_t k;
	UINT32 i, n;

	if (!t->p_table || t->table_size > 16)
		return HD_ERR_PARAM;
	if (osg_dev() < 0)
		return HD_ERR_SYS;
	memset(&k, 0, sizeof(k));
	if (hd_sys_ioctl(osg_fd, mask ? IOCTL_OSG_GET_MASK_PALETTE : IOCTL_OSG_GET_GRAPH_PALETTE, &k, 0) < 0)
		return HD_ERR_SYS;
	n = t->table_size;
	for (i = 0; i < n; i++) {
		if (set) {
			k.v[i][0] = (int)(t->p_table[i] >> 24);
			k.v[i][1] = (int)((t->p_table[i] >> 16) & 0xff);
			k.v[i][2] = (int)((t->p_table[i] >> 8) & 0xff);
			k.v[i][3] = (int)(t->p_table[i] & 0xff);
		} else {
			t->p_table[i] = (UINT32)(k.v[i][0] & 0xff) << 24 | (UINT32)(k.v[i][1] & 0xff) << 16 |
					(UINT32)(k.v[i][2] & 0xff) << 8 | (UINT32)(k.v[i][3] & 0xff);
		}
	}
	if (set && hd_sys_ioctl(osg_fd, mask ? IOCTL_OSG_SET_MASK_PALETTE : IOCTL_OSG_SET_GRAPH_PALETTE, &k, 0) < 0)
		return HD_ERR_SYS;
	return HD_OK;
}

/* the windows of channel (chip, minor) drawn into f, in place; the result goes to queue */
HD_RESULT hd_chip_osg_push(unsigned int chip, unsigned int minor, unsigned long queue, const HD_VIDEO_FRAME *f,
			   UINTPTR user)
{
	usr_trigger_osg_t t;
	unsigned int ddr;

	if (!f->phy_addr[0] || hd_chip_ddr_of_pa(f->phy_addr[0], &ddr) < 0 || ddr != f->ddr_id)
		return HD_ERR_PARAM;
	memset(&t, 0, sizeof(t));
	t.fd = osg_chan_fd(chip, minor);
	t.in.ddr_id = (int)f->ddr_id;
	t.in.addr_pa = f->phy_addr[0];
	t.in.size = (int)hd_frame_size(f->dim.w, f->dim.h, f->pxlfmt);
	t.info.type = nvt_buf_type(f->pxlfmt);
	t.info.w = f->dim.w;
	t.info.h = f->dim.h;
	t.info.pathid = f->reserved[0];
	t.queue_handle = queue;
	t.p_user_data = user;
	if (!t.fd)
		return HD_ERR_SYS;
	if (nvt_vpd_ioctl(USR_PROC_TRIGGER_OSG, &t, 0) < 0) {
		if (errno == ENOENT)
			HDAL_ERR("the frame %#lx is still in use: pull it before pushing it again",
				 (unsigned long)f->phy_addr[0]);
		return HD_ERR_SYS;
	}
	return HD_OK;
}

/* the result of a push: the picture with its windows drawn */
HD_RESULT hd_chip_osg_pull(unsigned long queue, INT32 wait_ms, HD_VIDEO_FRAME *f, UINTPTR *user)
{
	usr_recv_osg_t r;

	memset(&r, 0, sizeof(r));
	r.queue_handle = queue;
	r.wait_ms = wait_ms;
	if (nvt_vpd_ioctl(USR_PROC_RECV_DATA_OSG, &r, 0) < 0)
		return errno == ETIME || errno == 15 ? HD_ERR_TIMEDOUT : HD_ERR_SYS;
	if (r.status != 1)
		return HD_ERR_FAIL;
	f->phy_addr[0] = r.addr_pa;
	if (user)
		*user = r.p_user_data;
	return HD_OK;
}

/* ---- a videoproc output's VPE masks (/dev/kflow_vpe) ---- */

static int vpe_fd = -1;

static int vpe_dev(void)
{
	if (vpe_fd < 0)
		vpe_fd = hd_sys_open("/dev/kflow_vpe", O_RDWR);
	return vpe_fd;
}

static int vpe_entity(unsigned int dev, unsigned int out)
{
	int minor = hd_chip_vpe_minor(dev, out);

	return minor < 0 ? 0 : (int)(0x40000000u | (dev >> 9) << 20 | (unsigned int)minor);
}

/*
 * Mask window m->mask_idx of the output's vpe: on when m->index is not 0,
 * where (inside / outside / the line of the four points) and how (mosaic,
 * alpha), as the vendor's: the window, its parameters (palette entry 0),
 * 8x8 mosaic blocks; each failure HD_ERR_NG, the next one still sent.
 */
HD_RESULT hd_chip_vpe_mask_set(unsigned int dev, unsigned int out, const HD_VIDEOPROC_VPEMASK_ONEINFO *m)
{
	vpe_mask_win_t w;
	vpe_mask_param_t p;
	vpe_mask_mosaic_t z;
	unsigned int k;
	HD_RESULT r = HD_OK;
	int fd = vpe_entity(dev, out);

	if (vpe_dev() < 0 || !fd)
		return HD_ERR_SYS;
	memset(&w, 0, sizeof(w));
	w.fd = fd;
	w.mask_idx = (int32_t)m->mask_idx;
	w.enable = m->index != 0;
	w.mask_area = (int32_t)m->mask_area;
	for (k = 0; k < 4; k++) {
		w.point[k][0] = m->point[k].x;
		w.point[k][1] = m->point[k].y;
	}
	if (hd_sys_ioctl(vpe_fd, VPE_IOC_SET_MASK_WIN_INFO, &w, sizeof(w)) < 0)
		r = HD_ERR_NG;
	memset(&p, 0, sizeof(p));
	p.fd = fd;
	p.mask_idx = (int32_t)m->mask_idx;
	p.mosaic_en = (int32_t)m->mosaic_en;
	p.alpha = (int32_t)m->alpha;
	if (hd_sys_ioctl(vpe_fd, VPE_IOC_SET_MASK_PARAM_INFO, &p, sizeof(p)) < 0)
		r = HD_ERR_NG;
	z.fd = fd;
	z.blk_w = z.blk_h = 8;
	if (hd_sys_ioctl(vpe_fd, VPE_IOC_SET_MASK_MOSAIC_SIZE, &z, sizeof(z)) < 0)
		r = HD_ERR_NG;
	return r;
}

/* mask window m->mask_idx as the driver has it: index = on, area, points, mosaic, alpha */
HD_RESULT hd_chip_vpe_mask_get(unsigned int dev, unsigned int out, HD_VIDEOPROC_VPEMASK_ONEINFO *m)
{
	vpe_mask_win_t w;
	vpe_mask_param_t p;
	unsigned int k;
	int fd = vpe_entity(dev, out);

	if (vpe_dev() < 0 || !fd)
		return HD_ERR_SYS;
	memset(&w, 0, sizeof(w));
	w.fd = fd;
	w.mask_idx = (int32_t)m->mask_idx;
	if (hd_sys_ioctl(vpe_fd, VPE_IOC_GET_MASK_WIN_INFO, &w, sizeof(w)) < 0)
		return HD_ERR_NG;
	memset(&p, 0, sizeof(p));
	p.fd = fd;
	p.mask_idx = (int32_t)m->mask_idx;
	if (hd_sys_ioctl(vpe_fd, VPE_IOC_GET_MASK_PARAM_INFO, &p, sizeof(p)) < 0)
		return HD_ERR_NG;
	m->index = (UINT32)w.enable;
	m->mask_area = (UINT32)w.mask_area;
	for (k = 0; k < 4; k++) {
		m->point[k].x = w.point[k][0];
		m->point[k].y = w.point[k][1];
	}
	m->mosaic_en = (UINT32)p.mosaic_en;
	m->alpha = (UINT32)p.alpha;
	return HD_OK;
}
