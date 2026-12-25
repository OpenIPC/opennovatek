/* SPDX-License-Identifier: GPL-2.0 */
/* open_em internals, shared by em_*.c */
#ifndef EM_INT_H
#define EM_INT_H

#include <linux/list.h>
#include <linux/rbtree.h>
#include <linux/spinlock.h>
#include <comm/log.h>
#include <kflow_common/em.h>
#include "em_prop.h"
#include "em_type.h"

#define EM_VERSION	"v3.15"

/* ---- logging: errors to the kernel log and the printm ring, flow at levels ---- */

extern unsigned int em_log_level;

#define em_err(fmt, ...) do { \
	pr_err("em: " fmt, ##__VA_ARGS__); \
	printm("EM", fmt, ##__VA_ARGS__); \
} while (0)
#define em_log(level, fmt, ...) do { \
	if (em_log_level >= (level)) \
		printm("EM", fmt, ##__VA_ARGS__); \
} while (0)

/* ---- entity types ---- */

struct em_param;

struct em_type {
	int index;			/* bit (MS_EM << index) in buffer bitmaps */
	int type;			/* TYPE_* */
	int realtime;			/* completions in a tasklet (else the callback thread) */
	int max_p;			/* properties per em_set_param() data */
	int drv_sz;			/* em_set_param() data size */
	int has_binfo;			/* em_get_bufinfo() answers */
	/* em_set_param(): data to properties; NULL: em_set_param() not supported */
	int (*build_property)(const struct em_type *t, struct em_param *d, int pch);
	/* em_set_property(): properties back into the data */
	void (*build_data)(const struct em_type *t, struct em_param *d);
	/* the job's input properties from its version's parameters */
	int (*prepare_job_in)(struct video_entity_job_t *job);
	/* the properties a finished job passes downstream in out_buf.buf[0].buf_prop */
	int (*merge_buf_out)(struct video_entity_job_t *job);
	/* video_preprocess()/video_postprocess() */
	int (*preprocess)(struct video_entity_job_t *job, void *param);
	int (*postprocess)(struct video_entity_job_t *job, void *param);
};

const struct em_type *em_type_find(int type);

/* em_set_param()/em_set_property() data of one fd and version */
struct em_param {
	struct list_head list;
	int ver;
	struct video_properties_t user_prop;
	int count;
	unsigned char drv[];		/* drv_sz bytes, then the property array */
};

/* ---- per fd ---- */

struct em_process {			/* a queued pre/postprocess hook */
	struct list_head list;
	int high_priority;
	em_process_fn func;
	void *priv;
};

struct em_notify {
	unsigned int total;
	unsigned int interval;
};

struct em_container {
	struct rb_node node;
	unsigned int fd;
	struct video_entity_t *entity;
	struct list_head pre_list;	/* em_process, under em_process_lock */
	struct list_head post_list;
	struct list_head params;	/* em_param, under em_param_lock */
	unsigned long long last_root_time;
	unsigned int sync_target_fd;
	struct em_container *sync_target;
	long long sync_threshold;
	struct em_container *latency_target;
	unsigned long long latest_src_root_time;
	struct em_notify notify[VG_NOTIFY_TYPE_COUNT];
	int ongoing_callback;		/* under em_cb_lock */
	int ongoing_putjob;		/* under em_pj_lock */
	int list_count;			/* jobs waiting for the putjob thread */
	int put_job_count;		/* jobs at the entity */
	struct video_entity_job_t *last_put;	/* the newest job at the entity, under em_stat_lock */
	int fail_count;
	struct em_callback_func cb;	/* user jobs: from the last em_user_putjob() */
};

/* ---- buffer reservations ---- */

#define EM_BUF_MAGIC	0xabab0916

struct em_buf_handle {
	unsigned int magic;
	int dir;			/* 0 in, 1 out */
	int index;			/* 0 both buffers, 1 buf[0], 2 buf[1] */
	unsigned int fd;
	unsigned int jid;
	unsigned int pa;
	int bypass;			/* nothing was reserved */
	int in_use;
	struct video_bufinfo_t buf_info;	/* pa and ddr of the buffers */
	struct list_head list;
	struct em_container *container;
	int user_reserve;		/* through the user job's reserve_buf */
	int ms_reserve;			/* a user job's buf[0], in ms under bitmap */
	int (*free_buf)(unsigned int addr_pa, int ddr_id);	/* its free_buf */
	unsigned int bitmap;
};

/* ---- shared state ---- */

struct em_caches {
	void *container, *param, *job, *process, *out_prop, *in_prop, *buf_prop, *buf_handle;
};
extern struct em_caches em_cache;

#define EM_IN_PROP_BYTES	1280	/* 32 properties, then up to 1024 bytes of extra data */
#define EM_EXTRA_OFFSET		(MAX_PROCESS_PROPERTIES * 8)
#define EM_PROP_BYTES		(MAX_PROCESS_PROPERTIES * 8)
#define EM_PARAM_BYTES		2048

extern spinlock_t em_entity_lock;	/* entity list and ch_used */
extern spinlock_t em_ops_lock;		/* calls into an entity's ops */
extern spinlock_t em_container_lock;	/* the containers' rb trees */
extern spinlock_t em_param_lock;
extern spinlock_t em_process_lock;
extern spinlock_t em_stat_lock;		/* put_job_count, fail_count */
extern struct list_head em_entities;
extern struct list_head em_buf_handles;
extern spinlock_t em_buf_lock;
extern struct buffer_operations em_buf_ops;
extern struct vpd_operations *em_vpd_ops;
extern int em_preprocess_enabled, em_postprocess_enabled;
extern unsigned int em_notify_counts[VG_NOTIFY_TYPE_COUNT];

static inline struct list_head *entity_link(struct video_entity_t *e)
{
	return (struct list_head *)&e->entity_list;
}

#define entity_of(l) container_of((struct em_list *)(l), struct video_entity_t, entity_list)
/* under em_entity_lock */
#define for_each_entity(e, l) \
	for ((l) = em_entities.next; (l) != &em_entities && ((e) = entity_of(l)); (l) = (l)->next)

static inline struct rb_root *entity_root(struct video_entity_t *e)
{
	return (struct rb_root *)&e->root_node;
}

static inline const struct em_type *entity_type(struct video_entity_t *e)
{
	return e->func;
}

static inline struct list_head *job_pj_link(struct video_entity_job_t *j)
{
	return (struct list_head *)&j->putjob_list;
}

static inline struct list_head *job_cb_link(struct video_entity_job_t *j)
{
	return (struct list_head *)&j->callback_list;
}

/* em_entity.c */
struct video_entity_t *em_entity_by_fd(unsigned int fd);
struct em_container *em_container_get(struct video_entity_t *e, unsigned int fd, bool create);
void em_containers_free(struct video_entity_t *e);
struct em_param *em_param_find(struct em_container *c, int ver);
int em_entity_init(void);
void em_entity_exit(void);

/* em_job.c */
int em_job_init(void);
void em_job_exit(void);
int em_callback(void *job);
void em_run_process(struct video_entity_job_t *job, bool post);
void em_buf_handles_free(void);

/* em_user.c */
int em_user_callback(void *job);
void em_user_free_jobs(struct video_entity_job_t *job);

/* em_type.c */
int em_type_build(const struct em_type *t, struct em_param *d, int pch);
void em_type_build_data(const struct em_type *t, struct em_param *d);
int em_type_prepare(struct video_entity_job_t *job);
int em_type_merge(struct video_entity_job_t *job);
int em_type_preprocess(struct video_entity_job_t *job, void *param);
int em_type_postprocess(struct video_entity_job_t *job, void *param);

/* em_main.c */
int em_proc_init(void);
void em_proc_exit(void);

#endif
