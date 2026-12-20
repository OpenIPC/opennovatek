// SPDX-License-Identifier: GPL-2.0
/*
 * open_gs: the HDAL graph service (vendor kflow_common/gs/gs.ko v3.69) for
 * Linux 5.10. This file has the kernel side: the locks and timers the core
 * (gs_graph.c, gs_sched.c, gs_show.c) uses, the buffer operations handed
 * to em, /dev/gs, /proc/videograph/{graph,statistic,left_frames,
 * dump_buffers} and /proc/videograph/gs/, module parameters and the module.
 */
#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/slab.h>
#include <linux/vmalloc.h>
#include <linux/spinlock.h>
#include <linux/mutex.h>
#include <linux/jiffies.h>
#include <linux/ktime.h>
#include <linux/delay.h>
#include <linux/workqueue.h>
#include <linux/miscdevice.h>
#include <linux/fs.h>
#include <linux/uaccess.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <comm/log.h>
#include "gs_core.h"
#include <nvt_abi.h>
#include <nvt_compat.h>

/* /dev/gs: vendor gs.ko v3.69 (AArch32) / v3.84 (AArch64) */
NVT_ABI_SIZE(gs_left_frames_t, 24, 24);
NVT_ABI_SIZE(gs_preset_frame_t, 40, 48);
NVT_ABI_OFFSET(gs_preset_frame_t, format, 36, 44);
NVT_ABI_SIZE(gs_status_t, 24, 24);
NVT_ABI_VALUE(GS_IOC_GET_LEFT_FRAMES, 0xC0184701, 0xC0184701);
NVT_ABI_VALUE(GS_IOC_USR_INIT_FRAME, 0xC0284704, 0xC0304704);
NVT_ABI_VALUE(GS_IOC_GET_STATUS_LIST, 0xC0084706, 0xC0104706);

#define GS_VERSION	"v3.69-open"
#define GS_PROC_BUF	(32 * 1024)

/* ---- module parameters (the vendor's; see README) ---- */

static int preset_frame_delay;
module_param(preset_frame_delay, int, 0644);
MODULE_PARM_DESC(preset_frame_delay, "preset frame delay");
static int preset_frame_height;
module_param(preset_frame_height, int, 0644);
MODULE_PARM_DESC(preset_frame_height, "preset frame height");
static int preset_frame_width;
module_param(preset_frame_width, int, 0644);
MODULE_PARM_DESC(preset_frame_width, "preset frame width");
static int sch_head_latency;
module_param(sch_head_latency, int, 0644);
MODULE_PARM_DESC(sch_head_latency, "head latency");
static int max_pools = 64;
module_param(max_pools, int, 0444);
MODULE_PARM_DESC(max_pools, "max pools");
static int max_channels = 16;
module_param(max_channels, int, 0444);
MODULE_PARM_DESC(max_channels, "max channels");
static int dbg_category;
module_param(dbg_category, int, 0644);
MODULE_PARM_DESC(dbg_category, "dbg_category");
static int dbg_level;
module_param(dbg_level, int, 0644);
MODULE_PARM_DESC(dbg_level, "dbg_level");
static int def_enc_stream_cnt;
module_param(def_enc_stream_cnt, int, 0444);
MODULE_PARM_DESC(def_enc_stream_cnt, "total encode stream count");
static int def_disp_all_cnt;
module_param(def_disp_all_cnt, int, 0444);
MODULE_PARM_DESC(def_disp_all_cnt, "lv+pb count");
static int def_applylist_cnt;
module_param(def_applylist_cnt, int, 0444);
MODULE_PARM_DESC(def_applylist_cnt, "Applylist count");
static int def_refclk_cnt;
module_param(def_refclk_cnt, int, 0444);
MODULE_PARM_DESC(def_refclk_cnt, "Refclk count");
static int def_pool_cnt;
module_param(def_pool_cnt, int, 0444);
MODULE_PARM_DESC(def_pool_cnt, "Pool count");

/*
 * keep-frame (gs_sched.c): a display's frame starts as a copy of the last
 * one, and only the windows with a new picture are scaled into it. The
 * copy is the HWCOPY engine's (open_kdrv_hwcopy, looked up at load: without
 * it, or with keep_frame 0, every window is drawn on every tick as by the
 * vendor). Both can be changed at any time.
 */
#ifndef GS_KEEP_FRAME_DEFAULT
#define GS_KEEP_FRAME_DEFAULT 1
#endif
static int keep_frame = GS_KEEP_FRAME_DEFAULT;
module_param(keep_frame, int, 0644);
MODULE_PARM_DESC(keep_frame, "1: display frames start as a copy of the last one, unchanged windows are not scaled again");
static int keep_refresh_ms = 1000;
module_param(keep_refresh_ms, int, 0644);
MODULE_PARM_DESC(keep_refresh_ms, "keep_frame: a window is drawn again after this many ms without a new picture (0 never)");

#ifndef GS_NO_HWCOPY
#include <comm/hwcopy.h>
#include <kwrap/error_no.h>

static INT32 (*hwcp_trigger)(UINT32 id, struct hwcopy_request *req, KDRV_CALLBACK_FUNC *cb);
static INT32 (*hwcp_close)(UINT32 id);

/*
 * One copy: its blocks one after the other, each queued when the one
 * before is done (a frame of many windows has more blocks than the
 * engine's queue of 16, which open_nvt_dmasys shares).
 */
struct gs_hwcp {
	struct gs_copy *c;
	int next, failed;
	KDRV_CALLBACK_FUNC cb;
	struct hwcopy_request req;	/* the callback hands it back */
	struct hwcopy_mem src, dst;
	struct hwcopy_data data;
};

static int hwcp_queue(struct gs_hwcp *h)
{
	const typeof(h->c->seg[0]) *g = &h->c->seg[h->next++];

	memset(&h->src, 0, sizeof(h->src));
	memset(&h->dst, 0, sizeof(h->dst));
	memset(&h->data, 0, sizeof(h->data));
	h->dst.type = HWCOPY_MEM_DST;
	h->dst.addr = g->dst_pa;
	h->src.type = HWCOPY_MEM_SRC;
	h->src.addr = g->src_pa;
	h->src.next = &h->dst;
	if (g->height) {
		h->req.cmd = HWCOPY_BLOCK_COPY;
		h->src.width = h->dst.width = g->width;
		h->src.height = h->dst.height = g->height;
		h->src.lineoffset = h->dst.lineoffset = g->lineoffset;
	} else {
		h->req.cmd = HWCOPY_LINEAR_COPY;
		h->data.length = g->width;
	}
	h->req.mem = &h->src;
	h->req.data = &h->data;
	return hwcp_trigger(0, &h->req, &h->cb) == E_OK ? 0 : -1;
}

static void hwcp_finish(struct gs_hwcp *h)
{
	struct gs_copy *c = h->c;
	int ok = !h->failed;

	kfree(h);
	gs_copy_done(c, ok);
	gsp_module_hold(0);
}

/* the engine's IRQ thread: the next block, or the copy is done */
static INT32 hwcp_done(VOID *info, VOID *user)
{
	struct hwcopy_cb_info *i = info;
	struct gs_hwcp *h = container_of(i->request, struct gs_hwcp, req);

	if (i->status != E_OK)
		h->failed = 1;
	while (!h->failed && h->next < h->c->n) {
		if (!hwcp_queue(h))
			return 0;
		h->failed = 1;
	}
	hwcp_finish(h);
	return 0;
}

int gsp_frame_copy(struct gs_copy *c)
{
	struct gs_hwcp *h;

	if (!hwcp_trigger || c->n < 1 || c->n > GS_COPY_SEGS)
		return -1;
	h = kzalloc(sizeof(*h), GFP_ATOMIC);
	if (!h)
		return -1;
	h->c = c;
	h->cb.callback = hwcp_done;
	gsp_module_hold(1);		/* hwcp_done is called back into this module */
	if (hwcp_queue(h)) {
		kfree(h);
		gsp_module_hold(0);
		return -1;
	}
	return 0;
}

static void gs_copy_attach(void)
{
	INT32 (*op)(UINT32 id) = symbol_get(kdrv_hwcopy_open);

	hwcp_close = symbol_get(kdrv_hwcopy_close);
	hwcp_trigger = symbol_get(kdrv_hwcopy_trigger);
	if (op && hwcp_close && hwcp_trigger && !op(0)) {
		symbol_put(kdrv_hwcopy_open);
		return;
	}
	if (op)
		symbol_put(kdrv_hwcopy_open);
	if (hwcp_close)
		symbol_put(kdrv_hwcopy_close);
	if (hwcp_trigger)
		symbol_put(kdrv_hwcopy_trigger);
	hwcp_close = NULL;
	hwcp_trigger = NULL;
	pr_info("gs: no HWCOPY engine (open_kdrv_hwcopy): keep_frame off\n");
}

static void gs_copy_detach(void)
{
	if (!hwcp_trigger)
		return;
	hwcp_close(0);
	symbol_put(kdrv_hwcopy_close);
	symbol_put(kdrv_hwcopy_trigger);
	hwcp_trigger = NULL;
	hwcp_close = NULL;
}

static int gs_copy_ready(void)
{
	return READ_ONCE(hwcp_trigger) != NULL;
}
#elif defined(GS_COPY_BACKEND)
/* the chip's own engine (NA51068: the GM2D) */
#include GS_COPY_BACKEND
#else
/* no engine here yet: frames are drawn whole (see README) */
int gsp_frame_copy(struct gs_copy *c)
{
	return -1;
}

static void gs_copy_attach(void)
{
}

static void gs_copy_detach(void)
{
}

static int gs_copy_ready(void)
{
	return 0;
}
#endif

int gsp_keep_frame(void)
{
	return READ_ONCE(keep_frame) > 0 && gs_copy_ready();
}

unsigned int gsp_keep_refresh_ms(void)
{
	int ms = READ_ONCE(keep_refresh_ms);

	return ms > 0 ? (unsigned int)ms : 0;
}

/* ---- kernel services for the core ---- */

static DEFINE_SPINLOCK(gs_spin);
static DEFINE_MUTEX(gs_mutex);
static struct work_struct notify_work;
static struct delayed_work service_work;
static int gs_running;

void gsp_lock(unsigned long *flags)
{
	spin_lock_irqsave(&gs_spin, *flags);
}

void gsp_unlock(unsigned long flags)
{
	spin_unlock_irqrestore(&gs_spin, flags);
}

void gsp_api_lock(void)
{
	mutex_lock(&gs_mutex);
}

void gsp_api_unlock(void)
{
	mutex_unlock(&gs_mutex);
}

unsigned int gsp_jiffies(void)
{
	return jiffies_to_msecs(jiffies);
}

unsigned long long gsp_now_ms(void)
{
	return div_u64(ktime_get_ns(), NSEC_PER_MSEC);
}

void gsp_wake_notify(void)
{
	if (gs_running)
		schedule_work(&notify_work);
}

/*
 * Every job handed to em holds a reference, dropped when em calls back:
 * rmmod refuses (EBUSY) while jobs are at entities, whose callbacks would
 * run in freed code on freed jobs.
 */
void gsp_module_hold(int get)
{
	if (get)
		__module_get(THIS_MODULE);
	else
		module_put(THIS_MODULE);
}

/*
 * gs_service() in ms, or sooner when it is already due sooner: a pending
 * run is moved earlier, never later.
 */
static DEFINE_SPINLOCK(svc_spin);
static unsigned long svc_due;

void gsp_service_later(unsigned int ms)
{
	unsigned long due, now, flags;

	if (!gs_running)
		return;
	now = jiffies;
	due = now + msecs_to_jiffies(ms);
	spin_lock_irqsave(&svc_spin, flags);
	if (!delayed_work_pending(&service_work) || time_before(due, svc_due)) {
		svc_due = due;
		mod_delayed_work(system_wq, &service_work, due - now);
	}
	spin_unlock_irqrestore(&svc_spin, flags);
}

void gsp_log(int level, const char *fmt, ...)
{
	struct va_format vaf;
	va_list ap;

	if (level > dbg_level)
		return;
	va_start(ap, fmt);
	vaf.fmt = fmt;
	vaf.va = &ap;
	if (level == 0)
		pr_err("gs: %pV", &vaf);
	printm("GS", "%pV", &vaf);
	va_end(ap);
}

static struct work_struct kick_work;

static void kick_fn(struct work_struct *w)
{
	gs_kick_dirty();
}

void gsp_kick_soon(void)
{
	if (gs_running)
		schedule_work(&kick_work);
}

static void notify_fn(struct work_struct *w)
{
	gs_deliver_notifications();
}

static void service_fn(struct work_struct *w)
{
	gs_service();
	gs_deliver_notifications();
}

/* gs_out into a GS_PROC_BUF buffer (o->priv), truncating */
static void gs_buf_put(struct gs_out *o, const char *s)
{
	char *buf = o->priv;
	size_t have = strnlen(buf, GS_PROC_BUF);

	strlcpy(buf + have, s, GS_PROC_BUF - have);
}

/* the graphs and the scheduler state to the kernel log */
void gs_print_all_structure_values(void)
{
	unsigned long flags;
	struct gs_out o;
	char *buf, *p, *nl;

	buf = vzalloc(GS_PROC_BUF);
	if (!buf)
		return;
	o.put = gs_buf_put;
	o.priv = buf;
	gsp_lock(&flags);
	gs_show_graph(&o, MODE_PERF);
	gs_show_sch(&o);
	gsp_unlock(flags);
	for (p = buf; *p; p = nl + 1) {
		nl = strchr(p, '\n');
		if (nl)
			*nl = 0;
		pr_info("gs: %s\n", p);
		if (!nl)
			break;
	}
	vfree(buf);
}
EXPORT_SYMBOL(gs_print_all_structure_values);

/* ---- /proc ---- */

static int graph_mode = MODE_GRAPH;
static char left_name[GS_NAME_LEN];
static struct proc_dir_entry *gs_dir, *p_dump, *p_graph, *p_stat, *p_left;
static const char *const cat_names[] = {
	"interface", "buffer", "tick", "ratio", "flow", "group", "apply", "multipath",
};

static int show_into(struct seq_file *m, void (*fn)(struct gs_out *o, void *arg), void *arg)
{
	struct gs_out o;
	unsigned long flags;
	char *buf = vmalloc(GS_PROC_BUF);

	if (!buf)
		return -ENOMEM;
	buf[0] = 0;
	o.put = gs_buf_put;
	o.priv = buf;
	gsp_lock(&flags);
	fn(&o, arg);
	gsp_unlock(flags);
	seq_puts(m, buf);
	vfree(buf);
	return 0;
}

static void graph_fn(struct gs_out *o, void *arg)
{
	gs_show_graph(o, *(int *)arg);
}

static void sch_fn(struct gs_out *o, void *arg)
{
	gs_show_sch(o);
}

static void left_fn(struct gs_out *o, void *arg)
{
	gs_show_left_frames(o, arg);
}

static int graph_show(struct seq_file *m, void *v)
{
	int mode = graph_mode;

	show_into(m, graph_fn, &mode);
	seq_puts(m, "Usage:echo [mode] > /proc/videograph/graph, mode=ratio/group/pool/info\n");
	return 0;
}

static int perf_show(struct seq_file *m, void *v)
{
	int mode = MODE_PERF;

	return show_into(m, graph_fn, &mode);
}

static int stat_show(struct seq_file *m, void *v)
{
	int mode = MODE_STAT;

	return show_into(m, graph_fn, &mode);
}

static int sch_show(struct seq_file *m, void *v)
{
	return show_into(m, sch_fn, NULL);
}

static int left_show(struct seq_file *m, void *v)
{
	show_into(m, left_fn, left_name);
	seq_puts(m, "Usage: #echo [entity_name] > left_frames\n");
	return 0;
}

static int dbglevel_show(struct seq_file *m, void *v)
{
	seq_printf(m, "GS debug level: %d, echo [0-2] > dbglevel to set.\n", dbg_level);
	return 0;
}

static int log_show(struct seq_file *m, void *v)
{
	unsigned int i;

	seq_printf(m, "GS(%s) log level(%d) category(%#x)\n", GS_VERSION, dbg_level, dbg_category);
	seq_puts(m, "Category   On/Off\n");
	for (i = 0; i < ARRAY_SIZE(cat_names); i++)
		seq_printf(m, "%-10s %s\n", cat_names[i],
			   (dbg_category & (1 << (11 + i))) ? "1(on)" : "0(off)");
	seq_printf(m, "apply_timeout %d ms\n", gs.apply_timeout_ms);
	seq_puts(m, "Usage: echo [item] [1:on / 0:off] > log; echo apply_timeout [ms] > log\n");
	return 0;
}

static int config_show(struct seq_file *m, void *v)
{
	seq_printf(m, " * (d) Group job timer delay   : %d\n", gs.group_timer_delay);
	seq_printf(m, " * (b) Wait buffer timeout     : %d\n", gs.waitbuf_timeout);
	seq_printf(m, " * (g) timesync adjustment     : %d\n", gs.timesync_adjust);
	seq_puts(m, "Use 'echo [d/g/b] value > config' to change value\n");
	return 0;
}

static int init_frame_show(struct seq_file *m, void *v)
{
	gs_preset_frame_t f;
	unsigned long flags;

	gsp_lock(&flags);
	f = gs.preset;
	gsp_unlock(flags);
	if (!f.is_ready) {
		seq_puts(m, "PresetFrame: None\n");
		return 0;
	}
	seq_printf(m, "PresetFrame: pa %#x va %#lx size %#x ddr %u dim %ux%u bg %ux%u fmt %#x\n",
		   f.addr_pa, f.addr_va, f.size, f.ddr_id, f.dim.width, f.dim.height,
		   f.bg_dim.width, f.bg_dim.height, f.format);
	seq_printf(m, "params: delay %d size %dx%d\n", preset_frame_delay, preset_frame_width,
		   preset_frame_height);
	return 0;
}

static int dump_show(struct seq_file *m, void *v)
{
	seq_puts(m, "cmd: echo [entity name] in/out/bidir [path] > /proc/videograph/dump_buffers\n");
	seq_puts(m, "(buffer dumps to files are not implemented by open_gs)\n");
	return 0;
}

static int read_cmd(const char __user *ubuf, size_t len, char *cmd, size_t size)
{
	size_t n = min(len, size - 1);

	if (copy_from_user(cmd, ubuf, n))
		return -EFAULT;
	cmd[n] = 0;
	strim(cmd);
	return 0;
}

static ssize_t graph_write(struct file *f, const char __user *ub, size_t len, loff_t *off)
{
	char cmd[32];

	if (read_cmd(ub, len, cmd, sizeof(cmd)))
		return -EFAULT;
	if (!strcmp(cmd, "pool"))
		graph_mode = GRAPH_INFO_POOL_MODE;
	else if (!strcmp(cmd, "ratio"))
		graph_mode = GRAPH_INFO_RATIO_MODE;
	else if (!strcmp(cmd, "group"))
		graph_mode = GRAPH_INFO_GROUP_MODE;
	else if (!strcmp(cmd, "info"))
		graph_mode = GRAPH_INFO_INFO_MODE;
	else
		graph_mode = MODE_GRAPH;
	return len;
}

static ssize_t left_write(struct file *f, const char __user *ub, size_t len, loff_t *off)
{
	char cmd[GS_NAME_LEN];

	if (read_cmd(ub, len, cmd, sizeof(cmd)))
		return -EFAULT;
	strscpy(left_name, cmd, sizeof(left_name));
	return len;
}

static ssize_t dbglevel_write(struct file *f, const char __user *ub, size_t len, loff_t *off)
{
	char cmd[16];
	int v;

	if (read_cmd(ub, len, cmd, sizeof(cmd)) || kstrtoint(cmd, 0, &v))
		return -EINVAL;
	if (v < 0 || v > 2) {
		pr_info("Not support to set GS debug level(%d) > 2!\n", v);
		return -EINVAL;
	}
	dbg_level = v;
	return len;
}

static ssize_t log_write(struct file *f, const char __user *ub, size_t len, loff_t *off)
{
	char cmd[48], item[24];
	unsigned int i;
	int v;

	if (read_cmd(ub, len, cmd, sizeof(cmd)) || sscanf(cmd, "%23s %d", item, &v) != 2)
		return -EINVAL;
	if (!strcmp(item, "apply_timeout")) {
		if (v < 100)
			return -EINVAL;
		gs.apply_timeout_ms = v;
		return len;
	}
	for (i = 0; i < ARRAY_SIZE(cat_names); i++)
		if (!strcmp(item, cat_names[i])) {
			if (v)
				dbg_category |= 1 << (11 + i);
			else
				dbg_category &= ~(1 << (11 + i));
			return len;
		}
	/* apply_time, timeout_panic, check_count, ...: vendor debug switches, accepted */
	return len;
}

static ssize_t config_write(struct file *f, const char __user *ub, size_t len, loff_t *off)
{
	char cmd[32], c;
	int v;

	if (read_cmd(ub, len, cmd, sizeof(cmd)) || sscanf(cmd, "%c %d", &c, &v) != 2)
		return -EINVAL;
	if (c == 'd')
		gs.group_timer_delay = v;
	else if (c == 'b')
		gs.waitbuf_timeout = v;
	else if (c == 'g')
		gs.timesync_adjust = v;
	else
		return -EINVAL;
	return len;
}

static ssize_t accept_write(struct file *f, const char __user *ub, size_t len, loff_t *off)
{
	return len;
}

static ssize_t dump_write(struct file *f, const char __user *ub, size_t len, loff_t *off)
{
	pr_info("gs: buffer dumps are not implemented by open_gs\n");
	return -EOPNOTSUPP;
}

#define SEQ_FOPS(name, show_fn, write_fn) \
static int name##_open(struct inode *inode, struct file *file) \
{ \
	return single_open(file, show_fn, NULL); \
} \
static const struct proc_ops name##_fops = { \
	.proc_open = name##_open, \
	.proc_read = seq_read, \
	.proc_write = write_fn, \
	.proc_lseek = seq_lseek, \
	.proc_release = single_release, \
}

SEQ_FOPS(graph, graph_show, graph_write);
SEQ_FOPS(perf, perf_show, accept_write);
SEQ_FOPS(stat, stat_show, accept_write);
SEQ_FOPS(statistic, stat_show, accept_write);
SEQ_FOPS(sch, sch_show, accept_write);
SEQ_FOPS(left, left_show, left_write);
SEQ_FOPS(dbglevel, dbglevel_show, dbglevel_write);
SEQ_FOPS(log, log_show, log_write);
SEQ_FOPS(config, config_show, config_write);
SEQ_FOPS(init_frame, init_frame_show, accept_write);
SEQ_FOPS(dump, dump_show, dump_write);

static void gs_proc_exit(void)
{
	if (gs_dir)
		proc_remove(gs_dir);
	proc_remove(p_dump);
	proc_remove(p_graph);
	proc_remove(p_stat);
	proc_remove(p_left);
	gs_dir = NULL;
	p_dump = p_graph = p_stat = p_left = NULL;
}

static void gs_proc_init(void)
{
	/* /proc/videograph comes from open_log; without it gs runs without /proc */
	gs_dir = proc_mkdir("videograph/gs", NULL);
	if (!gs_dir) {
		pr_warn("gs: no /proc/videograph (open_log not loaded?): no /proc files\n");
		return;
	}
	proc_create("log", 0644, gs_dir, &log_fops);
	proc_create("dbglevel", 0644, gs_dir, &dbglevel_fops);
	proc_create("config", 0644, gs_dir, &config_fops);
	proc_create("perf", 0644, gs_dir, &perf_fops);
	proc_create("stat", 0644, gs_dir, &stat_fops);
	proc_create("sch", 0644, gs_dir, &sch_fops);
	proc_create("init_frame", 0644, gs_dir, &init_frame_fops);
	p_dump = proc_create("videograph/dump_buffers", 0644, NULL, &dump_fops);
	p_graph = proc_create("videograph/graph", 0644, NULL, &graph_fops);
	p_stat = proc_create("videograph/statistic", 0644, NULL, &statistic_fops);
	p_left = proc_create("videograph/left_frames", 0644, NULL, &left_fops);
}

/* ---- /dev/gs ---- */

static int tick_clock_exists(ENTITY_FD fd)
{
	unsigned long flags;
	int i, found = 0;

	gsp_lock(&flags);
	for (i = 0; i < GS_MAX_CLOCKS; i++)
		if (gs.clk[i].used && gs.clk[i].fd == fd)
			found = 1;
	gsp_unlock(flags);
	return found;
}

/*
 * cmd: the native number; c: a 32-bit caller (its USR_INIT_FRAME and
 * GET_STATUS_LIST arguments are converted, the rest are laid out alike)
 */
static long gs_do_ioctl(unsigned int cmd, void __user *uarg, bool c);

static long gs_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	return gs_do_ioctl(cmd, (void __user *)arg, false);
}

#if NVT_HAVE_COMPAT
struct gs_preset_frame32 {
	u32 is_ready;
	u32 addr_va;
	u32 addr_pa;
	u32 size;
	u32 ddr_id;
	u32 dim[2], bg_dim[2];
	u32 format;
};
struct gs_status_list32 {
	u32 nr;
	compat_uptr_t list;
};
NVT_COMPAT_SIZE(struct gs_preset_frame32, 40);
NVT_COMPAT_SIZE(struct gs_status_list32, 8);
#define GS32_IOC_USR_INIT_FRAME		_IOWR(GS_IOC_MAGIC, 4, struct gs_preset_frame32)
#define GS32_IOC_GET_STATUS_LIST	_IOWR(GS_IOC_MAGIC, 6, struct gs_status_list32)
static_assert(GS32_IOC_USR_INIT_FRAME == 0xC0284704 && GS32_IOC_GET_STATUS_LIST == 0xC0084706,
	      "the AArch32 numbers");

static long gs_compat_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	switch (cmd) {
	case GS32_IOC_USR_INIT_FRAME:
		cmd = GS_IOC_USR_INIT_FRAME;
		break;
	case GS32_IOC_GET_STATUS_LIST:
		cmd = GS_IOC_GET_STATUS_LIST;
		break;
	}
	return gs_do_ioctl(cmd, compat_ptr(arg), true);
}
#endif

/*
 * GS_IOC_GET_LEFT_FRAMES on a structure in the kernel (the ioctl's copy,
 * or NA51068's converted one): the counts asked for (not 0xffffffff)
 */
static long gs_left_frames(gs_left_frames_t *lf)
{
	int r1 = 0, r2 = 0, r3 = 0;

	if (lf->left_frames != 0xffffffff)
		r1 = sch_get_left_frames_by_entity(lf->entity_fd, &lf->left_frames);
	if (lf->done_frames != 0xffffffff)
		r2 = sch_get_done_frames_by_entity(lf->entity_fd, lf->path_fd, &lf->done_frames);
	if (lf->head_buf_cnt != 0xffffffff)
		r3 = sch_get_head_buf_cnt_by_entity(lf->entity_fd, &lf->head_buf_cnt);
	if (r1 || r2 || r3) {
		gsp_log(1, "ioctl(GS_IOC_GET_LEFT_FRAMES) fail, ret(%d,%d,%d)\n", r1, r2, r3);
		return -EFAULT;		/* the vendor's -14 */
	}
	return 0;
}

static long gs_do_ioctl(unsigned int cmd, void __user *uarg, bool c)
{
	unsigned long flags;
	int ret = 0;

	switch (cmd) {
	case GS_IOC_GET_LEFT_FRAMES: {
		gs_left_frames_t lf;
		long r;

		if (copy_from_user(&lf, uarg, sizeof(lf)))
			return -EFAULT;
		r = gs_left_frames(&lf);
		if (copy_to_user(uarg, &lf, sizeof(lf)))
			return -EFAULT;
		return r;
	}
	case GS_IOC_GET_NOT_CALL_EM_STOP:
	case GS_IOC_SET_NOT_CALL_EM_STOP: {
		gs_no_stop_t ns;

		if (copy_from_user(&ns, uarg, sizeof(ns)))
			return -EFAULT;
		if (cmd == GS_IOC_SET_NOT_CALL_EM_STOP) {
			ret = sch_set_no_call_em_stop(ns.entity_fd, &ns.enable);
		} else {
			ret = sch_get_no_call_em_stop(ns.entity_fd, &ns.enable);
			if (copy_to_user(uarg, &ns, sizeof(ns)))
				return -EFAULT;
		}
		return ret ? -EFAULT : 0;
	}
	case GS_IOC_USR_INIT_FRAME: {
		gs_preset_frame_t pf;

#if NVT_HAVE_COMPAT
		if (c) {
			struct gs_preset_frame32 f;

			if (copy_from_user(&f, uarg, sizeof(f)))
				return -EFAULT;
			pf.is_ready = f.is_ready;
			pf.addr_va = f.addr_va;
			pf.addr_pa = f.addr_pa;
			pf.size = f.size;
			pf.ddr_id = f.ddr_id;
			pf.dim.width = f.dim[0];
			pf.dim.height = f.dim[1];
			pf.bg_dim.width = f.bg_dim[0];
			pf.bg_dim.height = f.bg_dim[1];
			pf.format = f.format;
		} else
#endif
		if (copy_from_user(&pf, uarg, sizeof(pf)))
			return -EFAULT;
		gsp_lock(&flags);
		gs.preset = pf;
		gsp_unlock(flags);
		return 0;
	}
	case GS_IOC_GET_STATUS_LIST: {
		gs_status_list_t sl;
		gs_status_t *e;
		size_t sz;
		unsigned int i;

#if NVT_HAVE_COMPAT
		if (c) {
			struct gs_status_list32 l;

			/* the 24-byte entries are alike in both widths */
			if (copy_from_user(&l, uarg, sizeof(l)))
				return -EFAULT;
			sl.nr = l.nr;
			sl.list = (gs_status_t *)compat_ptr(l.list);
		} else
#endif
		if (copy_from_user(&sl, uarg, sizeof(sl)))
			return -EFAULT;
		if (!sl.nr || !sl.list || sl.nr > GS_STATUS_LIST_MAX)
			return -EFAULT;
		sz = sl.nr * sizeof(*e);
		e = kmalloc(sz, GFP_KERNEL);
		if (!e)
			return -ENOMEM;
		if (copy_from_user(e, (void __user *)sl.list, sz)) {
			kfree(e);
			return -EFAULT;
		}
		/* as the vendor: every entry is queried, failures only logged */
		for (i = 0; i < sl.nr; i++) {
			int r1 = sch_get_left_frames_by_entity(e[i].entity_fd, &e[i].left_frames);
			int r2 = sch_get_done_frames_by_entity(e[i].entity_fd, e[i].path_fd,
								&e[i].done_frames);
			int r3 = sch_get_no_call_em_stop(e[i].entity_fd, &e[i].no_call_em_stop);
			int r4 = sch_get_head_buf_cnt_by_entity(e[i].entity_fd, &e[i].head_buf_cnt);

			if (r1 || r2 || r3 || r4)
				gsp_log(1, "ioctl(GS_IOC_GET_STATUS_LIST) fail, ret(%d,%d,%d,%d)\n",
					r1, r2, r3, r4);
		}
		ret = copy_to_user((void __user *)sl.list, e, sz) ? -EFAULT : 0;
		kfree(e);
		return ret;
	}
	case GS_IOC_QUERY_TICK_TIME: {
		gs_tick_time_t tt;
		unsigned long long t;
		int tries = 10;

		if (copy_from_user(&tt, uarg, sizeof(tt)))
			return -EFAULT;
		/* as the vendor: wait while the display clock exists but has not ticked (here 1 s at most) */
		t = sch_query_current_tick_time(GS_TICK_TIME_FD);
		while (!t && tries-- && tick_clock_exists(GS_TICK_TIME_FD)) {
			msleep(100);
			t = sch_query_current_tick_time(GS_TICK_TIME_FD);
		}
		tt.tick_time = (unsigned int)t;
		return copy_to_user(uarg, &tt, sizeof(tt)) ? -EFAULT : 0;
	}
	default:
		gsp_log(0, "Invalid gs ioctl cmd(%#x)\n", cmd);
		return -EFAULT;			/* the vendor's -14 */
	}
}

static int gs_open(struct inode *inode, struct file *file)
{
	return 0;
}

static int gs_release(struct inode *inode, struct file *file)
{
	return 0;
}

/* another chip's user ABI can be put in front of gs_ioctl() (NA51068) */
#ifndef GS_IOCTL_ENTRY
#define GS_IOCTL_ENTRY gs_ioctl
#endif

static const struct file_operations gs_fops = {
	.owner = THIS_MODULE,
	.open = gs_open,
	.release = gs_release,
	.unlocked_ioctl = GS_IOCTL_ENTRY,
	NVT_COMPAT_IOCTL(gs_compat_ioctl)
};

static struct miscdevice gs_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "gs",
	.fops = &gs_fops,
};

/* ---- module ---- */

static struct buffer_operations gs_buf_ops = {
	.buffer_reserve_func = gs_buf_reserve,
	.buffer_free_func = gs_buf_free,
	.buffer_alloc_func = gs_buf_alloc,
	.buffer_realloc_func = gs_buf_realloc,
	.buffer_complete_func = gs_buf_complete,
	.buffer_va_to_pa = gs_va_to_pa,
	.entity_clock_tick = gs_clock_tick,
};

void gs_em_ops_attach(void)
{
	if (gs_running)
		em_register_buffer_ops(&gs_buf_ops);
}

static int __init gs_module_init(void)
{
	int ret;

	gs_core_init();
	gs_copy_attach();
	INIT_WORK(&notify_work, notify_fn);
	INIT_WORK(&kick_work, kick_fn);
	INIT_DELAYED_WORK(&service_work, service_fn);
	gs_running = 1;
	em_register_buffer_ops(&gs_buf_ops);
	gs_proc_init();
	ret = misc_register(&gs_dev);
	if (ret) {
		pr_err("Error. misc_register gs failed, ret(%d)\n", ret);
		gs_proc_exit();
		em_register_buffer_ops(NULL);
		gs_running = 0;
		gs_copy_detach();
		return ret;
	}
	pr_info("open_gs %s (max_channels %d, keep_frame %d%s)\n", GS_VERSION, max_channels,
		keep_frame, gs_copy_ready() ? "" : ", no copy engine");
	return 0;
}

static void __exit gs_module_exit(void)
{
	unsigned long flags;
	int i;

	misc_deregister(&gs_dev);
	gs_proc_exit();
	em_register_buffer_ops(NULL);
	gs_running = 0;
	cancel_delayed_work_sync(&service_work);
	cancel_work_sync(&notify_work);
	cancel_work_sync(&kick_work);
	/* clocks still registered at entities */
	for (i = 0; i < GS_MAX_CLOCKS; i++)
		if (gs.clk[i].used && gs.clk[i].registered)
			em_register_clock((int)gs.clk[i].fd, NULL);
	gsp_lock(&flags);
	if (gs.jobs_live)	/* only with rmmod -f: each job holds a module reference */
		pr_warn("gs: %u job(s) still at entities at unload\n", gs.jobs_live);
	gsp_unlock(flags);
	mutex_lock(&gs_mutex);
	gs_core_exit();
	mutex_unlock(&gs_mutex);
	gs_copy_detach();
	pr_info("GS driver, removed\n");
}

module_init(gs_module_init);
module_exit(gs_module_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Open replacement of the NA51103 HDAL gs.ko (graph service)");
MODULE_VERSION(GS_VERSION);
