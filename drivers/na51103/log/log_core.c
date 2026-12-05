// SPDX-License-Identifier: GPL-2.0
/*
 * printm and the log dump machinery of open_log.
 *
 * printm() appends "[tttt][MO]text" lines to a ring buffer (log_ksize KiB).
 * damnit(), dumplog() and reading /proc/videograph/dumplog ask the writer
 * thread ("log_thread") to save it: first the notifier thread
 * ("log_notify") runs the printout hooks (and after a damnit() the panic
 * hooks and the crash_notify script), each pass bounded by 3 s; then the
 * ring is written to <dump dir>/log.txt (mode 0, 3) or printed (mode 1).
 * While the writer reads the ring, printm drops lines (as the vendor does)
 * so the ring needs no copy. dumpbuf_va/pa() go through the same thread.
 */
#include <linux/delay.h>
#include <linux/fs.h>
#include <linux/io.h>
#include <linux/irqflags.h>
#include <linux/kernel.h>
#include <linux/kthread.h>
#include <linux/module.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/timekeeping.h>
#include <linux/umh.h>
#include <linux/vmalloc.h>
#include <nvt_drv_sys.h>
#include <comm/log.h>
#include "log_int.h"

#define LOG_VERSION	"v2.15"
#define LOG_LINE_MAX	512
/* the vendor prints its build date and time here; reproducible builds have none */
#define LOG_BUILD_DATE	"open"
#define LOG_BUILD_TIME	"source"
#define LOG_NOTIFY_WAIT	msecs_to_jiffies(3000)
#define LOG_WRITE_DONE	"\n======================\n Write DONE!!!!!!\n======================\n"
#define LOG_WRITE_FAIL	"\n======================\n Write FAIL!!!!!!\n======================\n"

struct log_global lg = {
	.lock = __SPIN_LOCK_UNLOCKED(lg.lock),
	.hdal_flow_flag = FLOW_ERR_FLAG,
	.gmlib_dbg_mode = "0",
	.version = "v0.7",
	.rt_threshold = 20,
	.dump_dir = "/mnt/nfs",
	.cb_lock = __MUTEX_INITIALIZER(lg.cb_lock),
	.cb_run_lock = __MUTEX_INITIALIZER(lg.cb_run_lock),
	.write_wq = __WAIT_QUEUE_HEAD_INITIALIZER(lg.write_wq),
	.notify_wq = __WAIT_QUEUE_HEAD_INITIALIZER(lg.notify_wq),
	.done_wq = __WAIT_QUEUE_HEAD_INITIALIZER(lg.done_wq),
};

/* printm */

static void log_print_seg(const char *p, u32 len);

static void log_busyloop_check(void)
{
	u32 now = get_nvt_jiffies();
	u32 bogomips, limit;
	struct log_seg seg[2];
	int i;

	if (!lg.busy_start) {
		lg.busy_start = now ? now : 1;
		return;
	}
	lg.busy_count++;
	if (now - lg.busy_start <= 5000)
		return;
	bogomips = loops_per_jiffy / (500000 / HZ);
	limit = bogomips * 500;
	if (lg.busy_count > limit) {
		lg.in_busyloop = 1;
		pr_err("printm busyloop detected! (%ds count %u over %u at %uMIPS)\n",
		       5, lg.busy_count, limit, bogomips);
		dump_stack();
		log_ring_segments(&lg.ring, seg);
		for (i = 0; i < 2; i++)
			log_print_seg(seg[i].p, seg[i].len);
		panic("printm busyloop detected! (%ds count %u over %u at %uMIPS)\n",
		      5, lg.busy_count, limit, bogomips);
	}
	lg.busy_count = 0;
	lg.busy_start = 0;
}

static void log_vprintm(const char *module, const char *fmt, va_list ap)
{
	char line[LOG_LINE_MAX];
	unsigned long flags;
	int n = 0;

	if (LOG_MODE() < 0 || READ_ONCE(lg.in_busyloop) || !lg.buf ||
	    test_bit(LOG_ST_WRITING, &lg.state))
		return;
	if (log_feature & 1)
		log_busyloop_check();
	if (module) {
		char a = '0', b = '0';

		if (strlen(module) == 2) {
			a = module[0];
			b = module[1];
		} else {
			pr_err("Error module naming %s (should be 2 chars)\n", module);
		}
		n = scnprintf(line, sizeof(line), "[%04x]", (u32)get_nvt_jiffies() & 0xffff);
		if (log_feature & 2)
			n += scnprintf(line + n, sizeof(line) - n, "[%c%c]",
				       '0' + raw_smp_processor_id(),
				       irqs_disabled() ? 'i' : 'I');
		n += scnprintf(line + n, sizeof(line) - n, "[%c%c]", a, b);
	}
	n += vscnprintf(line + n, sizeof(line) - n, fmt, ap);

	if (LOG_MODE() == 2) {
		pr_info("%s", line);
		return;
	}
	spin_lock_irqsave(&lg.lock, flags);
	if (!test_bit(LOG_ST_WRITING, &lg.state))
		log_ring_put(&lg.ring, line, n);
	spin_unlock_irqrestore(&lg.lock, flags);
}

void printm(char *module, const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	log_vprintm(module, fmt, ap);
	va_end(ap);
}
EXPORT_SYMBOL(printm);

void master_print(const char *fmt, ...)
{
	log_ucb_t cb = READ_ONCE(lg.master_print_cb);
	char buf[512];
	va_list ap;

	if (!cb)
		return;
	va_start(ap, fmt);
	vscnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	cb((unsigned long)buf);
}
EXPORT_SYMBOL(master_print);

/* notifiers */

static int log_cb_add(log_cb_t *tab, log_cb_t func)
{
	int i;

	mutex_lock(&lg.cb_lock);
	for (i = 0; i < LOG_NOTIFIER_MAX; i++) {
		if (!tab[i]) {
			tab[i] = func;
			break;
		}
	}
	mutex_unlock(&lg.cb_lock);
	if (i == LOG_NOTIFIER_MAX)
		pr_err("log: notifier table full, %ps not registered\n", func);
	return 1;
}

static int log_cb_del(log_cb_t *tab, log_cb_t func)
{
	int i;

	mutex_lock(&lg.cb_lock);
	for (i = 0; i < LOG_NOTIFIER_MAX; i++) {
		if (tab[i] == func) {
			tab[i] = NULL;
			break;
		}
	}
	mutex_unlock(&lg.cb_lock);
	/*
	 * Wait out a notifier pass that may still call func, unless func
	 * itself (or another notifier) is unregistering from inside that pass.
	 */
	if (READ_ONCE(lg.cb_runner) != current) {
		mutex_lock(&lg.cb_run_lock);
		mutex_unlock(&lg.cb_run_lock);
	}
	return 1;
}

int register_panic_notifier(int (*func)(int))
{
	return log_cb_add(lg.panic_cb, func);
}
EXPORT_SYMBOL(register_panic_notifier);

int unregister_panic_notifier(int (*func)(int))
{
	return log_cb_del(lg.panic_cb, func);
}
EXPORT_SYMBOL(unregister_panic_notifier);

int register_printout_notifier(int (*func)(int))
{
	return log_cb_add(lg.printout_cb, func);
}
EXPORT_SYMBOL(register_printout_notifier);

int unregister_printout_notifier(int (*func)(int))
{
	return log_cb_del(lg.printout_cb, func);
}
EXPORT_SYMBOL(unregister_printout_notifier);

static int log_cb_set(log_ucb_t *slot, log_ucb_t func)
{
	int ret = 1;

	mutex_lock(&lg.cb_lock);
	if (*slot && func && *slot != func) {
		pr_err("Double regiter to master print notifier(%p, %p)!\n", func, *slot);
		ret = -1;
	} else {
		WRITE_ONCE(*slot, func);
	}
	mutex_unlock(&lg.cb_lock);
	return ret;
}

int register_master_print_notifier(int (*func)(unsigned long))
{
	return log_cb_set(&lg.master_print_cb, func);
}
EXPORT_SYMBOL(register_master_print_notifier);

int register_hdal_proc_notifier(int (*func)(unsigned long))
{
	return log_cb_set(&lg.hdal_proc_cb, func);
}
EXPORT_SYMBOL(register_hdal_proc_notifier);

int register_hdal_flow_notifier(int (*func)(unsigned long))
{
	return log_cb_set(&lg.hdal_flow_cb, func);
}
EXPORT_SYMBOL(register_hdal_flow_notifier);

int register_gmlib_flow_notifier(int (*func)(unsigned long))
{
	return log_cb_set(&lg.gmlib_flow_cb, func);
}
EXPORT_SYMBOL(register_gmlib_flow_notifier);

void register_version(char *ver)
{
	if (ver && strlen(ver) < sizeof(lg.version))
		strscpy(lg.version, ver, sizeof(lg.version));
}
EXPORT_SYMBOL(register_version);

int get_cpu_state(void)
{
	return READ_ONCE(lg.cpu_state);
}
EXPORT_SYMBOL(get_cpu_state);

/* dump requests */

/* "system start H/M/S(..), <what> at H/M/S(..)" */
void log_now_hms(char *buf, size_t size, const char *what)
{
	struct timespec64 now;
	unsigned long bh, bm, bs, nh, nm, ns;

	ktime_get_real_ts64(&now);
	log_hms(lg.boot.tv_sec, &bh, &bm, &bs);
	log_hms(now.tv_sec, &nh, &nm, &ns);
	snprintf(buf, size,
		 "system start H/M/S(%.2lu:%.2lu:%.2lu), %s at H/M/S(%.2lu:%.2lu:%.2lu)\n",
		 bh, bm, bs, what, nh, nm, ns);
}

/* the vendor's wake_up_log_write(): notifier passes, then the writer */
void log_request_write(void)
{
	snprintf(lg.log_path, sizeof(lg.log_path), "%s/log.txt", lg.dump_dir);
	pr_info("[LOG] Notifying...\n");
	if (lg.is_panic)
		WRITE_ONCE(lg.panic_state, LOG_NOTIFY_PENDING);
	if (LOG_MODE() != 3)
		WRITE_ONCE(lg.printout_state, LOG_NOTIFY_PENDING);
	wake_up(&lg.notify_wq);
	WRITE_ONCE(lg.log_req, true);
	wake_up(&lg.write_wq);
}

/* common part of dumplog() and the /proc/videograph/dumplog read */
int log_dump_now(int n, const char *what)
{
	char hms[128];

	log_now_hms(hms, sizeof(hms), what);
	printm("LG", "LOG%d: %s", n, hms);
	if (test_and_set_bit(LOG_ST_BUSY, &lg.state))
		return -EBUSY;
	pr_info("\nlog%d %s (%s %s) log...\n", n, LOG_VERSION, LOG_BUILD_DATE, LOG_BUILD_TIME);
	log_request_write();
	return 0;
}

int dumplog(char *module)
{
	if (lg.dumped) {
		pr_info("[LOG] Log exists and skip dumplog.\n");
		return 0;
	}
	dump_stack();
	if (log_dump_now(1, "log")) {
		pr_info("[LOG]dump buffer already busy write1!\n");
		return 0;
	}
	lg.dumped = true;
	return 0;
}
EXPORT_SYMBOL(dumplog);

int damnit(char *module)
{
	char hms[128];

	if (lg.dumped) {
		pr_info("[LOG] Log exists and skip dumplog.\n");
		return 0;
	}
	printm(module, "###Error### damnit videograph v%s (%s %s) from 0x%lx\n",
	       lg.version, LOG_BUILD_DATE, LOG_BUILD_TIME, (unsigned long)__builtin_return_address(0));
	log_now_hms(hms, sizeof(hms), "log");
	printm("LG", "LOG2: %s", hms);
	if (test_and_set_bit(LOG_ST_PANIC, &lg.state)) {
		pr_info("Damnit from (%pS), PANIC already\n", __builtin_return_address(0));
		return 0;
	}
	if (test_and_set_bit(LOG_ST_BUSY, &lg.state)) {
		pr_info("Damnit from (%pS), BUSY already\n", __builtin_return_address(0));
		return 0;
	}
	pr_info("Damnit from (%pS)\n", __builtin_return_address(0));
	dump_stack();
	lg.is_panic = true;
	log_request_write();
	lg.dumped = true;
	return 0;
}
EXPORT_SYMBOL(damnit);

/* buffer dumps */

static void log_job_file(int i, const void *data, size_t len, const char *dir,
			 const char *name)
{
	lg.job[i].data = data;
	lg.job[i].len = len;
	snprintf(lg.job[i].path, sizeof(lg.job[i].path), "%s/%s",
		 dir ? dir : lg.dump_dir, name && name[0] ? name : "buffer.dat");
}

void dumpbuf_va(int ddr_id, unsigned long va, unsigned int size, char *filename, char *path)
{
	if (test_and_set_bit(LOG_ST_DUMPBUF, &lg.state)) {
		pr_info("[LOG]dump buffer already busy write!\n");
		return;
	}
	log_job_file(0, (const void *)(uintptr_t)va, size, path, filename);
	lg.njob = 1;
	WRITE_ONCE(lg.buf_req, true);
	wake_up(&lg.write_wq);
}
EXPORT_SYMBOL(dumpbuf_va);

void dumpbuf_pa(dump_info_t *info, unsigned int counts, char *path)
{
	size_t total = 0, cap = (size_t)log_ksize * 1024, off = 0;
	unsigned int i, n = min_t(unsigned int, counts, LOG_DUMP_FILES);
	char *stage;

	for (i = 0; i < n; i++)
		total += ALIGN(info[i].size, 16);
	if (total > cap) {
		pr_info("log_ksize=%dK, needs %zuK, write as it can...", log_ksize, total >> 10);
		total = cap;
	}
	if (!total)
		return;
	if (test_and_set_bit(LOG_ST_DUMPBUF, &lg.state)) {
		pr_info("[LOG]dump buffer already busy write!\n");
		return;
	}
	stage = vmalloc(total);
	if (!stage) {
		pr_err("[LOG] no memory for a %zu byte dump\n", total);
		clear_bit(LOG_ST_DUMPBUF, &lg.state);
		return;
	}
	lg.njob = 0;
	for (i = 0; i < n && off < total; i++) {
		size_t len = min_t(size_t, ALIGN(info[i].size, 16), total - off);
		void *src = memremap(info[i].pa, len, MEMREMAP_WB);

		if (!src) {
			pr_err("Error to do remap for %#x size 0x%zx\n", info[i].pa, len);
			break;
		}
		memcpy(stage + off, src, len);
		memunmap(src);
		log_job_file(lg.njob++, stage + off, len, path, info[i].filename);
		off += len;
	}
	if (!lg.njob) {
		vfree(stage);
		clear_bit(LOG_ST_DUMPBUF, &lg.state);
		return;
	}
	lg.staging = stage;
	WRITE_ONCE(lg.buf_req, true);
	wake_up(&lg.write_wq);
}
EXPORT_SYMBOL(dumpbuf_pa);

/* writer thread */

static ssize_t log_write_file(const char *path, const void *a, size_t alen,
			      const void *b, size_t blen)
{
	struct file *f;
	loff_t pos = 0;
	ssize_t r = 0;

	f = filp_open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (IS_ERR(f)) {
		pr_err("Error to open %s\n", path);
		return PTR_ERR(f);
	}
	if (alen)
		r = kernel_write(f, a, alen, &pos);
	if (r >= 0 && blen)
		r = kernel_write(f, b, blen, &pos);
	filp_close(f, NULL);
	return r < 0 ? r : pos;
}

/* print a piece of the ring line by line */
static void log_print_seg(const char *p, u32 len)
{
	while (len) {
		const char *nl = memchr(p, '\n', len);
		u32 n = nl ? nl - p + 1 : len;
		u32 m = min_t(u32, n, 1000);

		pr_info("%.*s", (int)m, p);
		p += m;
		len -= m;
	}
}

static void log_wait_notifiers(void)
{
	if (!wait_event_timeout(lg.done_wq,
				READ_ONCE(lg.panic_state) != LOG_NOTIFY_PENDING &&
				READ_ONCE(lg.printout_state) != LOG_NOTIFY_PENDING,
				LOG_NOTIFY_WAIT)) {
		if (READ_ONCE(lg.panic_state) == LOG_NOTIFY_PENDING)
			pr_err("Error to wait panic notifier function return well (3000ms timeout)!\n");
		if (READ_ONCE(lg.printout_state) == LOG_NOTIFY_PENDING)
			pr_err("Error to wait notifier function return well (3000ms timeout)!\n");
	}
	WRITE_ONCE(lg.panic_state, LOG_NOTIFY_IDLE);
	WRITE_ONCE(lg.printout_state, LOG_NOTIFY_IDLE);
}

static void log_write_log(void)
{
	struct log_seg seg[2];
	unsigned long flags;
	ssize_t r;
	u32 total;

	log_wait_notifiers();
	spin_lock_irqsave(&lg.lock, flags);
	set_bit(LOG_ST_WRITING, &lg.state);
	spin_unlock_irqrestore(&lg.lock, flags);

	total = log_ring_segments(&lg.ring, seg);
	pr_info("[LOG] Dumping log %u bytes...\n", total);
	if (!total) {
		pr_info("---NO Log Message---\n");
	} else if (LOG_MODE() == 0 || LOG_MODE() == 3) {
		pr_info("[LOG] Log Writing...\n");
		r = log_write_file(lg.log_path, seg[0].p, seg[0].len, seg[1].p, seg[1].len);
		pr_info("Write Log 0x%lx(%u bytes) && 0x%lx(0x%x) to %s\n",
			(unsigned long)seg[0].p, seg[0].len, (unsigned long)seg[1].p,
			seg[1].len, lg.log_path);
		pr_info("%s", r < 0 ? LOG_WRITE_FAIL : LOG_WRITE_DONE);
	} else {
		log_print_seg(seg[0].p, seg[0].len);
		log_print_seg(seg[1].p, seg[1].len);
	}
	clear_bit(LOG_ST_WRITING, &lg.state);
	clear_bit(LOG_ST_BUSY, &lg.state);
}

static void log_write_buffers(void)
{
	bool ok = true;
	int i;

	for (i = 0; i < lg.njob; i++)
		pr_info("[LOG] Dumping buffer %zu bytes... va(%#lx)\n", lg.job[i].len,
			(unsigned long)lg.job[i].data);
	for (i = 0; i < lg.njob; i++) {
		if (log_write_file(lg.job[i].path, lg.job[i].data, lg.job[i].len, NULL, 0) < 0) {
			ok = false;
			break;
		}
		pr_info("Write Buffer 0x%lx(%zu bytes) to %s\n",
			(unsigned long)lg.job[i].data, lg.job[i].len, lg.job[i].path);
	}
	pr_info("%s", ok ? LOG_WRITE_DONE : LOG_WRITE_FAIL);
	vfree(lg.staging);
	lg.staging = NULL;
	lg.njob = 0;
	clear_bit(LOG_ST_DUMPBUF, &lg.state);
}

static int log_write_thread(void *arg)
{
	set_user_nice(current, -20);
	while (!kthread_should_stop()) {
		wait_event_interruptible(lg.write_wq, READ_ONCE(lg.log_req) ||
					 READ_ONCE(lg.buf_req) || kthread_should_stop());
		if (xchg(&lg.log_req, false))
			log_write_log();
		if (xchg(&lg.buf_req, false))
			log_write_buffers();
		wake_up_all(&lg.done_wq);
	}
	return 0;
}

/* notifier thread */

/*
 * Notifiers run without cb_lock, so that they may (un)register notifiers;
 * cb_run_lock lets an unregister from another thread wait for the pass.
 */
static void log_run_cbs(log_cb_t *tab, const char *what)
{
	log_cb_t func;
	int i;

	mutex_lock(&lg.cb_run_lock);
	WRITE_ONCE(lg.cb_runner, current);
	for (i = 0; i < LOG_NOTIFIER_MAX; i++) {
		mutex_lock(&lg.cb_lock);
		func = tab[i];
		mutex_unlock(&lg.cb_lock);
		if (!func)
			continue;
		pr_info("[LOG] %s calling (%pS)", what, func);
		pr_cont("  at 0x%x\n", (u32)get_nvt_jiffies());
		func(0);
	}
	WRITE_ONCE(lg.cb_runner, NULL);
	mutex_unlock(&lg.cb_run_lock);
}

static void log_run_crash_notify(void)
{
	static char *envp[] = {
		"HOME=/root", "TERM=vt102",
		"PATH=/usr/bin:/usr/sbin:/usr/local/bin:/usr/local/sbin:/bin:/sbin",
		NULL
	};
	char *argv[] = { "/bin/sh", crash_notify, NULL };
	int r;

	if (!crash_notify || !crash_notify[0])
		return;
	r = call_usermodehelper(argv[0], argv, envp, UMH_WAIT_PROC);
	pr_info("[AP] Notify %s (return %d)\n", crash_notify, r);
}

static int log_notify_thread(void *arg)
{
	set_user_nice(current, -20);
	while (!kthread_should_stop()) {
		wait_event_interruptible_timeout(lg.notify_wq,
			READ_ONCE(lg.panic_state) == LOG_NOTIFY_PENDING ||
			READ_ONCE(lg.printout_state) == LOG_NOTIFY_PENDING ||
			kthread_should_stop(), msecs_to_jiffies(100));
		if (READ_ONCE(lg.panic_state) == LOG_NOTIFY_PENDING) {
			log_run_cbs(lg.panic_cb, "Damnit");
			log_run_crash_notify();
			WRITE_ONCE(lg.panic_state, LOG_NOTIFY_DONE);
			wake_up_all(&lg.done_wq);
		}
		if (READ_ONCE(lg.printout_state) == LOG_NOTIFY_PENDING) {
			log_run_cbs(lg.printout_cb, "Log printout");
			WRITE_ONCE(lg.printout_state, LOG_NOTIFY_DONE);
			wake_up_all(&lg.done_wq);
		}
	}
	return 0;
}

/*
 * "threadmon": sleeps 100 ms at a time and flags a late wake-up in
 * get_cpu_state(): 1 if later than threshold + 100 ms, 2 if later than
 * 2 * (threshold + 50) ms; back to 0 once as many punctual wake-ups
 * have followed as late ones.
 */
static int log_monitor_thread(void *arg)
{
	int late = 0;

	set_user_nice(current, 10);
	while (!kthread_should_stop()) {
		u32 t0 = get_nvt_jiffies(), dt;
		u32 thr = READ_ONCE(lg.rt_threshold);

		schedule_timeout_interruptible(msecs_to_jiffies(100));
		dt = get_nvt_jiffies() - t0;
		if (dt > (thr + 50) * 2) {
			late++;
			WRITE_ONCE(lg.cpu_state, 2);
		} else if (dt > thr + 100) {
			late++;
			WRITE_ONCE(lg.cpu_state, 1);
		} else if (late && --late == 0) {
			WRITE_ONCE(lg.cpu_state, 0);
		}
	}
	return 0;
}

int log_core_init(void)
{
	size_t size = (size_t)log_ksize * 1024;

	if (!size)
		size = 1024 * 1024;
	lg.buf = vzalloc(size);
	if (!lg.buf) {
		pr_err("Error to allocate debug buffer!\n");
		return -ENOMEM;
	}
	log_ring_init(&lg.ring, lg.buf, size);
	ktime_get_real_ts64(&lg.boot);
	pr_info("\nLOG base %lx(ddr%d) size %dK (start pointer %#lx)\n",
		(unsigned long)lg.buf, 0, (int)(size >> 10), (unsigned long)lg.buf);

	lg.write_task = kthread_run(log_write_thread, NULL, "log_thread");
	if (IS_ERR(lg.write_task))
		goto fail;
	lg.monitor_task = kthread_run(log_monitor_thread, NULL, "threadmon");
	if (IS_ERR(lg.monitor_task))
		goto fail;
	lg.notify_task = kthread_run(log_notify_thread, NULL, "log_notify");
	if (IS_ERR(lg.notify_task))
		goto fail;
	return 0;

fail:
	log_core_exit();
	return -ENOMEM;
}

void log_core_exit(void)
{
	struct task_struct **t[] = { &lg.write_task, &lg.monitor_task, &lg.notify_task };
	int i;

	for (i = 0; i < ARRAY_SIZE(t); i++) {
		if (!IS_ERR_OR_NULL(*t[i]))
			kthread_stop(*t[i]);
		*t[i] = NULL;
	}
	vfree(lg.staging);
	lg.staging = NULL;
	vfree(lg.buf);
	lg.buf = NULL;
}
