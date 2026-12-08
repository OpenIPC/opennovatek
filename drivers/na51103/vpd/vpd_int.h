/* SPDX-License-Identifier: GPL-2.0 */
/* open_vpd internals shared by its source files (kernel only). */
#ifndef VPD_INT_H
#define VPD_INT_H

#include <linux/mutex.h>
#include <linux/types.h>
#include <linux/wait.h>
#include <linux/atomic.h>
#include <kflow_common/vpd.h>
#include <kflow_common/em.h>
#include <kflow_common/gs.h>
#include <kflow_common/ms.h>
#include <comm/log.h>
#include "vpd_lib.h"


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
long vpd_ioctl_graph(unsigned int cmd, void __user *arg);
unsigned int vpd_em_fd(unsigned int em_type, int chip, int engine, int minor);
int vpd_proc_graph_show(struct seq_file *m, void *v);
int vpd_entity_notify(enum notify_type type, int fd);

/* vpd_mem.c */
long vpd_ioctl_mem(unsigned int cmd, void __user *arg);
void *vpd_pool_handle(unsigned int type, unsigned int ddr);
void *vpd_pool_layout(unsigned int type, unsigned int ddr);
int vpd_pool_hybrid_id(unsigned int type);
void vpd_mem_exit(void);
int vpd_proc_pool_show(struct seq_file *m, void *v);

/* vpd_usr.c */
int vpd_usr_init(void);
void vpd_usr_exit(void);
long vpd_ioctl_usr(unsigned int cmd, void __user *arg);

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
extern wait_queue_head_t vpd_dt_wait;
extern atomic_t vpd_dt_gen;

/* vpd_disp.c */
long vpd_ioctl_disp(unsigned int cmd, void __user *arg);
void vpd_disp_applied(void);
void vpd_disp_wait_painter(void);
void vpd_disp_exit(void);
const vpd_lcd_sys_info_t *vpd_lcd_info(unsigned int lcd);

/* vpd_vgbuf.c */
long vpd_ioctl_vgbuf(unsigned int cmd, void __user *arg);
void vpd_vgbuf_exit(void);

/* vpd_data.c */
long vpd_ioctl_data(unsigned int cmd, void __user *arg);
/* the em fd of a line's dataout (which 0), datain (1) or decoder (2); 0 if none */
unsigned int vpd_channel_fd(int id, int line_idx, int which);

/* vpd_graph.c: VPD_SET_GRAPH refuses descriptions of this length or more */
unsigned int vpd_graph_max_len(unsigned int type);

/* vpd_main.c: the native handler (vpd_compat.c runs converted commands through it) */
long vpd_native_ioctl(struct file *file, unsigned int cmd, unsigned long arg);
/*
 * A command vpd_compat.c converted from a 32-bit caller's, run through the
 * native handler from kernel memory (its kcall). A 32-bit caller's own
 * native-numbered command (the compat fallback) comes from user memory and
 * is not one.
 */
#ifdef CONFIG_COMPAT
#include <linux/compat.h>
#include <linux/uaccess.h>
#define vpd_converted_call()	(in_compat_syscall() && uaccess_kernel())
#else
#define vpd_converted_call()	false
#endif

/* vpd_compat.c: 32-bit callers on the AArch64 kernel (CONFIG_COMPAT) */
long vpd_compat_ioctl(struct file *file, unsigned int cmd, unsigned long arg);
int vpd_compat_check(void);

/* vplib exports (vpd_lib.c, vpd_main.c) */
int vplib_adjust_din_timestamp_base(int fd, int graph_idx, vplibTimeval_t *timeval);

#endif
