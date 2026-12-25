/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51068's differences for open_kflow_videodec's shared sources (vendor
 * kflow_videodec.ko 0x01000F00; NA51103's header of the same name lists
 * them). The rest of what differs, the property conversions and the JPEG
 * backend, is kflow_videodec/vdodec_prop68.c and vdodec_jpeg68.c here.
 */
#ifndef _KFLOW_VIDEODEC_VDODEC_CHIP_H_
#define _KFLOW_VIDEODEC_VDODEC_CHIP_H_

#define VDODEC_CHIP_VER		0x01000f00
/* the vendor's entity has 64 minors and a 1024-entry failed-job list */
#define VDODEC_CHIP_MINORS	64
#define VDODEC_CHIP_JOB_ARRAY	1024
/* the property conversions and the hardware spec: vdodec_prop68.c */
#define VDODEC_CHIP_OWN_PROP	1
/* kdrv_jpg's NA51068 interface: vdodec_jpeg68.c */
#define VDODEC_CHIP_OWN_JPEG	1
/*
 * The SDK's one-picture block (48 bytes, kernel virtual addresses), which
 * also carries the result: kdrv_videodec_jpeg_trigger(handle, &p), then
 * callback(&p, NULL). The same layout in NA51103's kdrv_videodec_jpeg.h
 * and in NA51068's.
 */
#define VDODEC_JPEG_PARAM	KDRV_VDODEC_PARAM
#define VDODEC_JPEG_RESULT	KDRV_VDODEC_PARAM

#endif
