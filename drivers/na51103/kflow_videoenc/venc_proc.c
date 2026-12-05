// SPDX-License-Identifier: GPL-2.0
/* open_kflow_videoenc: /proc/videograph/kflow_videoenc */
#include <linux/kernel.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include "venc_int.h"

#define VENC_PROC_DIR	"videograph/kflow_videoenc"

static struct proc_dir_entry *dir;

static const char *const state_names[] = {
	"init", "vg_putjob", "prepare_trigger", "triggered", "callback_done"
};

static int engine_spec_show(struct seq_file *m, void *v)
{
	seq_puts(m, "kflow_videoenc engine spec\n------------------------------------\n");
	seq_puts(m, " * H264 size range: min(208x144) ~ max(4096x4096)\n");
	seq_puts(m, "   H264 format/alignment: YUV420(w:16 h:2), YUV420SCE(w:16 h:16)\n");
	seq_puts(m, " * H265 size range: min(208x144) ~ max(4096x4096)\n");
	seq_puts(m, "   H265 format/alignment: YUV420(w:16 h:2), YUV420SCE(w:16 h:16)\n");
	seq_printf(m, "   H26x max osg num: %d\n", VENC_OSG_WINS);
	seq_puts(m, " * JPEG size range: min(16x16) ~ max(8192x8192)\n");
	seq_puts(m, "   JPEG format/alignment: YUV420(w:16 h:16), YUV420SCE(w:16 h:16)\n");
	seq_puts(m, "   JPEG max osg num: 0\n");
	seq_printf(m, " channels: h26x %u chip(s) x %u, jpeg %u chip(s) x %u\n",
		   venc_h26x.max_chip, venc_h26x.max_chn, venc_jpeg.max_chip, venc_jpeg.max_chn);
	return 0;
}

static int draw_win_show(struct seq_file *m, void *v)
{
	unsigned int i, w;

	for (i = 0; venc_h26x.chns && i < venc_h26x.max_chip * venc_h26x.max_chn; i++) {
		struct venc_chn *c = &venc_h26x.chns[i];

		if (!c->opened)
			continue;
		seq_printf(m, "====================  Chn(%u): fd(%#x) kdrv_id(%#x) ====================\n",
			   c->minor, c->fd, c->kdrv_id);
		seq_puts(m, "idx     type width heihgt loffset pos_x pos_y balpha falpha addr\n");
		for (w = 0; w < VENC_OSG_WINS; w++) {
			H26XENC_OSG_WIN *o = &c->osg_win[w];

			if (!o->enable)
				continue;
			seq_printf(m, "%3u %8u %5u %6u %7u %5u %5u %6u %6u 0x%lx\n", w, o->st_grap.type,
				   o->st_grap.width, o->st_grap.height, o->st_grap.line_offset,
				   o->st_disp.pos_x, o->st_disp.pos_y, o->st_disp.bg_alpha,
				   o->st_disp.fg_alpha, o->st_grap.pa_addr);
		}
	}
	seq_puts(m, "jpeg osg not support\n");
	return 0;
}

static void job_list(struct seq_file *m, struct venc_engine *e)
{
	struct venc_job *j;
	unsigned long flags;
	unsigned int i;

	spin_lock_irqsave(&e->lock, flags);
	list_for_each_entry(j, &e->active, node)
		seq_printf(m, "   job(%u): chn(%u) - %s\n", j->job->id, j->chn->minor,
			   state_names[j->state]);
	list_for_each_entry(j, &e->queue, node)
		seq_printf(m, "   job(%u): chn(%u) - %s\n", j->job->id, j->chn->minor,
			   state_names[j->state]);
	spin_unlock_irqrestore(&e->lock, flags);
	for (i = 0; e->chns && i < e->max_chip * e->max_chn; i++) {
		struct venc_chn *c = &e->chns[i];

		if (c->jobs)
			seq_printf(m, "chip%u chn(%u): fd(%#x) jobs %u done %u failed %u last jid(%u) bs(%u)\n",
				   c->chip, c->minor, c->fd, c->jobs, c->done, c->failed,
				   c->last_job_id, c->last_bs_len);
	}
}

static int h26x_job_show(struct seq_file *m, void *v)
{
	job_list(m, &venc_h26x);
	return 0;
}

static int jpeg_job_show(struct seq_file *m, void *v)
{
	job_list(m, &venc_jpeg);
	return 0;
}

static int h26x_param_show(struct seq_file *m, void *v)
{
	unsigned int i;

	for (i = 0; venc_h26x.chns && i < venc_h26x.max_chip * venc_h26x.max_chn; i++) {
		struct venc_chn *c = &venc_h26x.chns[i];
		const h26x_param_set *ps = &c->cfg.ps;
		const VG_H26XENC_RATE_CONTROL *rc = &ps->rate_control;
		const struct venc_rc_common *cm = (const void *)&rc->rc_param;

		if (!c->opened)
			continue;
		seq_printf(m, " ## Chip %u ##\n  Chn(%u): fd(%#x) kdrv_id(%#x) inited(%d)\n",
			   c->chip, c->minor, c->fd, c->kdrv_id, c->inited);
		if (!c->cfg.have_ps)
			continue;
		seq_printf(m, "   INIT: codec_type(%u) wh(%u,%u) fmt(%#x) gop(%u) rate(%u)\n",
			   ps->codec_type, c->cfg.in.src_dim >> 16, c->cfg.in.src_dim & 0xffff,
			   c->cfg.in.src_fmt, c->cfg.gop, c->cfg.frame_rate);
		seq_printf(m, "         pf(%u) lv(%u) ent(%u) svc(%u) ltr(%u,%u) rt(%u) gray(%u)\n",
			   ps->enc_feature.profile, ps->enc_feature.level_idc,
			   ps->enc_feature.entropy_mode, ps->enc_feature.svc_layer,
			   ps->enc_feature.ltr_interval, ps->enc_feature.ltr_pre_ref,
			   ps->enc_feature.rotate, ps->enc_feature.gray_en);
		seq_printf(m, "         lofs(%u,%u) c_ofs(%u) db(%u,%d,%d) vui(%u)\n", c->cfg.y_lofs,
			   c->cfg.c_lofs, c->cfg.c_ofs, ps->deblock.dis_ilf_idc, ps->deblock.db_alpha,
			   ps->deblock.db_beta, ps->vui.vui_en);
		if (rc->rc_mode == VENC_RC_FIXQP)
			seq_printf(m, "   FIXQP: fix(%u,%u)\n", rc->rc_param.fixqp.fix_i_qp,
				   rc->rc_param.fixqp.fix_p_qp);
		else
			seq_printf(m, "   RC(%u): br(%u) fr(%u/%u) i_qp(%u,%u~%u) p_qp(%u,%u~%u) st(%u) ip(%d)\n",
				   rc->rc_mode, cm->bitrate, cm->frame_rate_base, cm->frame_rate_incr,
				   cm->init_i_qp, cm->min_i_qp, cm->max_i_qp, cm->init_p_qp,
				   cm->min_p_qp, cm->max_p_qp, cm->static_time, cm->ip_weight);
		seq_printf(m, "   tmnr: en(%u)\n", c->tmnr_en.enable);
	}
	return 0;
}

static int jpeg_param_show(struct seq_file *m, void *v)
{
	unsigned int i;

	for (i = 0; venc_jpeg.chns && i < venc_jpeg.max_chip * venc_jpeg.max_chn; i++) {
		struct venc_chn *c = &venc_jpeg.chns[i];

		if (!c->opened)
			continue;
		seq_printf(m, " ## Chip %u ##\n  Chn(%u): fd(%#x) kdrv_id(%#x)\n", c->chip, c->minor,
			   c->fd, c->kdrv_id);
		seq_printf(m, "      PARAM: wh(%u*%u) fmt(%#x) qty(%u) rt(%u) restart(%u)\n",
			   c->jin.src_dim >> 16, c->jin.src_dim & 0xffff, c->jin.src_fmt,
			   c->jin.quality, c->jin.rotate, c->jin.restart);
		seq_printf(m, "      rc: enable(%u) bitrate(%u) min/max quality(%u,%u) vbr(%u) fr(%u/%u)\n",
			   c->jin.rc.enable, c->jin.rc.bitrate, c->jin.rc.min_quality,
			   c->jin.rc.max_quality, c->jin.rc.vbr_mode, c->jin.rc.frame_rate_base,
			   c->jin.rc.frame_rate_incr);
	}
	return 0;
}

static int level_show(struct seq_file *m, struct venc_engine *e)
{
	seq_printf(m, "Log level = %d (0: none, 1: flow, 2: detail)\n", e->log_level);
	return 0;
}

static int h26x_level_show(struct seq_file *m, void *v)
{
	return level_show(m, &venc_h26x);
}

static int jpeg_level_show(struct seq_file *m, void *v)
{
	return level_show(m, &venc_jpeg);
}

static ssize_t level_write(struct venc_engine *e, const char __user *ubuf, size_t count)
{
	char buf[16];
	int lv;

	if (count >= sizeof(buf)) {
		pr_err("kflow_videoenc: input is too large\n");
		return -EINVAL;
	}
	if (copy_from_user(buf, ubuf, count))
		return -EFAULT;
	buf[count] = 0;
	if (kstrtoint(strim(buf), 0, &lv) || lv < 0 || lv > 2)
		return -EINVAL;
	e->log_level = lv;
	return count;
}

static ssize_t h26x_level_write(struct file *f, const char __user *b, size_t n, loff_t *o)
{
	return level_write(&venc_h26x, b, n);
}

static ssize_t jpeg_level_write(struct file *f, const char __user *b, size_t n, loff_t *o)
{
	return level_write(&venc_jpeg, b, n);
}

#define VENC_PROC(name, wr) \
static int name##_open(struct inode *i, struct file *f) \
{ \
	return single_open(f, name##_show, NULL); \
} \
static const struct proc_ops name##_ops = { \
	.proc_open = name##_open, \
	.proc_read = seq_read, \
	.proc_lseek = seq_lseek, \
	.proc_release = single_release, \
	.proc_write = wr, \
}

VENC_PROC(engine_spec, NULL);
VENC_PROC(draw_win, NULL);
VENC_PROC(h26x_job, NULL);
VENC_PROC(jpeg_job, NULL);
VENC_PROC(h26x_param, NULL);
VENC_PROC(jpeg_param, NULL);
VENC_PROC(h26x_level, h26x_level_write);
VENC_PROC(jpeg_level, jpeg_level_write);

int venc_proc_init(void)
{
	dir = proc_mkdir(VENC_PROC_DIR, NULL);
	if (!dir) {
		pr_err("kflow_videoenc: Error to create %s proc\n", VENC_PROC_DIR);
		return -ENOMEM;
	}
	if (!proc_create("engine_spec", 0444, dir, &engine_spec_ops) ||
	    !proc_create("draw_win", 0444, dir, &draw_win_ops) ||
	    !proc_create("h26x_dbglevel", 0644, dir, &h26x_level_ops) ||
	    !proc_create("h26x_job", 0444, dir, &h26x_job_ops) ||
	    !proc_create("h26x_param", 0444, dir, &h26x_param_ops) ||
	    !proc_create("jpeg_dbglevel", 0644, dir, &jpeg_level_ops) ||
	    !proc_create("jpeg_job", 0444, dir, &jpeg_job_ops) ||
	    !proc_create("jpeg_param", 0444, dir, &jpeg_param_ops)) {
		pr_err("kflow_videoenc: Error to create %s/ files\n", VENC_PROC_DIR);
		proc_remove(dir);
		dir = NULL;
		return -ENOMEM;
	}
	return 0;
}

void venc_proc_exit(void)
{
	proc_remove(dir);
	dir = NULL;
}
