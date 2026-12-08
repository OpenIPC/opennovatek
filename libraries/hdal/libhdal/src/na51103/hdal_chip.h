/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * NA51103: what the chip layer's shared sources (this directory, which
 * src/na51068 builds too) take from the chip they are built for. Included
 * as <hdal_chip.h>: the build's -Isrc/$(CHIPARCH) picks the chip's.
 */
#ifndef HDAL_CHIP_H
#define HDAL_CHIP_H

#define HDAL_CHIP_NAME		"NA51103"

/* an em entity fd: type [31:24], chip [23:20], engine [19:12], minor [11:0] */
#define EM_CHIP_SHIFT		20
#define EM_ENGINE_SHIFT		12
#define EM_ENGINE_MASK		0xffu
#define EM_MINOR_MASK		0xfffu

/*
 * a playback line's decoder makes its reduced picture only for pictures wider
 * than this (0: always); the vpe takes it for windows below this fraction
 * (num << 16 | den; 0: the kernel's own rule): the vendor library's values
 */
#define VDEC_YUV_WIDTH_THLD	0
#define VPE_SUB_RATIO_THLD	0x20003

/* a decoder's output frame carries side and macroblock information (its size: hd_common_mem_calc_buf_size) */
#define VDEC_FRAME_SIDE_INFO	1

/* hd_common_mem_uninit takes the pools down (VPD_SET_MEM_UNINIT): not on NA51103 */
#define HDAL_MEM_UNINIT_CLEARS	0

/* LCD310 output types: the library's tables are NA51103's numbers (-1: none on the chip) */
#define LCD300_OTYPE_TO_CHIP(o)		((int)(o))
#define LCD300_OTYPE_FROM_CHIP(o)	(o)

/* an audio device's em entity fd (engine, minor): the kflow_audioio device as the engine */
#define AU_EM_ENGINE(tx, dev)		(dev)
#define AU_EM_MINOR(tx, dev)		0

/* the minor of an audio dataout (audioenc output n) and datain (audiodec path n): 0x100 + n, 0xc0 + n */
#define AU_DOUT_MINOR(n)		(0x100 + (n))
#define AU_DIN_MINOR(n)			(0xc0 + (n))

#endif
