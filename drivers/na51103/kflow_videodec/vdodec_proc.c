// SPDX-License-Identifier: GPL-2.0
/* open_kflow_videodec: /proc/videograph/kflow_videodec */
#include <linux/kernel.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include "vdodec_int.h"

static struct proc_dir_entry *root;

static int engine_spec_show(struct seq_file *m, void *v)
{
	KFLOW_VIDEODEC_HW_SPEC_INFO s;
	const VDODEC_H26X_SPEC *h[2];
	static const char *const name[2] = { "H.264", "H.265" };
	unsigned int k;
	int i;

	vdodec_fill_hw_spec(&s);
	h[0] = &s.h264;
	h[1] = &s.h265;
	seq_puts(m, "Decoder engine spec\n");
	for (i = 0; i < 2; i++) {
		seq_printf(m, "[%s]\n", name[i]);
		seq_printf(m, "  min_dim(%ux%u) max_dim(%ux%u)\n", h[i]->min_dim.w, h[i]->min_dim.h,
			   h[i]->max_dim.w, h[i]->max_dim.h);
		seq_printf(m, "  first_align(%ux%u) extra_align(%ux%u)\n", h[i]->first_align.w,
			   h[i]->first_align.h, h[i]->extra_align.w, h[i]->extra_align.h);
		seq_printf(m, "  addr_align: first_out(%u) extra_out(%u) mbinfo(%u)\n",
			   h[i]->first_out_buf_addr_align, h[i]->extra_out_buf_addr_align,
			   h[i]->mbinfo_buf_addr_align);
		seq_puts(m, "  out_buf_fmt(");
		for (k = 0; k < ARRAY_SIZE(h[i]->out_buf_fmt); k++)
			seq_printf(m, k ? " %#x" : "%#x", h[i]->out_buf_fmt[k]);
		seq_puts(m, ")\n");
	}
	seq_printf(m, "[H.26x] in_bs_buf_addr_align(%u)\n", s.h26x.in_bs_buf_addr_align);
	seq_puts(m, "[JPEG]\n");
	seq_printf(m, "  min_dim(%ux%u) max_dim(%ux%u) align(%ux%u)\n", s.jpeg.min_dim.w,
		   s.jpeg.min_dim.h, s.jpeg.max_dim.w, s.jpeg.max_dim.h, s.jpeg.align.w, s.jpeg.align.h);
	seq_printf(m, "  in_bs_buf_addr_align(%u) out_buf_addr_align(%u) out_buf_fmt(%#x)\n",
		   s.jpeg.in_bs_buf_addr_align, s.jpeg.out_buf_addr_align, s.jpeg.out_buf_fmt);
	return 0;
}

static int dbglevel_show(struct seq_file *m, void *v)
{
	seq_printf(m, "Log level = %d (%d: error, %d: flow, %d: detail)\n", vdodec_log_level, 0, 1, 2);
	return 0;
}

static int dump_bs_show(struct seq_file *m, void *v)
{
	seq_printf(m, "dump_bs = %d (0: no dump_bs, 1: dump_bs in log)\n", vdodec_dump_bs);
	return 0;
}

static const char *state_name(int s)
{
	switch (s) {
	case 0:
		return "init";
	case 1:
		return "vg_putjob";
	case 2:
		return "triggered";
	case 3:
		return "callback_done";
	}
	return "unknown";
}

static int job_show(struct seq_file *m, void *v)
{
	struct vdodec_item *it;
	unsigned long flags;
	int i;

	for (i = 0; i < VDODEC_MAX_CHIP; i++) {
		struct vdodec_chip_list *cl = &vdodec_chip_lists[i];

		spin_lock_irqsave(&cl->lock, flags);
		seq_printf(m, "## Chip%d ##\n", i);
		list_for_each_entry(it, &cl->head, list)
			seq_printf(m, "   job(%u): chn(%u) - %s\n", it->job_id, it->chn,
				   state_name(it->state));
		spin_unlock_irqrestore(&cl->lock, flags);
	}
	return 0;
}

/* runs fn for every channel with a kdrv handle, chip by chip */
static void for_chns(struct seq_file *m, void (*fn)(struct seq_file *m, unsigned int chn,
						      struct vdodec_chn *c))
{
	unsigned int chip, chn;
	unsigned long flags;

	for (chip = 0; chip < VDODEC_MAX_CHIP; chip++) {
		seq_printf(m, " ## Chip %u ##\n", chip);
		for (chn = 0; chn < VDODEC_MAX_CHN; chn++) {
			struct vdodec_chn *c = &vdodec_chns[VDODEC_IDX(chip, chn)];

			spin_lock_irqsave(&vdodec_chn_lock, flags);
			if (c->kdrv_id)
				fn(m, chn, c);
			spin_unlock_irqrestore(&vdodec_chn_lock, flags);
		}
	}
}

static void chn_one(struct seq_file *m, unsigned int chn, struct vdodec_chn *c)
{
	seq_printf(m, "  Chn(%u): fd(%#x) kdrv_id(%#x)\n", chn, c->job_fd, c->kdrv_id);
}

#if !VDODEC_CHIP_OWN_JPEG
void vdodec_jpeg_show_set(struct seq_file *m, const struct vdodec_chn *c)
{
	const KDRV_VDOJPGD_PARAM *j = &c->set.jpeg;

	seq_printf(m, "      INIT: fd(%#x) job_id(%u)\n", c->job_fd, j->job_id);
	seq_printf(m, "      IN_BUF: jpeg_hdr_addr(%#lx) size(%u)\n", j->bs_addr_va, j->bs_size[0]);
	seq_printf(m, "      OUT_BUF: y_addr(%#x) c_addr(%#x)\n", j->y_addr, j->c_addr);
}

void vdodec_jpeg_show_cb(struct seq_file *m, const struct vdodec_chn *c)
{
	const KDRV_VDOJPGD_RESULT *j = &c->cb.jpeg;

	seq_printf(m, "      Callback: job_id(%u) dst_fmt(%#08x)\n", j->job_id,
		   vdodec_vpd_buf_type(j->dst_fmt));
	seq_printf(m, "                out_dim(%ux%u) out_bg_dim(%ux%u)\n", j->width, j->height,
		   j->bg_width, j->bg_height);
}
#endif

static void kdrv_set_one(struct seq_file *m, unsigned int chn, struct vdodec_chn *c)
{
	const KDRV_VDODEC_H26X_PARAM *p = &c->set.h26x;

	seq_printf(m, "  Chn(%u): kdrv_id(%#x) %s\n", chn, c->kdrv_id, vdodec_codec_name(c->codec));
	if (c->codec == VDODEC_CODEC_JPEG) {
		vdodec_jpeg_show_set(m, c);
		return;
	}
	seq_printf(m, "      INIT: fd(%#x) job_id(%u) codec_type(%u) bs_size(%u) hdal_max_ref_num(%u)\n",
		   p->fd, p->frame_id, p->codec_type, p->bs_size, p->hdal_max_ref_num);
	seq_printf(m, "      IN_BUF: ddr_id(%d) pa(%#lx) va(%#lx) size(%u)\n", p->in_bs_buffer.ddr_id,
		   p->in_bs_buffer.addr_pa, p->in_bs_buffer.addr_va, p->in_bs_buffer.size);
	seq_printf(m, "      OUT_BUF: ddr_id(%d) pa(%#lx) va(%#lx) size(%u)\n",
		   p->out_frame_buffer.ddr_id, p->out_frame_buffer.addr_pa,
		   p->out_frame_buffer.addr_va, p->out_frame_buffer.size);
	seq_printf(m, "      MB_BUF: ddr_id(%d) pa(%#lx) va(%#lx) size(%u)\n", p->mbinfo_buffer.ddr_id,
		   p->mbinfo_buffer.addr_pa, p->mbinfo_buffer.addr_va, p->mbinfo_buffer.size);
	seq_printf(m, "      SUB_OUT_BUF: ddr_id(%d) pa(%#lx) va(%#lx) size(%u)\n",
		   p->sub_out_frame_buffer.ddr_id, p->sub_out_frame_buffer.addr_pa,
		   p->sub_out_frame_buffer.addr_va, p->sub_out_frame_buffer.size);
	seq_printf(m, "      OPTL: yuv_width_thrd(%u) sub_yuv_ratio(%u)\n", p->yuv_width_thrd,
		   p->sub_yuv_ratio);
}

static void cb_data_one(struct seq_file *m, unsigned int chn, struct vdodec_chn *c)
{
	const KDRV_VDODEC_H26X_CB_DATA *r = &c->cb.h26x;

	seq_printf(m, "  Chn(%u): codec(%s) kdrv_id(%#x)\n", chn, vdodec_codec_name(c->codec),
		   c->kdrv_id);
	if (c->codec == VDODEC_CODEC_JPEG) {
		vdodec_jpeg_show_cb(m, c);
		return;
	}
	seq_printf(m, "      Callback: job_id(%u) src_fmt(%#08x) dst_fmt(%#08x)\n", r->frame_id,
		   VDODEC_SRC_TYPE_DEC, r->dst_fmt);
	seq_printf(m, "                dst_xy(%#08x) out_dim(%ux%u) out_bg_dim(%ux%u) sub_bg_dim(%ux%u)\n",
		   0, r->out_dim.w, r->out_dim.h, r->out_bg_dim.w, r->out_bg_dim.h, r->sub_bg_dim.w,
		   r->sub_bg_dim.h);
	seq_printf(m, "                sub_yuv_ratio(%u) frm_interlace(%u) poc(%d) yuv_range(%d)\n",
		   r->sub_yuv_ratio, r->frame_interlace, r->poc, r->yuv_range);
}

static void max_ref_one(struct seq_file *m, unsigned int chn, struct vdodec_chn *c)
{
	seq_printf(m, "  Chn(%u): fd(%#x) codec(%s) kdrv_id(%#x)\n", chn, c->job_fd,
		   vdodec_codec_name(c->codec), c->kdrv_id);
	if (c->codec != VDODEC_CODEC_JPEG) {
		seq_printf(m, "       max_ref(%u) cur_ref(%u)\n", c->max_ref, c->cur_ref);
		c->max_ref = 0;		/* reading restarts the maximum */
	}
}

static int chn_show(struct seq_file *m, void *v)
{
	for_chns(m, chn_one);
	return 0;
}

static int kdrv_set_show(struct seq_file *m, void *v)
{
	for_chns(m, kdrv_set_one);
	return 0;
}

static int cb_data_show(struct seq_file *m, void *v)
{
	for_chns(m, cb_data_one);
	return 0;
}

static int max_ref_show(struct seq_file *m, void *v)
{
	for_chns(m, max_ref_one);
	return 0;
}

static ssize_t write_int(const char __user *buf, size_t count, int *val)
{
	char s[64];
	int v;

	if (count >= sizeof(s)) {
		pr_err("input is too large\n");
		return -EINVAL;
	}
	if (copy_from_user(s, buf, count)) {
		pr_err("proc log level copy from user failed\n");
		return -EFAULT;
	}
	s[count] = 0;
	if (kstrtoint(strim(s), 0, &v))
		return -EINVAL;
	*val = v;
	return count;
}

static ssize_t dbglevel_write(struct file *f, const char __user *buf, size_t count, loff_t *off)
{
	ssize_t r = write_int(buf, count, &vdodec_log_level);

	if (r > 0)
		pr_info("Log level = %d (%d: error, %d: flow, %d: detail)\n", vdodec_log_level, 0, 1, 2);
	return r;
}

static ssize_t dump_bs_write(struct file *f, const char __user *buf, size_t count, loff_t *off)
{
	ssize_t r = write_int(buf, count, &vdodec_dump_bs);

	if (r > 0)
		pr_info("dump_bs = %d (0: no dump_bs, 1: dump_bs in log)\n", vdodec_dump_bs);
	return r;
}

#define VD_PROC(name, wr) \
static int name##_open(struct inode *inode, struct file *file) \
{ \
	return single_open(file, name##_show, NULL); \
} \
static const struct proc_ops name##_ops = { \
	.proc_open = name##_open, \
	.proc_read = seq_read, \
	.proc_lseek = seq_lseek, \
	.proc_release = single_release, \
	.proc_write = wr, \
}

VD_PROC(engine_spec, NULL);
VD_PROC(dbglevel, dbglevel_write);
VD_PROC(job, NULL);
VD_PROC(chn, NULL);
VD_PROC(kdrv_set, NULL);
VD_PROC(cb_data, NULL);
VD_PROC(dump_bs, dump_bs_write);
VD_PROC(max_ref, NULL);

int vdodec_proc_init(void)
{
	static const struct {
		const char *name;
		const struct proc_ops *ops;
	} files[] = {
		{ "engine_spec", &engine_spec_ops },
		{ "dbglevel", &dbglevel_ops },
		{ "job", &job_ops },
		{ "chn", &chn_ops },
		{ "kdrv_set", &kdrv_set_ops },
		{ "cb_data", &cb_data_ops },
		{ "dump_bs", &dump_bs_ops },
		{ "max_ref", &max_ref_ops },
	};
	int i;

	root = proc_mkdir("videograph/kflow_videodec", NULL);
	if (!root) {
		vd_err("Error to create %s proc\n", "videograph/kflow_videodec");
		return -ENOMEM;
	}
	for (i = 0; i < ARRAY_SIZE(files); i++) {
		if (!proc_create(files[i].name, 0644, root, files[i].ops)) {
			vd_err("Error to create %s/%s proc\n", "videograph/kflow_videodec",
			       files[i].name);
			vdodec_proc_exit();
			return -ENOMEM;
		}
	}
	return 0;
}

void vdodec_proc_exit(void)
{
	proc_remove(root);
	root = NULL;
}
