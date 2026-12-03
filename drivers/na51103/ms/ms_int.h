/* SPDX-License-Identifier: GPL-2.0 */
/* open_ms: internal interfaces between ms_main.c and ms_pool.c */
#ifndef MS_INT_H
#define MS_INT_H

extern int ms_dbg_level;

/* /dev/ms ioctl */
long ms_pool_ioctl(unsigned int cmd, unsigned long arg);

#endif
