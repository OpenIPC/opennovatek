/* SPDX-License-Identifier: GPL-2.0 */
/*
 * What differs between the chips that share open_kflow_videodec's sources:
 * this is NA51103's. NA51068 has its own
 * drivers/na51068/include/kflow_videodec/vdodec_chip.h, found first there.
 */
#ifndef _KFLOW_VIDEODEC_VDODEC_CHIP_H_
#define _KFLOW_VIDEODEC_VDODEC_CHIP_H_

#define VDODEC_CHIP_VER		0x01001e00	/* the vendor NBD build's */
/* module parameter defaults: max_minor_num, max_job_array */
#define VDODEC_CHIP_MINORS	128
#define VDODEC_CHIP_JOB_ARRAY	2048
/* the property conversions and the hardware spec are vdodec_prop.c's */
#define VDODEC_CHIP_OWN_PROP	0
/* the JPEG backend is vdodec_main.c's (NA51103's kdrv_jpg) */
#define VDODEC_CHIP_OWN_JPEG	0
/* kdrv_jpg's decode job and result (include/kdrv_videojpeg/kdrv_videodec_jpeg.h) */
#define VDODEC_JPEG_PARAM	KDRV_VDOJPGD_PARAM
#define VDODEC_JPEG_RESULT	KDRV_VDOJPGD_RESULT

#endif
