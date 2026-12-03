// SPDX-License-Identifier: GPL-2.0
/*
 * open_nvt_vencrc: H.26x rate control for open_kdrv_venc (vendor
 * hdal/nvt_vencrc/nvt_vencrc.ko).
 *
 * At load it fills the encoder's rate control table (rc_cb_init(), the
 * four callbacks), at unload it clears it.  /proc/vencrc/ shows each
 * channel's rate control and takes tuning commands.  The rate control is
 * in vencrc_core.c.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include <linux/ratelimit.h>

#include "vencrc_core.h"

#define VENCRC_PROC_DIR		"vencrc"
#define VENCRC_MAX_CHN		128	/* channels /proc/vencrc/info looks at */
#define PROC_MAX_BUFFER		64

enum { RC_LOG_ERR = 1, RC_LOG_WRN, RC_LOG_DBG, RC_LOG_INF };

static unsigned int vencrc_log_level = RC_LOG_WRN;
static struct proc_dir_entry *proc_dir;

/* ---- the callbacks ---- */

static int rc_init_cb(H26XEncRC *rc, H26XEncRCParam *param)
{
	int r = vencrc_init(rc, param);

	if (r && vencrc_log_level >= RC_LOG_ERR)
		pr_err_ratelimited("vencrc: {chn%u} rate control mode %u not supported\n",
				   param ? param->uiEncId : 0, param ? param->uiRCMode : 0);
	else if (!r && vencrc_log_level >= RC_LOG_DBG)
		pr_info("vencrc: {chn%u} %s gop %u fr %u/%u br %u qp I %u (%u-%u) P %u (%u-%u)\n",
			rc->chn, vencrc_mode_name(rc->param.uiRCMode), rc->param.uiGOP,
			rc->param.uiFrameRateBase, rc->param.uiFrameRateIncr, rc->param.uiBitRate,
			rc->param.uiInitIQp, rc->param.uiMinIQp, rc->param.uiMaxIQp,
			rc->param.uiInitPQp, rc->param.uiMinPQp, rc->param.uiMaxPQp);
	return r;
}

static int rc_prepare_cb(H26XEncRC *rc, H26XEncRCPreparePic *pic)
{
	return vencrc_prepare(rc, pic);
}

static int rc_update_cb(H26XEncRC *rc, H26XEncRCUpdatePic *upic)
{
	int r = vencrc_update(rc, upic);

	/* called in the encoder's completion path: keep it short */
	if (!r && vencrc_tune.dbg_chn == (int)rc->chn)
		pr_info_ratelimited("vencrc: {chn%u} #%u level %u qp %u target %u actual %u buffer %d\n",
				    rc->chn, rc->log.frame, rc->log.level, rc->log.qp,
				    rc->log.target_bits, rc->log.actual_bits, rc->log.buffer_bits);
	return r;
}

static int rc_get_log_cb(H26XEncRC *rc, uintptr_t *log_addr)
{
	return vencrc_get_log(rc, log_addr);
}

/* ---- /proc/vencrc/info ---- */

static int info_show(struct seq_file *m, void *v)
{
	H26XEncRCInitInfo i;
	unsigned int chn;

	seq_printf(m, "H26xenc rate control version v%d.%d.%d (open_nvt_vencrc)\n",
		   VENCRC_VER_MAJOR, VENCRC_VER_MINOR, VENCRC_VER_PATCH);
	seq_puts(m, "chn  mode     gop/kp     frame rate  bitrate(gop)    I qp      P qp    weight   c.pos  still qp  m.aq  qp  max size   rate(1s)\n");
	seq_puts(m, "===  =====  ===========  ==========  ============  ========  ========  =======  =====  ========  ====  ==  ========  =========\n");
	for (chn = 0; chn < VENCRC_MAX_CHN; chn++) {
		H26XEncRC *rc = rc_cb_get_state(chn);

		if (!rc || !rc->valid)
			continue;
		vencrc_info(rc, &i);
		if (i.rc_mode != H26X_RC_FixQp)
			seq_printf(m, "%3u  %-5s  %3u/%-2u(%3u)   %4u/%-4u   %10lld   %2u/%2u/%2u  %2u/%2u/%2u  %3d/%-3d",
				   chn, vencrc_mode_name(i.rc_mode), i.gop, i.kp_period,
				   i.smooth_win_size, i.framerate_base, i.framerate_incr,
				   i.gop_bitrate, i.min_i_qp, i.init_i_qp, i.max_i_qp,
				   i.min_p_qp, i.init_p_qp, i.max_p_qp, i.ip_weight, i.kp_weight);
		else
			seq_printf(m, "%3u  %-5s  %3u          %4u/%-4u    ----------      %2u        %2u     ---/---",
				   chn, vencrc_mode_name(i.rc_mode), i.gop, i.framerate_base,
				   i.framerate_incr, i.init_i_qp, i.init_p_qp);
		if (i.rc_mode == H26X_RC_EVBR)
			seq_printf(m, "   ---   %02u/%02u/%02u%c ", i.still_i_qp, i.still_kp_qp,
				   i.still_p_qp, i.evbr_state_char);
		else if (i.rc_mode == H26X_RC_CBR || i.rc_mode == H26X_RC_FixQp)
			seq_puts(m, "   ---     -----   ");
		else
			seq_printf(m, "   %3u     -----   ", i.change_pos);
		seq_printf(m, "%3d   %2d  %8u  %9u\n", i.motion_aq_str, i.active_qp,
			   i.max_frame_size, rc->measured_rate);
	}
	return 0;
}

static int info_open(struct inode *inode, struct file *file)
{
	return single_open(file, info_show, NULL);
}

static const struct proc_ops info_ops = {
	.proc_open = info_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

/* ---- /proc/vencrc/loglevel ---- */

static int loglevel_show(struct seq_file *m, void *v)
{
	seq_printf(m, "Log level = %u (%d: err, %d: wrn, %d: dbg, %d: info)\n",
		   vencrc_log_level, RC_LOG_ERR, RC_LOG_WRN, RC_LOG_DBG, RC_LOG_INF);
	return 0;
}

static int loglevel_open(struct inode *inode, struct file *file)
{
	return single_open(file, loglevel_show, NULL);
}

static int read_user(char *buf, const char __user *ubuf, size_t count)
{
	if (count >= PROC_MAX_BUFFER)
		return -EINVAL;
	if (copy_from_user(buf, ubuf, count))
		return -EFAULT;
	buf[count] = 0;
	return 0;
}

static ssize_t loglevel_write(struct file *file, const char __user *ubuf,
			      size_t count, loff_t *ppos)
{
	char buf[PROC_MAX_BUFFER];
	unsigned int lv;
	int r = read_user(buf, ubuf, count);

	if (r)
		return r;
	if (kstrtouint(strim(buf), 0, &lv) || lv > RC_LOG_INF)
		return -EINVAL;
	vencrc_log_level = lv;
	return count;
}

static const struct proc_ops loglevel_ops = {
	.proc_open = loglevel_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
	.proc_write = loglevel_write,
};

/* ---- /proc/vencrc/cmd ---- */

static int cmd_show(struct seq_file *m, void *v)
{
	const struct vencrc_tune_desc *d;

	seq_printf(m, "usage: echo [param name] [value] > /proc/%s/cmd\n", VENCRC_PROC_DIR);
	seq_puts(m, "     parameter        value                      comment\n");
	seq_puts(m, "====================  =====  ===============================================\n");
	for (d = vencrc_tune_desc; d->name; d++)
		seq_printf(m, "%-20s  %5d  %s (%d..%d)\n", d->name, *d->val, d->comment,
			   d->min, d->max);
	return 0;
}

static int cmd_open(struct inode *inode, struct file *file)
{
	return single_open(file, cmd_show, NULL);
}

static ssize_t cmd_write(struct file *file, const char __user *ubuf,
			 size_t count, loff_t *ppos)
{
	char buf[PROC_MAX_BUFFER], name[32];
	int val, r = read_user(buf, ubuf, count);

	if (r)
		return r;
	if (sscanf(buf, "%31s %d", name, &val) != 2)
		return -EINVAL;
	r = vencrc_set_tune(name, val);
	if (r == -1)
		pr_warn("vencrc: unknown parameter %s\n", name);
	else if (r)
		pr_warn("vencrc: %s %d out of range\n", name, val);
	return r ? -EINVAL : count;
}

static const struct proc_ops cmd_ops = {
	.proc_open = cmd_open,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
	.proc_write = cmd_write,
};

/* ---- module ---- */

static int __init nvt_vencrc_module_init(void)
{
	rc_cb *cb;

	proc_dir = proc_mkdir(VENCRC_PROC_DIR, NULL);
	if (!proc_dir) {
		pr_err("vencrc: Error to create %s proc\n", VENCRC_PROC_DIR);
		return -ENOMEM;
	}
	if (!proc_create("info", 0644, proc_dir, &info_ops) ||
	    !proc_create("loglevel", 0644, proc_dir, &loglevel_ops) ||
	    !proc_create("cmd", 0644, proc_dir, &cmd_ops)) {
		pr_err("vencrc: Error to create %s/ files\n", VENCRC_PROC_DIR);
		proc_remove(proc_dir);
		return -ENOMEM;
	}

	/* the encoder calls these from now on; the init callback last */
	cb = rc_cb_init();
	cb->h26xEnc_RcGetLog = rc_get_log_cb;
	cb->h26xEnc_RcUpdatePicture = rc_update_cb;
	cb->h26xEnc_RcPreparePicture = rc_prepare_cb;
	smp_wmb();
	cb->h26xEnc_RcInit = rc_init_cb;
	pr_info("vencrc: H26xenc rate control version v%d.%d.%d\n",
		VENCRC_VER_MAJOR, VENCRC_VER_MINOR, VENCRC_VER_PATCH);
	return 0;
}

static void __exit nvt_vencrc_module_exit(void)
{
	rc_cb_release();
	proc_remove(proc_dir);
}

module_init(nvt_vencrc_module_init);
module_exit(nvt_vencrc_module_exit);

MODULE_DESCRIPTION("H.26x rate control for open_kdrv_venc");
MODULE_AUTHOR("OpenIPC");
MODULE_LICENSE("GPL");
MODULE_VERSION("1.0.0");
