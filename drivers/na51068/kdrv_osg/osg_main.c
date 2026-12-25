// SPDX-License-Identifier: GPL-2.0
/*
 * Shared with NA51103 (the same engine and driver interface), with
 * NA51068's job layout (include/kdrv_videoosg/osg_drv_ctl.h: no DDR ids,
 * no address bits 35:32) and its name for the clock gating parameter,
 * osg_sw_gate (NA51103: gating_en).
 */
#define OSG_GATING_PARAM_ELSEWHERE
#include "../../na51103/kdrv_osg/osg_main.c"

module_param_named(osg_sw_gate, gating_en, int, 0644);
MODULE_PARM_DESC(osg_sw_gate, "1 for enable sw auto gating, 0 for always release.");

/* the NA51068 SDK's layout, as the vendor's kdrv_osg.ko 1.02.2 reads it */
static_assert(offsetof(struct osg_drv_job_cfg, dst_img.addr) == 0x04);
static_assert(offsetof(struct osg_drv_job_cfg, dst_img.w) == 0x08);
static_assert(offsetof(struct osg_drv_job_cfg, dst_img.fmt) == 0x0c);
static_assert(offsetof(struct osg_drv_job_cfg, graph.img_addr) == 0x10);
static_assert(offsetof(struct osg_drv_job_cfg, graph.img_w) == 0x18);
static_assert(offsetof(struct osg_drv_job_cfg, graph.src_fmt) == 0x1c);
static_assert(offsetof(struct osg_drv_job_cfg, graph.rot_addr) == 0x24);
static_assert(offsetof(struct osg_drv_job_cfg, graph.fg_alpha) == 0x2c);
static_assert(offsetof(struct osg_drv_job_cfg, graph.color_key_en) == 0x34);
static_assert(offsetof(struct osg_drv_job_cfg, graph.color_key) == 0x36);
static_assert(offsetof(struct osg_drv_job_cfg, graph.pal_tab) == 0x3a);
static_assert(offsetof(struct osg_drv_job_cfg, mask.hollow_bd_size) == 0x1c);
static_assert(offsetof(struct osg_drv_job_cfg, mask.y0) == 0x20);
static_assert(offsetof(struct osg_drv_job_cfg, mask.fg_alpha) == 0x24);
static_assert(offsetof(struct osg_drv_job_cfg, mosaic.block_size) == 0x1c);
static_assert(offsetof(struct osg_drv_job_cfg, sts) == 0x7c);
static_assert(offsetof(struct osg_drv_job_cfg, list) == 0x80);
static_assert(sizeof(struct osg_drv_job_cfg) == 0x88);
static_assert(offsetof(struct osg_drv_job_head, num) == 0x08);
static_assert(offsetof(struct osg_drv_job_head, id) == 0x0c);
static_assert(offsetof(struct osg_drv_job_head, job_list_root) == 0x10);
static_assert(offsetof(struct osg_drv_job_head, callback) == 0x18);
static_assert(sizeof(struct osg_drv_job_head) == 0x1c);
