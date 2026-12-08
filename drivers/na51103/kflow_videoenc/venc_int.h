/* SPDX-License-Identifier: GPL-2.0 */
/* open_kflow_videoenc internals: engines, channels, jobs. */
#ifndef _VENC_INT_H_
#define _VENC_INT_H_

#include <linux/list.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>
#include <linux/mutex.h>
#include <kflow_videoenc/kflow_videoenc_h26x.h>
#include "venc_map.h"

#define VENC_JOB_MAGIC		0x87878877	/* as the vendor's job items */
#define VENC_MASK_WINS		8
#define VENC_ST_TMNR_EN		(1u << 0)
#define VENC_ST_TMNR		(1u << 1)
#define VENC_ST_MASK_PAL	(1u << 2)
#define VENC_ST_MOSAIC		(1u << 3)
#define VENC_ST_RGB2YUV		(1u << 4)
#define VENC_OSG_WINS		8	/* as the vendor: osg_max_num */

enum venc_job_state {
	VJ_INIT = 0,		/* "init" */
	VJ_QUEUED,		/* "vg_putjob" */
	VJ_PREPARE,		/* "prepare_trigger" */
	VJ_TRIGGERED,		/* "triggered" */
	VJ_DONE,		/* "callback_done" */
};

struct venc_engine;

struct venc_chn {
	struct venc_engine *eng;
	unsigned int chip, minor;
	unsigned int fd;		/* the em fd last seen, 0 none */
	int kdrv_id;
	int opened;			/* kdrv channel open */
	int inited;			/* VDOENC_SET_INIT done */
	int busy;			/* a job is with the hardware */
	int stopping;
	unsigned int warned;		/* features kdrv refused, logged once */
	/* H.26x */
	struct venc_h26x_cfg cfg;
	FD_H26XENC_EN_INFO tmnr_en;
	H26XENC_TMNR_PARAM tmnr;
	H26XENC_MASK_WIN mask_win[VENC_MASK_WINS];
	H26XENC_MASK_PALETTE_TABLE mask_pal;
	H26XENC_MASK_MOSAIC_BLOCK mosaic;
	H26XENC_OSG_RGB2YUV rgb2yuv;
	H26XENC_OSG_WIN osg_win[VENC_OSG_WINS];
	unsigned int stored;		/* VENC_ST_*: settings given through /dev/videoenc */
	unsigned int mask_set, osg_set;	/* windows given, by index */
	/* JPEG */
	struct venc_jpeg_in jin;
	KDRV_VDOJPGE_RC jrc;		/* the rate control last set, valid with jrc_set */
	int jrc_set;
	/* statistics, /proc */
	unsigned int jobs, done, failed;
	unsigned int last_job_id, last_bs_len;
};

struct venc_job {
	struct list_head node;
	u32 magic;
	enum venc_job_state state;
	struct video_entity_job_t *job;
	struct venc_chn *chn;
	int preprocessed;
	/*
	 * video_postprocess()'s argument: for H.26x, em's h26x postprocess
	 * takes it as the bitstream length it completes the job's output
	 * buffer with (the vendor's h26xenc_vg_callback passes the length,
	 * 1024 for a failed or empty picture); 0 for JPEG.
	 */
	unsigned long post_param;
	int on_hw;			/* taken by the work item: its channel is busy */
	union {
		KDRV_VDOENC_FRAME frame;	/* H.26x: handed to kdrv_videoenc_trigger */
		KDRV_VDOJPGE_PARAM jparam;
	};
};

struct venc_engine {
	const char *name;		/* "h26x" / "jpeg" */
	const char *tag;		/* printm module: "VE" / "JE" */
	struct video_entity_t entity;
	struct video_entity_ops_t ops;
	unsigned int max_chip, max_chn;
	struct venc_chn *chns;
	spinlock_t lock;		/* queue, busy flags */
	struct list_head queue;		/* jobs not yet with the hardware */
	struct list_head active;	/* jobs with the hardware */
	struct work_struct work;
	struct mutex cfg_lock;		/* channel open/close/setup */
	int log_level;			/* 0 none, 1 flow, 2 detail */
	int registered;
	/* engine specific */
	int (*start)(struct venc_job *j);	/* work context: < 0 fails the job */
	int (*open)(struct venc_chn *c);
	void (*close)(struct venc_chn *c);
	void (*stop)(struct venc_chn *c);
};

extern struct venc_engine venc_h26x, venc_jpeg;
extern int kflow_venc_dbg_bs;
extern struct workqueue_struct *venc_wq;

#define venc_log(e, lvl, fmt, ...) do { \
	if ((e)->log_level >= (lvl)) \
		printm((char *)(e)->tag, fmt, ##__VA_ARGS__); \
} while (0)

#define venc_err(e, fmt, ...) do { \
	printm((char *)(e)->tag, fmt, ##__VA_ARGS__); \
	pr_err("kflow_videoenc: %s: " fmt, (e)->name, ##__VA_ARGS__); \
} while (0)

/* venc_flow.c: what both engines share */
int venc_engine_init(struct venc_engine *e, int type, const char *entity_name);
void venc_engine_exit(struct venc_engine *e);
struct venc_chn *venc_chn_of(struct venc_engine *e, unsigned int fd);
void venc_job_done(struct venc_job *j, int ok);
int venc_stop_fd(struct venc_engine *e, unsigned int fd);
int venc_chn_open(struct venc_chn *c, unsigned int fd);
void venc_chn_close(struct venc_chn *c);

/* venc_h26x.c, venc_jpeg.c */
int venc_h26x_setup(void);
int venc_jpeg_setup(void);
long venc_h26x_ioctl(unsigned int cmd, void __user *arg);
long venc_h26x_osg_win(int set, FD_H26XENC_OSG_WIN *o);

/* venc_proc.c */
int venc_proc_init(void);
void venc_proc_exit(void);

#endif
