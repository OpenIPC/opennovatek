// SPDX-License-Identifier: GPL-2.0
/*
 * open_vcap316_common: /proc/vcap316/vcap0 (host) and vcap0.0 (device).
 * docs/vcap316-sw.md section 5; the files the App and the load script use
 * (scaler_rule, diagnostic/clear, diagnostic/channel) keep the vendor's
 * formats, the others are this module's own.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include <plat/nvt_jiffies.h>
#include "vcap_int.h"

static int copy_cmd(char *s, size_t n, const char __user *buf, size_t count)
{
	if (count >= n)
		return -EFAULT;
	if (copy_from_user(s, buf, count))
		return -EFAULT;
	s[count] = 0;
	return 0;
}

#define PROC_OPS(name, wr) \
static int name##_open(struct inode *inode, struct file *file) \
{ \
	return single_open(file, name##_show, PDE_DATA(inode)); \
} \
static const struct proc_ops name##_ops = { \
	.proc_open = name##_open, .proc_read_iter = seq_read_iter, .proc_write = wr, \
	.proc_lseek = seq_lseek, .proc_release = single_release, \
}

#define SEQ_HOST(m)	((struct vcap_host *)(m)->private)
#define FILE_HOST(f)	SEQ_HOST((struct seq_file *)(f)->private_data)

/* ---- host: scaler_rule, frame_filter, vg_info ---- */

static const char *const ratio_name[VCAP_SD_RULES] = {
	"1.00X", "1/1.25X", "1/1.50X", "1/1.75X", "1/2.00X", "1/2.25X", "1/2.50X", "1/2.75X",
	"1/3.00X", "1/3.25X", "1/3.50X", "1/3.75X", "1/4.00X", "1/5.00X", "1/6.00X", "1/7.00X",
	"1/8.00X",
};

static int scaler_rule_show(struct seq_file *m, void *v)
{
	struct vcap_host *h = SEQ_HOST(m);
	int i;

	seq_puts(m, "Rule Ratio    MAP H_LUMA V_LUMA H_CHROMA V_CHROMA H_COEF            V_COEF\n");
	mutex_lock(&h->mlock);
	for (i = 0; i < VCAP_SD_RULES; i++) {
		struct vcap_ioc_scaler_rule_t *r = &h->rules[i];

		seq_printf(m, "%-4d %-8s %-3d %-6d %-6d %-8d %-8d %3d %3d %3d %3d   %3d %3d %3d %3d\n",
			   i, ratio_name[i], r->map_select, r->h_luma_algo, r->v_luma_algo,
			   r->h_chroma_algo, r->v_chroma_algo, r->h_coef[0], r->h_coef[1],
			   r->h_coef[2], r->h_coef[3], r->v_coef[0], r->v_coef[1], r->v_coef[2],
			   r->v_coef[3]);
	}
	mutex_unlock(&h->mlock);
	seq_puts(m, "\necho [rule] [param] [v0] [v1] [v2] [v3]  param 0:MAP 1:LUMA(h v) 2:CHROMA(h v) 3:H_COEF 4:V_COEF; 99: defaults\n");
	return 0;
}

static ssize_t scaler_rule_write(struct file *file, const char __user *buf, size_t count,
				 loff_t *ppos)
{
	struct vcap_host *h = FILE_HOST(file);
	int rule, id, v[4] = { 0 }, n, i;
	struct vcap_ioc_scaler_rule_t *r;
	unsigned long flags;
	char s[128];

	if (copy_cmd(s, sizeof(s), buf, count))
		return -EFAULT;
	n = sscanf(s, "%d %d %d %d %d %d", &rule, &id, &v[0], &v[1], &v[2], &v[3]);
	mutex_lock(&h->mlock);
	spin_lock_irqsave(&h->lock, flags);
	if (n >= 1 && rule == 99) {
		vcap_sd_default_rules(h->rules);
	} else if (n >= 3 && rule >= 0 && rule < VCAP_SD_RULES) {
		r = &h->rules[rule];
		switch (id) {
		case 0:
			if (v[0] >= 0 && v[0] < 2)
				r->map_select = v[0];
			break;
		case 1:
			if (v[0] >= 0 && v[0] < 4)
				r->h_luma_algo = v[0];
			if (n >= 4 && v[1] >= 0 && v[1] < 4)
				r->v_luma_algo = v[1];
			break;
		case 2:
			if (v[0] >= 0 && v[0] < 4)
				r->h_chroma_algo = v[0];
			if (n >= 4 && v[1] >= 0 && v[1] < 4)
				r->v_chroma_algo = v[1];
			break;
		case 3:
			for (i = 0; i < 4 && i < n - 2; i++)
				r->h_coef[i] = v[i];
			break;
		case 4:
			for (i = 0; i < 4 && i < n - 2; i++)
				r->v_coef[i] = v[i];
			break;
		}
	}
	spin_unlock_irqrestore(&h->lock, flags);
	mutex_unlock(&h->mlock);
	return count;
}

static const char *const filter_name[VCAP_ERR_COUNT] = {
	"VI_FIFO_FULL", "PIXEL_LACK", "PIXEL_FATAL_LACK", "LINE_LACK", "CM_OVF", "SD_FAIL",
	"SD_JOB_OVF", "DMA_OVF",
};

static int frame_filter_show(struct seq_file *m, void *v)
{
	struct vcap_host *h = SEQ_HOST(m);
	int i;

	for (i = 0; i < VCAP_ERR_COUNT; i++)
		seq_printf(m, "[%02d] %-17s: %s\n", i, filter_name[i],
			   h->frame_filter & BIT(i) ? "Mask" : "UnMask");
	seq_puts(m, "\necho [bit] [0:UnMask 1:Mask]  (Mask: the frame is still good on that error)\n");
	return 0;
}

static ssize_t frame_filter_write(struct file *file, const char __user *buf, size_t count,
				  loff_t *ppos)
{
	struct vcap_host *h = FILE_HOST(file);
	int bit, v;
	char s[64];

	if (copy_cmd(s, sizeof(s), buf, count))
		return -EFAULT;
	if (sscanf(s, "%d %d", &bit, &v) == 2 && bit >= 0 && bit < VCAP_ERR_COUNT) {
		if (v)
			h->frame_filter |= BIT(bit);
		else
			h->frame_filter &= ~BIT(bit);
	}
	return count;
}

/*
 * FD_Start is the sn libhdal gives a capture entity (cap_info's
 * engine_minor + path). NA51068's vpd reads sns as chip 19:16, engine 15:8,
 * minor 7:0 (the vendor's 0.2.12 vcap316: 0x10000000 | vch << 8), not as
 * the em fd.
 */
static u32 vg_info_fd(u32 vch)
{
#ifdef CHIP_NA51068
	return (u32)TYPE_CAPTURE << 24 | vch << 8;
#else
	return vcap_fd(0, vch, 0);
#endif
}

static int vg_info_show(struct seq_file *m, void *v)
{
	struct vcap_ioc_vg_info_t info;
	int i;

	memset(&info, 0, sizeof(info));
	vcap_kdrv_vg_get_info(0, &info);
	seq_puts(m, "VCH#  CHIP#  VCAP_ID#  VCAP_CH#  #Path  FD_Start    Resolution  VLOS  FPS  P/I\n");
	for (i = 0; i < info.nr_of_vch; i++) {
		u32 vch = (info.vch[i].vi_ch & 0xf) * 4 + (info.vch[i].vi_ch >> 4), x = info.vch[i].info;

		/* VLOS Yes / No as the vendor's: vpd parses this table */
		seq_printf(m, "%-5d %-6d %-9d %-9d %-6d 0x%08x  %4ux%-6u %-5s %-4d %s\n",
			   info.vch[i].vch_id, 0, 0, vch, VCAP_PATH_MAX, vg_info_fd(vch),
			   x & 0x3fff, (x >> 14) & 0x3fff, x & BIT(29) ? "Yes" : "No", info.vch[i].fps,
			   x & BIT(28) ? "P" : "I");
	}
	return 0;
}

PROC_OPS(scaler_rule, scaler_rule_write);
PROC_OPS(frame_filter, frame_filter_write);
PROC_OPS(vg_info, NULL);

int vcap_proc_host_init(struct vcap_host *h)
{
	h->proc_dir = proc_mkdir(h->name, vcap_proc_root);
	if (!h->proc_dir)
		return -ENOMEM;
	proc_create_data("vg_info", 0444, h->proc_dir, &vg_info_ops, h);
	proc_create_data("scaler_rule", 0644, h->proc_dir, &scaler_rule_ops, h);
	proc_create_data("frame_filter", 0644, h->proc_dir, &frame_filter_ops, h);
	return 0;
}

void vcap_proc_host_remove(struct vcap_host *h)
{
	proc_remove(h->proc_dir);
	h->proc_dir = NULL;
}

/* ---- device: vcap0.0 ---- */

static const char *const diag_name[DIAG_MAX] = {
	"VI no clock", "VI fifo full", "Pixel lack", "Pixel fatal lack", "Line lack",
	"CM overflow", "SD process fail", "SD job/pjob count overflow", "DMA overflow",
	"Grab Timeout", "LL status id mismatch",
};

static const char *const path_state_name[] = { "IDLE", "INITED", "START", "STOP" };

static int sel_ch_lo(struct vcap_dev *d)
{
	return d->sel_ch < VCAP_CH_MAX ? d->sel_ch : 0;
}

static int sel_ch_hi(struct vcap_dev *d)
{
	return d->sel_ch < VCAP_CH_MAX ? d->sel_ch : VCAP_CH_MAX - 1;
}

static ssize_t sel_write(struct file *file, const char __user *buf, size_t count, loff_t *ppos)
{
	struct vcap_host *h = FILE_HOST(file);
	unsigned long flags;
	char s[8];
	int v;

	if (copy_cmd(s, sizeof(s), buf, count))
		return -EFAULT;
	if (kstrtoint(strim(s), 0, &v) || v < 0)
		return count;
	spin_lock_irqsave(&h->lock, flags);
	if (h->dev)
		h->dev->sel_ch = v;
	spin_unlock_irqrestore(&h->lock, flags);
	return count;
}

static int diag_channel_show(struct seq_file *m, void *v)
{
	struct vcap_host *h = SEQ_HOST(m);
	unsigned long flags;
	struct vcap_dev *d;
	int ch, i, p;

	spin_lock_irqsave(&h->lock, flags);
	d = h->dev;
	if (d) {
		for (ch = sel_ch_lo(d); ch <= sel_ch_hi(d); ch++) {
			struct vcap_ch *c = &d->ch[ch];

			if (!c->active && d->sel_ch >= VCAP_CH_MAX)
				continue;
			seq_printf(m, "===== [CH#%d Diagnostic] =====\n", ch);
			for (i = 0; i < DIAG_MAX; i++)
				seq_printf(m, "%-28s: %u\n", diag_name[i], c->diag[i]);
			for (p = 0; p < VCAP_PATH_MAX; p++) {
				struct vcap_path *pa = &c->path[p];

				seq_printf(m, "[P%d] done: %u  fail: %u  dummy: %u  jump table update: %u  null frame: %u  id mismatch: %u  timeout: %u\n",
					   p, pa->done, pa->fail, pa->dummy, pa->jump, pa->null_frame,
					   pa->mismatch, pa->timeout);
			}
		}
	}
	spin_unlock_irqrestore(&h->lock, flags);
	return 0;
}

static int diag_global_show(struct seq_file *m, void *v)
{
	struct vcap_host *h = SEQ_HOST(m);
	unsigned long flags;
	struct vcap_dev *d;
	int i;

	spin_lock_irqsave(&h->lock, flags);
	d = h->dev;
	if (d) {
		seq_printf(m, "IRQ: %u  sync ticks: %u\n", d->irqs, d->ticks);
		for (i = 0; i < VCAP_VI_MAX * 2; i++)
			seq_printf(m, "VI#%d demux#%d sync not ready: %u\n", i / 2, i % 2, d->demux_nr[i]);
		seq_printf(m, "DMA error: %u\nLL error: %u\nTimestamp overflow: %u\n", d->dma_err,
			   d->ll_err, d->ts_ovf);
		seq_printf(m, "PatGen frame start/end: %u/%u\n", d->patgen_start, d->patgen_end);
		seq_printf(m, "Fatal reset: %u\n", d->fatal_resets);
	}
	spin_unlock_irqrestore(&h->lock, flags);
	return 0;
}

static int diag_clear_show(struct seq_file *m, void *v)
{
	seq_puts(m, "echo [cmd] [ch] > clear  1:all 2:global 3:channel 4:channel frame count 5:patgen\n");
	return 0;
}

static ssize_t diag_clear_write(struct file *file, const char __user *buf, size_t count,
				loff_t *ppos)
{
	struct vcap_host *h = FILE_HOST(file);
	int cmd = 0, ch = -1;
	unsigned long flags;
	struct vcap_dev *d;
	char s[32];

	if (copy_cmd(s, sizeof(s), buf, count))
		return -EFAULT;
	if (sscanf(s, "%d %d", &cmd, &ch) < 1)
		return count;
	spin_lock_irqsave(&h->lock, flags);
	d = h->dev;
	if (d) {
		switch (cmd) {
		case 1: vcap_dev_clear_diag(d, -1); break;
		case 2: d->dma_err = d->ll_err = d->ts_ovf = 0; break;
		case 3: vcap_dev_clear_diag(d, ch); break;
		case 4: if (ch >= 0 && ch < VCAP_CH_MAX) d->ch[ch].frame_cnt = 0; break;
		case 5: d->patgen_start = d->patgen_end = 0; break;
		}
	}
	spin_unlock_irqrestore(&h->lock, flags);
	return count;
}

static int status_show(struct seq_file *m, void *v)
{
	struct vcap_host *h = SEQ_HOST(m);
	unsigned long flags;
	struct vcap_dev *d;
	int ch, p;

	spin_lock_irqsave(&h->lock, flags);
	d = h->dev;
	if (d) {
		seq_printf(m, "Capture: %s  GCTRL0: %08x  GCTRL1: %08x  CH_EN: %08x\n",
			   vcap_rd(d, GCTRL1) & GCTRL1_CAPTURE_EN ? "on" : "off", vcap_rd(d, GCTRL0),
			   vcap_rd(d, GCTRL1), vcap_rd(d, CH_EN));
		for (ch = 0; ch < VCAP_CH_MAX; ch++) {
			struct vcap_ch *c = &d->ch[ch];

			if (!c->exists)
				continue;
			seq_printf(m, "CH#%-2d %-8s %4ux%-4u%c fps %u", ch, c->active ? "active" : "-",
				   c->in.width, c->in.height, c->in.prog ? 'P' : 'I', c->in.fps);
			for (p = 0; p < VCAP_PATH_MAX; p++)
				seq_printf(m, "  P%d:%s(%d)", p, path_state_name[c->path[p].state & 3],
					   c->path[p].nlinked);
			seq_putc(m, '\n');
		}
	}
	spin_unlock_irqrestore(&h->lock, flags);
	return 0;
}

static int lli_info_show(struct seq_file *m, void *v)
{
	struct vcap_host *h = SEQ_HOST(m);
	unsigned long flags;
	struct vcap_dev *d;
	int ch, p, used, i;

	spin_lock_irqsave(&h->lock, flags);
	d = h->dev;
	if (d) {
		for (used = 0, i = 0; i < d->upd_count; i++)
			used += test_bit(i, d->upd_used);
		seq_printf(m, "Update tables: %d (in use %d), first slot %d\n", d->upd_count, used,
			   d->upd_base);
		for (ch = sel_ch_lo(d); ch <= sel_ch_hi(d); ch++) {
			if (!d->ch[ch].exists)
				continue;
			for (p = 0; p < VCAP_PATH_MAX; p++) {
				struct vcap_path *pa = &d->ch[ch].path[p];

				seq_printf(m, "CH#%d-P%d normal %04x null %04x linked %d park %04x LL_CUR %04x LL_NEXT %04x\n",
					   ch, p, LLI_SLOT_OFF(pa->normal_base) & 0xffff,
					   LLI_SLOT_OFF(pa->null_base) & 0xffff, pa->nlinked,
					   LLI_SLOT_OFF(pa->park) & 0xffff,
					   readw(d->base + VCAP_CH_BASE(ch) + CH_LL_CUR(p)),
					   readw(d->base + VCAP_CH_BASE(ch) + CH_LL_NEXT(p)));
			}
		}
	}
	spin_unlock_irqrestore(&h->lock, flags);
	return 0;
}

static void dump_range(struct seq_file *m, struct vcap_dev *d, u32 from, u32 to)
{
	u32 off;

	for (off = from; off <= to; off += 16)
		seq_printf(m, "[dev]:0x%04x: %08x %08x %08x %08x\n", off, vcap_rd(d, off),
			   vcap_rd(d, off + 4), vcap_rd(d, off + 8), vcap_rd(d, off + 12));
}

static int dump_reg_show(struct seq_file *m, void *v)
{
	struct vcap_host *h = SEQ_HOST(m);
	unsigned long flags;
	struct vcap_dev *d;

	spin_lock_irqsave(&h->lock, flags);
	d = h->dev;
	if (d) {
		dump_range(m, d, 0x6000, 0x6090);
		dump_range(m, d, 0x6200, 0x6210);
		dump_range(m, d, 0x6300, 0x6310);
		dump_range(m, d, 0x6400, 0x64a0);
		dump_range(m, d, 0x6500, 0x6550);
		dump_range(m, d, 0x6600, 0x67e0);
	}
	spin_unlock_irqrestore(&h->lock, flags);
	return 0;
}

static int dump_ch_show(struct seq_file *m, void *v)
{
	struct vcap_host *h = SEQ_HOST(m);
	unsigned long flags;
	struct vcap_dev *d;
	int ch;

	spin_lock_irqsave(&h->lock, flags);
	d = h->dev;
	if (d) {
		for (ch = sel_ch_lo(d); ch <= sel_ch_hi(d); ch++) {
			if (!d->ch[ch].exists)
				continue;
			seq_printf(m, "CH#%d\n", ch);
			dump_range(m, d, VCAP_CH_BASE(ch), VCAP_CH_BASE(ch) + VCAP_CH_STRIDE - 16);
		}
	}
	spin_unlock_irqrestore(&h->lock, flags);
	return 0;
}

static int ts_timer_show(struct seq_file *m, void *v)
{
	struct vcap_host *h = SEQ_HOST(m);
	unsigned long flags;
	struct vcap_dev *d;

	spin_lock_irqsave(&h->lock, flags);
	d = h->dev;
	if (d) {
		seq_printf(m, "Capture timer: %u [Re-Sync: %u (s)]\n", vcap_rd(d, TS_NOW),
			   d->ts_sync_ms / 1000);
		seq_printf(m, "System timer : %lu\n", get_nvt_jiffies());
	}
	spin_unlock_irqrestore(&h->lock, flags);
	seq_puts(m, "\necho 98 [s] > ts_timer: re-sync period; echo 99 > ts_timer: re-sync now\n");
	return 0;
}

static ssize_t ts_timer_write(struct file *file, const char __user *buf, size_t count,
			      loff_t *ppos)
{
	struct vcap_host *h = FILE_HOST(file);
	unsigned long flags;
	struct vcap_dev *d;
	int id, v = 0;
	char s[64];

	if (copy_cmd(s, sizeof(s), buf, count))
		return -EFAULT;
	if (sscanf(s, "%d %d", &id, &v) < 1)
		return count;
	spin_lock_irqsave(&h->lock, flags);
	d = h->dev;
	if (d) {
		if (id == 98 && v >= 0)
			d->ts_sync_ms = v * 1000;
		if (id == 99) {
			d->ts_last = get_nvt_jiffies();
			vcap_wr(d, TS_PRESET, d->ts_last);
		}
	}
	spin_unlock_irqrestore(&h->lock, flags);
	return count;
}

static int dbg_mode_show(struct seq_file *m, void *v)
{
	seq_printf(m, "Debug_Mode: %d\n\necho [0~3] > dbg_mode; echo 99 > dbg_mode: fatal reset\n", vcap_dbg);
	return 0;
}

static ssize_t dbg_mode_write(struct file *file, const char __user *buf, size_t count,
			      loff_t *ppos)
{
	char s[8];
	int v;

	if (copy_cmd(s, sizeof(s), buf, count))
		return -EFAULT;
	if (kstrtoint(strim(s), 0, &v))
		return count;
	if (v >= 0 && v <= 3)
		vcap_dbg = v;
	if (v == 99) {		/* fatal reset by hand */
		struct vcap_host *h = FILE_HOST(file);
		unsigned long flags;

		spin_lock_irqsave(&h->lock, flags);
		vcap_dev_fatal_reset(h);
		spin_unlock_irqrestore(&h->lock, flags);
	}
	return count;
}

static int ability_show(struct seq_file *m, void *v)
{
	struct vcap_host *h = SEQ_HOST(m);
	struct vcap_ioc_hw_ability_t a;
	u32 cap = h->dev ? h->dev->hw_cap : 0;

	memset(&a, 0, sizeof(a));
	vcap_kdrv_get_hw_ability(&a);
	seq_printf(m, "HW capability register: %08x (VI %u, mask windows %u, scalers %u)\n", cap,
		   (cap >> 20) & 0xf, (cap >> 8) & 0x1f, cap & 0xf);
	seq_printf(m, "VI: %u  CH/VI: %u  Scaler: %u (max width %u, ratio %u/%u, quality %u/%u)\n",
		   a.vi_max, a.vi_ch_max, a.scaler_max, a.scaler_h_size_max, a.scaler_h_ratio_max,
		   a.scaler_v_ratio_max, a.scaler_h_ratio_qty_max, a.scaler_v_ratio_qty_max);
	seq_printf(m, "Mask windows: %u  Palette: %u  MD MB: %ux%u  PatGen: %u  DMA formats: %#x\n",
		   a.mask_win_max, a.palette_max, a.md_mb_x_num_max, a.md_mb_y_num_max,
		   a.patgen_ability, a.dma_out_fmt_ability);
	/* the vendor's lines, which open_vpd reads (slvsys_parsing_cap_ability) */
	seq_printf(m, "Scaler_H_Size_Max        : %u\n", a.scaler_h_size_max);
	seq_printf(m, "Scaler_H_SD_Ratio_Max    : %u\n", a.scaler_h_ratio_max);
	seq_printf(m, "Scaler_V_SD_Ratio_Max    : %u\n", a.scaler_v_ratio_max);
	seq_printf(m, "Scaler_H_SD_Ratio_QTY_Max: %u\n", a.scaler_h_ratio_qty_max);
	seq_printf(m, "Scaler_V_SD_Ratio_QTY_Max: %u\n", a.scaler_v_ratio_qty_max);
	return 0;
}

static int limit_show(struct seq_file *m, void *v)
{
	struct vcap_ioc_hw_limit_t l;

	memset(&l, 0, sizeof(l));
	vcap_kdrv_get_hw_limit(&l);
	seq_printf(m, "VI_CH       w_align %u h_align %u w %u~%u h %u~%u\n", l.vi_ch.w_align,
		   l.vi_ch.h_align, l.vi_ch.w_min, l.vi_ch.w_max, l.vi_ch.h_min, l.vi_ch.h_max);
	seq_printf(m, "SOURCE_CROP x/y align %u/%u w/h align %u/%u w %u~%u h %u~%u\n", l.sc.x_align,
		   l.sc.y_align, l.sc.w_align, l.sc.h_align, l.sc.w_min, l.sc.w_max, l.sc.h_min,
		   l.sc.h_max);
	seq_printf(m, "SCALER      w_align %u h_align %u w %u~%u h %u~%u\n", l.scaler.w_align,
		   l.scaler.h_align, l.scaler.w_min, l.scaler.w_max, l.scaler.h_min, l.scaler.h_max);
	seq_printf(m, "DMA YUV420  w_align %u h_align %u; YUV422 w_align %u h_align %u; address align %u\n",
		   l.dma.yuv_w_align[0], l.dma.yuv_h_align[0], l.dma.yuv_w_align[1],
		   l.dma.yuv_h_align[1], l.dma.yuv_addr_align);
	return 0;
}

PROC_OPS(diag_channel, sel_write);
PROC_OPS(diag_global, NULL);
PROC_OPS(diag_clear, diag_clear_write);
PROC_OPS(status, NULL);
PROC_OPS(lli_info, sel_write);
PROC_OPS(dump_reg, NULL);
PROC_OPS(dump_ch, sel_write);
PROC_OPS(ts_timer, ts_timer_write);
PROC_OPS(dbg_mode, dbg_mode_write);
PROC_OPS(ability, NULL);
PROC_OPS(limit, NULL);

static struct proc_dir_entry *link_ability, *link_limit;

int vcap_proc_dev_init(struct vcap_host *h)
{
	struct vcap_dev *d = h->dev;
	char name[24];

	snprintf(name, sizeof(name), "%s.0", h->name);
	d->proc_dir = proc_mkdir(name, h->proc_dir);
	if (!d->proc_dir)
		return -ENOMEM;
	d->proc_cfg = proc_mkdir("cfg", d->proc_dir);
	d->proc_diag = proc_mkdir("diagnostic", d->proc_dir);
	proc_create_data("dbg_mode", 0644, d->proc_dir, &dbg_mode_ops, h);
	proc_create_data("ability", 0444, d->proc_dir, &ability_ops, h);
	proc_create_data("limit", 0444, d->proc_dir, &limit_ops, h);
	proc_create_data("dump_reg", 0444, d->proc_dir, &dump_reg_ops, h);
	proc_create_data("dump_ch", 0644, d->proc_dir, &dump_ch_ops, h);
	proc_create_data("status", 0444, d->proc_dir, &status_ops, h);
	proc_create_data("lli_info", 0644, d->proc_dir, &lli_info_ops, h);
	proc_create_data("ts_timer", 0644, d->proc_dir, &ts_timer_ops, h);
	if (d->proc_diag) {
		proc_create_data("global", 0444, d->proc_diag, &diag_global_ops, h);
		proc_create_data("channel", 0644, d->proc_diag, &diag_channel_ops, h);
		proc_create_data("clear", 0644, d->proc_diag, &diag_clear_ops, h);
	}
	snprintf(name, sizeof(name), "%s.0/ability", h->name);
	link_ability = proc_symlink("ability", h->proc_dir, name);
	snprintf(name, sizeof(name), "%s.0/limit", h->name);
	link_limit = proc_symlink("limit", h->proc_dir, name);
	return 0;
}

void vcap_proc_dev_remove(struct vcap_host *h)
{
	proc_remove(link_ability);
	proc_remove(link_limit);
	link_ability = link_limit = NULL;
	if (h->dev) {
		proc_remove(h->dev->proc_dir);
		h->dev->proc_dir = NULL;
	}
}
