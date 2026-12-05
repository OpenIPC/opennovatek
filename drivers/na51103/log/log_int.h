/* SPDX-License-Identifier: GPL-2.0 */
/* open_log internals shared by its source files. */
#ifndef LOG_INT_H
#define LOG_INT_H

#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/spinlock.h>
#include <linux/time64.h>
#include <linux/wait.h>
#include "log_logic.h"

#define LOG_NOTIFIER_MAX	20
#define LOG_DUMP_FILES		10
#define LOG_PATH_LEN		128
#define LOG_DUMP_DIR_LEN	60

/* lg.state bits */
#define LOG_ST_WRITING		0	/* writer owns the ring; printm drops lines */
#define LOG_ST_PANIC		1	/* damnit() happened */
#define LOG_ST_BUSY		2	/* a log dump is requested or running */
#define LOG_ST_DUMPBUF		3	/* a buffer dump is requested or running */

/* notifier pass states */
#define LOG_NOTIFY_IDLE		0
#define LOG_NOTIFY_PENDING	1
#define LOG_NOTIFY_DONE		2

typedef int (*log_cb_t)(int);
/* the single hooks: a pointer-sized argument */
typedef int (*log_ucb_t)(unsigned long);

struct log_dump_file {
	const void *data;
	size_t len;
	char path[LOG_PATH_LEN];
};

struct log_global {
	/* printm ring */
	spinlock_t lock;
	struct log_ring ring;
	char *buf;

	/* /dev/log_vg mmap area */
	void *shm;

	unsigned long state;
	bool dumped;			/* dumplog()/damnit() wrote the log once */
	bool is_panic;
	int panic_state, printout_state;
	int in_busyloop;
	u32 busy_start, busy_count;
	int cpu_state;

	u32 hdal_flow_flag;
	char gmlib_dbg_mode[11];
	char version[10];
	int rt_threshold;		/* ms, /proc/videograph/debug/thread_realtime_test */
	char dump_dir[LOG_DUMP_DIR_LEN + 1];
	u32 hdal_version, impl_version;
	char hdal_cmd[64];
	struct timespec64 boot;

	/* notifiers */
	struct mutex cb_lock;		/* the notifier tables */
	struct mutex cb_run_lock;	/* held while notifiers run */
	struct task_struct *cb_runner;	/* the thread running them */
	log_cb_t panic_cb[LOG_NOTIFIER_MAX];
	log_cb_t printout_cb[LOG_NOTIFIER_MAX];
	log_ucb_t master_print_cb, hdal_proc_cb, hdal_flow_cb, gmlib_flow_cb;

	/* writer jobs: the log, and/or a set of buffers */
	bool log_req, buf_req;
	char log_path[LOG_PATH_LEN];
	int njob;
	struct log_dump_file job[LOG_DUMP_FILES];
	void *staging;			/* dumpbuf_pa() copy, vfree'd after writing */

	wait_queue_head_t write_wq, notify_wq, done_wq;
	struct task_struct *write_task, *notify_task, *monitor_task;
};

extern struct log_global lg;
extern unsigned int log_mode;	/* module parameter "mode", used as an int */
extern unsigned int log_feature;
extern unsigned int log_ksize;
extern char *crash_notify;

#define LOG_MODE()	((int)READ_ONCE(log_mode))

/* log_core.c */
int log_core_init(void);
void log_core_exit(void);
void log_request_write(void);
int log_dump_now(int n, const char *what);
void log_now_hms(char *buf, size_t size, const char *what);

/* log_proc.c */
int log_proc_init(void);
void log_proc_exit(void);

/* vg_info.c */
int vg_info_init(struct proc_dir_entry *vg_dir, struct proc_dir_entry *debug_dir);
void vg_info_exit(void);

#endif /* LOG_INT_H */
