/* SPDX-License-Identifier: GPL-2.0 */
/* open_ms: internal interfaces between ms_main.c and ms_pool.c */
#ifndef MS_INT_H
#define MS_INT_H

extern int ms_dbg_level;

struct proc_dir_entry;

/* /dev/ms ioctl */
long ms_pool_ioctl(unsigned int cmd, unsigned long arg);
/* a 32-bit caller on the AArch64 kernel (CONFIG_COMPAT) */
long ms_pool_compat_ioctl(unsigned int cmd, unsigned long arg);

/* ms_pool.c: the pools' state and /proc files (fixed_pool_count, ...) */
int ms_pool_init(struct proc_dir_entry *ms_dir, struct proc_dir_entry *fixed,
		 struct proc_dir_entry *varlen);
void ms_pool_exit(void);
void ms_proc_pools_changed(void);

#endif
