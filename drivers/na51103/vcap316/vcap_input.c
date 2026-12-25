// SPDX-License-Identifier: GPL-2.0
/*
 * open_vcap316_common: the input-device registry (vcap_input_*): what an
 * AD-chip driver, or VCAP_IOC_VI_REGISTER for the App, says about each VI
 * and its channels, and /proc/vcap316/input_module. The capture side
 * reads a channel's fields when it starts the channel.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include "vcap_int.h"

static struct vcap_input_dev_t *slots[VCAP_INPUT_DEV_MAX];
static DEFINE_SPINLOCK(slot_lock);
static DEFINE_MUTEX(slot_mutex);
static struct proc_dir_entry *input_root;
static struct proc_dir_entry *dev_dirs[VCAP_INPUT_DEV_MAX];
static int show_hidden;

u32 vcap_input_get_version(void)
{
	return VCAP_INPUT_VERSION;
}
EXPORT_SYMBOL(vcap_input_get_version);

struct vcap_input_dev_t *vcap_input_get(int idx)
{
	return idx >= 0 && idx < VCAP_INPUT_DEV_MAX ? READ_ONCE(slots[idx]) : NULL;
}

int vcap_input_get_ch(int idx, int ch, struct vcap_input_ch_t *out)
{
	unsigned long flags;
	int r = -1;

	if (ch < 0 || ch >= VCAP_INPUT_CH_MAX)
		return -1;
	spin_lock_irqsave(&slot_lock, flags);
	if (idx >= 0 && idx < VCAP_INPUT_DEV_MAX && slots[idx]) {
		*out = slots[idx]->ch[ch];
		r = 0;
	}
	spin_unlock_irqrestore(&slot_lock, flags);
	return r;
}

void vcap_input_module_get(int idx)
{
	struct vcap_input_dev_t *d = vcap_input_get(idx);

	if (d && !d->used) {
		d->used = 1;
		if (d->module_get)
			d->module_get();
	}
}

void vcap_input_module_put(int idx)
{
	struct vcap_input_dev_t *d = vcap_input_get(idx);

	if (d && d->used) {
		d->used = 0;
		if (d->module_put)
			d->module_put();
	}
}

static int param_check(struct vcap_input_dev_t *d)
{
	if (d->vi_idx < 0 || d->vi_idx >= VCAP_INPUT_DEV_MAX || d->vi_idx % 4 >= VCAP_VI_MAX)
		return -1;
	if (d->vi_src < 0 || d->vi_src >= VCAP_IOC_VI_SRC_MAX)
		return -1;
	if (d->vi_fmt < 0 || d->vi_fmt >= VCAP_IOC_VI_FMT_MAX)
		return -1;
	if (d->tdm < 0 || d->tdm >= VCAP_IOC_VI_TDM_MAX)
		return -1;
	if (d->latch_edge < 0 || d->latch_edge > 1)
		return -1;
	return 0;
}

int vcap_input_device_register(struct vcap_input_dev_t *d)
{
	unsigned long flags;
	int r = -1;

	if (!d || param_check(d)) {
		vcap_err("input: invalid device parameter\n");
		return -1;
	}
	mutex_lock(&slot_mutex);
	spin_lock_irqsave(&slot_lock, flags);
	if (slots[d->vi_idx]) {
		vcap_err("vi source have registered to other device (slot %d)\n", d->vi_idx);
	} else {
		d->attached = -1;
		d->used = 0;
		slots[d->vi_idx] = d;
		r = 0;
	}
	spin_unlock_irqrestore(&slot_lock, flags);
	mutex_unlock(&slot_mutex);
	/* the VI's clock settings reach the hardware if the device is built */
	if (!r)
		vcap_input_apply_clk(d->vi_idx);
	return r;
}
EXPORT_SYMBOL(vcap_input_device_register);

void vcap_input_device_deregister(struct vcap_input_dev_t *d)
{
	unsigned long flags;

	if (!d || d->vi_idx < 0 || d->vi_idx >= VCAP_INPUT_DEV_MAX)
		return;
	mutex_lock(&slot_mutex);
	spin_lock_irqsave(&slot_lock, flags);
	if (slots[d->vi_idx] == d)
		slots[d->vi_idx] = NULL;
	spin_unlock_irqrestore(&slot_lock, flags);
	mutex_unlock(&slot_mutex);
}
EXPORT_SYMBOL(vcap_input_device_deregister);

/* type: VCAP_INPUT_NOTIFY_* -> the entity's notification for every path with an fd */
int vcap_input_device_notify(int id, int ch, int type)
{
	static const int map[] = { VG_SIGNAL_LOSS, VG_SIGNAL_PRESENT, VG_FRAMERATE_CHANGE,
				   VG_HW_CONFIG_CHANGE };
	struct vcap_input_dev_t *d = vcap_input_get(id);
	struct vcap_host *h = vcap_hosts[0];

	if (!d || d->is_dup)
		return 0;
	if (type < 0 || type > VCAP_INPUT_NOTIFY_NORM_CHANGE || ch < 0 || ch >= VCAP_INPUT_CH_MAX)
		return -1;
	if (h)
		vcap_vg_notify(h, (id % 4) * 4 + ch, -1, map[type]);
	return 0;
}
EXPORT_SYMBOL(vcap_input_device_notify);

/* the VI's clock and swap settings, now, if the device exists */
void vcap_input_apply_clk(int idx)
{
	struct vcap_host *h = vcap_hosts[0];
	unsigned long flags;

	if (!h || idx >= VCAP_VI_MAX)
		return;
	spin_lock_irqsave(&h->lock, flags);
	if (h->dev)
		vcap_dev_vi_clk_apply(h->dev, idx, 0);
	spin_unlock_irqrestore(&h->lock, flags);
}

static int set_vport(int id, int vport, int *field, int v, int max)
{
	struct vcap_input_dev_t *d = vcap_input_get(id);

	if (!d || vport < 0 || vport > 1 || v < 0 || v > max)
		return -1;
	field[vport] = v;
	vcap_input_apply_clk(id);
	return 0;
}

int vcap_input_device_set_data_swap(int id, int vport, int swap)
{
	struct vcap_input_dev_t *d = vcap_input_get(id);

	return d ? set_vport(id, vport, d->data_swap, swap, 1) : -1;
}
EXPORT_SYMBOL(vcap_input_device_set_data_swap);

int vcap_input_device_set_clk_inv(int id, int vport, int inv)
{
	struct vcap_input_dev_t *d = vcap_input_get(id);

	return d ? set_vport(id, vport, d->clk_inv, inv, 1) : -1;
}
EXPORT_SYMBOL(vcap_input_device_set_clk_inv);

int vcap_input_device_set_clk_delay(int id, int vport, int dly)
{
	struct vcap_input_dev_t *d = vcap_input_get(id);

	/* only the XCAP clock delay (vport 0, 0..15) reaches the hardware */
	return d ? set_vport(id, vport, d->clk_dly, dly, vport ? 0x1f : 15) : -1;
}
EXPORT_SYMBOL(vcap_input_device_set_clk_delay);

int vcap_input_device_set_clk_divider(int id, int vport, int div)
{
	struct vcap_input_dev_t *d = vcap_input_get(id);

	/* no divider register on this chip: stored only */
	return d ? set_vport(id, vport, d->clk_div, div, 0xff) : -1;
}
EXPORT_SYMBOL(vcap_input_device_set_clk_divider);

#if VCAP_IOC_HAS_CSI
int vcap_input_device_set_csi_ch_src(int id, int ch, int src)
{
	struct vcap_input_dev_t *d = vcap_input_get(id);

	if (!d || ch < 0 || ch >= VCAP_INPUT_CH_MAX || src < 0 || src > 3)
		return -1;
	d->ch[ch].csi_ch_src = src;	/* no CSI input on NT98331 */
	return 0;
}
EXPORT_SYMBOL(vcap_input_device_set_csi_ch_src);
#endif

/* ---- /proc ---- */

struct proc_dir_entry *vcap_input_proc_create_entry(const char *name, umode_t mode,
						    struct proc_dir_entry *parent,
						    const struct proc_ops *fops, void *data)
{
	if (!parent)
		parent = input_root;
	if (mode & S_IFDIR)
		return proc_mkdir(name, parent);
	return proc_create_data(name, mode, parent, fops, data);
}
EXPORT_SYMBOL(vcap_input_proc_create_entry);

void vcap_input_proc_remove_entry(struct proc_dir_entry *e)
{
	proc_remove(e);
}
EXPORT_SYMBOL(vcap_input_proc_remove_entry);

static const char *const tdm_name[] = {
	"1CH_BYPASS", "4CH_MUX", "2CH_DUALEDGE", "2CH_MUX", "2CH_2P_BYPASS", "4CH_2P_MUX",
	"3CH_2P_MIX1", "3CH_2P_MIX2", "1CH_2P_DUP",
};
static const char *const fmt_name[] = {
	"BT656", "BT1120", "BT656DH", "BT656DE", "FMT4", "CSI_16BIT", "FMT6", "BT1120DE",
};

static int vi_param_show(struct seq_file *m, void *v)
{
	struct vcap_input_dev_t *d = m->private;

	seq_puts(m, "[VI Parameter]\n");
	seq_printf(m, "[--] VI_IDX       : %d\n", d->vi_idx);
	if (d->vi_src >= VCAP_IOC_VI_SRC_CSI0)
		seq_printf(m, "[--] VI_SRC       : CSI%d\n", d->vi_src - VCAP_IOC_VI_SRC_CSI0);
	else if (d->vi_src >= VCAP_IOC_VI_SRC_XCAP0_1)
		seq_printf(m, "[--] VI_SRC       : XCAP%d_%d\n", (d->vi_src - 8) * 2,
			   (d->vi_src - 8) * 2 + 1);
	else
		seq_printf(m, "[--] VI_SRC       : XCAP%d\n", d->vi_src);
	seq_printf(m, "[--] VI_FMT       : %s\n", d->vi_fmt == 1 ? "BT1120" : d->vi_fmt == 2 ? "CSI" : "BT656");
	seq_printf(m, "[--] TDM          : %s\n", tdm_name[d->tdm % VCAP_IOC_VI_TDM_MAX]);
	seq_printf(m, "[--] ID_Extract   : %d\n", d->id_extract);
	seq_printf(m, "[--] Latch_Edge   : %s\n", d->latch_edge ? "Dual" : "Single");
	seq_printf(m, "[--] Clock_Pin    : P0:%d P1:%d\n", d->clk_pin[0], d->clk_pin[1]);
	seq_printf(m, "[01] Clock_Invert : P0:%s P1:%s\n", d->clk_inv[0] ? "Yes" : "No",
		   d->clk_inv[1] ? "Yes" : "No");
	seq_printf(m, "[02] Clock_Delay  : P0:%d P1:%d\n", d->clk_dly[0], d->clk_dly[1]);
	seq_printf(m, "[03] Clock_Div    : P0:%s P1:%s\n", d->clk_div[0] ? "Yes" : "No",
		   d->clk_div[1] ? "Yes" : "No");
	seq_printf(m, "[04] Data_Swap    : P0:%s P1:%s\n", d->data_swap[0] ? "BIT" : "None",
		   d->data_swap[1] ? "BIT" : "None");
	seq_puts(m, "\necho [id] [p0] [p1] > param  (-1: unchanged)\n");
	return 0;
}

/* "id p0 p1": 1 clock invert, 2 clock delay, 3 clock divider, 4 data swap */
static ssize_t vi_param_write(struct file *file, const char __user *buf, size_t count,
			      loff_t *ppos)
{
	struct vcap_input_dev_t *d = ((struct seq_file *)file->private_data)->private;
	int id = -1, v[2] = { -1, -1 }, port;
	char s[64];

	if (count >= sizeof(s))
		return -EFAULT;
	if (copy_from_user(s, buf, count))
		return -EFAULT;
	s[count] = 0;
	if (sscanf(s, "%d %d %d", &id, &v[0], &v[1]) < 2)
		return count;
	for (port = 0; port < 2; port++) {
		if (v[port] < 0)
			continue;
		switch (id) {
		case 1: vcap_input_device_set_clk_inv(d->vi_idx, port, v[port]); break;
		case 2: vcap_input_device_set_clk_delay(d->vi_idx, port, v[port]); break;
		case 3: vcap_input_device_set_clk_divider(d->vi_idx, port, v[port]); break;
		case 4: vcap_input_device_set_data_swap(d->vi_idx, port, v[port]); break;
		}
	}
	return count;
}

static int ch_param_show(struct seq_file *m, void *v)
{
	struct vcap_input_dev_t *d = m->private;
	int c;

#define ROW(name, fmt, ...) do { \
	seq_printf(m, "%-18s", name); \
	for (c = 0; c < VCAP_INPUT_CH_MAX; c++) \
		seq_printf(m, " " fmt, __VA_ARGS__); \
	seq_putc(m, '\n'); \
} while (0)
	seq_printf(m, "%-18s", "[CH Parameter]");
	for (c = 0; c < VCAP_INPUT_CH_MAX; c++)
		seq_printf(m, " %-11s", c == 0 ? "CH#0" : c == 1 ? "CH#1" : c == 2 ? "CH#2" : "CH#3");
	seq_putc(m, '\n');
	ROW("[--] Active", "%-11d", d->ch[c].active);
	ROW("[01] Format", "%-11s", fmt_name[d->ch[c].format & 7]);
	ROW("[02] Resolution", "%4dx%-6d", d->ch[c].width, d->ch[c].height);
	ROW("[03] Prog", "%-11d", d->ch[c].prog);
	ROW("[04] FPS", "%-11d", d->ch[c].fps);
	ROW("[05] TimeOut(ms)", "%-11d", d->ch[c].timeout_ms);
	ROW("[06] YC_Swap", "%-11d", d->ch[c].yc_swap);
	ROW("[07] Field_Order", "%-11d", d->ch[c].field_order);
	ROW("[08] Data_Range", "%-11d", d->ch[c].data_range);
	ROW("[09] DownSample", "%-11d", d->ch[c].ds2);
	ROW("[10] H_Scaling", "%-11d", d->ch[c].h_scaling);
	ROW("[11] VLOS", "%-11d", d->ch[c].vlos);
	ROW("[12] VCH_ID", "%-11d", d->ch[c].vch_id);
	ROW("[13] DATA_SRC", "%-11d", d->ch[c].data_src);
	ROW("[14] CSI_VC", "%-11d", d->ch[c].csi_ch_src);
#undef ROW
	seq_puts(m, "\necho [ch] [param] [v0] [v1] [v2] [v3] > param  (ch >= 4: all)\n");
	return 0;
}

static ssize_t ch_param_write(struct file *file, const char __user *buf, size_t count,
			      loff_t *ppos)
{
	struct vcap_input_dev_t *d = ((struct seq_file *)file->private_data)->private;
	int ch = -1, id = -1, v[4] = { -1, -1, -1, -1 }, c, n;
	char s[64];

	if (count >= sizeof(s))
		return -EFAULT;
	if (copy_from_user(s, buf, count))
		return -EFAULT;
	s[count] = 0;
	n = sscanf(s, "%d %d %d %d %d %d", &ch, &id, &v[0], &v[1], &v[2], &v[3]);
	if (n < 3 || ch < 0)
		return count;
	for (c = 0; c < VCAP_INPUT_CH_MAX; c++) {
		struct vcap_input_ch_t *x = &d->ch[c];
		int notify = -1;

		if ((ch < VCAP_INPUT_CH_MAX && c != ch) || !x->active)
			continue;
		switch (id) {
		case 1: if (v[0] >= 0 && v[0] <= 7) { x->format = v[0]; notify = 3; } break;
		case 2:
			if (v[0] > 0 && v[1] > 0) {
				x->width = v[0];
				x->height = v[1];
				x->org_width = v[2] > 0 ? v[2] : v[0];
				x->org_height = v[3] > 0 ? v[3] : v[1];
				notify = 3;
			}
			break;
		case 3: if (v[0] == 0 || v[0] == 1) { x->prog = v[0]; notify = 3; } break;
		case 4: if (v[0] > 0) { x->fps = v[0]; notify = 2; } break;
		case 5: if (v[0] > 0) x->timeout_ms = v[0]; break;
		case 6: if (v[0] >= 0 && v[0] <= 3) x->yc_swap = v[0]; break;
		case 7: if (v[0] >= 0 && v[0] <= 2) { x->field_order = v[0]; notify = 3; } break;
		case 9: if (v[0] == 0 || v[0] == 1) { x->ds2 = v[0]; notify = 3; } break;
		case 10: if (v[0] >= 0 && v[0] <= 3) { x->h_scaling = v[0]; notify = 3; } break;
		case 11: if (v[0] == 0 || v[0] == 1) { x->vlos = v[0]; notify = !v[0]; } break;
		case 12: x->vch_id = v[0]; break;
		case 13: if (v[0] == 0 || v[0] == 1) { x->data_src = v[0]; notify = 3; } break;
		case 14: if (v[0] >= 0 && v[0] <= 3) x->csi_ch_src = v[0]; break;
		}
		if (notify >= 0)
			vcap_input_device_notify(d->vi_idx, c, notify);
	}
	return count;
}

#define SEQ_OPS(name, wr) \
static int name##_open(struct inode *inode, struct file *file) \
{ \
	return single_open(file, name##_show, PDE_DATA(inode)); \
} \
static const struct proc_ops name##_ops = { \
	.proc_open = name##_open, .proc_read = seq_read, .proc_write = wr, \
	.proc_lseek = seq_lseek, .proc_release = single_release, \
}

SEQ_OPS(vi_param, vi_param_write);
SEQ_OPS(ch_param, ch_param_write);

int vcap_input_device_proc_init(struct vcap_input_dev_t *d)
{
	struct proc_dir_entry *dir, *sub;

	if (!d || d->vi_idx < 0 || d->vi_idx >= VCAP_INPUT_DEV_MAX || d->is_dup)
		return -1;
	dir = proc_mkdir(d->name, input_root);
	if (!dir)
		return -1;
	sub = proc_mkdir("vi", dir);
	if (sub)
		proc_create_data("param", 0644, sub, &vi_param_ops, d);
	sub = proc_mkdir("ch", dir);
	if (sub)
		proc_create_data("param", 0644, sub, &ch_param_ops, d);
	dev_dirs[d->vi_idx] = dir;
	return 0;
}
EXPORT_SYMBOL(vcap_input_device_proc_init);

void vcap_input_device_proc_remove(struct vcap_input_dev_t *d)
{
	if (!d || d->vi_idx < 0 || d->vi_idx >= VCAP_INPUT_DEV_MAX)
		return;
	proc_remove(dev_dirs[d->vi_idx]);
	dev_dirs[d->vi_idx] = NULL;
}
EXPORT_SYMBOL(vcap_input_device_proc_remove);

static int version_show(struct seq_file *m, void *v)
{
	seq_puts(m, "Version: " VCAP_KDRV_VERSION_STR "\n");
	return 0;
}

static int table_show(struct seq_file *m, void *v)
{
	int i, c;

	seq_puts(m, "VI#  Name          TDM           XCAP#  CH#  VCH#  Format     Resolution  P/I  FPS\n");
	mutex_lock(&slot_mutex);
	for (i = 0; i < VCAP_INPUT_DEV_MAX; i++) {
		struct vcap_input_dev_t *d = slots[i];
		bool first = true;

		if (!d || (d->is_dup && !show_hidden))
			continue;
		for (c = 0; c < VCAP_INPUT_CH_MAX; c++) {
			struct vcap_input_ch_t *x = &d->ch[c];

			if (!x->active)
				continue;
			if (first)
				seq_printf(m, "%-4d %-13s %-13s %-6d", i, d->name,
					   tdm_name[d->tdm % VCAP_IOC_VI_TDM_MAX], d->vi_src);
			else
				seq_printf(m, "%-4s %-13s %-13s %-6s", "-", "-", "-", "-");
			seq_printf(m, " %-4d %-5d %-10s %4dx%-6d %-4s %d\n", c, x->vch_id,
				   fmt_name[x->format & 7], x->width, x->height, x->prog ? "P" : "I",
				   x->fps);
			first = false;
		}
	}
	mutex_unlock(&slot_mutex);
	return 0;
}

static ssize_t table_write(struct file *file, const char __user *buf, size_t count, loff_t *ppos)
{
	char s[8];
	int v;

	if (count >= sizeof(s))
		return -EFAULT;
	if (copy_from_user(s, buf, count))
		return -EFAULT;
	s[count] = 0;
	if (kstrtoint(strim(s), 0, &v) == 0 && v < 2)
		show_hidden = v;
	return count;
}

SEQ_OPS(version, NULL);
SEQ_OPS(table, table_write);

int vcap_input_init(void)
{
	input_root = proc_mkdir("input_module", vcap_proc_root);
	if (!input_root)
		return -ENOMEM;
	proc_create_data("version", 0444, input_root, &version_ops, NULL);
	proc_create_data("table", 0644, input_root, &table_ops, NULL);
	return 0;
}

void vcap_input_exit(void)
{
	proc_remove(input_root);
	input_root = NULL;
}
