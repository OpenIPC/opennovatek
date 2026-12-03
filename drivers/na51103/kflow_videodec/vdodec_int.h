/* SPDX-License-Identifier: GPL-2.0 */
/* open_kflow_videodec: shared state of vdodec_main.c, vdodec_ioctl.c, vdodec_proc.c */
#ifndef _KFLOW_VIDEODEC_VDODEC_INT_H_
#define _KFLOW_VIDEODEC_VDODEC_INT_H_

#include <linux/list.h>
#include <linux/spinlock.h>
#include <comm/log.h>
#include "vdodec_prop.h"

#define VDODEC_VER		0x01001e00	/* the vendor NBD build's */
#define VDODEC_MAX_CHN		VDODEC_CHN_PER_CHIP
#define VDODEC_CHANNELS		(VDODEC_MAX_CHIP * VDODEC_MAX_CHN)
#define VDODEC_ITEMS		(VDODEC_CHANNELS * 4)

extern int vdodec_log_level;
extern int vdodec_dump_bs;

#define vd_err(fmt, ...) do { \
	pr_err("[VD]" fmt, ##__VA_ARGS__); \
	printm("VD", fmt, ##__VA_ARGS__); \
} while (0)
#define vd_log(level, fmt, ...) do { \
	if (vdodec_log_level >= (level)) \
		printm("VD", fmt, ##__VA_ARGS__); \
} while (0)

enum vdodec_job_state {
	VDODEC_JOB_INIT,
	VDODEC_JOB_PUTJOB,
	VDODEC_JOB_TRIGGERED,
	VDODEC_JOB_CALLBACK_DONE,
};

/* one job handed to a kdrv */
struct vdodec_item {
	struct video_entity_job_t *job;
	struct list_head list;		/* on its chip's in-flight list */
	unsigned int job_id;
	unsigned int chip;
	unsigned int chn;
	int used;
	int state;			/* enum vdodec_job_state */
	unsigned int ref_pa;		/* H.26x: out buffer pa, the reserve key */
	unsigned int fd;
	int codec;
	void *res_out;			/* video_reserve_buffer() handle */
	union {
		KDRV_VDODEC_H26X_DATA h26x;
		KDRV_VDOJPGD_PARAM jpeg;
	} d;
};

/* a decoder channel (fd minor) */
struct vdodec_chn {
	unsigned int kdrv_id;		/* kdrv handle, 0: none */
	unsigned int chip;
	unsigned int chn;
	unsigned int job_fd;
	int codec;
	unsigned int user_flag;		/* last property 0x40c */
	union {				/* last parameters given to the kdrv */
		KDRV_VDODEC_H26X_PARAM h26x;
		KDRV_VDOJPGD_PARAM jpeg;
	} set;
	union {				/* last results */
		KDRV_VDODEC_H26X_CB_DATA h26x;
		KDRV_VDOJPGD_RESULT jpeg;
	} cb;
	unsigned int cur_ref;
	unsigned int max_ref;
};

struct vdodec_chip_list {
	struct list_head head;
	spinlock_t lock;
};

extern struct vdodec_chn *vdodec_chns;
extern struct vdodec_chip_list vdodec_chip_lists[VDODEC_MAX_CHIP];
extern spinlock_t vdodec_chn_lock;

struct vdodec_chn *vdodec_chn_of(unsigned int chip, unsigned int chn);

/* the JPEG half of kdrv_jpg.ko, taken at run time */
struct vdodec_jpeg_ops {
	INT32 (*open)(UINT32 chip, UINT32 engine);
	INT32 (*close)(UINT32 handle);
	INT32 (*trigger)(UINT32 handle, VOID *param, VOID *user_data);
	INT32 (*get)(UINT32 handle, KDRV_VDODEC_GET_PARAM_ID id, VOID *param);
	INT32 (*set)(UINT32 handle, KDRV_VDODEC_SET_PARAM_ID id, VOID *param);
};
const struct vdodec_jpeg_ops *vdodec_jpeg(void);

int vdodec_proc_init(void);
void vdodec_proc_exit(void);
int vdodec_ioctl_init(void);
void vdodec_ioctl_exit(void);

#endif
