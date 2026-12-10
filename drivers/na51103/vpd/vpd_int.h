/* SPDX-License-Identifier: GPL-2.0 */
/* open_vpd internals shared by its source files (kernel only). */
#ifndef VPD_INT_H
#define VPD_INT_H

#include <linux/mutex.h>
#include <linux/types.h>
#include <linux/wait.h>
#include <linux/atomic.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <linux/version.h>
#include <kflow_common/vpd.h>
#include <kflow_common/em.h>
#include <kflow_common/gs.h>
#include <kflow_common/ms.h>
#include <comm/log.h>
#include "vpd_lib.h"


/*
 * A command's argument: the caller's structure in user memory, or one a
 * front (vpd_compat.c, NA51068's vpd_abi68.c) converted into kernel memory
 * in the native layout (vpd_kernel_ioctl()). Only the structure itself is
 * read and written through vpd_arg_in() / vpd_arg_out(): every pointer
 * inside it (bitstreams, pictures, lines, tables, strings) names the
 * caller's user memory and is reached with copy_{from,to}_user() under the
 * caller's own address limit, which nothing here raises, so a kernel
 * address there fails as it does from user space. The arrays VPD_POLL and
 * the multi copies point to (poll_objs, multi_bs) are converted by the
 * fronts as well: they come in "array" and those pointers are not
 * followed; a vpe group a front converted is one array (the structure).
 */
typedef struct {
	union {
		void __user *user;
		void *kernel;
	};
	void *array;		/* kernel: the converted array of VPD_POLL / the multi copies */
	bool is_kernel;
} vpd_arg_t;

static inline vpd_arg_t vpd_uarg(void __user *u)
{
	vpd_arg_t a = { .user = u };

	return a;
}

static inline vpd_arg_t vpd_karg(void *k, void *array)
{
	vpd_arg_t a = { .kernel = k, .array = array, .is_kernel = true };

	return a;
}

/* the argument from its offs'th byte on */
static inline vpd_arg_t vpd_arg_at(vpd_arg_t a, size_t offs)
{
	if (a.is_kernel)
		a.kernel = a.kernel ? (char *)a.kernel + offs : NULL;
	else
		a.user = (char __user *)a.user + offs;
	return a;
}

/* the array the structure points to by user (poll_objs, multi_bs) */
static inline vpd_arg_t vpd_arg_array(vpd_arg_t a, unsigned long user)
{
	return a.is_kernel ? vpd_karg(a.array, NULL) : vpd_uarg((void __user *)user);
}

/* the pointer's value (VPD_CLEAR_ALL_BLK passes a number) */
static inline unsigned long vpd_arg_value(vpd_arg_t a)
{
	return a.is_kernel ? (unsigned long)a.kernel : (unsigned long)a.user;
}

/* 0, or -EFAULT */
static inline int vpd_arg_in(void *dst, vpd_arg_t a, size_t n)
{
	if (!a.is_kernel)
		return copy_from_user(dst, a.user, n) ? -EFAULT : 0;
	if (!a.kernel)
		return -EFAULT;
	memcpy(dst, a.kernel, n);
	return 0;
}

static inline int vpd_arg_out(vpd_arg_t a, const void *src, size_t n)
{
	if (!a.is_kernel)
		return copy_to_user(a.user, src, n) ? -EFAULT : 0;
	if (!a.kernel)
		return -EFAULT;
	memcpy(a.kernel, src, n);
	return 0;
}

/*
 * A pointer in a structure: n bytes of the caller's user memory (no kernel
 * address), as copy_{from,to}_user() will find them. Checked before a job
 * is taken, so that a bad one leaves the job where it was.
 */
#if LINUX_VERSION_CODE < KERNEL_VERSION(5, 0, 0)
#define vpd_user_ok(p, n)	access_ok(VERIFY_WRITE, (const void __user *)(p), (n))
#else
#define vpd_user_ok(p, n)	access_ok((const void __user *)(p), (n))
#endif

/*
 * A 32-bit caller's command vpd_compat.c converted (in kernel memory). A
 * 32-bit caller's own native-numbered command (the compat fallback) comes
 * from user memory and is not one.
 */
#ifdef CONFIG_COMPAT
#include <linux/compat.h>
#define vpd_arg_converted(a)	((a).is_kernel && in_compat_syscall())
#else
#define vpd_arg_converted(a)	false
#endif

/* module parameters (vpd_main.c) */
extern int max_channels;
extern unsigned int apply_num;
extern unsigned int gmlib_dbgmode, gmlib_dbglevel, vpd_dbglevel, quiet;
extern int destroy_timeout;
extern int debug_user;
extern unsigned int datain_engines, datain_minors, dataout_engines, dataout_minors;
extern unsigned int dataout_video_timeout_ms, dataout_au_timeout_ms;

#define vpd_err(fmt, ...) do { \
	pr_err("vpd: " fmt, ##__VA_ARGS__); \
	printm("VP", "[err] " fmt, ##__VA_ARGS__); \
} while (0)
#define vpd_dbg(fmt, ...) do { \
	if (vpd_dbglevel) \
		printm("VP", fmt, ##__VA_ARGS__); \
} while (0)

extern struct mutex vpd_lock;		/* graphs, pools, fd table */

/* vpd_main.c */
int vpd_send_sig(vpd_sig_info_t *sig);

/* vpd_graph.c */
int vpd_graph_init(void);
void vpd_graph_exit(void);
/* vpd_lock held: deletes the replaced versions gs has done with; how many are left */
int vpd_graph_retire(void);
long vpd_ioctl_graph(unsigned int cmd, vpd_arg_t arg);
unsigned int vpd_em_fd(unsigned int em_type, int chip, int engine, int minor);
int vpd_proc_graph_show(struct seq_file *m, void *v);
int vpd_entity_notify(enum notify_type type, int fd);

/* vpd_mem.c */
long vpd_ioctl_mem(unsigned int cmd, vpd_arg_t arg);
void *vpd_pool_handle(unsigned int type, unsigned int ddr);
void *vpd_pool_layout(unsigned int type, unsigned int ddr);
int vpd_pool_hybrid_id(unsigned int type);
void vpd_mem_exit(void);
int vpd_proc_pool_show(struct seq_file *m, void *v);

/* vpd_usr.c */
#define VPD_MAX_VPE_GROUP	16	/* a vpe trigger group, at most (a front converts as many) */
int vpd_usr_init(void);
void vpd_usr_exit(void);
long vpd_ioctl_usr(unsigned int cmd, vpd_arg_t arg);

/* vpd_queue.c (exported) */
void *vg_create_queue(void);
int vg_destroy_queue(void *q);
int vg_put_to_queue(void *q, int type, void *data);
int vg_skip_to_queue(void *q, int type);
int vg_get_from_queue(void *q, int *type, void **data, int wait_ms);
int vg_add_count_to_queue(void *q);
int vg_del_count_to_queue(void *q);
int vg_get_count_of_queue(void *q, unsigned int *todo, unsigned int *done);
int is_vg_queue_empty(void *q);
int vg_clear_queue(void *q);
int vpd_queue_valid(void *q);	/* a queue of this module, not destroyed */
void vpd_queue_exit(void);

/* vpd_dt.c (dt_* exported) */
enum dt_type_tag {
	DT_UNKNUWN_TYPE,
	DT_DATAIN_TYPE,
	DT_DATAOUT_TYPE,
	DT_DISPLAY_TYPE,
};
enum dt_type_tag dt_get_type(int fd);
int dt_init(enum dt_type_tag dt_type);
void dt_deinit(enum dt_type_tag dt_type);
unsigned int dt_acquire(unsigned int fd);
unsigned int dt_dequire(unsigned int fd);
unsigned int dt_next_win_size(unsigned int fd, int *p_bs_len, int *p_extra_len, int *keyframe);
int dt_get(unsigned int fd, void *binfo);
int dt_put(unsigned int fd, void *binfo, int status);
void dt_set_fps(unsigned int fd, int fps, int buf_nr);
int vpd_dt_proc_show(struct seq_file *m, void *v);
int vpd_dt_free_by_time(unsigned int fd, unsigned long long ts);
/* arrival queues (vpd_dt.c): every job, datain / dataout ones, an fd's (hashed) */
#define VPD_DTQ_ANY	0
#define VPD_DTQ_IN	1
#define VPD_DTQ_OUT	2
#define VPD_DTQ_FD0	3
void vpd_dt_waitq_init(void);
int vpd_dtq_fd(unsigned int fd);
unsigned int vpd_dtq_gen(int q);
wait_queue_head_t *vpd_dtq_wq(int q);

/* vpd_disp.c */
long vpd_ioctl_disp(unsigned int cmd, vpd_arg_t arg);
void vpd_disp_applied(void);
void vpd_disp_wait_painter(void);
void vpd_disp_exit(void);
const vpd_lcd_sys_info_t *vpd_lcd_info(unsigned int lcd);

/* vpd_vgbuf.c */
long vpd_ioctl_vgbuf(unsigned int cmd, vpd_arg_t arg);
void vpd_vgbuf_exit(void);

/* vpd_data.c */
long vpd_ioctl_data(unsigned int cmd, vpd_arg_t arg);
void vpd_data_proc_show(struct seq_file *m);
/* the em fd of a line's dataout (which 0), datain (1) or decoder (2); 0 if none */
unsigned int vpd_channel_fd(int id, int line_idx, int which);

/* vpd_graph.c: VPD_SET_GRAPH refuses descriptions of this length or more */
unsigned int vpd_graph_max_len(unsigned int type);

/* vpd_main.c: the native handler, from user memory */
long vpd_native_ioctl(struct file *file, unsigned int cmd, unsigned long arg);
/*
 * The same on a structure a front converted into kernel memory (vpd_arg_t;
 * array: VPD_POLL's objects, the multi copies' entries, else NULL)
 */
long vpd_kernel_ioctl(struct file *file, unsigned int cmd, void *k, void *array);

/* vpd_compat.c: 32-bit callers on the AArch64 kernel (CONFIG_COMPAT) */
long vpd_compat_ioctl(struct file *file, unsigned int cmd, unsigned long arg);
int vpd_compat_check(void);

/* vplib exports (vpd_lib.c, vpd_main.c) */
int vplib_adjust_din_timestamp_base(int fd, int graph_idx, vplibTimeval_t *timeval);

#endif
