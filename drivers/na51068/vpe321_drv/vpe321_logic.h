/* SPDX-License-Identifier: GPL-2.0 */
/*
 * VPE321 (NA51068's scaler): the hardware-independent part of the open
 * driver, built in the kernel module and in the host test.
 *
 *   job (struct vpe321_config_s, kflow_vpe's)
 *     -> checks (vpe321_job_check)
 *     -> register image (struct vpe321_cfg, one int per field)
 *     -> link-list commands (register writes, vendor order)
 *
 * See ../docs/vpe321.md.
 */
#ifndef VPE321_LOGIC_H
#define VPE321_LOGIC_H

#include <kdrv_videoprocess/vpe321_drv.h>
#include "vpe321_cfg.h"

#define VPE321_REG_GLOCTL	0x000
#define VPE321_REG_LLADDR	0x300
#define VPE321_REG_INTS		0x400	/* status, write 1 to clear */
#define VPE321_REG_INTEN	0x404
#define VPE321_REG_STATUS	0x410
#define VPE321_REG_VERSION	0x414
#define VPE321_GLOCTL_RESET	(1u << 0)
#define VPE321_GLOCTL_DMA0_DIS	(1u << 1)
#define VPE321_GLOCTL_LLFIRE	(1u << 31)
#define VPE321_INT_FRAME_DONE	(1u << 0)
#define VPE321_INT_LL_DONE	(1u << 2)
#define VPE321_INT_ERRORS	0x1a	/* LL error, DMA0 / DMA1 error */
#define VPE321_INT_MD_TAMPER	(1u << 8)
#define VPE321_INT_MD_SCENE	(1u << 9)

/* link-list commands: 64 bits, low word (value) first */
#define VPE321_LL_WRITE(reg)	(0x8f000000u | (reg))	/* all byte enables */
#define VPE321_LL_NEXT(pa)	(0x20000000u | ((u32)(pa) >> 24))
#define VPE321_LL_NEXT_LO(pa)	((u32)(pa) << 8)
#define VPE321_LL_CMDS		(12 * 1024 / 8)	/* one job's list: 12 KiB */

/* a register field: offset, lowest bit, width, the int of the block it takes */
struct vpe321_fld {
	u16 reg;
	u8 lsb;
	u8 width;
	s16 src;		/* -1: always 0 */
};

#define VPE321_TABLES(X) \
	X(ctl_global, 34) X(glo_size, 16) X(ctl_pipe, 16) X(col_size, 12) \
	X(pal, 24) X(mrnr, 39) X(shp, 28) X(edge_smooth, 10) X(tmnr, 117) \
	X(md, 64) X(mask, 174) X(dma, 29) X(res_ctl, 19) X(res_size, 10) \
	X(sca, 19) X(res_tc, 2) X(res_sca_crop, 2) X(res_col_size, 13)
#define VPE321_DECLARE_TABLE(name, n) extern const struct vpe321_fld vpe321_##name##_flds[n];
VPE321_TABLES(VPE321_DECLARE_TABLE)

/* a job's list as it is built: pairs of words, value then command */
struct vpe321_ll {
	u32 *w;
	int n;			/* words used */
	int max;		/* words available */
};

/* kdrv_vpe321_get(): the columns a picture needs; 0, -1 or -2 (vendor's) */
int vpe321_column_cal(struct col_info_get_s *q);

/*
 * The vendor's per-job check (vpe321_drv_job_check): 0 or -1. Messages go
 * through vpe321_log (NULL: quiet).
 */
extern void (*vpe321_log)(const char *fmt, ...);
int vpe321_job_check(const struct vpe321_config_s *job);

/*
 * Turns one checked job into its register writes, appended to ll; cfg is
 * the register image, cleared once per job list (as the vendor does: some
 * fields carry over between the jobs of a list). seed[3] are the TMNR
 * dither seeds (random). Returns 0, -1 when the whole list must be given
 * up (the vendor's hardware checks), -2 when ll is full.
 */
int vpe321_job_build(struct vpe321_cfg *cfg, const struct vpe321_config_s *job,
		     struct vpe321_ll *ll, const u32 seed[3]);

#endif
