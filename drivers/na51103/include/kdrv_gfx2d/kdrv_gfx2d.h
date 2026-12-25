/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Common part of the 2D engine drivers (open_kdrv_ssca, open_kdrv_age)
 * and their one user, open_kflow_gfx: the job head kflow_gfx hands to
 * ssca_drv_ctl_put_job() / age_drv_ctl_put_job(), and the status values.
 *
 * The layouts are the vendor modules' (kflow_gfx.ko, kdrv_ssca.ko,
 * kdrv_age.ko of the Xiongmai NA51103 build): a 0x28-byte head from the
 * "SSCA_flow_job_head" / "AGE_flow_job_head" ms caches, its job
 * configurations linked through cfg_list. Plain C types: the header also
 * builds on the host (tests). docs/gfx2d.md has the whole flow.
 */
#ifndef _KDRV_GFX2D_KDRV_GFX2D_H_
#define _KDRV_GFX2D_KDRV_GFX2D_H_

#ifdef __KERNEL__
#include <linux/list.h>
#include <linux/types.h>
#else
#include <stdint.h>
struct list_head {
	struct list_head *next, *prev;
};
#endif

/* put_job() results (the vendor's job state names, 7 "OK" and 6 "ERR") */
#define GFX2D_PUT_JOB_OK	7
#define GFX2D_PUT_JOB_ERR	6

/* state of one job configuration (cfg->status), "IDLE".."OK" in the vendor's tables */
enum gfx2d_job_sts {
	GFX2D_STS_IDLE = 0,
	GFX2D_STS_QUEUE = 1,
	GFX2D_STS_PROC = 2,
	GFX2D_STS_PEND = 3,
	GFX2D_STS_DONE = 4,	/* the engine finished it */
	GFX2D_STS_FLUSH = 5,
	GFX2D_STS_ERR = 6,	/* bad parameters, or the engine timed out */
};

struct gfx2d_job_head;
typedef void (*gfx2d_job_cb)(struct gfx2d_job_head *head);

/*
 * One put_job() call: job_num configurations on cfg_list, all for one
 * engine. The driver sets every cfg's status (DONE or ERR) and then calls
 * callback(head) once, from its worker thread (never from put_job's caller
 * when put_job returns GFX2D_PUT_JOB_OK). cb_sts, flags and node belong to
 * the caller (kflow_gfx); the driver never touches them.
 */
struct gfx2d_job_head {
	uint32_t chip;			/* 0x00 chip id (0) */
	uint32_t eng;			/* 0x04 engine id (0) */
	uint32_t job_id;		/* 0x08 caller's sequence number */
	uint16_t job_num;		/* 0x0c entries on cfg_list */
	uint16_t flags;			/* 0x0e caller's (vendor: padding) */
	struct list_head cfg_list;	/* 0x10 the configurations */
	gfx2d_job_cb callback;		/* 0x18 required */
	int32_t cb_sts;			/* 0x1c caller's: 1 pending, 2 done, -1 failed */
	struct list_head node;		/* 0x20 caller's */
};

#endif /* _KDRV_GFX2D_KDRV_GFX2D_H_ */
