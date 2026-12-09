// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Open HDAL: on-screen graphics of hd_videoout and hd_videoenc (stamps,
 * masks, mosaics); hd_videoenc's part at the end.
 *
 * A stamp or mask is a path of its own: hd_videoout_open(HD_VIDEOOUT_IN(dev,
 * win), HD_VIDEOOUT_OUT(dev, HD_STAMP_EX(i) / HD_MASK_EX(i))), 32 stamps and
 * 16 masks a window. Setting one only stores it; starting it adds it to
 * the display's OSG, stopping or closing it takes it away. The OSG is the
 * display's own (the osg entity of its graph, channel = the display), so
 * positions are in the display's input picture whatever window the path
 * names. A display's set is sent whole: every started stamp of every
 * window, then every started mask, in window and port order. On a virtual
 * display (2..5), which has no graph, the set goes out with each pushed
 * frame, which the OSG draws into and gives back (pull_out_buf).
 *
 * As Novatek's NA51103 library: alphas are given to the engine as they
 * are (stamps 0..7, masks 0..255), a mask's palette index is its colour,
 * its border 2 pixels, masks need at least 8x8 and a rectangle's four
 * corners. Unlike it: the stamp alignment is converted to the engine's
 * values (the vendor passes HD's, whose names differ past TOP_RIGHT), a
 * mask palette can be read back, the mosaic attributes too, and a virtual
 * display's channel is that of chip 0.
 */
#include <stdlib.h>
#include <string.h>

#include "hdal_int.h"

/* the chip's port counts and places (hd_type.h, hd_chip.h): NA51103 0xa2 / 0xd2, NA51068 0xa2 / 0xea */
#define VO_STAMPS	HD_STAMP_EX_NUM
#define VO_MASKS	(HD_MASK_EX_MAX - HD_MASK_EX_BASE + 1)
#define VO_STAMP_PORT0	(HD_STAMP_EX_BASE + 1)	/* output byte of HD_STAMP_EX(0) */
#define VO_MASK_PORT0	(HD_MASK_EX_BASE + 1)	/* output byte of HD_MASK_EX(0) */

struct osg_stamp {
	unsigned char opened, enabled, img_set;
	HD_OSG_STAMP_IMG img;
	HD_OSG_STAMP_ATTR attr;
};

enum { MK_NONE, MK_MASK, MK_MOSAIC };

struct osg_mask {
	unsigned char opened, enabled, kind;
	HD_OSG_MASK_ATTR m;
	HD_OSG_MOSAIC_ATTR z;
};

struct vo_win {
	struct osg_stamp s[VO_STAMPS];
	struct osg_mask k[VO_MASKS];
};

static struct vo_win *vo[HD_VIDEOOUT_DEVS][HD_VIDEOOUT_PORTS];
static pthread_mutex_t osg_lock = PTHREAD_MUTEX_INITIALIZER;

int hd_osg_is_path(HD_PATH_ID path)
{
	return HD_GET_CTRL(path) != HD_CTRL && (HD_GET_IN(path) > 0x80 || HD_GET_OUT(path) > 0x80);
}

/* a videoout OSG path: device, window, and the stamp (kind 0) or mask (kind 1) */
static int vo_split(HD_PATH_ID path, unsigned int *dev, unsigned int *win, int *kind, unsigned int *idx)
{
	unsigned int in = HD_GET_IN(path), out = HD_GET_OUT(path);

	if (hd_unit_dev(HD_UNIT_VIDEOOUT, HD_GET_DEV(path), dev) < 0 || *dev >= HD_VIDEOOUT_DEVS)
		return -1;
	if (!in || in > HD_VIDEOOUT_PORTS)
		return -1;
	*win = in - 1;
	if (out >= VO_STAMP_PORT0 && out < VO_STAMP_PORT0 + VO_STAMPS) {
		*kind = 0;
		*idx = out - VO_STAMP_PORT0;
	} else if (out >= VO_MASK_PORT0 && out < VO_MASK_PORT0 + VO_MASKS) {
		*kind = 1;
		*idx = out - VO_MASK_PORT0;
	} else {
		return -1;
	}
	return 0;
}

/* HD's alignment -> the engine's (the corners and the middles it has) */
static UINT32 osg_align(HD_OSG_ALIGN_TYPE a)
{
	switch (a) {
	case HD_OSG_ALIGN_TYPE_TOP_MIDDLE: return 1;
	case HD_OSG_ALIGN_TYPE_TOP_RIGHT: return 2;
	case HD_OSG_ALIGN_TYPE_BOTTOM_LEFT: return 3;
	case HD_OSG_ALIGN_TYPE_BOTTOM_MIDDLE: return 4;
	case HD_OSG_ALIGN_TYPE_BOTTOM_RIGHT: return 5;
	case HD_OSG_ALIGN_TYPE_CENTER_MIDDLE: return 6;
	default: return 0;
	}
}

/*
 * A stamp's picture: an address in the DDR it names, for the engine reads
 * it by that address (else refused, and the one set before stays)
 */
static int stamp_img_ok(const HD_OSG_STAMP_IMG *img)
{
	unsigned int ddr;

	return img->p_addr && hd_chip_ddr_of_pa(img->p_addr, &ddr) == 0 && ddr == img->ddr_id;
}

static int mosaic_blk_ok(UINT32 w, UINT32 h)
{
	return w == h && (w == 8 || w == 16 || w == 32 || w == 64);
}

/* a display's started stamps and masks to its OSG channel */
static HD_RESULT vo_apply(unsigned int dev, int stamps, int masks)
{
	struct hd_osg_graph *g = NULL;
	struct hd_osg_mwin *m = NULL;
	unsigned int w, i, ng = 0, nm = 0, k;
	HD_RESULT r = HD_OK;

	if (stamps)
		g = calloc(HD_VIDEOOUT_PORTS * VO_STAMPS, sizeof(*g));
	if (masks)
		m = calloc(HD_VIDEOOUT_PORTS * VO_MASKS, sizeof(*m));
	if ((stamps && !g) || (masks && !m)) {
		free(g);
		free(m);
		return HD_ERR_NOMEM;
	}
	for (w = 0; w < HD_VIDEOOUT_PORTS; w++) {
		struct vo_win *v = vo[dev][w];

		if (!v)
			continue;
		for (i = 0; stamps && i < VO_STAMPS; i++) {
			const struct osg_stamp *s = &v->s[i];
			int t = hd_chip_osg_type(s->img.fmt);

			if (!s->enabled)
				continue;
			if (t < 0) {
				r = HD_ERR_NG;
				goto out;
			}
			g[ng].type = (UINT32)t;
			g[ng].w = s->img.dim.w;
			g[ng].h = s->img.dim.h;
			g[ng].pa = s->img.p_addr;
			g[ng].ddr = s->img.ddr_id;
			g[ng].x = (UINT32)s->attr.position.x;
			g[ng].y = (UINT32)s->attr.position.y;
			g[ng].alpha = s->attr.alpha & 0xff;
			g[ng].align = osg_align(s->attr.align_type);
			ng++;
		}
		for (i = 0; masks && i < VO_MASKS; i++) {
			const struct osg_mask *q = &v->k[i];
			const HD_UPOINT *p = q->kind == MK_MOSAIC ? q->z.position : q->m.position;

			if (!q->enabled || q->kind == MK_NONE)
				continue;
			for (k = 0; k < 4; k++) {
				m[nm].pos[k][0] = p[k].x;
				m[nm].pos[k][1] = p[k].y;
			}
			m[nm].border = 2;
			if (q->kind == MK_MOSAIC) {
				if (!mosaic_blk_ok(q->z.mosaic_blk_w, q->z.mosaic_blk_h)) {
					r = HD_ERR_SYS;
					goto out;
				}
				m[nm].mosaic = 1;
				m[nm].blk = q->z.mosaic_blk_w;
				m[nm].alpha = q->z.alpha > 255 ? 255 : q->z.alpha;
				m[nm].hollow = q->z.type != HD_OSG_MASK_TYPE_SOLID;
			} else {
				m[nm].alpha = q->m.alpha > 255 ? 255 : q->m.alpha;
				m[nm].hollow = q->m.type != HD_OSG_MASK_TYPE_SOLID;
				m[nm].pal = q->m.color & 0xff;
			}
			nm++;
		}
	}
	if (stamps)
		r = hd_chip_osg_windows(0, dev, g, ng);
	if (r == HD_OK && masks)
		r = hd_chip_osg_masks(0, dev, m, nm);
out:
	free(g);
	free(m);
	return r;
}

HD_RESULT hd_osg_vout_open(HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *path)
{
	HD_PATH_ID p = (HD_GET_DEV(out_id) << 16) | (HD_GET_IN(in_id) << 8) | HD_GET_OUT(out_id);
	unsigned int dev, win, idx;
	struct vo_win *v;
	int kind;
	HD_RESULT r = HD_OK;

	if (!path)
		return HD_ERR_NULL_PTR;
	if (HD_GET_DEV(in_id) != HD_GET_DEV(out_id) || vo_split(p, &dev, &win, &kind, &idx) < 0)
		return HD_ERR_IO;
	pthread_mutex_lock(&osg_lock);
	if (!(v = vo[dev][win]) && !(v = vo[dev][win] = calloc(1, sizeof(*v)))) {
		r = HD_ERR_NOMEM;
	} else if (kind ? v->k[idx].opened : v->s[idx].opened) {
		r = HD_ERR_ALREADY_OPEN;
	} else if (kind) {
		v->k[idx].opened = 1;
	} else {
		v->s[idx].opened = 1;
	}
	pthread_mutex_unlock(&osg_lock);
	*path = p;
	return r;
}

/* the record of an open OSG path */
static HD_RESULT vo_rec(HD_PATH_ID path, unsigned int *dev, struct osg_stamp **s, struct osg_mask **k)
{
	unsigned int win, idx;
	int kind;

	*s = NULL;
	*k = NULL;
	if (vo_split(path, dev, &win, &kind, &idx) < 0)
		return HD_ERR_PATH;
	if (!vo[*dev][win])
		return HD_ERR_NOT_OPEN;
	if (kind)
		*k = &vo[*dev][win]->k[idx];
	else
		*s = &vo[*dev][win]->s[idx];
	if (kind ? !(*k)->opened : !(*s)->opened)
		return HD_ERR_NOT_OPEN;
	return HD_OK;
}

HD_RESULT hd_osg_vout_start(HD_PATH_ID path, int start)
{
	struct osg_stamp *s;
	struct osg_mask *k;
	unsigned int dev;
	HD_RESULT r;

	pthread_mutex_lock(&osg_lock);
	if ((r = vo_rec(path, &dev, &s, &k)) != HD_OK)
		goto out;
	if (start && s && (!s->img_set || hd_chip_osg_type(s->img.fmt) < 0)) {
		r = HD_ERR_NO_CONFIG;
		goto out;
	}
	if (start && k && k->kind == MK_NONE) {
		r = HD_ERR_NO_CONFIG;
		goto out;
	}
	if (s)
		s->enabled = start != 0;
	else
		k->enabled = start != 0;
	/* virtual displays: with the next push */
	if (dev < 2 || !start)
		r = vo_apply(dev, s != NULL, k != NULL);
out:
	pthread_mutex_unlock(&osg_lock);
	return r;
}

HD_RESULT hd_osg_vout_close(HD_PATH_ID path)
{
	struct osg_stamp *s;
	struct osg_mask *k;
	unsigned int dev;
	HD_RESULT r;
	int was;

	pthread_mutex_lock(&osg_lock);
	if ((r = vo_rec(path, &dev, &s, &k)) != HD_OK) {
		pthread_mutex_unlock(&osg_lock);
		return r;
	}
	was = s ? s->enabled : k->enabled;
	if (s)
		memset(s, 0, sizeof(*s));
	else
		memset(k, 0, sizeof(*k));
	if (was)
		vo_apply(dev, s != NULL, k != NULL);
	pthread_mutex_unlock(&osg_lock);
	return HD_OK;
}

/* a rectangle's four corners (top left, top right, bottom right, bottom left), at least 8x8 */
static HD_RESULT mask_shape(unsigned int dev, const HD_UPOINT *p)
{
	UINT32 w, h;

	if (p[1].x < p[0].x || p[1].y != p[0].y || p[2].x != p[1].x || p[2].y < p[0].y || p[3].y != p[2].y ||
	    p[3].x != p[0].x)
		return HD_ERR_NG;
	if (p[1].x - p[0].x < 8 || p[2].y - p[0].y < 8)
		return HD_ERR_NOT_SUPPORT;
	hd_chip_lcd_dim(dev, &w, &h);
	if (w > 64 && h > 64 && (p[2].x > w || p[2].y > h))
		return HD_ERR_NG;
	return HD_OK;
}

HD_RESULT hd_osg_vout_set(HD_PATH_ID path, HD_VIDEOOUT_PARAM_ID id, void *p)
{
	struct osg_stamp *s;
	struct osg_mask *k;
	unsigned int dev, i;
	HD_RESULT r;

	pthread_mutex_lock(&osg_lock);
	if ((r = vo_rec(path, &dev, &s, &k)) != HD_OK)
		goto out;
	switch (id) {
	case HD_VIDEOOUT_PARAM_OUT_STAMP_IMG: {
		HD_OSG_STAMP_IMG *img = p;

		if (!s) {
			r = HD_ERR_NG;
			break;
		}
		if (!stamp_img_ok(img)) {
			r = HD_ERR_PARAM;
			break;
		}
		s->img = *img;
		s->img_set = 1;
		break;
	}
	case HD_VIDEOOUT_PARAM_OUT_STAMP_ATTR:
		if (!s)
			r = HD_ERR_NG;
		else
			s->attr = *(HD_OSG_STAMP_ATTR *)p;
		break;
	case HD_VIDEOOUT_PARAM_OUT_MASK_ATTR: {
		HD_OSG_MASK_ATTR *m = p;

		if (!k) {
			r = HD_ERR_NG;
			break;
		}
		if ((r = mask_shape(dev, m->position)) != HD_OK)
			break;
		k->m = *m;
		k->kind = MK_MASK;
		break;
	}
	case HD_VIDEOOUT_PARAM_OUT_MOSAIC_ATTR: {
		HD_OSG_MOSAIC_ATTR *z = p;

		if (!k) {
			r = HD_ERR_NG;
			break;
		}
		if ((r = mask_shape(dev, z->position)) != HD_OK)
			break;
		if (z->type != HD_OSG_MASK_TYPE_SOLID && z->type != HD_OSG_MASK_TYPE_INVERSE) {
			r = HD_ERR_NOT_SUPPORT;
			break;
		}
		k->z = *z;
		for (i = 0; i < 4; i++) {
			k->z.position[i].x &= ~1u;
			k->z.position[i].y &= ~1u;
		}
		k->kind = MK_MOSAIC;
		break;
	}
	case HD_VIDEOOUT_PARAM_OUT_PALETTE_TABLE:
		r = hd_chip_osg_palette(k != NULL, 1, p);
		break;
	default:	/* OUT_STAMP_BUF and the others: none on an OSG path */
		r = HD_ERR_NG;
		break;
	}
out:
	pthread_mutex_unlock(&osg_lock);
	return r;
}

HD_RESULT hd_osg_vout_get(HD_PATH_ID path, HD_VIDEOOUT_PARAM_ID id, void *p)
{
	struct osg_stamp *s;
	struct osg_mask *k;
	unsigned int dev;
	HD_RESULT r;

	pthread_mutex_lock(&osg_lock);
	if ((r = vo_rec(path, &dev, &s, &k)) != HD_OK)
		goto out;
	switch (id) {
	case HD_VIDEOOUT_PARAM_OUT_STAMP_IMG:
		if (!s)
			r = HD_ERR_NG;
		else
			*(HD_OSG_STAMP_IMG *)p = s->img;
		break;
	case HD_VIDEOOUT_PARAM_OUT_STAMP_ATTR:
		if (!s)
			r = HD_ERR_NG;
		else
			*(HD_OSG_STAMP_ATTR *)p = s->attr;
		break;
	case HD_VIDEOOUT_PARAM_OUT_MASK_ATTR:
		if (!k)
			r = HD_ERR_NG;
		else
			*(HD_OSG_MASK_ATTR *)p = k->m;
		break;
	case HD_VIDEOOUT_PARAM_OUT_MOSAIC_ATTR:
		if (!k)
			r = HD_ERR_NG;
		else
			*(HD_OSG_MOSAIC_ATTR *)p = k->z;
		break;
	case HD_VIDEOOUT_PARAM_OUT_PALETTE_TABLE:
		r = hd_chip_osg_palette(k != NULL, 0, p);
		break;
	default:
		r = HD_ERR_NG;
		break;
	}
out:
	pthread_mutex_unlock(&osg_lock);
	return r;
}

HD_RESULT hd_osg_vout_push(unsigned int dev, unsigned int win, unsigned long queue, HD_VIDEO_FRAME *f,
			   HD_VIDEO_FRAME *outf)
{
	HD_RESULT r;

	(void)win;
	if (!f->phy_addr[0])
		return HD_ERR_NOT_SUPPORT;
	pthread_mutex_lock(&osg_lock);
	r = vo_apply(dev, 1, 1);
	pthread_mutex_unlock(&osg_lock);
	if (r != HD_OK)
		return r;
	return hd_chip_osg_push(0, dev, queue, f, outf ? outf->blk : 0);
}

HD_RESULT hd_osg_vout_pull(unsigned int dev, unsigned long queue, HD_VIDEO_FRAME *f, INT32 wait_ms)
{
	UINTPTR user = 0;
	HD_RESULT r;

	(void)dev;
	r = hd_chip_osg_pull(queue, wait_ms, f, &user);
	if (r == HD_OK)
		f->blk = user;
	return r;
}

/* hd_videoout_uninit: every display's OSG emptied, the records freed */
void hd_osg_vout_uninit(void)
{
	unsigned int d, w;

	pthread_mutex_lock(&osg_lock);
	for (d = 0; d < HD_VIDEOOUT_DEVS; d++) {
		int any = 0;

		for (w = 0; w < HD_VIDEOOUT_PORTS; w++) {
			unsigned int i;

			if (!vo[d][w])
				continue;
			for (i = 0; i < VO_STAMPS; i++)
				any |= vo[d][w]->s[i].enabled;
			for (i = 0; i < VO_MASKS; i++)
				any |= vo[d][w]->k[i].enabled;
			free(vo[d][w]);
			vo[d][w] = NULL;
		}
		if (any)
			vo_apply(d, 1, 1);
	}
	pthread_mutex_unlock(&osg_lock);
}

/*
 * ---- videoenc: stamps and masks of an encode channel ----
 *
 * Paths hd_videoenc_open(HD_VIDEOENC_IN(dev, HD_STAMP(i) / HD_MASK(i)),
 * HD_VIDEOENC_OUT(dev, ch)): 16 stamps and 16 masks a channel, drawn by
 * the encoder itself (its OSD and mask windows, as the vendor library
 * does unless libvendor_media selects an external OSG). Set stores;
 * start puts it on the encoder, stop and close take it off.
 */
#define VE_STAMPS	16
#define VE_MASKS	HD_MASK_NUM
#define VE_STAMP_PORT0	(HD_STAMP_BASE + 1)	/* input byte of HD_STAMP(0) */
#define VE_MASK_PORT0	(HD_MASK_BASE + 1)	/* input byte of HD_MASK(0) */

struct ve_chan {
	struct osg_stamp s[VE_STAMPS];
	struct osg_mask k[VE_MASKS];
};

static struct ve_chan *ve[HD_VIDEOENC_DEVS][HD_VIDEOENC_PORTS];

static int ve_split(HD_PATH_ID path, unsigned int *dev, unsigned int *ch, int *kind, unsigned int *idx)
{
	unsigned int in = HD_GET_IN(path), out = HD_GET_OUT(path);

	if (hd_unit_dev(HD_UNIT_VIDEOENC, HD_GET_DEV(path), dev) < 0 || *dev >= HD_VIDEOENC_DEVS || !out ||
	    out > HD_VIDEOENC_PORTS)
		return -1;
	*ch = out - 1;
	if (in >= VE_STAMP_PORT0 && in < VE_STAMP_PORT0 + VE_STAMPS) {
		*kind = 0;
		*idx = in - VE_STAMP_PORT0;
	} else if (in >= VE_MASK_PORT0 && in < VE_MASK_PORT0 + VE_MASKS) {
		*kind = 1;
		*idx = in - VE_MASK_PORT0;
	} else {
		return -1;
	}
	return 0;
}

HD_RESULT hd_osg_venc_open(HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *path)
{
	HD_PATH_ID p = (HD_GET_DEV(out_id) << 16) | (HD_GET_IN(in_id) << 8) | HD_GET_OUT(out_id);
	unsigned int dev, ch, idx;
	struct hd_enc_cfg *c;
	struct ve_chan *v;
	int kind;
	HD_RESULT r = HD_OK;

	if (!path)
		return HD_ERR_NULL_PTR;
	if (HD_GET_DEV(in_id) != HD_GET_DEV(out_id) || ve_split(p, &dev, &ch, &kind, &idx) < 0)
		return HD_ERR_IO;
	c = hd_enc_cfg(dev, ch);
	if (!c || !c->opened)
		return HD_ERR_NG;	/* the channel's own path first */
	pthread_mutex_lock(&osg_lock);
	if (!(v = ve[dev][ch]) && !(v = ve[dev][ch] = calloc(1, sizeof(*v))))
		r = HD_ERR_NOMEM;
	else if (kind ? v->k[idx].opened : v->s[idx].opened)
		r = HD_ERR_ALREADY_OPEN;
	else if (kind)
		v->k[idx].opened = 1;
	else
		v->s[idx].opened = 1;
	pthread_mutex_unlock(&osg_lock);
	*path = p;
	return r;
}

static HD_RESULT ve_rec(HD_PATH_ID path, struct hd_enc_cfg **c, unsigned int *idx, struct osg_stamp **s,
			struct osg_mask **k)
{
	unsigned int dev, ch;
	int kind;

	*s = NULL;
	*k = NULL;
	if (ve_split(path, &dev, &ch, &kind, idx) < 0)
		return HD_ERR_PATH;
	*c = hd_enc_cfg(dev, ch);
	if (!*c || !(*c)->opened || !ve[dev][ch])
		return HD_ERR_NOT_OPEN;
	if (kind)
		*k = &ve[dev][ch]->k[*idx];
	else
		*s = &ve[dev][ch]->s[*idx];
	if (kind ? !(*k)->opened : !(*s)->opened)
		return HD_ERR_NOT_OPEN;
	return HD_OK;
}

static HD_RESULT ve_apply(const struct hd_enc_cfg *c, unsigned int idx, struct osg_stamp *s, struct osg_mask *k, int on)
{
	if (s)
		return hd_chip_venc_osd(c, idx, on, &s->img, &s->attr);
	return hd_chip_venc_mask(c, idx, on, k->kind == MK_MASK ? &k->m : NULL, k->kind == MK_MOSAIC ? &k->z : NULL);
}

HD_RESULT hd_osg_venc_start(HD_PATH_ID path, int start)
{
	struct hd_enc_cfg *c;
	struct osg_stamp *s;
	struct osg_mask *k;
	unsigned int idx;
	HD_RESULT r;

	pthread_mutex_lock(&osg_lock);
	if ((r = ve_rec(path, &c, &idx, &s, &k)) != HD_OK)
		goto out;
	if (start && s && (!s->img_set ||
			   (s->img.dim.w && s->attr.position.x + (INT64)s->img.dim.w > (INT64)c->in.dim.w) ||
			   (s->img.dim.h && s->attr.position.y + (INT64)s->img.dim.h > (INT64)c->in.dim.h))) {
		r = HD_ERR_PARAM;	/* not set, or past the encoded picture (the vendor's -34) */
		goto out;
	}
	if (start && k && k->kind == MK_NONE) {
		r = HD_ERR_NO_CONFIG;
		goto out;
	}
	r = ve_apply(c, idx, s, k, start);
	if (r == HD_OK) {
		if (s)
			s->enabled = start != 0;
		else
			k->enabled = start != 0;
	}
out:
	pthread_mutex_unlock(&osg_lock);
	return r;
}

HD_RESULT hd_osg_venc_close(HD_PATH_ID path)
{
	struct hd_enc_cfg *c;
	struct osg_stamp *s;
	struct osg_mask *k;
	unsigned int idx;
	HD_RESULT r;

	pthread_mutex_lock(&osg_lock);
	if ((r = ve_rec(path, &c, &idx, &s, &k)) == HD_OK) {
		if (s ? s->enabled : k->enabled)
			ve_apply(c, idx, s, k, 0);
		if (s)
			memset(s, 0, sizeof(*s));
		else
			memset(k, 0, sizeof(*k));
	}
	pthread_mutex_unlock(&osg_lock);
	return r;
}

HD_RESULT hd_osg_venc_set(HD_PATH_ID path, HD_VIDEOENC_PARAM_ID id, void *p)
{
	struct hd_enc_cfg *c;
	struct osg_stamp *s;
	struct osg_mask *k;
	unsigned int idx, i;
	HD_RESULT r;

	pthread_mutex_lock(&osg_lock);
	if ((r = ve_rec(path, &c, &idx, &s, &k)) != HD_OK)
		goto out;
	switch (id) {
	case HD_VIDEOENC_PARAM_IN_STAMP_IMG:
		if (!s) {
			r = HD_ERR_NG;
			break;
		}
		if (!stamp_img_ok(p)) {
			r = HD_ERR_PARAM;
			break;
		}
		/* the encoder's OSD: widths a multiple of 4, heights even (as the vendor's) */
		s->img = *(HD_OSG_STAMP_IMG *)p;
		s->img.dim.w = (s->img.dim.w + 2) & ~3u;
		s->img.dim.h &= ~1u;
		s->img_set = 1;
		break;
	case HD_VIDEOENC_PARAM_IN_STAMP_ATTR: {
		HD_OSG_STAMP_ATTR *a = p;

		if (!s) {
			r = HD_ERR_NG;
		} else if (a->align_type != HD_OSG_ALIGN_TYPE_TOP_LEFT || a->alpha >= 8) {
			r = HD_ERR_NOT_SUPPORT;
		} else if ((s->img.dim.w && a->position.x + (INT64)s->img.dim.w > (INT64)c->in.dim.w) ||
			   (s->img.dim.h && a->position.y + (INT64)s->img.dim.h > (INT64)c->in.dim.h)) {
			r = HD_ERR_NG;
		} else {
			s->attr = *a;
		}
		break;
	}
	case HD_VIDEOENC_PARAM_IN_MASK_ATTR: {
		HD_OSG_MASK_ATTR *m = p;
		const HD_UPOINT *q = m->position;

		if (!k) {
			r = HD_ERR_NG;
		} else if (q[1].x < q[0].x || q[1].y != q[0].y || q[2].x != q[1].x || q[2].y < q[0].y ||
			   q[3].y != q[2].y || q[3].x != q[0].x) {
			r = HD_ERR_NG;
		} else if (q[1].x - q[0].x < 8 || q[2].y - q[0].y < 8) {
			r = HD_ERR_NOT_SUPPORT;
		} else if (q[2].x > c->in.dim.w || q[2].y > c->in.dim.h) {
			r = HD_ERR_NG;
		} else {
			k->m = *m;
			k->kind = MK_MASK;
		}
		break;
	}
	case HD_VIDEOENC_PARAM_IN_MOSAIC_ATTR: {
		HD_OSG_MOSAIC_ATTR *z = p;
		const HD_UPOINT *q = z->position;

		if (!k) {
			r = HD_ERR_NG;
		} else if (q[1].x < q[0].x || q[1].y != q[0].y || q[2].x != q[1].x || q[2].y < q[0].y ||
			   q[3].y != q[2].y || q[3].x != q[0].x) {
			r = HD_ERR_NG;
		} else if (q[1].x - q[0].x < 8 || q[2].y - q[0].y < 8 ||
			   (z->type != HD_OSG_MASK_TYPE_SOLID && z->type != HD_OSG_MASK_TYPE_INVERSE)) {
			r = HD_ERR_NOT_SUPPORT;
		} else {
			k->z = *z;
			for (i = 0; i < 4; i++) {
				k->z.position[i].x &= ~1u;
				k->z.position[i].y &= ~1u;
			}
			k->kind = MK_MOSAIC;
		}
		break;
	}
	default:	/* IN_STAMP_BUF and the rest: none on an OSG path */
		r = HD_ERR_NG;
		break;
	}
out:
	pthread_mutex_unlock(&osg_lock);
	return r;
}

HD_RESULT hd_osg_venc_get(HD_PATH_ID path, HD_VIDEOENC_PARAM_ID id, void *p)
{
	struct hd_enc_cfg *c;
	struct osg_stamp *s;
	struct osg_mask *k;
	unsigned int idx;
	HD_RESULT r;

	pthread_mutex_lock(&osg_lock);
	if ((r = ve_rec(path, &c, &idx, &s, &k)) != HD_OK)
		goto out;
	if (id == HD_VIDEOENC_PARAM_IN_STAMP_IMG && s)
		*(HD_OSG_STAMP_IMG *)p = s->img;
	else if (id == HD_VIDEOENC_PARAM_IN_STAMP_ATTR && s)
		*(HD_OSG_STAMP_ATTR *)p = s->attr;
	else if (id == HD_VIDEOENC_PARAM_IN_MASK_ATTR && k)
		*(HD_OSG_MASK_ATTR *)p = k->m;
	else if (id == HD_VIDEOENC_PARAM_IN_MOSAIC_ATTR && k)
		*(HD_OSG_MOSAIC_ATTR *)p = k->z;
	else
		r = HD_ERR_NG;
out:
	pthread_mutex_unlock(&osg_lock);
	return r;
}
