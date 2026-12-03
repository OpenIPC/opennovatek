/* SPDX-License-Identifier: GPL-2.0 */
/* open_usr_proc internals shared by its source files. */
#ifndef USR_INT_H
#define USR_INT_H

#include <linux/printk.h>
#include <comm/log.h>
#include "usr_build.h"

#define USR_LOG_NONE	0
#define USR_LOG_FLOW	1
#define USR_LOG_DETAIL	2

extern int user_trigger_log_level;

/* errors go to the printm log (/proc/videograph/...) and the kernel log */
#define usr_err(fmt, ...) do {					\
		printm("TR", fmt, ##__VA_ARGS__);		\
		pr_err("usr_proc: " fmt, ##__VA_ARGS__);	\
	} while (0)
#define usr_flow(fmt, ...) do {					\
		if (user_trigger_log_level >= USR_LOG_FLOW)	\
			printm("TR", fmt, ##__VA_ARGS__);	\
	} while (0)
#define usr_detail(fmt, ...) do {				\
		if (user_trigger_log_level >= USR_LOG_DETAIL)	\
			printm("TR", fmt, ##__VA_ARGS__);	\
	} while (0)

/* usr_em.c: em.ko and ms.ko taken at run time */
int usr_mem_init(void);
void usr_mem_exit(void);
struct video_user_work_t *usr_work_alloc(void);
void usr_work_free(struct video_user_work_t *w);
h26x_param_set *usr_h26x_alloc(void);
void usr_h26x_free(h26x_param_set *set);

/* true once em_* are resolved; tries again on every call until then */
bool usr_em_ready(void);
unsigned int usr_em_alloc_fd(int type, int chip, int engine, int minor);
int usr_em_free_fd(unsigned int fd);
int usr_em_signal(int fd, int sig, void *param);
int usr_em_stopjob(int fd);
int usr_em_putjob(struct video_user_work_t *w);

#endif /* USR_INT_H */
