/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * NA51068 (NT98321, NT98323): what the shared chip sources (src/na51103,
 * built here through the one-line wrappers of this directory) take from
 * the chip. Included as <hdal_chip.h>. The kernel ABI differences are
 * abi68.c's.
 */
#ifndef HDAL_CHIP_H
#define HDAL_CHIP_H

#define HDAL_CHIP_NAME		"NA51068"

/* an em entity fd: type [31:24], chip [19:16], engine [15:8], minor [7:0] */
#define EM_CHIP_SHIFT		16
#define EM_ENGINE_SHIFT		8
#define EM_ENGINE_MASK		0xffu
#define EM_MINOR_MASK		0xffu

/* the decoder's reduced picture: only past 720 pixels; the vpe's rule its own (the vendor library's) */
#define VDEC_YUV_WIDTH_THLD	720
#define VPE_SUB_RATIO_THLD	0

/* a decoder's output frame is the picture alone (64-aligned), as the vendor library sizes it */
#define VDEC_FRAME_SIDE_INFO	0

/* the capture's ioctl structures (vcap316 0.2.12, the SDK's vcap_ioctl.h 0.2.3) */
#define VCAP_IOC_VERSION	0x203

/* hd_common_mem_uninit takes the pools down, as the vendor library (VPD_SET_MEM_UNINIT) */
#define HDAL_MEM_UNINIT_CLEARS	1

/*
 * LCD310 output types: NA51068's flcd300-pip has not NA51103's VGA 720x480
 * (2), so from 3 on its numbers are one less, and it ends at the BT.656
 * pair (NA51103's 33, 34); the library's tables are NA51103's numbers
 */
#define LCD300_OTYPE_TO_CHIP(o)		((o) <= 1 ? (int)(o) : (o) == 2 || (o) > 34 ? -1 : (int)(o) - 1)
#define LCD300_OTYPE_FROM_CHIP(o)	((o) <= 1 ? (o) : (o) + 1)

/* an audio device's em entity fd, as the SDK's library opens them: record device n engine 0 minor n, playback engine 1 minor n */
#define AU_EM_ENGINE(tx, dev)		((tx) ? 1 : 0)
#define AU_EM_MINOR(tx, dev)		(dev)

/* the minor of an audio dataout (audioenc output n) and datain (audiodec path n), as the SDK's library: 0x80 + n */
#define AU_DOUT_MINOR(n)		(0x80 + (n))
#define AU_DIN_MINOR(n)			(0x80 + (n))

/* rotations, rectangles and lines as the SDK's library draws them (na51068/gfx.c, hd_chip_gfx_draw) */
#define HDAL_GFX_CHIP_DRAW	1

#endif
