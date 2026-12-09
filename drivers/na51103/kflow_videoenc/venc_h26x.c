// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_videoenc: the H.264/H.265 entity ("h26xenc", TYPE_H26X_ENC)
 * over open_kdrv_venc.
 */
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <kwrap/cpu.h>
#include <comm/log.h>
#include "venc_int.h"
#include <nvt_hdal_mem.h>

/* defaults when kdrv cannot tell (32 channels; kdrv_venc tells the real count) */
#define H26X_DEF_CHIPS		1
#define H26X_DEF_CHNS		32

static int h26x_cb(void *info, void *user_data);
static INT32 h26x_reserve(UINT32 pa, int ddr) { return 0; }
static INT32 h26x_free(UINT32 pa, int ddr) { return 0; }

static KDRV_VDOENC_CALLBACK_FUNC h26x_cb_ops = {
	.callback = (INT32 (*)(VOID *, VOID *))h26x_cb,
	.reserve_buf = h26x_reserve,
	.free_buf = h26x_free,
};

/* kdrv set, logged; optional features only warn once a channel */
static int kset(struct venc_chn *c, KDRV_VDOENC_SET_PARAM_ID id, void *p, int optional)
{
	int r = kdrv_videoenc_set(c->kdrv_id, id, p);

	if (r < 0 && optional && id < 32) {
		if (!(c->warned & (1u << id))) {
			printm((char *)c->eng->tag, "chn(%u): kdrv refuses setting %d (%d)\n",
			       c->minor, id, r);
			pr_warn("kflow_videoenc: chn(%u): kdrv refuses setting %d (%d)\n",
				c->minor, id, r);
		}
		c->warned |= 1u << id;
	} else if (r < 0) {
		venc_err(c->eng, "chn(%u): kdrv setting %d failed (%d)\n", c->minor, id, r);
	}
	return r;
}

static int h26x_chn_open(struct venc_chn *c)
{
	int id = kdrv_videoenc_open(c->chip, EM_FD_ENGINE(c->fd));

	if (id < 0)
		return id;
	c->kdrv_id = id;
	if (kdrv_videoenc_set(id, VDOENC_SET_CB_FUN, &h26x_cb_ops) < 0) {
		kdrv_videoenc_close(id);
		return -EIO;
	}
	return 0;
}

static void h26x_chn_close(struct venc_chn *c)
{
	kdrv_videoenc_close(c->kdrv_id);
	c->kdrv_id = -1;
}

static void h26x_chn_stop(struct venc_chn *c)
{
	int r = kdrv_videoenc_set(c->kdrv_id, VDOENC_SET_STOP, NULL);

	venc_log(c->eng, 1, "chn(%u): call stop, ret(%d)\n", c->minor, r);
	c->inited = 0;		/* the next job starts with an IDR */
}

static void tmnr_to_kdrv(const H26XENC_TMNR_PARAM *s, KDRV_VODENC_TMNR_PARAM *d);
static void osg_to_kdrv(const H26XENC_OSG_WIN *s, KDRV_VDOENC_OSG_WIN *d);

/*
 * After a channel's init: send what /dev/videoenc set while the channel
 * was not open (the ioctls only store it then). TMNR parameters before
 * its enable, as kdrv_venc wants them.
 */
static void h26x_replay(struct venc_chn *c)
{
	union {
		KDRV_VODENC_TMNR_PARAM tmnr;
		KDRV_VDOENC_OSG_WIN osg;
		KDRV_VDOENC_OSG_RGB rgb;
	} *u;
	unsigned int i;

	u = kmalloc(sizeof(*u), GFP_KERNEL);
	if (!u)
		return;
	if (c->stored & VENC_ST_TMNR) {
		tmnr_to_kdrv(&c->tmnr, &u->tmnr);
		kset(c, VDOENC_SET_TMNR_PARAM, &u->tmnr, 1);
	}
	if (c->stored & VENC_ST_TMNR_EN)
		kset(c, VDOENC_SET_TMNR_EN, &c->tmnr_en.enable, 1);
	if (c->stored & VENC_ST_RGB2YUV) {
		memcpy(u->rgb.rgb2yuv, c->rgb2yuv.rgb_to_yuv, sizeof(u->rgb.rgb2yuv));
		kset(c, VDOENC_SET_OSG_RGB, &u->rgb, 1);
	}
	for (i = 0; i < VENC_OSG_WINS; i++)
		if (c->osg_set & (1u << i)) {
			osg_to_kdrv(&c->osg_win[i], &u->osg);
			kset(c, VDOENC_SET_OSG_WIN, &u->osg, 1);
		}
	if (c->stored & VENC_ST_MASK_PAL)
		kset(c, VDOENC_SET_MASK_PAL, &c->mask_pal, 1);
	if (c->stored & VENC_ST_MOSAIC)
		kset(c, VDOENC_SET_MASK_MOSAIC, &c->mosaic, 1);
	for (i = 0; i < VENC_MASK_WINS; i++)
		if (c->mask_set & (1u << i))
			kset(c, VDOENC_SET_MASK_WIN, &c->mask_win[i], 1);
	kfree(u);
}

/* apply what the parameter set changed */
static int h26x_apply(struct venc_chn *c, unsigned int mask)
{
	struct venc_h26x_cfg *cfg = &c->cfg;
	union {
		KDRV_VDOENC_INIT init;
		KDRV_VDOENC_CBR cbr;
		KDRV_VDOENC_VBR vbr;
		KDRV_VDOENC_EVBR evbr;
		KDRV_VDOENC_FIXQP fixqp;
		KDRV_VDOENC_ROW_RC row_rc;
		KDRV_VDOENC_AQ aq;
		KDRV_VDOENC_ROI roi;
		KDRV_VDOENC_SLICE_SPLIT slice;
		KDRV_VDOENC_GDR gdr;
		KDRV_VDOENC_USR_QP qp;
	} *u;
	KDRV_VDOENC_SET_PARAM_ID id;
	int r = 0;

	u = kmalloc(sizeof(*u), GFP_KERNEL);
	if (!u)
		return -ENOMEM;
	if (!c->inited || (mask & (H26X_UPD_FEATURE | H26X_UPD_VUI | H26X_UPD_DEBLOCK))) {
		if (venc_h26x_init(cfg, &u->init) < 0) {
			venc_err(c->eng, "{chn%u} unknown rate control mode %u\n", c->minor,
				 cfg->ps.rate_control.rc_mode);
			r = -EINVAL;
			goto out;
		}
		venc_log(c->eng, 2, "chn(%u): init codec(%d) %ux%u fr(%u) br(%u) gop(%u)\n",
			 c->minor, u->init.codec_type, u->init.width, u->init.height,
			 u->init.frame_rate, u->init.byte_rate * 8, u->init.gop);
		r = kset(c, VDOENC_SET_INIT, &u->init, 0);
		if (r < 0) {
			venc_err(c->eng, "chn(%u): set VDOENC_SET_INIT failed, ret(%d)\n", c->minor, r);
			goto out;
		}
		c->inited = 1;
		h26x_replay(c);
	}
	/* after a full init, only the blocks the parameter set carries */
	if (mask == 0xffffffff)
		mask = cfg->ps.update_mask;
	if ((mask & H26X_UPD_RATE_CONTROL) && venc_h26x_rc(cfg, &id, u, sizeof(*u)) == 0)
		kset(c, id, u, 1);
	if (mask & H26X_UPD_ROW_RC) {
		venc_h26x_row_rc(&cfg->ps, &u->row_rc);
		kset(c, VDOENC_SET_ROWRC, &u->row_rc, 1);
	}
	if (mask & H26X_UPD_USR_QP) {
		memset(&u->qp, 0, sizeof(u->qp));
		u->qp.enable = cfg->ps.usr_qp.enable;
		u->qp.qp_map_addr = (UINT8 *)(uintptr_t)cfg->ps.usr_qp.qp_map_addr;
		/* two bytes a 16x16 unit, as the vendor sizes it */
		u->qp.qp_map_loft = (((cfg->in.src_dim >> 16) + 15) / 16) * 2;
		u->qp.qp_map_size = u->qp.qp_map_loft * (((cfg->in.src_dim & 0xffff) + 15) / 16);
		kset(c, VDOENC_SET_QPMAP, &u->qp, 1);
	}
	if (mask & H26X_UPD_AQ) {
		venc_h26x_aq(&cfg->ps, &u->aq);
		kset(c, VDOENC_SET_AQ, &u->aq, 1);
	}
	if (mask & H26X_UPD_ROI) {
		venc_h26x_roi(&cfg->ps, &u->roi);
		kset(c, VDOENC_SET_ROI, &u->roi, 1);
	}
	if (mask & H26X_UPD_SLICE_SPLIT) {
		u->slice.enable = cfg->ps.slice_split.enable;
		u->slice.slice_row_num = cfg->ps.slice_split.slice_row_num;
		kset(c, VDOENC_SET_SLICESPLIT, &u->slice, 1);
	}
	if (mask & H26X_UPD_GDR) {
		u->gdr.enable = cfg->ps.gdr.enable;
		u->gdr.period = cfg->ps.gdr.period;
		u->gdr.number = cfg->ps.gdr.number;
		kset(c, VDOENC_SET_GDR, &u->gdr, 1);
	}
out:
	kfree(u);
	return r;
}

static int h26x_start(struct venc_job *j)
{
	struct venc_chn *c = j->chn;
	struct video_entity_job_t *job = j->job;
	struct venc_h26x_cfg *cfg = &c->cfg;
	struct video_property_t pre[10];
	const h26x_param_set *ps;
	const char *why = NULL;
	unsigned int mask, i;
	int r;

	venc_h26x_parse_props(cfg, job->in_prop.p, job->in_prop.max_p_num);
	ps = (const h26x_param_set *)(uintptr_t)cfg->in.param_addr;
	if (!ps && cfg->have_ps)
		ps = &cfg->ps;		/* no new set: keep the last */
	if (venc_h26x_check(cfg, ps, &why) < 0) {
		if (ps && ps->ver != VIDEOENC_PARAM_H_VER)
			venc_err(c->eng, "input ver is 0x%x, but compiler ver is 0x%x\n", ps->ver,
				 VIDEOENC_PARAM_H_VER);
		else
			venc_err(c->eng, "{chn%u} job %u: %s\n", c->minor, job->id, why);
		return -EINVAL;
	}
	if (ps != &c->cfg.ps) {
		mask = venc_h26x_update(cfg, ps);
	} else {
		mask = cfg->changed & VENC_CHG_PARAM ? H26X_UPD_RATE_CONTROL : 0;
		cfg->changed = 0;
	}
	if (mask || !c->inited) {
		venc_log(c->eng, 2, "chn(%u): param update(%#x)\n", c->minor, mask);
		r = h26x_apply(c, mask);
		if (r < 0)
			return r;
	}

	memset(pre, 0, sizeof(pre));
	if (video_preprocess(job, pre) < 0) {
		venc_err(c->eng, "{chn%u} video preprocess fail\n", c->minor);
		return -EIO;
	}
	j->preprocessed = 1;
	j->post_param = 1024;		/* until it is coded */
	for (i = 0; i < 10 && pre[i].id; i++)
		if (pre[i].id == VENC_PROP_FORCE_INTRA && pre[i].value == 1)
			cfg->in.force_idr = 1;
	if (cfg->in.force_idr)
		kdrv_videoenc_set(c->kdrv_id, VDOENC_SET_RESET_IFRAME, NULL);

	memset(&j->frame, 0, sizeof(j->frame));
	j->frame.frame_id = job->id;
	j->frame.user_priv = j;
	venc_h26x_frame(cfg, job, &j->frame.param);
	j->state = VJ_TRIGGERED;
	venc_log(c->eng, 1, "chn(%u): trigger, jid(%u)\n", c->minor, job->id);
	r = kdrv_videoenc_trigger(c->kdrv_id, &j->frame);
	if (r < 0) {
		j->state = VJ_PREPARE;
		venc_err(c->eng, "chn(%u): trigger failed, jid(%u) ret(%d)\n", c->minor, job->id, r);
		return r;
	}
	return 0;
}

/* kdrv's completion: (frame, &frame->result), any context */
static int h26x_cb(void *info, void *user_data)
{
	KDRV_VDOENC_FRAME *frame = info;
	KDRV_VDOENC_RESULT *res = user_data ? user_data : (frame ? &frame->result : NULL);
	struct venc_job *j = frame ? frame->user_priv : NULL;
	struct video_entity_job_t *job;
	struct video_buf_t *out;
	int ok;

	if (!j || !res || j->magic != VENC_JOB_MAGIC) {
		pr_err("kflow_videoenc: Invalid h26x job data. p(%p) magic(%#x)\n", j,
		       j ? j->magic : 0);
		return 0;
	}
	job = j->job;
	ok = res->status == KDRV_VDOENC_OK;
	if (job->out_prop.p)
		venc_h26x_result_props(res, job->out_prop.p, job->out_prop.max_p_num);
	j->chn->last_bs_len = ok ? res->bs_len : 0;
	j->post_param = ok && res->bs_len ? res->bs_len : 1024;
	out = &job->out_buf.buf[0];
	if (ok && res->bs_len && out->addr_va) {
		vos_cpu_dcache_sync(out->addr_va, res->bs_len, VOS_DMA_FROM_DEVICE_NON_ALIGN);
		if (kflow_venc_dbg_bs) {
			const u8 *b = (const u8 *)(uintptr_t)out->addr_va;

			printm("VE", "venc jid(%u) len(%u) bs: %*ph ... %*ph\n", job->id,
			       res->bs_len, (int)min_t(u32, res->bs_len, 16), b,
			       (int)min_t(u32, res->bs_len, 8),
			       b + res->bs_len - min_t(u32, res->bs_len, 8));
		}
	}
	venc_job_done(j, ok);
	return 0;
}

static int h26x_stop_fd(unsigned int fd)
{
	return venc_stop_fd(&venc_h26x, fd);
}

struct venc_engine venc_h26x = {
	.name = "h26x",
	.tag = "VE",
	.start = h26x_start,
	.open = h26x_chn_open,
	.close = h26x_chn_close,
	.stop = h26x_chn_stop,
};

int venc_h26x_setup(void)
{
	KDRV_VDOENC_MODULE_INFO info;
	int r;

	memset(&info, 0, sizeof(info));
	if (kdrv_videoenc_get(0, VDOENC_GET_MODULE_INFO, &info) >= 0 &&
	    info.max_chip && info.max_chn_id) {
		venc_h26x.max_chip = info.max_chip;
		venc_h26x.max_chn = info.max_chn_id;
	} else {
		venc_h26x.max_chip = H26X_DEF_CHIPS;
		venc_h26x.max_chn = H26X_DEF_CHNS;
	}
	r = venc_engine_init(&venc_h26x, TYPE_H26X_ENC, "h26xenc");
	if (r)
		return r;
	venc_h26x.ops.stop = h26x_stop_fd;
	return 0;
}

/* ---- /dev/videoenc: the H.26x ioctls ---- */

static struct venc_chn *chn_by_fd(unsigned int fd)
{
	if (EM_FD_TYPE(fd) != TYPE_H26X_ENC)
		return NULL;
	return venc_chn_of(&venc_h26x, fd);
}

/* copy in a structure whose first word is the fd; the channel or an error */
static struct venc_chn *get_arg(void *k, size_t len, void __user *arg, int *err)
{
	struct venc_chn *c;

	if (copy_from_user(k, arg, len)) {
		*err = -EFAULT;
		return NULL;
	}
	c = chn_by_fd(*(u32 *)k);
	*err = c ? 0 : -EINVAL;
	return c;
}

static void tmnr_to_kdrv(const H26XENC_TMNR_PARAM *s, KDRV_VODENC_TMNR_PARAM *d)
{
	/* the same fields in the same order */
	BUILD_BUG_ON(sizeof(*s) != sizeof(*d));
	memcpy(d, s, sizeof(*d));
}

static void osg_to_kdrv(const H26XENC_OSG_WIN *s, KDRV_VDOENC_OSG_WIN *d)
{
	int clamped;

	memset(d, 0, sizeof(*d));
	d->win_idx = s->osg_idx;
	d->enable = s->enable;
	d->st_grap.type = s->st_grap.type;
	d->st_grap.width = s->st_grap.width;
	d->st_grap.height = s->st_grap.height;
	d->st_grap.addr = s->st_grap.pa_addr;
	d->st_grap.line_offset = s->st_grap.line_offset;
	d->st_disp.mode = s->st_disp.mode;
	d->st_disp.str_x = s->st_disp.pos_x;
	d->st_disp.str_y = s->st_disp.pos_y;
	d->st_disp.bg_alpha = venc_osg_alpha(s->st_disp.bg_alpha, &clamped);
	if (clamped)
		venc_err(&venc_h26x, "bg alpha(%d) is over max bg alpha(%d), bg alpha set to %d\n",
			 s->st_disp.bg_alpha, VENC_OSG_ALPHA_MAX, VENC_OSG_ALPHA_MAX);
	d->st_disp.fg_alpha = venc_osg_alpha(s->st_disp.fg_alpha, &clamped);
	if (clamped)
		venc_err(&venc_h26x, "fg alpha(%d) is over max fg alpha(%d), fg alpha set to %d\n",
			 s->st_disp.fg_alpha, VENC_OSG_ALPHA_MAX, VENC_OSG_ALPHA_MAX);
}

/*
 * H26X_ENC_IOC_SET/GET_OSG_WIN on a structure already in the kernel (the
 * native ioctl's and the AArch32 callers' converted one); cfg_lock held.
 * Returns kdrv's result, *err the ioctl's own error.
 */
static long osg_win_locked(int set, FD_H26XENC_OSG_WIN *o, KDRV_VDOENC_OSG_WIN *k, int *err)
{
	struct venc_chn *c = chn_by_fd(o->fd);

	*err = 0;
	if (!c) {
		*err = -EINVAL;
		return 0;
	}
	if (o->st_osg_win.osg_idx >= VENC_OSG_WINS) {
		venc_err(&venc_h26x, "h26x osg_idx(%d) must smaller than osg_max_num(%d)\n",
			 o->st_osg_win.osg_idx, VENC_OSG_WINS);
		*err = -EINVAL;
		return 0;
	}
	if (!set) {
		o->st_osg_win = c->osg_win[o->st_osg_win.osg_idx];
		return 0;
	}
	if (o->st_osg_win.enable && !o->st_osg_win.st_disp.mode) {
		/*
		 * a picture window (mode 0; a mask, mode 1, reads none): the
		 * engine reads the picture by physical address, so it has to
		 * be HDAL memory (a pool), as libhdal checks its stamp images,
		 * and of a size the engine takes as given
		 */
		const H26XENC_OSG_GRAP *g = &o->st_osg_win.st_grap;
		u64 len = venc_osg_graph_bytes(g->type, g->width, g->height, g->line_offset);

		if (!len || !g->pa_addr || !nvt_hdal_mem_ok(g->pa_addr, len)) {
			venc_err(&venc_h26x, "h26x osg %d: picture at %#lx (%llu bytes) not in the HDAL memory\n",
				 o->st_osg_win.osg_idx, (unsigned long)g->pa_addr, (unsigned long long)len);
			*err = -EINVAL;
			return 0;
		}
	}
	c->osg_win[o->st_osg_win.osg_idx] = o->st_osg_win;
	c->osg_set |= 1u << o->st_osg_win.osg_idx;
	if (!c->opened)
		return 0;
	osg_to_kdrv(&o->st_osg_win, k);
	return kset(c, VDOENC_SET_OSG_WIN, k, 1);
}

long venc_h26x_osg_win(int set, FD_H26XENC_OSG_WIN *o)
{
	KDRV_VDOENC_OSG_WIN *k;
	int err;
	long r;

	k = kzalloc(sizeof(*k), GFP_KERNEL);
	if (!k)
		return -ENOMEM;
	mutex_lock(&venc_h26x.cfg_lock);
	r = osg_win_locked(set, o, k, &err);
	mutex_unlock(&venc_h26x.cfg_lock);
	kfree(k);
	if (err)
		return err;
	return r < 0 ? -EIO : 0;
}

long venc_h26x_ioctl(unsigned int cmd, void __user *arg)
{
	union {
		FD_H26XENC_EN_INFO en;
		FD_H26XENC_TMNR_PARAM tmnr;
		FD_H26XENC_MASK_WIN mask;
		FD_H26XENC_MASK_PALETTE_TABLE pal;
		FD_H26XENC_MASK_MOSAIC_BLOCK mosaic;
		FD_H26XENC_OSG_RGB2YUV rgb;
		FD_H26XENC_OSG_WIN osg;
		KDRV_VODENC_TMNR_PARAM ktmnr;
		KDRV_VDOENC_OSG_WIN kosg;
		KDRV_VDOENC_OSG_RGB krgb;
	} *u;
	struct venc_chn *c;
	int set = _IOC_DIR(cmd) == _IOC_WRITE, err = 0;
	long r = 0;

	u = kzalloc(sizeof(*u) * 2, GFP_KERNEL);
	if (!u)
		return -ENOMEM;
	mutex_lock(&venc_h26x.cfg_lock);
	switch (_IOC_NR(cmd)) {
	case 110:	/* TMNR enable */
		c = get_arg(&u->en, sizeof(u->en), arg, &err);
		if (!c)
			break;
		if (set) {
			c->tmnr_en = u->en;
			c->stored |= VENC_ST_TMNR_EN;
			if (c->opened)
				r = kset(c, VDOENC_SET_TMNR_EN, &u->en.enable, 1);
		} else {
			u->en.enable = c->tmnr_en.enable;
			if (copy_to_user(arg, &u->en, sizeof(u->en)))
				err = -EFAULT;
		}
		break;
	case 111:	/* TMNR parameters */
		c = get_arg(&u->tmnr, sizeof(u->tmnr), arg, &err);
		if (!c)
			break;
		if (set) {
			c->tmnr = u->tmnr.st_tmnr_param;
			c->stored |= VENC_ST_TMNR;
			if (c->opened) {
				tmnr_to_kdrv(&c->tmnr, &u[1].ktmnr);
				r = kset(c, VDOENC_SET_TMNR_PARAM, &u[1].ktmnr, 1);
			}
		} else {
			u->tmnr.st_tmnr_param = c->tmnr;
			if (copy_to_user(arg, &u->tmnr, sizeof(u->tmnr)))
				err = -EFAULT;
		}
		break;
	case 120:	/* mask window */
		c = get_arg(&u->mask, sizeof(u->mask), arg, &err);
		if (!c)
			break;
		if (u->mask.st_mask_win.mask_idx >= VENC_MASK_WINS) {
			err = -EINVAL;
			break;
		}
		if (set) {
			c->mask_win[u->mask.st_mask_win.mask_idx] = u->mask.st_mask_win;
			c->mask_set |= 1u << u->mask.st_mask_win.mask_idx;
			BUILD_BUG_ON(sizeof(H26XENC_MASK_WIN) != sizeof(KDRV_VDOENC_MASK_WIN));
			if (c->opened)
				r = kset(c, VDOENC_SET_MASK_WIN, &u->mask.st_mask_win, 1);
		} else {
			u->mask.st_mask_win = c->mask_win[u->mask.st_mask_win.mask_idx];
			if (copy_to_user(arg, &u->mask, sizeof(u->mask)))
				err = -EFAULT;
		}
		break;
	case 121:	/* mask palette */
		c = get_arg(&u->pal, sizeof(u->pal), arg, &err);
		if (!c)
			break;
		if (set) {
			c->mask_pal = u->pal.st_mask_pal;
			c->stored |= VENC_ST_MASK_PAL;
			if (c->opened)
				r = kset(c, VDOENC_SET_MASK_PAL, &u->pal.st_mask_pal, 1);
		} else {
			u->pal.st_mask_pal = c->mask_pal;
			if (copy_to_user(arg, &u->pal, sizeof(u->pal)))
				err = -EFAULT;
		}
		break;
	case 122:	/* mosaic block */
		c = get_arg(&u->mosaic, sizeof(u->mosaic), arg, &err);
		if (!c)
			break;
		if (set) {
			c->mosaic = u->mosaic.st_mask_mosaic_block;
			c->stored |= VENC_ST_MOSAIC;
			if (c->opened)
				r = kset(c, VDOENC_SET_MASK_MOSAIC, &u->mosaic.st_mask_mosaic_block, 1);
		} else {
			u->mosaic.st_mask_mosaic_block = c->mosaic;
			if (copy_to_user(arg, &u->mosaic, sizeof(u->mosaic)))
				err = -EFAULT;
		}
		break;
	case 130:	/* OSG colour transform */
		c = get_arg(&u->rgb, sizeof(u->rgb), arg, &err);
		if (!c)
			break;
		if (set) {
			c->rgb2yuv = u->rgb.st_osg_rgb2yuv;
			c->stored |= VENC_ST_RGB2YUV;
			if (c->opened) {
				memcpy(u[1].krgb.rgb2yuv, c->rgb2yuv.rgb_to_yuv,
				       sizeof(u[1].krgb.rgb2yuv));
				r = kset(c, VDOENC_SET_OSG_RGB, &u[1].krgb, 1);
			}
		} else {
			u->rgb.st_osg_rgb2yuv = c->rgb2yuv;
			if (copy_to_user(arg, &u->rgb, sizeof(u->rgb)))
				err = -EFAULT;
		}
		break;
	case 131:	/* OSG window */
		if (copy_from_user(&u->osg, arg, sizeof(u->osg))) {
			err = -EFAULT;
			break;
		}
		r = osg_win_locked(set, &u->osg, &u[1].kosg, &err);
		if (!err && !set && copy_to_user(arg, &u->osg, sizeof(u->osg)))
			err = -EFAULT;
		break;
	default:
		err = -ENOIOCTLCMD;
	}
	mutex_unlock(&venc_h26x.cfg_lock);
	kfree(u);
	if (err)
		return err;
	return r < 0 ? -EIO : 0;
}
