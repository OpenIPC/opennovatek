// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * NA51103: kernel graphs (vpd) for bound flows.
 *
 * A group (all lines into one videoout device) becomes one description for
 * VPD_SET_GRAPH: a vpd_graph_t header, then the entities ("ENTY" records:
 * vpd_entity_t + the type's data) and the lines ("LINE" records: links
 * between entity records). A playback line videodec -> videoproc ->
 * videoout gives datain -> decoder -> vpe -> osg -> display, the last two
 * shared by all lines of the display. The description is rebuilt from the
 * current settings on every apply and set again under the group's graph id;
 * VPD_APPLY then switches the kernel to it. Field values follow the vendor
 * library (see docs in this directory's README).
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hdal_int.h"
#include "na51103.h"

#define DESC_STEP	0x2000
#define MAX_ENT_PER_LINE	8
#define FLOW_1_1	0x10001

struct desc {
	unsigned char *buf;
	size_t len, cap;
	unsigned int last_ent;		/* offset of the last entity record */
	int nr_ent;
	/* per line: its entity record offsets in order */
	unsigned int ent[HD_GROUP_LINES][MAX_ENT_PER_LINE];
	int nent[HD_GROUP_LINES];
	int line_idx[HD_GROUP_LINES];
	int nlines;
	unsigned int groupfd;
};

/* ---- formats ---- */

unsigned int nvt_buf_type(HD_VIDEO_PXLFMT fmt)
{
	switch ((UINT32)fmt) {
	case HD_VIDEO_PXLFMT_YUV420:		return 0x10;
	case HD_VIDEO_PXLFMT_YUV420_NVX3:	return 0x11;
	case HD_VIDEO_PXLFMT_YUV420_MB:		return 0x12;
	case HD_VIDEO_PXLFMT_YUV420_MB2:	return 0x13;
	case HD_VIDEO_PXLFMT_YUV420_W8:		return 0x14;
	case 0x610c4420:			return 0x15;	/* YUV420_NVX4 */
	case 0x510cd420:			return 0x16;	/* YUV420_MB3 */
	case HD_VIDEO_PXLFMT_YUV422_ONE:	return 0x20;
	case HD_VIDEO_PXLFMT_YUV422_NVX3:	return 0x21;
	case HD_VIDEO_PXLFMT_ARGB1555:		return 0x31;
	case HD_VIDEO_PXLFMT_ARGB8888:		return 0x32;
	case HD_VIDEO_PXLFMT_RGB565:		return 0x33;
	case HD_VIDEO_PXLFMT_RGB888_PLANAR:	return 0x34;
	default:				return 0;
	}
}

HD_VIDEO_PXLFMT nvt_pxlfmt(unsigned int t)
{
	static const struct { unsigned int t; UINT32 f; } map[] = {
		{ 0x10, HD_VIDEO_PXLFMT_YUV420 }, { 0x11, HD_VIDEO_PXLFMT_YUV420_NVX3 },
		{ 0x12, HD_VIDEO_PXLFMT_YUV420_MB }, { 0x13, HD_VIDEO_PXLFMT_YUV420_MB2 },
		{ 0x14, HD_VIDEO_PXLFMT_YUV420_W8 }, { 0x20, HD_VIDEO_PXLFMT_YUV422_ONE },
		{ 0x21, HD_VIDEO_PXLFMT_YUV422_NVX3 }, { 0x31, HD_VIDEO_PXLFMT_ARGB1555 },
		{ 0x32, HD_VIDEO_PXLFMT_ARGB8888 }, { 0x33, HD_VIDEO_PXLFMT_RGB565 },
	};
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(map); i++)
		if (map[i].t == t)
			return map[i].f;
	return HD_VIDEO_PXLFMT_NONE;
}

/* frame size of a vpd buffer type */
UINT32 nvt_buf_type_size(unsigned int w, unsigned int h, unsigned int t)
{
	switch (t) {
	case 0x10: return HD_ALIGN_UP(h, 2) * HD_ALIGN_UP(w, 16) * 3 / 2;
	case 0x11: return HD_ALIGN_UP(h, 2) * ((((w + 31) >> 5) * 3 + 1) / 2) * 24;
	case 0x12: return HD_ALIGN_UP(h, 16) * HD_ALIGN_UP(w, 16) * 3 / 2;
	case 0x13: case 0x14: case 0x16:
		return HD_ALIGN_UP(h, 64) * HD_ALIGN_UP(w, 64) * 3 / 2;
	case 0x20: return HD_ALIGN_UP(h, 2) * HD_ALIGN_UP(w, 8) * 2;
	case 0x21: return HD_ALIGN_UP(h, 2) * ((w + 31) >> 5) * 48;
	case 0x22: return HD_ALIGN_UP(h, 16) * HD_ALIGN_UP(w, 16) * 2;
	case 0x31: case 0x33: return w * h * 2;
	case 0x32: return w * h * 4;
	case 0x34: return w * h * 3;
	default: return 0;
	}
}

/* ---- decoder capabilities: alignment of its frames per codec ---- */

static void vdec_align(HD_VIDEO_CODEC codec, unsigned int *aw, unsigned int *ah,
		       unsigned int *xw, unsigned int *xh)
{
	unsigned int off;
	uint32_t *s = (uint32_t *)g_nvt.vdec_spec;

	if (!g_nvt.vdec_spec_valid) {
		int fd = hd_sys_open("/dev/vdodec_ioctl", O_RDWR);

		if (fd >= 0) {
			if (hd_sys_ioctl(fd, _IOC(_IOC_READ | _IOC_WRITE, 'd', 102, 160), g_nvt.vdec_spec, 0) == 0)
				g_nvt.vdec_spec_valid = 1;
			hd_sys_close(fd);
		}
	}
	/* h264 at 0, h265 at 60: first_align at +16, extra_align at +24; jpeg align at 140 */
	off = codec == HD_CODEC_TYPE_H265 ? 60 : 0;
	if (g_nvt.vdec_spec_valid && codec != HD_CODEC_TYPE_JPEG && s[(off + 16) / 4] && s[(off + 20) / 4]) {
		*aw = s[(off + 16) / 4];
		*ah = s[(off + 20) / 4];
		*xw = s[(off + 24) / 4] ? s[(off + 24) / 4] : 1;
		*xh = s[(off + 28) / 4] ? s[(off + 28) / 4] : 1;
	} else if (g_nvt.vdec_spec_valid && codec == HD_CODEC_TYPE_JPEG && s[140 / 4]) {
		*aw = s[140 / 4];
		*ah = s[144 / 4];
		*xw = *xh = 1;
	} else {
		*aw = *ah = codec == HD_CODEC_TYPE_JPEG ? 16 : 64;
		*xw = *xh = 16;
	}
}

/* bitstream to raw size ratio (percent) for a codec at a QP: the kernel's tables */
static unsigned int bs_ratio(HD_VIDEO_CODEC codec, unsigned int qp)
{
	const unsigned char *t = g_nvt.spec.data;
	unsigned int i, n, base;

	switch (codec) {
	case HD_CODEC_TYPE_H264: base = 0; n = 20; break;
	case HD_CODEC_TYPE_H265: base = 40; n = 20; break;
	case HD_CODEC_TYPE_JPEG: base = 80; n = 100; break;
	case HD_CODEC_TYPE_RAW: return 100;
	default: return 30;
	}
	for (i = 0; i < n; i++)
		if (t[base + 2 * i] <= qp)
			return t[base + 2 * i + 1];
	return 30;
}

/* ---- the description buffer ---- */

static int desc_grow(struct desc *d, size_t need)
{
	size_t cap = d->cap;
	unsigned char *nb;

	while (d->len + need > cap)
		cap += need > DESC_STEP ? HD_ALIGN_UP(need, 4096) : DESC_STEP;
	if (cap == d->cap)
		return 0;
	nb = realloc(d->buf, cap);
	if (!nb)
		return -1;
	memset(nb + d->cap, 0, cap - d->cap);
	d->buf = nb;
	d->cap = cap;
	return 0;
}

static vpd_entity_t *ent_at(struct desc *d, unsigned int off)
{
	return (vpd_entity_t *)(d->buf + off + 8);
}

static void *ent_data(struct desc *d, unsigned int off)
{
	return d->buf + off + 8 + sizeof(vpd_entity_t);
}

/* existing record of (type, sn), or 0 */
static unsigned int ent_find(struct desc *d, unsigned int type, int sn)
{
	unsigned int o = sizeof(vpd_graph_t);

	if (!d->nr_ent)
		return 0;
	for (;;) {
		vpd_entity_t *e = ent_at(d, o);
		uint32_t next;

		if (e->type == type && e->sn == sn)
			return o;
		memcpy(&next, d->buf + o + 4, 4);
		if (!next)
			return 0;
		o = next;
	}
}

/* a new entity record with its data area preset to "not set" (0xFE bytes) */
static unsigned int ent_add(struct desc *d, unsigned int type, int sn, unsigned int bindfd, size_t data_size)
{
	size_t sz = 8 + sizeof(vpd_entity_t) + data_size;
	unsigned int off;
	uint32_t magic = VPD_ENTITY_MAGIC, next = 0;
	vpd_entity_t *e;

	if (desc_grow(d, sz) < 0)
		return 0;
	off = d->len;
	memcpy(d->buf + off, &magic, 4);
	memcpy(d->buf + off + 4, &next, 4);
	e = ent_at(d, off);
	memset(e, 0, sizeof(*e));
	e->type = type;
	e->group_id = 0xfe;
	e->sn = sn;
	e->ap_bindfd = bindfd;
	memset(ent_data(d, off), 0xfe, data_size);
	if (d->nr_ent) {
		uint32_t o = off;

		memcpy(d->buf + d->last_ent + 4, &o, 4);
	}
	d->last_ent = off;
	d->nr_ent++;
	d->len += sz;
	return off;
}

/* the user pointers inside the description, set once the buffer stops moving */
static void desc_fix_pointers(struct desc *d)
{
	unsigned int o = sizeof(vpd_graph_t);
	int i;

	for (i = 0; i < d->nr_ent; i++) {
		uint32_t next;

		ent_at(d, o)->e = (kulong)(uintptr_t)ent_data(d, o);
		memcpy(&next, d->buf + o + 4, 4);
		o = next;
	}
}

static void pool_common(vpd_pool_t *p, unsigned int type, const char *name, int w, int h, int fps, int vch,
			unsigned int fmt, unsigned int size)
{
	p->type = type;
	snprintf(p->name, sizeof(p->name), "%s", name);
	p->width = w;
	p->height = h;
	p->fps = fps;
	p->vch = vch;
	p->dst_fmt = fmt;
	p->gs_flow_rate = FLOW_1_1;
	p->size = size;
	p->enable = 1;
}

static unsigned int ceil10(unsigned int c)
{
	return (c + 9) / 10;
}

/* ---- entities of a playback line ---- */

static HD_PATH_ID path_of(enum hd_unit u, unsigned int dev, unsigned int in, unsigned int out)
{
	static const HD_DAL base[] = { HD_DAL_VIDEODEC_BASE, HD_DAL_VIDEOPROC_BASE, HD_DAL_VIDEOOUT_BASE,
				       HD_DAL_VIDEOENC_BASE };

	return ((base[u] + dev) << 16) | ((in + 1) << 8) | (out + 1);
}

static int dec_fps(const struct hd_dec_cfg *c)
{
	UINT32 f = c->path.max_mem.frame_rate;

	return f && f != VPD_NULL ? (int)f : 30;
}

static HD_VIDEO_PXLFMT dec_main_fmt(HD_VIDEO_CODEC codec)
{
	return codec == HD_CODEC_TYPE_H265 ? HD_VIDEO_PXLFMT_YUV420_MB2 : HD_VIDEO_PXLFMT_YUV420;
}

static unsigned int add_datain(struct desc *d, const struct hd_line_member *m)
{
	struct hd_dec_cfg *c = hd_dec_cfg(m->out);
	const HD_VIDEODEC_MAXMEM *mm = &c->path.max_mem;
	int sn = 0x70000000 | (m->out * nvt_chip_num() + m->dev);
	unsigned int o, w = HD_ALIGN_UP(mm->dim.w, 16), h = HD_ALIGN_UP(mm->dim.h, 16);
	unsigned int win, avg, size, cnt10, maxc, bsc = mm->bs_counts, fps = dec_fps(c);
	vpd_pool_t *p;
	vpd_din_entity_t *din;
	char name[64];

	if (!c->set)
		return 0;
	if ((o = ent_find(d, VPD_DIN_ENTITY, sn)))
		return o;
	o = ent_add(d, VPD_DIN_ENTITY, sn, path_of(HD_UNIT_VIDEODEC, m->dev, m->in, m->out), sizeof(*din));
	if (!o)
		return 0;
	ent_at(d, o)->feature = VPD_FLAG_OUTBUF_MAX_CNT | VPD_FLAG_STOP_WHEN_APPLY;
	win = mm->max_bs_size;
	if (!win) {
		unsigned int qp = mm->codec_type == HD_CODEC_TYPE_JPEG ? 85 : 15;

		win = nvt_buf_type_size(w, h, 0x10) * bs_ratio(mm->codec_type, qp) / 100;
		if (win < 0x21c00)
			win = 0x21c00;
	}
	avg = (mm->max_bitrate ? mm->max_bitrate : 0x300000) / 8 / (mm->frame_rate ? mm->frame_rate : 25);
	size = bsc > 2 ? avg * (bsc - 2) + 2 * win : 2 * win;
	cnt10 = bsc > 2 ? 10 * bsc : 20;
	maxc = bsc > 2 ? bsc : 2;
	p = &ent_at(d, o)->pool[0];
	snprintf(name, sizeof(name), "disp_dec_in_%#x", sn);
	pool_common(p, VPD_POOL_DISP_DEC_IN, name, w, h, fps, m->dev, VPD_BUF_DATA, size);
	p->ddr_id = mm->ddr_id;
	p->win_size = win;
	p->count_decuple = cnt10;
	p->max_counts = maxc;
	din = ent_data(d, o);
	din->pch = m->out;
	din->fmt = VPD_BUF_DATA;
	din->buf_dim.w = din->dim.w = w;
	din->buf_dim.h = din->dim.h = h;
	din->attr_vch = m->dev;
	din->is_audio = 0;
	return o;
}

static unsigned int add_decoder(struct desc *d, const struct hd_line_member *m)
{
	struct hd_dec_cfg *c = hd_dec_cfg(m->out);
	const HD_VIDEODEC_MAXMEM *mm = &c->path.max_mem;
	HD_VIDEO_CODEC codec = mm->codec_type;
	int sn = 0x20000000 | (m->dev << 20) | m->out;
	unsigned int o, k, w = HD_ALIGN_UP(mm->dim.w, 16), h = HD_ALIGN_UP(mm->dim.h, 16), fps = dec_fps(c);
	unsigned int aw, ah, xw, xh, mw, mh, sw, sh, ratio = c->sub_ratio ? c->sub_ratio : 2, num = 1, den;
	unsigned int main_t = nvt_buf_type(dec_main_fmt(codec)), sub_t = nvt_buf_type(HD_VIDEO_PXLFMT_YUV420);
	vpd_dec_entity_t *de;
	char name[64];

	if (!c->set)
		return 0;
	if ((o = ent_find(d, VPD_DEC_ENTITY, sn)))
		return o;
	o = ent_add(d, VPD_DEC_ENTITY, sn, path_of(HD_UNIT_VIDEODEC, m->dev, m->in, m->out), sizeof(*de));
	if (!o)
		return 0;
	ent_at(d, o)->feature = VPD_FLAG_OUTBUF_MAX_CNT;
	vdec_align(codec, &aw, &ah, &xw, &xh);
	mw = HD_ALIGN_UP(mm->dim.w, aw);
	mh = HD_ALIGN_UP(mm->dim.h, ah);
	/* sub picture: 1/2..1/4, or 10/16 and 12/16 */
	den = ratio;
	if (ratio == 0x20) { num = 10; den = 16; }
	else if (ratio == 0x40) { num = 12; den = 16; }
	sw = HD_ALIGN_UP(mw * num / den, xw);
	sh = HD_ALIGN_UP(mh * num / den, xh);
	for (k = 0; k < 4; k++) {
		const HD_VIDEODEC_POOL *dp = &c->path.data_pool[k];
		vpd_pool_t *p = &ent_at(d, o)->pool[k];
		unsigned int n;

		if (dp->mode == HD_VIDEODEC_POOL_DISABLE || (dp->mode == HD_VIDEODEC_POOL_AUTO && k >= 2))
			continue;
		if (dp->mode == HD_VIDEODEC_POOL_ENABLE) {
			n = ceil10(dp->counts);
			if (n < mm->max_ref_num || n + 1 - mm->max_ref_num < 2) {
				HDAL_ERR("decoder %u: pool %u counts %u too small for %u references", m->out, k,
					 (unsigned)dp->counts, (unsigned)mm->max_ref_num);
				return 0;
			}
			p->ddr_id = dp->ddr_id;
			p->count_decuple = dp->counts;
			p->max_counts = n + 1 - mm->max_ref_num;
		} else {
			p->count_decuple = 15;
			p->max_counts = 2;
		}
		if (k == 0) {
			snprintf(name, sizeof(name), "disp_dec_out_%#x", sn);
			pool_common(p, VPD_POOL_DISP_DEC_OUT, name, w, h, fps, m->dev, main_t,
				    (codec == HD_CODEC_TYPE_JPEG ? 0 : (HD_ALIGN_UP(mh, 64) * HD_ALIGN_UP(mw, 64)) >> 4) +
				    nvt_buf_type_size(mw, mh, main_t));
		} else if (k == 1) {
			snprintf(name, sizeof(name), "disp_dec_out_ratio_%#x", sn);
			pool_common(p, VPD_POOL_DISP_DEC_OUT_RATIO, name, w, h, fps, m->dev, sub_t,
				    nvt_buf_type_size(sw, sh, sub_t));
		} else {
			p->width = w;
			p->height = h;
			p->fps = fps;
			p->vch = m->dev;
			p->gs_flow_rate = FLOW_1_1;
			p->enable = 1;
		}
	}
	de = ent_data(d, o);
	de->pch = m->out;
	de->attr_vch = m->dev;
	de->dst_pos.x = de->dst_pos.y = 0;
	de->dst_bg_dim.w = w;
	de->dst_bg_dim.h = h;
	de->dst_fmt = main_t;
	de->yuv_width_threshold = 0;
	de->sub_yuv_ratio = ent_at(d, o)->pool[1].enable ? ratio : 0;
	de->max_ref_num = mm->max_ref_num;
	de->codec_type = codec;
	de->dec_out_mode = 0;
	de->dec_out_mode2 = 0;
	return o;
}

/* vpe minors: handed out in order of first use, per (device, output) */
static unsigned int vpe_keys[256];
static int vpe_used[256];

static int vpe_minor(unsigned int dev, unsigned int out)
{
	unsigned int key = dev << 16 | out, i;

	for (i = 0; i < 256; i++)
		if (vpe_used[i] && vpe_keys[i] == key)
			return i;
	for (i = 0; i < 256; i++) {
		if (!vpe_used[i]) {
			vpe_used[i] = 1;
			vpe_keys[i] = key;
			return i;
		}
	}
	return -1;
}

int hd_chip_vpe_minor(unsigned int dev, unsigned int out)
{
	return vpe_minor(dev, out);
}

void hd_chip_graph_forget_dev(enum hd_unit u, unsigned int dev, unsigned int out)
{
	unsigned int i;

	if (u != HD_UNIT_VIDEOPROC)
		return;
	for (i = 0; i < 256; i++)
		if (vpe_used[i] && vpe_keys[i] == (dev << 16 | out))
			vpe_used[i] = 0;
}

static unsigned int add_vpe(struct desc *d, const struct hd_line_member *m, const struct hd_line_member *dec,
			    const struct hd_line_member *vo)
{
	struct hd_proc_cfg *c = hd_proc_cfg(m->dev);
	const HD_VIDEOPROC_OUT *po = &c->out[m->out];
	struct hd_out_win *ow = hd_out_win(vo->dev, vo->in);
	struct hd_dec_cfg *dc = hd_dec_cfg(dec->out);
	unsigned int lcd = vo->dev, o, k, fmt, bgw, bgh, visible;
	int minor = vpe_minor(m->dev, m->out), sn;
	const vpd_lcd_sys_info_t *li = nvt_lcd(lcd);
	vpd_vpe_entity_t *v;
	char name[16];

	if (!c->out_set[m->out] || !po->bg.w || !po->bg.h || !po->pxlfmt) {
		HDAL_ERR("videoproc %u out %u: HD_VIDEOPROC_PARAM_OUT (bg, pxlfmt) not set", m->dev, m->out);
		return 0;
	}
	if (minor < 0)
		return 0;
	sn = 0x40000000 | ((m->dev >> 9) << 20) | minor;
	if ((o = ent_find(d, VPD_VPE_1_ENTITY, sn)))
		return o;
	o = ent_add(d, VPD_VPE_1_ENTITY, sn, path_of(HD_UNIT_VIDEOPROC, m->dev, m->in, m->out), sizeof(*v));
	if (!o)
		return 0;
	visible = ow->win_set ? ow->win.visible : 1;
	ent_at(d, o)->feature = VPD_FLAG_OUTBUF_MAX_CNT | VPD_FLAG_HIGH_PRIORITY | VPD_FLAG_NEED_INBUF |
				VPD_FLAG_FLOW_BY_TICK | VPD_FLAG_ONE_BY_TICK | VPD_FLAG_GROUP |
				VPD_FLAG_DONT_CARE_CB_FAIL | (visible ? VPD_FLAG_ENODE_ENABLE : VPD_FLAG_DIR_CB);
	ent_at(d, o)->group_id = 0x02000000 | ((d->groupfd & 0xff) << 16) | lcd;
	fmt = nvt_buf_type(po->pxlfmt);
	bgw = po->bg.w;
	bgh = po->bg.h;
	snprintf(name, sizeof(name), "disp%u_in", lcd);
	for (k = 0; k < 4; k++) {
		const HD_VIDEOPROC_POOL *pp = &c->dev.data_pool[k];
		vpd_pool_t *p = &ent_at(d, o)->pool[k];

		if (pp->mode == HD_VIDEOPROC_POOL_DISABLE || (pp->mode == HD_VIDEOPROC_POOL_AUTO && k))
			continue;
		if (pp->mode == HD_VIDEOPROC_POOL_ENABLE && c->dev_set) {
			if (ceil10(pp->counts) < 3) {
				HDAL_ERR("videoproc %u: a display needs 3 output buffers", m->dev);
				return 0;
			}
			p->ddr_id = pp->ddr_id;
			p->count_decuple = pp->counts;
			p->max_counts = ceil10(pp->counts);
		} else {
			p->count_decuple = 30;
			p->max_counts = 3;
		}
		pool_common(p, VPD_POOL_DISP_IN(lcd), name, bgw, bgh, nvt_lcd_fps(lcd), lcd, fmt,
			    nvt_buf_type_size(bgw, bgh, fmt));
	}
	v = ent_data(d, o);
	v->pch_count = 1;
	v->engine_nu = 0;
	v->pch = 0;
	if (c->in_crop.mode == HD_CROP_ON) {
		v->crop_rect.x = c->in_crop.win.rect.x;
		v->crop_rect.y = c->in_crop.win.rect.y;
		v->crop_rect.w = c->in_crop.win.rect.w;
		v->crop_rect.h = c->in_crop.win.rect.h;
		v->crop_bg_dim.w = c->in_crop.win.coord.w;
		v->crop_bg_dim.h = c->in_crop.win.coord.h;
	}
	v->buf_size = nvt_buf_type_size(HD_ALIGN_UP(dc->path.max_mem.dim.w, 16), HD_ALIGN_UP(dc->path.max_mem.dim.h, 16),
					nvt_buf_type(dec_main_fmt(dc->path.max_mem.codec_type)));
	v->dst_fmt = fmt;
	v->dst_bg_dim.w = li->fb0_win.width;
	v->dst_bg_dim.h = li->fb0_win.height;
	if (visible) {
		const HD_URECT *r = ow->win_set ? &ow->win.rect : &po->rect;

		/* the scaler writes even sizes on 4-pixel steps (vendor: aligned down) */
		v->dst_rect.x = HD_ALIGN_DOWN(r->x, 4);
		v->dst_rect.y = HD_ALIGN_DOWN(r->y, 2);
		v->dst_rect.w = HD_ALIGN_DOWN(r->w, 4);
		v->dst_rect.h = HD_ALIGN_DOWN(r->h, 2);
	} else {
		v->dst_rect.x = v->dst_rect.y = 0;
		v->dst_rect.w = 64;
		v->dst_rect.h = 64;
	}
	if (ow->psr_set && ow->psr.visible) {
		v->dst_rect2.x = HD_ALIGN_DOWN(ow->psr.rect.x, 4);
		v->dst_rect2.y = HD_ALIGN_DOWN(ow->psr.rect.y, 2);
		v->dst_rect2.w = HD_ALIGN_DOWN(ow->psr.rect.w, 4);
		v->dst_rect2.h = HD_ALIGN_DOWN(ow->psr.rect.h, 2);
	}
	v->draw_sequence = ow->win_set && ow->win.layer < HD_WIN_LAYER_MAX ? ow->win.layer : 0;
	v->flip_mode = (po->dir & HD_VIDEO_DIR_MIRRORX ? 1 : 0) | (po->dir & HD_VIDEO_DIR_MIRRORY ? 2 : 0);
	v->rotate_mode = 0;
	v->is_combined_job = 0;
	v->sub_ratio_thld = 0x20003;	/* the vendor's default */
	return o;
}

static unsigned int add_osg(struct desc *d, unsigned int lcd, const struct hd_line_member *proc)
{
	struct hd_proc_cfg *c = hd_proc_cfg(proc->dev);
	const HD_VIDEOPROC_POOL *pp = &c->dev.data_pool[0];
	const vpd_lcd_sys_info_t *li = nvt_lcd(lcd);
	unsigned int o, fmt = nvt_buf_type(c->out[proc->out].pxlfmt), w = li->fb0_win.width, h = li->fb0_win.height;
	vpd_osg_entity_t *g;
	vpd_pool_t *p;
	char name[16];

	if ((o = ent_find(d, VPD_OSG_ENTITY, 0x41000000 | lcd)))
		return o;
	o = ent_add(d, VPD_OSG_ENTITY, 0x41000000 | lcd, path_of(HD_UNIT_VIDEOOUT, lcd, 0, 0), sizeof(*g));
	if (!o)
		return 0;
	p = &ent_at(d, o)->pool[0];
	if (c->dev_set && pp->mode == HD_VIDEOPROC_POOL_DISABLE) {
		p->enable = 0;
	} else {
		snprintf(name, sizeof(name), "disp%u_in", lcd);
		pool_common(p, VPD_POOL_DISP_IN(lcd), name, w, h, nvt_lcd_fps(lcd) > 30 ? 30 : nvt_lcd_fps(lcd),
			    lcd, fmt, nvt_buf_type_size(w, h, fmt));
		if (c->dev_set && pp->mode == HD_VIDEOPROC_POOL_ENABLE) {
			p->ddr_id = pp->ddr_id;
			p->count_decuple = pp->counts;
			p->max_counts = pp->max_counts / 10;
			p->min_counts = pp->min_counts / 10;
		} else {
			p->count_decuple = 30;
			p->max_counts = 3;
		}
		p->is_duplicate = 1;
	}
	g = ent_data(d, o);
	g->attr_vch = 0;
	g->src_fmt = fmt;
	g->src_bg_dim.w = w;
	g->src_bg_dim.h = h;
	g->param = 0x3efefefe;	/* direction bits clear */
	return o;
}

static unsigned int add_display(struct desc *d, unsigned int lcd, const struct hd_line_member *proc)
{
	struct hd_proc_cfg *c = hd_proc_cfg(proc->dev);
	const vpd_lcd_sys_info_t *li = nvt_lcd(lcd);
	unsigned int type_byte = (li->word[0] >> 16) & 0xff, chip = (li->word[0] >> 4) & 3;
	unsigned int o, w = li->fb0_win.width, h = li->fb0_win.height;
	unsigned int fps = nvt_lcd_fps(lcd) > 30 ? 30 : nvt_lcd_fps(lcd);
	int sn = (type_byte << 24) | (chip << 20);
	vpd_disp_entity_t *de;
	vpd_pool_t *p;

	if ((o = ent_find(d, VPD_DISP_ENTITY, sn)))
		return o;
	o = ent_add(d, VPD_DISP_ENTITY, sn, path_of(HD_UNIT_VIDEOOUT, lcd, 0, 0), sizeof(*de));
	if (!o)
		return 0;
	ent_at(d, o)->feature = VPD_FLAG_HIGH_PRIORITY | VPD_FLAG_REFERENCE_CLOCK;
	p = &ent_at(d, o)->pool[0];
	pool_common(p, VPD_POOL_END, "end", w, h, fps, lcd, 0, 0);
	de = ent_data(d, o);
	de->lcd_vch = lcd;
	de->src_fmt = nvt_buf_type(c->out[proc->out].pxlfmt);
	de->src_bg_dim.w = w;
	de->src_bg_dim.h = h;
	de->src_rect.x = de->src_rect.y = 0;
	de->src_rect.w = w;
	de->src_rect.h = h;
	de->disp1_rect.x = de->disp1_rect.y = 0;
	de->disp1_rect.w = li->desk_res.width;
	de->disp1_rect.h = li->desk_res.height;
	de->src_frame_rate = fps;
	de->feature = 0;
	return o;
}

/* ---- entities of an encode line ---- */

/* the frame rate an encoder runs at (its rate control), 0 if not known */
static unsigned int enc_fps(const struct hd_enc_cfg *c)
{
	UINT32 base, incr;

	if (c->out.codec_type == HD_CODEC_TYPE_JPEG) {
		base = c->jpeg_rc.frame_rate_base;
		incr = c->jpeg_rc.frame_rate_incr;
	} else if (!(c->set & HD_ENC_SET_RC)) {
		return 0;
	} else if (c->rc.rc_mode == HD_RC_MODE_FIX_QP) {
		base = c->rc.fixqp.frame_rate_base;
		incr = c->rc.fixqp.frame_rate_incr;
	} else if (c->rc.rc_mode >= HD_RC_MODE_CBR && c->rc.rc_mode <= HD_RC_MODE_EVBR) {
		base = c->rc.cbr.frame_rate_base;
		incr = c->rc.cbr.frame_rate_incr;
	} else {
		return 0;
	}
	return base && incr ? base / incr : 0;
}

/* the encode size (IN, turned for 90 / 270) and its buffer size */
static void enc_dims(const struct hd_enc_cfg *c, unsigned int *w, unsigned int *h, unsigned int *bw,
		     unsigned int *bh)
{
	UINT32 rot = (UINT32)c->in.dir & 0x01ff0000u;

	*w = c->in.dim.w;
	*h = c->in.dim.h;
	if (rot == HD_VIDEO_DIR_ROTATE_90 || rot == HD_VIDEO_DIR_ROTATE_270) {
		*w = c->in.dim.h;
		*h = c->in.dim.w;
	}
	*bw = HD_ALIGN_UP(*w, 16);
	*bh = HD_ALIGN_UP(*h, 2);
}

static unsigned int dir_rotate(HD_VIDEO_DIR dir)
{
	switch ((UINT32)dir & 0x01ff0000u) {
	case HD_VIDEO_DIR_ROTATE_180: return 3;
	case HD_VIDEO_DIR_ROTATE_270: return 1;
	case HD_VIDEO_DIR_ROTATE_90: return 2;
	default: return 0;
	}
}

/* the scaler feeding an encoder: its output is the encoder's input picture */
static unsigned int add_vpe_enc(struct desc *d, const struct hd_line_member *m, const struct hd_line_member *dec,
				const struct hd_line_member *ve)
{
	struct hd_proc_cfg *c = hd_proc_cfg(m->dev);
	const HD_VIDEOPROC_OUT *po = &c->out[m->out];
	struct hd_enc_cfg *ec = hd_enc_cfg(ve->dev, ve->in);
	struct hd_dec_cfg *dc = hd_dec_cfg(dec->out);
	unsigned int o, k, fmt, ow, oh, fps = 30, flow = FLOW_1_1, in_fps, out_fps;
	int minor = vpe_minor(m->dev, m->out), sn;
	HD_VIDEO_PXLFMT pf;
	vpd_vpe_entity_t *v;
	char name[64];

	if (!ec || minor < 0)
		return 0;
	/* HD_VIDEOPROC_PARAM_OUT, or else the encoder's input */
	if (c->out_set[m->out] && po->bg.w && po->bg.h && po->pxlfmt) {
		ow = po->bg.w;
		oh = po->bg.h;
		pf = po->pxlfmt;
	} else if (ec->set & HD_ENC_SET_IN) {
		ow = ec->in.dim.w;
		oh = ec->in.dim.h;
		pf = ec->in.pxl_fmt;
	} else {
		HDAL_ERR("videoproc %u out %u: no output size (HD_VIDEOPROC_PARAM_OUT or the encoder's IN)", m->dev, m->out);
		return 0;
	}
	fmt = nvt_buf_type(pf);
	ow = HD_ALIGN_UP(ow, 16);
	oh = HD_ALIGN_UP(oh, 2);
	sn = 0x40000000 | ((m->dev >> 9) << 20) | minor;
	if ((o = ent_find(d, VPD_VPE_1_ENTITY, sn)))
		return o;
	if (!nvt_pool_exists(VPD_POOL_ENC_SCL_OUT, 0)) {
		HDAL_ERR("no enc_scl_out pool (HD_COMMON_MEM_ENC_SCL_OUT_POOL)");
		return 0;
	}
	o = ent_add(d, VPD_VPE_1_ENTITY, sn, path_of(HD_UNIT_VIDEOPROC, m->dev, m->in, m->out), sizeof(*v));
	if (!o)
		return 0;
	ent_at(d, o)->feature = 0x8605;
	ent_at(d, o)->group_id = 0xf1000000;
	/* transcode: the encoder's rate if it is the decoder's or lower */
	in_fps = dc->path.max_mem.frame_rate;
	out_fps = enc_fps(ec);
	if (in_fps && out_fps && out_fps <= in_fps) {
		fps = out_fps;
		flow = out_fps < in_fps ? in_fps | out_fps << 16 : FLOW_1_1;
	}
	snprintf(name, sizeof(name), "enc_scl_out_%#x", sn);
	for (k = 0; k < 4; k++) {
		const HD_VIDEOPROC_POOL *pp = &c->dev.data_pool[k];
		vpd_pool_t *p = &ent_at(d, o)->pool[k];

		if (pp->mode == HD_VIDEOPROC_POOL_DISABLE || (pp->mode == HD_VIDEOPROC_POOL_AUTO && k))
			continue;
		if (pp->mode == HD_VIDEOPROC_POOL_ENABLE && c->dev_set) {
			if (ceil10(pp->counts) < 1)
				return 0;
			p->ddr_id = pp->ddr_id;
			p->count_decuple = pp->counts;
			p->max_counts = ceil10(pp->counts);
		} else {
			p->count_decuple = 30;
			p->max_counts = 1;
		}
		pool_common(p, VPD_POOL_ENC_SCL_OUT, name, ow, oh, fps, ve->dev, fmt, nvt_buf_type_size(ow, oh, fmt));
		p->gs_flow_rate = flow;
	}
	v = ent_data(d, o);
	v->pch_count = 1;
	v->engine_nu = 0;
	v->pch = 0;
	if (c->in_crop.mode == HD_CROP_ON) {
		v->crop_rect.x = c->in_crop.win.rect.x;
		v->crop_rect.y = c->in_crop.win.rect.y;
		v->crop_rect.w = c->in_crop.win.rect.w;
		v->crop_rect.h = c->in_crop.win.rect.h;
		v->crop_bg_dim.w = c->in_crop.win.coord.w;
		v->crop_bg_dim.h = c->in_crop.win.coord.h;
	}
	v->buf_size = nvt_buf_type_size(HD_ALIGN_UP(dc->path.max_mem.dim.w, 16), HD_ALIGN_UP(dc->path.max_mem.dim.h, 16),
					nvt_buf_type(dec_main_fmt(dc->path.max_mem.codec_type)));
	v->dst_fmt = fmt;
	v->dst_bg_dim.w = ow;
	v->dst_bg_dim.h = oh;
	if (c->out_set[m->out] && po->rect.w && po->rect.h) {
		v->dst_rect.x = po->rect.x;
		v->dst_rect.y = po->rect.y;
		v->dst_rect.w = po->rect.w;
		v->dst_rect.h = po->rect.h;
	} else {
		v->dst_rect.x = v->dst_rect.y = 0;
		v->dst_rect.w = ow;
		v->dst_rect.h = oh;
	}
	v->flip_mode = c->out_set[m->out] ? ((po->dir & HD_VIDEO_DIR_MIRRORX ? 1 : 0) |
					     (po->dir & HD_VIDEO_DIR_MIRRORY ? 2 : 0)) : 0;
	v->rotate_mode = 0;
	v->is_combined_job = 1;
	v->sub_ratio_thld = 0x20003;
	return o;
}

/* the H.26x or JPEG encoder: its bitstream pool and settings */
static unsigned int add_venc(struct desc *d, const struct hd_line_member *m)
{
	struct hd_enc_cfg *c = hd_enc_cfg(m->dev, m->in);
	HD_VIDEO_CODEC codec;
	unsigned int o, k, w, h, bw, bh, fps, qp, frame, avg, bitrate, type;
	int sn;
	unsigned char *b;
	char name[64];

	if (!c || !(c->set & HD_ENC_SET_OUT) || !(c->set & HD_ENC_SET_IN)) {
		HDAL_ERR("videoenc %u in %u: HD_VIDEOENC_PARAM_IN and _OUT_ENC_PARAM are required", m->dev, m->in);
		return 0;
	}
	codec = c->out.codec_type;
	if (codec != HD_CODEC_TYPE_JPEG && !(c->set & HD_ENC_SET_RC)) {
		HDAL_ERR("videoenc %u in %u: HD_VIDEOENC_PARAM_OUT_RATE_CONTROL is required", m->dev, m->in);
		return 0;
	}
	type = codec == HD_CODEC_TYPE_JPEG ? VPD_MJPEG_ENTITY : VPD_H26X_ENTITY;
	sn = (codec == HD_CODEC_TYPE_JPEG ? 0x33000000 : 0x31000000) | (m->dev << 20) | m->in;
	if ((o = ent_find(d, type, sn)))
		return o;
	enc_dims(c, &w, &h, &bw, &bh);
	fps = enc_fps(c);
	if (codec == HD_CODEC_TYPE_JPEG) {
		bitrate = c->jpeg_rc.bitrate;
		qp = c->jpeg_rc.vbr_mode == 2 ? c->out.jpeg.image_quality : c->jpeg_rc.max_quality;
	} else if (c->rc.rc_mode == HD_RC_MODE_FIX_QP) {
		bitrate = 0;
		qp = c->rc.fixqp.fix_i_qp;
	} else {
		bitrate = c->rc.cbr.bitrate;
		qp = c->rc.cbr.min_i_qp;
	}
	/* a picture's bitstream estimate: the compressed frame size at that QP's ratio */
	frame = bs_ratio(codec, qp) * nvt_buf_type_size(w, h, 0x11) / 100;
	if (frame < 0x19500)
		frame = 0x19500;
	avg = fps ? bitrate / 8 / fps : 0;
	o = ent_add(d, type, sn, path_of(HD_UNIT_VIDEOENC, m->dev, m->in, m->out),
		    type == VPD_H26X_ENTITY ? VPD_H26X_DATA_SIZE : VPD_MJPEG_DATA_SIZE);
	if (!o)
		return 0;
	ent_at(d, o)->feature = VPD_FLAG_OUTBUF_MAX_CNT | 0x200;
	snprintf(name, sizeof(name), "enc_out_%#x", sn);
	for (k = 0; k < 4; k++) {
		const HD_VIDEOENC_POOL *ep = &c->path.data_pool[k];
		vpd_pool_t *p = &ent_at(d, o)->pool[k];
		unsigned int n, size, maxc, cnt10;

		/* a pool not used stays all zero (as the vendor's) */
		if (ep->mode == HD_VIDEOENC_POOL_DISABLE || (ep->mode == HD_VIDEOENC_POOL_AUTO && k))
			continue;
		if (ep->mode == HD_VIDEOENC_POOL_ENABLE) {
			n = ceil10(ep->counts);
			size = n <= 2 ? 2 * frame : avg * (n - 2) + 2 * frame;
			maxc = n <= 2 ? 2 : n;
			cnt10 = ep->counts;
		} else {
			n = 3;
			size = avg + 2 * frame;
			maxc = 3;
			cnt10 = 30;
		}
		pool_common(p, VPD_POOL_ENC_OUT, name, HD_ALIGN_UP(w, 16), HD_ALIGN_UP(h, 16), fps, m->in, VPD_BUF_DATA,
			    size);
		p->gs_flow_rate = 0x001e001e;
		p->ddr_id = ep->mode == HD_VIDEOENC_POOL_ENABLE ? (unsigned int)ep->ddr_id : 0;
		p->win_size = frame;
		p->count_decuple = cnt10;
		p->max_counts = maxc;
		p->min_counts = 0;
	}
	b = ent_data(d, o);
	if (type == VPD_H26X_ENTITY) {
		uint32_t wv[4] = { m->in, codec <= HD_CODEC_TYPE_H265 ? (uint32_t)codec : 2, fps, 0x001e001e };
		uint32_t src[7] = { nvt_buf_type(c->in.pxl_fmt), bw, bh, 0, 0, w, h };

		memcpy(b, wv, sizeof(wv));
		memcpy(b + 0xec, src, sizeof(src));
		nvt_venc_h26x_params(b + 0x108, c, bw, bh, c->in.pxl_fmt);
	} else {
		uint32_t jv[17] = { m->in, nvt_buf_type(c->in.pxl_fmt), bw, bh, 0, 0, w, h, c->jpeg_rc.vbr_mode,
				    c->jpeg_rc.vbr_mode == 2 ? c->out.jpeg.image_quality : c->jpeg_rc.quality,
				    c->jpeg_rc.min_quality, c->jpeg_rc.max_quality, c->jpeg_rc.bitrate,
				    c->jpeg_rc.frame_rate_base, c->jpeg_rc.frame_rate_incr, dir_rotate(c->in.dir),
				    c->out.jpeg.retstart_interval };

		memcpy(b, jv, sizeof(jv));
	}
	return o;
}

/* the dataout the application reads the bitstreams from */
static unsigned int add_dout(struct desc *d, const struct hd_line_member *m)
{
	struct hd_enc_cfg *c = hd_enc_cfg(m->dev, m->in);
	int sn = 0x71000000 | (m->out * nvt_chip_num() + m->dev);
	unsigned int o, fps;
	uint32_t *w;

	if ((o = ent_find(d, VPD_DOUT_ENTITY, sn)))
		return o;
	o = ent_add(d, VPD_DOUT_ENTITY, sn, path_of(HD_UNIT_VIDEOENC, m->dev, m->in, m->out), VPD_DOUT_DATA_SIZE);
	if (!o)
		return 0;
	pool_common(&ent_at(d, o)->pool[0], VPD_POOL_END, "end", 0, 0, 30, 0, 0, 0);
	w = ent_data(d, o);
	fps = c && (c->set & HD_ENC_SET_RC) ? enc_fps(c) : 30;
	w[3] = fps;			/* src_frame_rate */
	w[4] = FLOW_1_1;		/* fps_ratio */
	return o;
}

static int add_line(struct desc *d, const struct hd_line *l)
{
	const struct hd_line_member *dec = &l->m[0], *proc = &l->m[1], *vo = &l->m[2];
	unsigned int e[5];
	int i, n = d->nlines;

	if (l->nr != 3 || dec->unit != HD_UNIT_VIDEODEC || proc->unit != HD_UNIT_VIDEOPROC)
		return -1;
	if (vo->unit == HD_UNIT_VIDEOENC) {
		/* transcode: datain -> decoder -> vpe -> h26x / mjpeg -> dataout */
		if (!(e[0] = add_datain(d, dec)) || !(e[1] = add_decoder(d, dec)) ||
		    !(e[2] = add_vpe_enc(d, proc, dec, vo)) || !(e[3] = add_venc(d, vo)) || !(e[4] = add_dout(d, vo)))
			return -1;
		goto links;
	}
	if (vo->unit != HD_UNIT_VIDEOOUT)
		return -1;
	if (!(e[0] = add_datain(d, dec)) || !(e[1] = add_decoder(d, dec)) ||
	    !(e[2] = add_vpe(d, proc, dec, vo)) || !(e[3] = add_osg(d, vo->dev, proc)) ||
	    !(e[4] = add_display(d, vo->dev, proc)))
		return -1;
links:
	for (i = 0; i < 5; i++)
		d->ent[n][i] = e[i];
	d->nent[n] = 5;
	d->line_idx[n] = l->idx;
	d->nlines++;
	return 0;
}

/* line records; a link already in an earlier line is left out */
static int add_line_records(struct desc *d, unsigned int *first)
{
	unsigned int prev = 0;
	int i, j, k, lines = 0;

	*first = 0;
	for (i = 0; i < d->nlines; i++) {
		uint32_t links[2 * MAX_ENT_PER_LINE], rec[4];
		int nl = 0;

		for (j = 0; j + 1 < d->nent[i]; j++) {
			int dup = 0;

			for (k = 0; k < i && !dup; k++) {
				int jj;

				for (jj = 0; jj + 1 < d->nent[k]; jj++)
					if (d->ent[k][jj] == d->ent[i][j] && d->ent[k][jj + 1] == d->ent[i][j + 1])
						dup = 1;
			}
			if (dup)
				continue;
			links[2 * nl] = d->ent[i][j];
			links[2 * nl + 1] = d->ent[i][j + 1];
			nl++;
		}
		if (!nl)
			continue;
		if (desc_grow(d, 16 + 8 * nl) < 0)
			return -1;
		rec[0] = VPD_LINE_MAGIC;
		rec[1] = 0;
		rec[2] = d->line_idx[i];
		rec[3] = nl;
		memcpy(d->buf + d->len, rec, 16);
		memcpy(d->buf + d->len + 16, links, 8 * nl);
		if (prev) {
			uint32_t o = d->len;

			memcpy(d->buf + prev + 4, &o, 4);
		} else {
			*first = d->len;
		}
		prev = d->len;
		d->len += 16 + 8 * nl;
		lines++;
	}
	return lines;
}

/* VPD_SET_GRAPH + VPD_APPLY of a description; writes back the graph id */
static int set_and_apply(unsigned char *buf, int *id)
{
	vpd_graph_t *g = (vpd_graph_t *)buf;
	int mask;

	g->len = HD_ALIGN_UP(g->len, 8);
	if (hd_sys_ioctl(g_nvt.vpd_fd, VPD_SET_GRAPH, buf, g->len) < 0) {
		HDAL_ERR("VPD_SET_GRAPH: %s", strerror(errno));
		return -1;
	}
	*id = g->id;
	mask = 1 << (g->id & 0xffff);
	if ((g->id & 0xffff) > VPD_MAX_GRAPH_ID || hd_sys_ioctl(g_nvt.vpd_fd, VPD_APPLY, &mask, 0) < 0) {
		HDAL_ERR("VPD_APPLY of graph %d: %s", g->id, strerror(errno));
		return -1;
	}
	return 0;
}

int nvt_graph_apply_empty(int id)
{
	union {
		vpd_graph_t g;
		unsigned char b[sizeof(vpd_graph_t)];
	} u;

	memset(&u, 0, sizeof(u));
	u.g.valid = 1;
	u.g.len = sizeof(vpd_graph_t);
	u.g.buf_size = DESC_STEP;
	u.g.id = id;
	u.g.type = 2;
	return set_and_apply(u.b, &id);
}

/*
 * Black video plane. The vendor library leaves the display's input frames as
 * they are (all zeros: green), and boards' module_init programs paint them;
 * this library paints them black itself (our choice), so a window that gets
 * no pictures shows black. The frames are the disp<lcd>_in pool's: every
 * frame-sized slot of the pool gets Y = 16 (bg_w x bg_h at its start) and
 * CbCr = 128 interleaved after it. Done before a group's graph is first
 * applied; YUV420 planes only.
 */
static void clear_disp_pool(unsigned int lcd, unsigned int w, unsigned int h, unsigned int fmt)
{
	vpd_pool_size_info_t q;
	size_t frame = (size_t)w * h * 3 / 2, n, k;
	unsigned char *p;

	if (fmt != 0x10 || !w || !h)
		return;
	memset(&q, 0, sizeof(q));
	q.type = VPD_POOL_DISP_IN(lcd);
	if (hd_sys_ioctl(g_nvt.vpd_fd, VPD_GET_POOL_INFO, &q, 0) != 0 || !q.size || !q.start_addr)
		return;
	p = hd_mem_map(0, q.start_addr, q.size);
	if (!p)
		return;
	n = q.size / frame;
	for (k = 0; k < n; k++) {
		memset(p + k * frame, 16, (size_t)w * h);
		memset(p + k * frame + (size_t)w * h, 128, (size_t)w * h / 2);
	}
	hd_mem_unmap(p);
}

/* the whole description of a group, from the current settings */
static int build_desc(struct desc *d, const struct hd_group_desc *gd)
{
	vpd_graph_t *g;
	unsigned int line_first;
	int i, lines;

	d->groupfd = gd->groupfd;
	if (desc_grow(d, sizeof(vpd_graph_t)) < 0)
		return -1;
	d->len = sizeof(vpd_graph_t);
	for (i = 0; i < gd->nr_lines; i++)
		if (add_line(d, &gd->lines[i]) < 0)
			return -1;
	lines = add_line_records(d, &line_first);
	if (lines < 0)
		return -1;
	desc_fix_pointers(d);
	g = (vpd_graph_t *)d->buf;
	g->valid = 1;
	g->len = d->len;
	g->id = gd->graph_id;
	g->buf_size = d->cap;
	g->type = 2;	/* display (playback / liveview) */
	g->entity_nr = d->nr_ent;
	g->line_nr = lines;
	g->entity_offs = d->nr_ent ? sizeof(vpd_graph_t) : 0;
	g->line_offs = line_first;
	return 0;
}

HD_RESULT hd_chip_graph_apply(struct hd_group_desc *gd)
{
	struct desc *d = calloc(1, sizeof(*d));
	int r = -1;

	if (!d)
		return HD_ERR_NOMEM;
	if (!gd->graph_id && gd->end_unit == HD_UNIT_VIDEOOUT) {
		const vpd_lcd_sys_info_t *li = nvt_lcd(gd->end_dev);

		clear_disp_pool(gd->end_dev, li->fb0_win.width, li->fb0_win.height, li->lcd_fmt);
	}
	if (build_desc(d, gd) == 0 && set_and_apply(d->buf, &gd->graph_id) == 0)
		r = 0;
	free(d->buf);
	free(d);
	return r ? HD_ERR_NG : HD_OK;
}

/*
 * A running line's crop changed (HD_VIDEOPROC_PARAM_IN_CROP / _PSR): the
 * vpe entity's new data goes to the kernel with VPD_UPDATE_ENTITY_SETTING
 * instead of a new graph: a header (the line index and graph id, the
 * entity's em fd), a copy of its vpd_entity_t, then its data.
 */
HD_RESULT hd_chip_graph_update_vpe(struct hd_group_desc *gd, const struct hd_line *l)
{
	struct desc *d = calloc(1, sizeof(*d));
	struct {
		vpd_update_entity_t h;
		vpd_vpe_entity_t data;
	} __attribute__((packed, aligned(8))) u;
	unsigned int o;
	int i, n = -1, r = -1;

	if (!d)
		return HD_ERR_NOMEM;
	if (build_desc(d, gd) < 0)
		goto out;
	for (i = 0; i < d->nlines; i++)
		if (d->line_idx[i] == l->idx)
			n = i;
	if (n < 0 || d->nent[n] < 3) {
		r = HD_ERR_NOT_FOUND;
		goto out;
	}
	o = d->ent[n][2];
	if (ent_at(d, o)->type != VPD_VPE_1_ENTITY) {
		r = HD_ERR_NOT_FOUND;
		goto out;
	}
	memset(&u, 0, sizeof(u));
	u.h.magic = VPD_ENTITY_MAGIC;
	u.h.len = sizeof(u.h) + sizeof(u.data);
	u.h.channel_fd.line_idx = l->idx;
	u.h.channel_fd.id = gd->graph_id;
	u.h.channel_fd.gs_ver_id = ent_at(d, o)->sn;
	u.h.id = gd->graph_id;
	u.h.entity = *ent_at(d, o);
	u.h.entity_offs = offsetof(__typeof__(u), data);
	memcpy(&u.data, ent_data(d, o), sizeof(u.data));
	/* EINVAL: vpd is between graphs; the crop is in the next one anyway */
	if (hd_sys_ioctl(g_nvt.vpd_fd, VPD_UPDATE_ENTITY_SETTING, &u, sizeof(u)) < 0 && errno != EINVAL)
		r = HD_ERR_NG;
	else
		r = 0;
out:
	free(d->buf);
	free(d);
	return r;
}

/* the em fd, type and line fd of a unit's entity in a running line */
int hd_chip_line_buf(const struct hd_line *l, int graph_id, enum hd_unit u, struct hd_line_buf *lb)
{
	const struct hd_line_member *m;
	unsigned int groupfd = l->groupfd;
	int minor;

	memset(lb, 0, sizeof(*lb));
	/* group fd, line index, first and "end 1" entity of the line (decoder line: 0 and 2) */
	lb->linefd = groupfd << 24 | (l->idx & 0xff) << 16 | 2;
	switch (u) {
	case HD_UNIT_VIDEODEC:
		m = &l->m[0];
		lb->entity_type = VPD_DEC_ENTITY;
		lb->entity_fd = 0x20000000 | (m->dev << 20) | m->out;
		lb->output = 1;
		return 0;
	case HD_UNIT_VIDEOPROC:
		m = &l->m[1];
		minor = vpe_minor(m->dev, m->out);
		if (minor < 0)
			return -1;
		lb->entity_type = VPD_VPE_1_ENTITY;
		lb->entity_fd = 0x40000000 | ((m->dev >> 9) << 20) | minor;
		lb->output = 1;
		return 0;
	case HD_UNIT_VIDEOOUT: {
		const vpd_lcd_sys_info_t *li = nvt_lcd(l->m[l->nr - 1].dev);

		lb->entity_type = VPD_DISP_ENTITY;
		lb->entity_fd = (((li->word[0] >> 16) & 0xff) << 24) | (((li->word[0] >> 4) & 3) << 20);
		lb->output = 0;
		return 0;
	}
	default:
		return -1;
	}
}

HD_RESULT hd_chip_graph_release(struct hd_group_desc *gd)
{
	if (!gd->graph_id)
		return HD_OK;
	if (nvt_graph_apply_empty(gd->graph_id) < 0)
		return HD_ERR_NG;
	gd->graph_id = 0;
	return HD_OK;
}

/* ---- bitstreams into bound decoders: VPD_PUT_COPY_MULTI_DIN ---- */

HD_RESULT hd_chip_send_bs(struct hd_chip_bs *bs, unsigned int n, INT32 wait_ms)
{
	vpd_multi_din_t e[64];
	vpd_put_copy_multi_bs_t h;
	unsigned int i;
	int r;

	if (n > ARRAY_SIZE(e))
		return HD_ERR_NOMEM;
	memset(e, 0, n * sizeof(e[0]));
	for (i = 0; i < n; i++) {
		uint32_t res[5];

		if (!bs[i].buf || !bs[i].len)
			continue;
		e[i].din.channel_fd.line_idx = bs[i].line_idx;
		e[i].din.channel_fd.id = bs[i].graph_id;
		e[i].din.bs_len = bs[i].len;
		e[i].din.bs_buf = (kulong)(uintptr_t)bs[i].buf;
		switch (bs[i].time_align) {
		case VPD_TIME_ALIGN_DISABLE: e[i].din.time_align_by_user = 1; break;
		case VPD_TIME_ALIGN_USER: e[i].din.time_align_by_user = bs[i].time_diff; break;
		case 0xfefe0afeu: e[i].din.time_align_by_user = 2; break;
		default: e[i].din.time_align_by_user = 0; break;
		}
		/* the user's time stamp and flags, which vpd copies into the datain buffer */
		res[0] = (uint32_t)bs[i].timestamp;
		res[1] = (uint32_t)(bs[i].timestamp >> 32);
		res[2] = bs[i].user_flag;
		res[3] = 0;
		res[4] = bs[i].user_reserved;
		memcpy(e[i].din.reserved, res, sizeof(res));
	}
	h.nr_bs = n;
	h.timeout_ms = wait_ms;
	h.multi_bs = (kulong)(uintptr_t)e;
	r = hd_sys_ioctl(g_nvt.vpd_fd, VPD_PUT_COPY_MULTI_DIN, &h, 0);
	if (r < 0) {
		int err = errno;

		if (err == EINTR || err == ETIMEDOUT || err == 4)
			return HD_ERR_TIMEDOUT;
		HDAL_ERR("VPD_PUT_COPY_MULTI_DIN: %s", strerror(err));
		return HD_ERR_NG;
	}
	for (i = 0; i < n; i++) {
		bs[i].fail_jobs = e[i].din.din_buf.fail_job_count;
		bs[i].time_ofs = e[i].din.din_buf.time_ofs;
	}
	return HD_OK;
}
