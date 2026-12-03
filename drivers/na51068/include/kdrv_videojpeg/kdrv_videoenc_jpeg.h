/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51068's JPEG encode kdrv API, as the NT9832x SDK v1.02.024
 * (code/hdal/drivers/k_driver/include/kdrv_videojpeg/kdrv_videoenc_jpeg.h)
 * and the vendor kdrv_jpg.ko 1.00.022 / kflow_videoenc.ko 0x01001200 have
 * it.  Overrides NA51103's version (a larger parameter block, other ids).
 * open_kdrv_jpg (NA51068) implements it, open_kflow_videoenc uses it.
 *
 * Channel ids: kdrv_videoenc_jpeg_open(chip, 0) returns 0x00420001 (one
 * engine, one parameter block for all callers, as the vendor).
 */
#ifndef __KDRV_VIDEOENC_JPEG_H__
#define __KDRV_VIDEOENC_JPEG_H__

#include "kdrv_type.h"

typedef enum {
	KDRV_VDOJPGE_OK = 0,
	KDRV_VDOJPGE_FAIL = 0xffff
} KDRV_VDOJPGE_STATUS;

typedef enum {
	KDRV_JPEGYUV_FORMAT_422,
	KDRV_JPEGYUV_FORMAT_420,
	KDRV_JPEGYUV_FORMAT_420MB
} KDRV_JPEGYUV_FORMAT;

typedef struct {
	UINT32 retstart_interval;
	UINT32 encode_width;
	UINT32 encode_height;
	KDRV_JPEGYUV_FORMAT in_fmt;
} KDRV_JPEG_INFO;

/* VDOJPGE_SET_JPEG_PARAM: 80 bytes (the vendor copies 0x50) */
typedef struct {
	UINT32 job_id;			/* 0x00 */
	UINT32 y_addr;			/* 0x04 Y, physical */
	UINT32 c_addr;			/* 0x08 CbCr (NV12), physical */
	UINT32 y_line_offset;		/* 0x0c bytes */
	UINT32 c_line_offset;		/* 0x10 */
	UINT32 src_ddr_id;		/* 0x14 */
	UINT32 bs_addr_pa;		/* 0x18 bitstream buffer, physical */
	UINT32 bs_addr_va;		/* 0x1c its kernel virtual address */
	UINT32 bs_size;			/* 0x20 */
	UINT32 bs_hdr_size;		/* 0x24 [r] header bytes */
	UINT32 bs_ddr_id;		/* 0x28 */
	UINT32 src_cmps_en;		/* 0x2c reserved */
	UINT32 quality;			/* 0x30 1..100 */
	UINT32 retstart_interval;	/* 0x34 MCUs, 0 none */
	UINT32 encode_time;		/* 0x38 reserved */
	UINT32 encode_width;		/* 0x3c */
	UINT32 encode_height;		/* 0x40 */
	KDRV_JPEGYUV_FORMAT in_fmt;	/* 0x44 */
	UINT32 rotation_type;		/* 0x48 0 none, 1 90 ccw, 2 90 cw */
	UINT32 user_data;		/* 0x4c */
} KDRV_VDOJPGE_PARAM;

/* the callback's info: (KDRV_VDOJPGE_RESULT *, the trigger's user_data) */
typedef struct {
	KDRV_VDOJPGE_STATUS status;
	UINT32 job_id;
	UINT32 bs_len;			/* the whole JPEG, header included */
} KDRV_VDOJPGE_RESULT;

typedef enum {
	VDOJPGE_SET_JPEG_FREQ,		/* 0: refused (-1), as the vendor */
	VDOJPGE_SET_JPEG_INFO,		/* 1: refused (-1) */
	VDOJPGE_SET_JPEG_CB_FUN,	/* 2: KDRV_CALLBACK_FUNC *, all channels */
	VDOJPGE_SET_JPEG_PARAM,		/* 3: KDRV_VDOJPGE_PARAM *, for the next trigger */
	ENUM_DUMMY4WORD(KDRV_VDOJPGE_SET_PARAM_ID)
} KDRV_VDOJPGE_SET_PARAM_ID;

typedef enum {
	VDOJPGE_GET_JPEG_FREQ,		/* the vendor returns 0 for every get */
	ENUM_DUMMY4WORD(KDRV_VDOJPGE_GET_PARAM_ID)
} KDRV_VDOJPGE_GET_PARAM_ID;

/*
 * Not part of NA51068's kdrv API: the JPEG rate-control settings the
 * shared (NA51103) kflow sources keep per channel.  NA51068's kdrv_jpg
 * has no rate control; its kflow never sends these.
 */
typedef struct {
	UINT32 enable;
	UINT32 base_qp;
	UINT32 vbr_mode;
	UINT32 min_quality;
	UINT32 max_quality;
	UINT32 bitrate;
	UINT32 frame_rate_base;
	UINT32 frame_rate_incr;
} KDRV_VDOJPGE_RC;

INT32 kdrv_videoenc_jpeg_open(UINT32 chip, UINT32 engine);
INT32 kdrv_videoenc_jpeg_close(UINT32 id);
/* encodes with the block set last (VDOJPGE_SET_JPEG_PARAM); 0 when queued */
INT32 kdrv_videoenc_jpeg_trigger(UINT32 id, VOID *p_user_data);
INT32 kdrv_videoenc_jpeg_get(UINT32 id, KDRV_VDOJPGE_GET_PARAM_ID parm_id, VOID *param);
INT32 kdrv_videoenc_jpeg_set(UINT32 id, KDRV_VDOJPGE_SET_PARAM_ID parm_id, VOID *param);

#endif
