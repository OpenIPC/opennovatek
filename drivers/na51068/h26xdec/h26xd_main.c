// SPDX-License-Identifier: GPL-2.0
/* Shared with NA51103 */
#include "../../na51103/h26xdec/h26xd_main.c"

/*
 * NA51068's parameter names (vendor h26xdec.ko 0x00102b00): its debug
 * knobs are NA51103's under shorter names; the rest is accepted for
 * vg_boot.sh-style command lines and not used.
 */
module_param_named(dbglevel, h26xd_dbglevel, int, 0644);
MODULE_PARM_DESC(dbglevel, "log message level");
module_param_named(dbgpos, h26xd_dbgpos, int, 0644);
module_param_named(dbg_mode, h26xd_dbg_mode, int, 0644);
static int h264d_ignore_dec_err_flag, h26xd_ignore_ad_err_flag;
static uint h26xd_sw_gate;
module_param(h264d_ignore_dec_err_flag, int, 0644);
MODULE_PARM_DESC(h264d_ignore_dec_err_flag, "accepted, not used: concealed pictures are output");
module_param(h26xd_ignore_ad_err_flag, int, 0644);
MODULE_PARM_DESC(h26xd_ignore_ad_err_flag, "accepted, not used");
module_param(h26xd_sw_gate, uint, 0644);
MODULE_PARM_DESC(h26xd_sw_gate, "accepted, not used: the clocks stay on while loaded");
