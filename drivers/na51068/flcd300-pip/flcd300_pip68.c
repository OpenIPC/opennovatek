// SPDX-License-Identifier: GPL-2.0
/*
 * NA51068's flcd300-pip.ko (2.1.24) parameters that NA51103's does not
 * have: accepted with the vendor's defaults and shown under
 * /sys/module/open_flcd300_pip/parameters, not acted on. The planes'
 * sizes come from the HDAL (LCD300_IOC_SET_MP_INIT) or, without it, from
 * desk_res; run-length GUI decoding and the write-back are not
 * implemented (see the README).
 */
#include <linux/module.h>
#include <linux/moduleparam.h>

static int fb0_state = 1, fb1_state, fb2_state = 1;
module_param(fb0_state, int, 0444);
MODULE_PARM_DESC(fb0_state, "fb0 default state (accepted)");
module_param(fb1_state, int, 0444);
MODULE_PARM_DESC(fb1_state, "fb1 default state (accepted)");
module_param(fb2_state, int, 0444);
MODULE_PARM_DESC(fb2_state, "fb2 default state (accepted)");

#define FB_PARAMS(n)								\
	static int fb##n##_rld;							\
	module_param(fb##n##_rld, int, 0444);					\
	MODULE_PARM_DESC(fb##n##_rld, "fb" #n " support run length decode (accepted)"); \
	static int fb##n##_max_wh[2];						\
	module_param_array(fb##n##_max_wh, int, NULL, 0444);			\
	MODULE_PARM_DESC(fb##n##_max_wh, "max src image width and height (accepted)"); \
	static int fb##n##_src_wh[2];						\
	module_param_array(fb##n##_src_wh, int, NULL, 0444);			\
	MODULE_PARM_DESC(fb##n##_src_wh, "src image width and height (accepted)")
FB_PARAMS(0);
FB_PARAMS(1);
FB_PARAMS(2);
FB_PARAMS(3);

static int dfb_size;
module_param(dfb_size, int, 0444);
MODULE_PARM_DESC(dfb_size, "accepted");
static int vtc_wb;
module_param(vtc_wb, int, 0444);
MODULE_PARM_DESC(vtc_wb, "write-back from the timing generator (accepted, no write-back)");
static int rle_wratio = 100;
module_param(rle_wratio, int, 0444);
MODULE_PARM_DESC(rle_wratio, "run-length buffer ratio (accepted)");
static int max_planes = 3;
module_param(max_planes, int, 0444);
MODULE_PARM_DESC(max_planes, "The number of planes is supported (3)");
static int fb0_fb1_share;
module_param(fb0_fb1_share, int, 0444);
MODULE_PARM_DESC(fb0_fb1_share, "fb0-fb1 share the same frame buffer (accepted)");
static ushort cursor_cp_size;
module_param(cursor_cp_size, ushort, 0444);
MODULE_PARM_DESC(cursor_cp_size, "accepted");
static int dark_level;
module_param(dark_level, int, 0444);
MODULE_PARM_DESC(dark_level, "0 ~ 255 (accepted)");
static int regv_test;
module_param(regv_test, int, 0444);
MODULE_PARM_DESC(regv_test, "accepted");
