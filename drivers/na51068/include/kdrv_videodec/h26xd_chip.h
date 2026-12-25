/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51068's differences for open_h26xdec's shared sources (NA51103's
 * header of the same name lists them). From the vendor h26xdec.ko
 * 0x00102b00 (AHB80N16T-LM-V2, NBD80N32RA-KL) and 0x00102b02
 * (AHB80N04R-MH); docs/h26xdec.md here.
 */
#ifndef _KDRV_VIDEODEC_H26XD_CHIP_H_
#define _KDRV_VIDEODEC_H26XD_CHIP_H_

#define H26XD_CHIP_NAME		"NA51068"
/* clk_get() by name; NA51068's APB clock is h26xd_pclk */
#define H26XD_CHIP_CLOCKS	{ "h264d_mclk", "h264d_aclk", "h265d_mclk", "h265d_aclk", "h26xd_pclk" }
/* /proc/videograph/h26xd/<this>: the log level */
#define H26XD_CHIP_PROC_LEVEL	"dbglevel"
/* IMVQ_VDEC_LLReset() writes 1 then 0, without waiting */
#define H26XD_CHIP_LL_RESET_POLL	0
/*
 * The vendor's handler takes an H.264 job from the core's flags
 * (CSL_H264DEC_Get_INT_FLG) and never acknowledges 0x1848, which it
 * clears before each job: the line follows 0x103c & 0x1038.
 */
#define H26XD_CHIP_H264_IRQ_FLG	1
/*
 * probe (imvq_init): the wraps reset (0x0004 |= 0x10001, then 0x10 and
 * 0x100, each polled clear) and on (0x20222), the H.264 BIN stage's
 * configuration once (0x1808 = 0x11f), and h26xd_hw_gate in 0x1868 and
 * 0x0110 bit 2
 */
#define H26XD_CHIP_WRAP_ENABLE	0x20222
#define H26XD_CHIP_WRAP_RESET	1
#define H26XD_CHIP_HW_GATE_BITS	1
#define H26XD_CHIP_BIN_CFG_INIT	0x11f
/* the H.264 and H.265 lists and reduced copies: h26xdec/h26xd_hw68.c, h265_hw68.c */
#define H26XD_CHIP_OWN_LL	1
/* h26xd_ll_fire() leaves 0x302c alone */
#define H26XD_CHIP_LL_CFG	0
/*
 * H.265 as the vendor's default flow: AD and BIN run together (FIFO);
 * the CABAC buffer is for pictures with tiles only; the bitstream table
 * covers the access unit from its start; the AD -> BIN command area and
 * three work areas are the driver's
 */
#define H26XD_CHIP_H265_FIFO	1
/* the H.265 list itself writes 0x1800 = 0 (as the vendor's): nothing on a codec change */
#define H26XD_CHIP_H265_TAKES_ENGINE	0
/* parsePPS refuses more than 10 columns or 11 rows */
#define H26XD_CHIP_H265_TILE_COLS	10
#define H26XD_CHIP_H265_TILE_ROWS	11
/* 0x1894: bit 0 on, bit 1 a quarter of the height, bit 2 of the width */
#define H264D_SUB_CTRL_WORD(code)	(1 | (code))
/* no compressed reduced copy (kflow_videodec leaves sub_out_pack 0) */
#define H26XD_CHIP_SUB_SCE	0

#endif
