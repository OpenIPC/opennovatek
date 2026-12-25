/* SPDX-License-Identifier: GPL-2.0 */
/*
 * What differs between the chips that share open_h26xdec's sources: this
 * is NA51103's (vendor h26xdec.ko 0x00100302). NA51068 has its own
 * drivers/na51068/include/kdrv_videodec/h26xd_chip.h, found first there.
 * See docs/h26xdec.md.
 */
#ifndef _KDRV_VIDEODEC_H26XD_CHIP_H_
#define _KDRV_VIDEODEC_H26XD_CHIP_H_

#define H26XD_CHIP_NAME		"NA51103"
/* the clock names, in the order open_h26xdec takes them */
#define H26XD_CHIP_CLOCKS	{ "h264d_mclk", "h264d_aclk", "h265d_mclk", "h265d_aclk", "h264d_pclk" }
/* /proc/videograph/h26xd/<this>: the log level */
#define H26XD_CHIP_PROC_LEVEL	"h26xd_dbglevel"
/* the list wrapper's reset: wait for 0x3008 bit 31 */
#define H26XD_CHIP_LL_RESET_POLL	1
/* an H.264 job's interrupt also from the core's flags (0x103c & 0x1f), not only 0x184c */
#define H26XD_CHIP_H264_IRQ_FLG	0
/* probe: 0x0004 |= this (the AXI wraps on); no wrap resets, no gating bits */
#define H26XD_CHIP_WRAP_ENABLE	0x220222
#define H26XD_CHIP_WRAP_RESET	0
#define H26XD_CHIP_HW_GATE_BITS	0
/* 0x1808 at probe (0: written by each H.264 list instead) */
#define H26XD_CHIP_BIN_CFG_INIT	0
/* the H.264 and H.265 lists and reduced copies are h26xd_hw.c's / h265_hw.c's (else the chip's own file's) */
#define H26XD_CHIP_OWN_LL	0
/* 0x302c |= 0xff00 before each list */
#define H26XD_CHIP_LL_CFG	1
/*
 * H.265 AD and BIN of a picture in sequence (0), the AD -> BIN command area
 * and bin data in the CABAC buffer from user space; or as a FIFO (1), the
 * CABAC buffer only for pictures with tiles, the bitstream table from the
 * access unit's start, the work areas the driver's own
 */
#define H26XD_CHIP_H265_FIFO	0
/*
 * the first H.265 picture after H.264 (or since probe) resets the H.264
 * side and clears 0x1800 by CPU writes first (the vendor's
 * IMVQ_VDEC_CheckH264Enable / VPU_AcquireHW(1)): this chip's H.265 list
 * does not write 0x1800
 */
#define H26XD_CHIP_H265_TAKES_ENGINE	1
/* tiles the H.265 hardware takes (columns, rows) */
#define H26XD_CHIP_H265_TILE_COLS	20
#define H26XD_CHIP_H265_TILE_ROWS	22
/* 0x1894 from the h264d_sub_layout() code */
#define H264D_SUB_CTRL_WORD(code)	(1 | (code) << 8)
/*
 * 0x1894's and H.265's 0x1d0's bit 12: the reduced copy compressed (SCE,
 * HDAL's YUV420 SCE: lines of ((w + 31) & ~31) * 3 / 4 bytes, 16-aligned).
 * The vendor sets it from KDRV_VDODEC_H26X_PARAM.sub_out_pack
 * (H264Dec_SetExWrite, H265Dec_SetRecBufferAddr); 0: the chip has none.
 */
#define H26XD_CHIP_SUB_SCE	(1u << 12)

#endif
