// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * NA51103: the capture host (/dev/vcap0, the vcap316 driver), the capture
 * channels of the platform information, and the capture user trigger.
 *
 * hd_videocap_drv_set / _get map one to one onto the host's ioctls: each
 * structure is the HDAL one behind the interface version word (0x301), with
 * the VI source and format renumbered on registration as the vendor library
 * does. Changing a channel's norm reads it first and keeps what the HDAL
 * structure does not carry (the data source), then refreshes the platform
 * information, from which vpd lists the capture channels: entry n is the
 * channel whose VCH id is n, i.e. videocap device n.
 */
#include <errno.h>
#include <fcntl.h>
#include <stddef.h>
#include <string.h>

#include "hdal_int.h"
#include "na51103.h"

static int vcap_fd = -1;
static uint32_t ability[VCAP_ABILITY_SIZE / 4], limit[VCAP_LIMIT_SIZE / 4];
static int caps_valid;

static int vcap_dev(void)
{
	if (vcap_fd < 0)
		vcap_fd = hd_sys_open("/dev/vcap0", O_RDWR);
	return vcap_fd;
}

HD_RESULT hd_chip_cap_open(void)
{
	if (vcap_dev() < 0) {
		HDAL_ERR("/dev/vcap0: %s", strerror(errno));
		return HD_ERR_NG;
	}
	memset(limit, 0, sizeof(limit));
	memset(ability, 0, sizeof(ability));
	limit[0] = ability[0] = VCAP_IOC_VERSION;
	if (hd_chip_ioctl(vcap_fd, VCAP_IOC_HW_LIMIT, limit, 0) < 0 ||
	    hd_chip_ioctl(vcap_fd, VCAP_IOC_HW_ABILITY, ability, 0) < 0) {
		HDAL_ERR("vcap HW_LIMIT / HW_ABILITY: %s", strerror(errno));
		return HD_ERR_NG;
	}
	caps_valid = 1;
	return HD_OK;
}

void hd_chip_cap_close(void)
{
	hd_sys_close(vcap_fd);
	vcap_fd = -1;
	caps_valid = 0;
}

/* HDAL VI source -> vcap316's: XCAP0..7, XCAP0_1..6_7, CSI0..7 */
static int vi_src(uint32_t s, uint32_t *k)
{
	if (s < 8)
		*k = s;
	else if (s >= HD_VIDEOCAP_VI_SRC_XCAP0_1 && s <= HD_VIDEOCAP_VI_SRC_XCAP6_7)
		*k = 8 + s - HD_VIDEOCAP_VI_SRC_XCAP0_1;
	else if (s >= HD_VIDEOCAP_VI_SRC_CSI0 && s <= HD_VIDEOCAP_VI_SRC_CSI7)
		*k = 12 + s - HD_VIDEOCAP_VI_SRC_CSI0;
	else
		return -1;
	return 0;
}

/* HDAL VI format -> vcap316's: BT656 0, BT1120 1, CSI 2 */
static int vi_fmt(uint32_t f, uint32_t *k)
{
	switch (f) {
	case HD_VIDEOCAP_VI_FMT_BT656: *k = 0; return 0;
	case HD_VIDEOCAP_VI_FMT_BT1120: *k = 1; return 0;
	case HD_VIDEOCAP_VI_FMT_CSI_16BIT: *k = 2; return 0;
	default: return -1;
	}
}

static HD_RESULT vcap_ioctl(unsigned long cmd, void *arg)
{
	if (vcap_dev() < 0 || hd_chip_ioctl(vcap_fd, cmd, arg, 0) < 0)
		return HD_ERR_SYS;
	return HD_OK;
}

static HD_RESULT cap_norm(void *p, int set, int norm3)
{
	HD_VIDEOCAP_VI_CH_NORM3 *n = p;	/* NORM is NORM3 without data_src */
	vcap_ioc_norm_t k;
	HD_RESULT r;

	memset(&k, 0, sizeof(k));
	k.version = VCAP_IOC_VERSION;
	k.chip = n->chip;
	k.vcap = n->vcap;
	k.vi = n->vi;
	k.ch = n->ch;
	r = vcap_ioctl(VCAP_IOC_VI_CH_GET_NORM, &k);
	if (!set) {
		if (r == HD_OK)
			memcpy(&n->cap_width, &k.cap_width, 11 * 4);
		return r;
	}
	/* what the structure does not carry stays as it is */
	k.version = VCAP_IOC_VERSION;
	k.chip = n->chip;
	k.vcap = n->vcap;
	k.vi = n->vi;
	k.ch = n->ch;
	memcpy(&k.cap_width, &n->cap_width, 10 * 4);
	if (norm3)
		k.data_src = n->data_src;
	r = vcap_ioctl(VCAP_IOC_VI_CH_SET_NORM, &k);
	/* the channel's new size and rate in the platform information */
	if (g_nvt.vpd_fd >= 0 && nvt_env_update() < 0)
		HDAL_ERR("platform information not updated");
	return r;
}

HD_RESULT hd_chip_cap_drv(HD_VIDEOCAP_DRV_PARAM_ID id, void *p, int set)
{
	switch (id) {
	case HD_VIDEOCAP_DRV_PARAM_INIT_HOST: {
		const HD_VIDEOCAP_HOST *h = p;
		vcap_ioc_host_t k;
		uint32_t md;
		unsigned int i;

		memset(&k, 0, sizeof(k));
		k.version = VCAP_IOC_VERSION;
		k.host = h->host;
		k.nr_of_vi = h->nr_of_vi;
		for (i = 0; i < h->nr_of_vi && i < HD_VIDEOCAP_VI_MAX; i++) {
			k.vi[i].chip = h->vi[i].chip;
			k.vi[i].vcap = h->vi[i].vcap;
			k.vi[i].vi = h->vi[i].vi;
			k.vi[i].mode = h->vi[i].mode;
		}
		memcpy(&md, &h->md, 4);
		k.md = md & 0x3ffffff;
		return vcap_ioctl(VCAP_IOC_HOST_INIT, &k);
	}
	case HD_VIDEOCAP_DRV_PARAM_UNINIT_HOST: {
		vcap_ioc_host_id_t k;

		memset(&k, 0, sizeof(k));
		k.version = VCAP_IOC_VERSION;
		k.host = ((const HD_VIDEOCAP_HOST_ID *)p)->host;
		return vcap_ioctl(VCAP_IOC_HOST_UNINIT, &k);
	}
	case HD_VIDEOCAP_DRV_PARAM_REGISTER_VI:
	case HD_VIDEOCAP_DRV_PARAM_GET_VI: {
		HD_VIDEOCAP_VI *v = p;
		vcap_ioc_vi_t k;
		HD_RESULT r;
		unsigned int i;

		memset(&k, 0, sizeof(k));
		k.version = VCAP_IOC_VERSION;
		k.chip = v->chip;
		k.vcap = v->vcap;
		k.vi = v->vi;
		if (id == HD_VIDEOCAP_DRV_PARAM_GET_VI) {
			/* the driver's own numbers back, as the vendor library */
			r = vcap_ioctl(VCAP_IOC_VI_GET_INFO, &k);
			if (r != HD_OK)
				return r;
			v->global.src = k.src;
			v->global.format = k.format;
			v->global.tdm = k.tdm;
			v->global.id_extract = k.id_extract;
			v->global.latch_edge = k.latch_edge;
			for (i = 0; i < 2; i++) {
				v->vport[i].data_swap = k.vport[i].data_swap;
				v->vport[i].clk_pin = k.vport[i].clk_pin;
				v->vport[i].clk_inv = k.vport[i].clk_inv;
				v->vport[i].clk_dly = k.vport[i].clk_dly;
				v->vport[i].clk_pdly = k.vport[i].clk_pdly;
			}
			return HD_OK;
		}
		if (vi_src(v->global.src, &k.src) < 0 || vi_fmt(v->global.format, &k.format) < 0) {
			HDAL_ERR("VI %u: source %u / format %u not known", v->vi, (unsigned)v->global.src,
				 (unsigned)v->global.format);
			return HD_ERR_SYS;
		}
		k.tdm = v->global.tdm;
		k.id_extract = v->global.id_extract;
		k.latch_edge = v->global.latch_edge;
		for (i = 0; i < 2; i++) {
			k.vport[i].data_swap = v->vport[i].data_swap;
			k.vport[i].clk_pin = v->vport[i].clk_pin;
			k.vport[i].clk_inv = v->vport[i].clk_inv;
			k.vport[i].clk_dly = v->vport[i].clk_dly;
			k.vport[i].clk_pdly = v->vport[i].clk_pdly;
		}
		return vcap_ioctl(VCAP_IOC_VI_REGISTER, &k);
	}
	case HD_VIDEOCAP_DRV_PARAM_DEREGISTER_VI: {
		const HD_VIDEOCAP_VI_ID *v = p;
		vcap_ioc_vi_id_t k;

		memset(&k, 0, sizeof(k));
		k.version = VCAP_IOC_VERSION;
		k.chip = v->chip;
		k.vcap = v->vcap;
		k.vi = v->vi;
		return vcap_ioctl(VCAP_IOC_VI_DEREGISTER, &k);
	}
	case HD_VIDEOCAP_DRV_PARAM_VI_VPORT:
	case HD_VIDEOCAP_DRV_PARAM_VI_CH_PARAM: {
		/* HD_VIDEOCAP_VI_VPORT and _VI_CH_PARAM: {chip, vcap, vi, port / ch}, pid, value */
		HD_VIDEOCAP_VI_CH_PARAM *c = p;
		int vport = id == HD_VIDEOCAP_DRV_PARAM_VI_VPORT;
		vcap_ioc_param_t k;
		HD_RESULT r;

		memset(&k, 0, sizeof(k));
		k.version = VCAP_IOC_VERSION;
		k.chip = c->chip;
		k.vcap = c->vcap;
		k.vi = c->vi;
		k.port = c->ch;
		k.pid = c->pid;
		if (set) {
			k.value = c->value;
			return vcap_ioctl(vport ? VCAP_IOC_VI_VPORT_SET_PARAM : VCAP_IOC_VI_CH_SET_PARAM, &k);
		}
		r = vcap_ioctl(vport ? VCAP_IOC_VI_VPORT_GET_PARAM : VCAP_IOC_VI_CH_GET_PARAM, &k);
		if (r == HD_OK)
			c->value = k.value;
		return r;
	}
	case HD_VIDEOCAP_DRV_PARAM_VI_CH_NORM:
		return cap_norm(p, set, 0);
	case HD_VIDEOCAP_DRV_PARAM_VI_CH_NORM3:
		return set ? cap_norm(p, 1, 1) : HD_ERR_NOT_SUPPORT;
	default:
		return HD_ERR_NOT_SUPPORT;
	}
}

/* ---- the capture channels of the platform information ---- */

static int cap_entry(unsigned int dev, vpd_cap_sys_info_t *e)
{
	if (dev >= 128)
		return -1;
	/* a copy: in the packed AArch64 layout the entries are not aligned */
	memcpy(e, (const char *)&g_nvt.info + offsetof(vpd_sys_info_t, cap_info) + dev * sizeof(*e), sizeof(*e));
	/* vcapch [8:0], -1: no channel */
	return (e->word[0] & 0x100) ? -1 : 0;
}

int hd_chip_cap_info(unsigned int dev, struct hd_cap_info *ci, int refresh)
{
	vpd_cap_sys_info_t e;

	if (refresh && g_nvt.vpd_fd >= 0)
		nvt_env_update();
	if (dev >= HD_VIDEOCAP_DEVS || cap_entry(dev, &e) < 0)
		return -1;
	/* chip [10:9], paths [14:11], fps [26:18]; w, h; the em fd of path 0 */
	ci->chip = (e.word[0] >> 9) & 3;
	ci->paths = (e.word[0] >> 11) & 0xf;
	ci->fps = (e.word[0] >> 18) & 0x1ff;
	ci->w = e.word[2] & 0xffff;
	ci->h = e.word[2] >> 16;
	ci->fd = e.engine_minor;
	ci->engine = EM_FD_ENGINE(ci->fd);
	ci->minor = EM_FD_MINOR(ci->fd);
	ci->max_w = e.ability[1] & 0xffff;
	return 0;
}

unsigned int hd_chip_cap_last(int refresh)
{
	vpd_cap_sys_info_t e;
	unsigned int dev, last = 0;

	if (refresh && g_nvt.vpd_fd >= 0)
		nvt_env_update();
	for (dev = 0; dev < HD_VIDEOCAP_DEVS; dev++)
		if (cap_entry(dev, &e) == 0)
			last = dev;
	return last;
}

void hd_chip_cap_limits(struct hd_cap_limits *l)
{
	const uint16_t *h = (const uint16_t *)limit;

	l->ratio_h = caps_valid && ability[VCAP_ABILITY_SC_H_RATIO / 4] ? ability[VCAP_ABILITY_SC_H_RATIO / 4] : 16;
	l->ratio_v = caps_valid && ability[VCAP_ABILITY_SC_V_RATIO / 4] ? ability[VCAP_ABILITY_SC_V_RATIO / 4] : 16;
	l->crop_wmin = caps_valid ? h[VCAP_LIMIT_SC_W_MIN / 2] : 64;
	l->crop_hmin = caps_valid ? h[VCAP_LIMIT_SC_H_MIN / 2] : 1;
	l->crop_wmax = caps_valid && h[VCAP_LIMIT_SC_W_MAX / 2] ? h[VCAP_LIMIT_SC_W_MAX / 2] : 4096;
	l->crop_hmax = caps_valid && h[VCAP_LIMIT_SC_H_MAX / 2] ? h[VCAP_LIMIT_SC_H_MAX / 2] : 4096;
	l->fmt_ability = caps_valid ? ability[VCAP_ABILITY_DMA_FMT / 4] : 0x3;
}

int hd_chip_cap_fmt_ok(HD_VIDEO_PXLFMT fmt)
{
	struct hd_cap_limits l;
	unsigned int bit;

	switch (nvt_buf_type(fmt)) {
	case 0x10: bit = 0x2; break;	/* YUV420 */
	case 0x11: bit = 0x8; break;	/* YUV420 SCE */
	case 0x12: bit = 0x20; break;	/* YUV420 MB */
	case 0x20: bit = 0x1; break;	/* YUV422 */
	case 0x21: bit = 0x4; break;	/* YUV422 SCE */
	case 0x22: bit = 0x10; break;	/* YUV422 MB */
	default: return 0;
	}
	hd_chip_cap_limits(&l);
	return (l.fmt_ability & bit) != 0;
}

/* ---- one picture by user trigger ---- */

/*
 * USR_PROC_TRIGGER_CAPTURE: the path's output (HD_VIDEOCAP_PARAM_OUT, or
 * the frame's size and format) into the frame's buffer, its input cropped
 * by HD_VIDEOCAP_PARAM_IN_CROP. Unlike the vendor library this one states
 * the buffer's picture size (dst_bg): the vendor's leaves it 0 and the
 * capture (vendor and open alike) then refuses every such job.
 */
HD_RESULT hd_chip_cap_push(const struct hd_trig_cap *t, const HD_VIDEO_FRAME *f)
{
	const struct hd_cap_path *c = t->cfg;
	struct hd_cap_info ci;
	usr_trigger_cap_t k;
	UINT32 w = c->out_set ? c->out.dim.w : f->dim.w;
	UINT32 h = c->out_set ? c->out.dim.h : f->dim.h;
	HD_VIDEO_PXLFMT fmt = c->out_set ? c->out.pxlfmt : f->pxlfmt;
	unsigned int ddr;

	if (!w || !h || !hd_chip_cap_fmt_ok(fmt))
		return HD_ERR_PARAM;
	if (hd_chip_ddr_of_pa(f->phy_addr[0], &ddr) < 0 || ddr != f->ddr_id)
		return HD_ERR_PARAM;
	if (hd_chip_cap_info(t->dev, &ci, 0) < 0)
		return HD_ERR_NOT_AVAIL;
	memset(&k, 0, sizeof(k));
	k.fd = t->fd;
	k.out.ddr_id = f->ddr_id;
	k.out.addr_pa = f->phy_addr[0];
	k.out.size = hd_frame_size(w, h, fmt);
	k.info.type = nvt_buf_type(fmt);
	k.info.w = w;
	k.info.h = h;
	/*
	 * the reservation's owner: a vendor vpd that checks capture buffers
	 * (v2.133) reserves the buffer under this id and refuses 0, which the
	 * vendor library sends; the path's id when the frame names none
	 */
	k.info.pathid = f->reserved[0] ? f->reserved[0] : t->path_id;
	k.src_bg_w = ci.w;
	k.src_bg_h = ci.h;
	k.ch = t->dev;
	k.path = t->out;
	k.frame_rate = 30;
	if (c->crop.mode == HD_CROP_ON) {
		k.scale_enable = 1;
		k.src_crop.x = c->crop.win.rect.x;
		k.src_crop.y = c->crop.win.rect.y;
		k.src_crop.w = c->crop.win.rect.w;
		k.src_crop.h = c->crop.win.rect.h;
		k.dst_rect.w = w;
		k.dst_rect.h = h;
	}
	k.flip_mode = (c->out.dir & HD_VIDEO_DIR_MIRRORX ? 1 : 0) | (c->out.dir & HD_VIDEO_DIR_MIRRORY ? 2 : 0);
	k.cap_method = f->reserved[4] <= 2 ? f->reserved[4] : 0;
	k.dst_bg_w = w;
	k.dst_bg_h = h;
	k.queue_handle = t->queue;
	if (nvt_vpd_ioctl(USR_PROC_TRIGGER_CAPTURE, &k, 0) < 0)
		return HD_ERR_SYS;
	return HD_OK;
}

HD_RESULT hd_chip_cap_pull(const struct hd_trig_cap *t, HD_VIDEO_FRAME *f, INT32 wait_ms)
{
	usr_recv_cap_t k;

	memset(&k, 0, sizeof(k));
	k.queue_handle = t->queue;
	k.wait_ms = wait_ms;
	k.fd = t->fd;
	if (hd_chip_ioctl(g_nvt.vpd_fd, USR_PROC_RECV_DATA_CAPTURE, &k, 0) < 0)
		return errno == 15 ? HD_ERR_TIMEDOUT : HD_ERR_SYS;
	if (k.status != 1)
		return k.status == 0 ? HD_ERR_TIMEDOUT : HD_ERR_FAIL;
	f->phy_addr[0] = k.addr_pa;
	f->timestamp = k.timestamp * 1000;	/* us */
	if (!f->dim.w || !f->dim.h) {
		f->dim.w = k.w;
		f->dim.h = k.h;
	}
	if (!f->pxlfmt)
		f->pxlfmt = nvt_pxlfmt(k.fmt);
	return HD_OK;
}

/* ---- privacy masks (VCAP316's mask windows, drawn into every path of a channel) ---- */

/* the capture ids (chip, vcap, vi, ch) and the paths of videocap device dev */
static int cap_ids(unsigned int dev, vcap_ioc_vg_fd_t *a, struct hd_cap_info *ci)
{
	if (hd_chip_cap_info(dev, ci, 0) < 0)
		return -1;
	memset(a, 0, sizeof(*a));
	a->version = VCAP_IOC_VERSION;
	a->fd = EM_FD(0x10, ci->chip, EM_FD_ENGINE(ci->fd), EM_FD_MINOR(ci->fd));	/* path 0's entity */
	return vcap_ioctl(VCAP_IOC_VG_FD_CONVERT, a) == HD_OK ? 0 : -1;
}

static HD_RESULT mask_ctrl(const vcap_ioc_vg_fd_t *id, unsigned int path, unsigned int win, int en)
{
	vcap_ioc_mask_ctrl_t c;

	memset(&c, 0, sizeof(c));
	c.version = VCAP_IOC_VERSION;
	c.chip = id->chip;
	c.vcap = id->vcap;
	c.vi = id->vi;
	c.ch = id->ch;
	c.path = (unsigned char)path;
	c.win_idx = win;
	c.win_enb = en != 0;
	return vcap_ioctl(VCAP_IOC_MASK_CTRL, &c);
}

/* the mask window on every path of the channel: off or on */
HD_RESULT hd_chip_cap_mask_enable(unsigned int dev, unsigned int win, int en)
{
	vcap_ioc_vg_fd_t id;
	struct hd_cap_info ci;
	unsigned int k;
	HD_RESULT r;

	if (cap_ids(dev, &id, &ci) < 0)
		return HD_ERR_SYS;
	for (k = 0; k < ci.paths; k++)
		if ((r = mask_ctrl(&id, k, win, en)) != HD_OK)
			return r;
	return HD_OK;
}

/* alpha 0..255 as the mask's 0..7 (0, 12.5 .. 100 %) */
static uint32_t mask_alpha(UINT32 a)
{
	static const UINT32 top[] = { 0, 64, 95, 127, 159, 191, 223 };
	uint32_t i;

	for (i = 0; i < 7; i++)
		if (a <= top[i])
			return i;
	return 7;
}

/*
 * Mask window win of channel dev: the rectangle from corner 0 to corners
 * 1 (width) and 3 (height), in the channel's input; then on, on every
 * path (as the vendor's: a mask shows as soon as it is set).
 */
HD_RESULT hd_chip_cap_mask_set(unsigned int dev, unsigned int win, const HD_OSG_MASK_ATTR *m)
{
	vcap_ioc_vg_fd_t id;
	vcap_ioc_mask_win_t w;
	struct hd_cap_info ci;
	HD_RESULT r;

	if (cap_ids(dev, &id, &ci) < 0)
		return HD_ERR_SYS;
	if ((m->position[0].x & 1) || m->position[1].x <= m->position[0].x || m->position[3].y <= m->position[0].y ||
	    (ci.w & 3) || m->color >= 8)
		return HD_ERR_NG;
	if ((r = hd_chip_cap_mask_enable(dev, win, 0)) != HD_OK)
		return r;
	memset(&w, 0, sizeof(w));
	w.version = VCAP_IOC_VERSION;
	w.chip = id.chip;
	w.vcap = id.vcap;
	w.vi = id.vi;
	w.ch = id.ch;
	w.win_idx = win;
	w.x = m->position[0].x;
	w.y = m->position[0].y;
	w.w = m->position[1].x - m->position[0].x;
	w.h = m->position[3].y - m->position[0].y;
	w.bg_w = ci.w;
	w.bg_h = ci.h;
	w.color = m->color;
	w.alpha = mask_alpha(m->alpha);
	if ((r = vcap_ioctl(VCAP_IOC_MASK_SET_WIN, &w)) != HD_OK)
		return r;
	return hd_chip_cap_mask_enable(dev, win, 1);
}

/* the capture's mask palette (8 colours), set or read back */
HD_RESULT hd_chip_cap_palette(unsigned int dev, HD_OSG_PALETTE_TBL *t, int set)
{
	vcap_ioc_vg_fd_t id;
	vcap_ioc_palette_t p;
	struct hd_cap_info ci;
	unsigned int i;
	HD_RESULT r;

	if (cap_ids(dev, &id, &ci) < 0)
		return HD_ERR_SYS;
	for (i = 0; i < 8; i++) {
		memset(&p, 0, sizeof(p));
		p.version = VCAP_IOC_VERSION;
		p.chip = id.chip;
		p.vcap = id.vcap;
		p.p_id = i;
		if (set) {
			p.color = (uint32_t)t->pal_cr[i] << 16 | (uint32_t)t->pal_cb[i] << 8 | t->pal_y[i];
			r = vcap_ioctl(VCAP_IOC_PALETTE_SET_COLOR, &p);
		} else {
			r = vcap_ioctl(VCAP_IOC_PALETTE_GET_COLOR, &p);
			t->pal_y[i] = (UINT8)p.color;
			t->pal_cb[i] = (UINT8)(p.color >> 8);
			t->pal_cr[i] = (UINT8)(p.color >> 16);
		}
		if (r != HD_OK)
			return r;
	}
	return HD_OK;
}
