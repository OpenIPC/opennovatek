// SPDX-License-Identifier: GPL-2.0
/*
 * /proc/kdrv_venc: the vendor kdrv_venc's tree (names kept).  info, chn_info,
 * engine, job, utilization, buf, ref, ll show this driver's state;
 * dbglevel and gating_en can be written; the tuning entries (param/...,
 * enc_param, show_param, tmnr, mem_pool, dbg) exist and say they are not
 * implemented.
 */
#include <linux/kernel.h>
#include <linux/proc_fs.h>
#include <linux/sched/clock.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include "venc_drv.h"

static struct proc_dir_entry *proc_root, *proc_param;

static const char *codec_name(const struct venc_chn *ch)
{
	return ch->ctx.cfg.codec == VENC_CODEC_H264 ? "H264" : "H265";
}

static int info_show(struct seq_file *m, void *v)
{
	struct venc_engine *e = venc_eng;
	unsigned int i;

	seq_puts(m, VENC_PROC_TITLE "\n");
	if (!e) {
		seq_puts(m, "no engine\n");
		return 0;
	}
	seq_printf(m, "mode %s, max %ux%u, channels %u\n",
		   h26x_enc_link_list ? "link-list" : "direct",
		   h26x_enc_max_width, h26x_enc_max_height, venc_max_chn);
	seq_printf(m, "info buffer: 0x%08lx, %u bytes (not used)\n",
		   venc_info_buf.addr_pa, venc_info_buf.size);
	seq_printf(m, "reference pool: %u buffers (channels' working memory)\n",
		   READ_ONCE(venc_ref_buf_num));
	venc_ref_pool_show(m);
	seq_printf(m, "rate control: %s\n",
		   venc_rc_table.h26xEnc_RcInit ? "nvt_vencrc" : "none (fixed QP)");
	seq_puts(m, "chn codec  width height gop  frames      bytes  qp type errors\n");
	for (i = 0; i < venc_max_chn; i++) {
		struct venc_chn *ch = &venc_chns[i];

		if (!ch->used || !ch->inited)
			continue;
		seq_printf(m, "%3u %5s %6u %6u %4u %7u %10llu %3u %4s %6u\n",
			   i, codec_name(ch), ch->ctx.cfg.width,
			   ch->ctx.cfg.height, ch->ctx.cfg.gop, ch->frames,
			   ch->bytes, ch->last_qp,
			   ch->last_type == VENC_P_SLICE ? "P" : "I", ch->errors);
	}
	return 0;
}

static int chn_info_show(struct seq_file *m, void *v)
{
	unsigned int i;

	for (i = 0; venc_chns && i < venc_max_chn; i++) {
		struct venc_chn *ch = &venc_chns[i];
		const struct venc_cfg *c = &ch->ctx.cfg;

		if (!ch->used)
			continue;
		seq_printf(m, "channel %u: %s\n", i, ch->inited ? "set up" : "open");
		if (!ch->inited)
			continue;
		seq_printf(m, "  %s %ux%u level %u profile %u %s gop %u fps %u.%03u\n",
			   codec_name(ch), c->width, c->height,
			   ch->ctx.seq.level_idc, ch->ctx.seq.profile_idc,
			   ch->ctx.seq.cabac ? "CABAC" : "CAVLC", c->gop,
			   c->frame_rate / 1000, c->frame_rate % 1000);
		seq_printf(m, "  qp I %u [%u,%u] P %u [%u,%u], rc mode %u, %u bps\n",
			   c->init_i_qp, c->min_i_qp, c->max_i_qp, c->init_p_qp,
			   c->min_p_qp, c->max_p_qp, ch->rcp.uiRCMode,
			   ch->rcp.uiBitRate);
		seq_printf(m, "  db %u alpha %d beta %d, sao %u, vui %u\n",
			   c->disable_db, c->db_alpha, c->db_beta,
			   ch->ctx.seq.sao_en, c->vui_en);
		seq_printf(m, "  svc %u, long-term interval %u (pre ref %u), rotate %u, tmnr %u\n",
			   c->svc, c->ltr_interval, c->ltr_pre_ref, c->rotate,
			   ch->tmnr.enable);
		seq_printf(m, "  pictures %u (gop position %u), queued %u, last %u bytes qp %u\n",
			   ch->ctx.pic_cnt, ch->ctx.gop_pos, ch->queued,
			   ch->last_len, ch->last_qp);
	}
	return 0;
}

static int engine_show(struct seq_file *m, void *v)
{
	struct venc_engine *e = venc_eng;

	if (!e)
		return 0;
	seq_puts(m, "chip  engine    base(pa)  irq  busy  done  failed  time-outs  last int\n");
	seq_printf(m, "%4u  %6u  0x%08lx  %3d  %4u  %4u  %6u  %9u  0x%08x\n",
		   0, 0, (unsigned long)e->base_pa, e->irq, e->busy,
		   e->jobs_done, e->jobs_failed, e->timeouts, e->last_int);
	return 0;
}

static int job_show(struct seq_file *m, void *v)
{
	struct venc_engine *e = venc_eng;
	struct venc_job *job;
	unsigned long flags;

	if (!e)
		return 0;
	spin_lock_irqsave(&e->lock, flags);
	seq_printf(m, "queued %u, engine %s\n", e->queue_len,
		   e->busy ? "busy" : "idle");
	list_for_each_entry(job, &e->queue, node)
		seq_printf(m, "  chn %u frame %u\n", job->chn, job->frame->frame_id);
	spin_unlock_irqrestore(&e->lock, flags);
	return 0;
}

static int utilization_show(struct seq_file *m, void *v)
{
	struct venc_engine *e = venc_eng;
	static u64 last_busy, last_t;
	u64 now = local_clock(), busy;

	if (!e)
		return 0;
	busy = e->busy_ns;
	if (last_t && now > last_t)
		seq_printf(m, "engine 0: %llu%% busy since the last read\n",
			   div64_u64((busy - last_busy) * 100, now - last_t));
	else
		seq_puts(m, "engine 0: read again for the busy share\n");
	last_busy = busy;
	last_t = now;
	return 0;
}

static int buf_show(struct seq_file *m, void *v)
{
	unsigned int i, k;

	for (i = 0; venc_chns && i < venc_max_chn; i++) {
		struct venc_chn *ch = &venc_chns[i];
		const struct venc_layout *l = &ch->ctx.lay;

		if (!ch->used || !ch->inited)
			continue;
		seq_printf(m, "%2u  control 0x%08llx/0x%x  work %s\n",
			   i, (unsigned long long)ch->ctl_pa, VENC_CTL_SIZE,
			   ch->own_work ? "driver" : ch->pool_n ? "reference pool" : "caller");
		for (k = 0; k < l->nfb; k++)
			seq_printf(m, "    frame %u at 0x%08x (%u of %u bytes): rec +0x%x/+0x%x side +0x%x colmv +0x%x\n",
				   k, venc_fb_addr(&ch->ctx, k), l->fb_size, l->fb_stride,
				   l->rec_y[0], l->rec_c[0], l->side[0], l->colmv[0]);
		seq_printf(m, "    rest at 0x%08x: aux +0x%x rrc +0x%x +0x%x, %u bytes\n",
			   venc_fb_addr(&ch->ctx, l->nfb), l->aux - l->ext_off,
			   l->rrc[0][0] - l->ext_off, l->rrc[1][0] - l->ext_off, l->ext_size);
		seq_printf(m, "    row RC %s, AQ %s, Aslog2 %u\n",
			   ch->ctx.rrc.enable ? "on" : "off",
			   ch->ctx.aq.enable ? "on" : "off", ch->ctx.aq.aslog2);
	}
	return 0;
}

static int ref_show(struct seq_file *m, void *v)
{
	static const char * const name[VENC_FB_IDX] = { "st0", "lt", "st1", "none" };
	unsigned int i, k;

	seq_puts(m, "chn  frame buffers (luma)                       last rec  ref  label\n");
	for (i = 0; venc_chns && i < venc_max_chn; i++) {
		struct venc_chn *ch = &venc_chns[i];
		const struct venc_order *o = &ch->ctx.ord;

		if (!ch->used || !ch->inited)
			continue;
		seq_printf(m, "%3u ", i);
		for (k = 0; k < ch->ctx.lay.nfb; k++)
			seq_printf(m, " 0x%08x", venc_fb_addr(&ch->ctx, k) +
				   ch->ctx.lay.rec_y[0]);
		seq_printf(m, "  %s  %s  %u\n", name[o->rec & 3], name[o->ref & 3],
			   o->label);
	}
	return 0;
}

static int ll_show(struct seq_file *m, void *v)
{
	seq_printf(m, "link list %s, one job a list (h26xenc_max_ll_num not used)\n",
		   h26x_enc_link_list ? "on" : "off");
	return 0;
}

static int dbglevel_show(struct seq_file *m, void *v)
{
	seq_printf(m, "%d\n", venc_log_level);
	return 0;
}

static int gating_show(struct seq_file *m, void *v)
{
	seq_printf(m, "%u\n", h26x_enc_auto_gating_clock);
	return 0;
}

static int stub_show(struct seq_file *m, void *v)
{
	seq_printf(m, "%s: not implemented by " VENC_MOD_NAME "\n",
		   (const char *)m->private);
	return 0;
}

static int read_uint(const char __user *buf, size_t len, int *out)
{
	char tmp[16];

	if (len >= sizeof(tmp))
		return -EINVAL;
	if (copy_from_user(tmp, buf, len))
		return -EFAULT;
	tmp[len] = 0;
	return kstrtoint(strim(tmp), 0, out);
}

static ssize_t dbglevel_write(struct file *f, const char __user *buf,
			      size_t len, loff_t *ppos)
{
	int v, ret = read_uint(buf, len, &v);

	if (ret)
		return ret;
	venc_log_level = v;
	return len;
}

static ssize_t gating_write(struct file *f, const char __user *buf,
			    size_t len, loff_t *ppos)
{
	int v, ret = read_uint(buf, len, &v);

	if (ret)
		return ret;
	h26x_enc_auto_gating_clock = !!v;
	return len;
}

static ssize_t stub_write(struct file *f, const char __user *buf, size_t len,
			  loff_t *ppos)
{
	return -EOPNOTSUPP;
}

#define VENC_PROC(name, show_fn, write_fn) \
static int name##_open(struct inode *inode, struct file *file) \
{ \
	return single_open(file, show_fn, PDE_DATA(inode)); \
} \
static const struct proc_ops name##_ops = { \
	.proc_open = name##_open, \
	.proc_read = seq_read, \
	.proc_lseek = seq_lseek, \
	.proc_release = single_release, \
	.proc_write = write_fn, \
}

VENC_PROC(info, info_show, NULL);
VENC_PROC(chn_info, chn_info_show, NULL);
VENC_PROC(engine, engine_show, NULL);
VENC_PROC(job, job_show, NULL);
VENC_PROC(utilization, utilization_show, NULL);
VENC_PROC(buf, buf_show, NULL);
VENC_PROC(ref, ref_show, NULL);
VENC_PROC(ll, ll_show, NULL);
VENC_PROC(dbglevel, dbglevel_show, dbglevel_write);
VENC_PROC(gating, gating_show, gating_write);
VENC_PROC(stub, stub_show, stub_write);

static const struct { const char *name; const struct proc_ops *ops; } entries[] = {
	{ "info", &info_ops }, { "dbglevel", &dbglevel_ops },
	{ "utilization", &utilization_ops }, { "job", &job_ops },
	{ "chn_info", &chn_info_ops }, { "mem_pool", &stub_ops },
	{ "engine", &engine_ops }, { "gating_en", &gating_ops },
	{ "show_param", &stub_ops }, { "enc_param", &stub_ops },
	{ "tmnr", &stub_ops }, { "dbg", &stub_ops }, { "buf", &buf_ops },
	{ "ref", &ref_ops }, { "ll", &ll_ops },
};

static const char * const params[] = {
	"rdo264", "rdo265", "fro264", "fro265", "var", "lpm264", "lpm265",
	"rowrc", "aq", "rnd", "scd", "motion_aq", "qp265", "jnd", "bgr", "gdr",
	"osg_rgb", "mask_param",
};

int venc_proc_init(void)
{
	unsigned int i;

	proc_root = proc_mkdir(VENC_PROC_DIR, NULL);
	if (!proc_root)
		return -ENOMEM;
	for (i = 0; i < ARRAY_SIZE(entries); i++)
		if (!proc_create_data(entries[i].name, 0644, proc_root,
				      entries[i].ops, (void *)entries[i].name))
			goto err;
	proc_param = proc_mkdir("param", proc_root);
	if (!proc_param)
		goto err;
	for (i = 0; i < ARRAY_SIZE(params); i++)
		if (!proc_create_data(params[i], 0644, proc_param, &stub_ops,
				      (void *)params[i]))
			goto err;
	return 0;
err:
	proc_remove(proc_root);
	return -ENOMEM;
}

void venc_proc_exit(void)
{
	proc_remove(proc_root);
}
