/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51068's JPEG decode kdrv API, as the NT9832x SDK v1.02.024
 * (code/hdal/drivers/k_driver/include/kdrv_videojpeg/kdrv_videodec_jpeg.h)
 * and the vendor kdrv_jpg.ko 1.00.022 have it -- the interface
 * kflow_videodec uses on NA51068.  Overrides NA51103's version (there the
 * trigger takes a third argument and another parameter block).
 *
 *   id = kdrv_videodec_jpeg_open(chip, 0x3300)     0x00330001, or < 0
 *   kdrv_videodec_jpeg_set(id, VDODEC_SET_CB_FUNC, &cb)  one callback
 *                                                  for every caller; NULL
 *                                                  clears it (do so before
 *                                                  unloading, jobs drained)
 *   kdrv_videodec_jpeg_trigger(id, &p)             p: KDRV_VDODEC_PARAM,
 *                                                  kept by the caller
 *                                                  until the callback
 *   cb.callback(&p, NULL)                          p.uiWidth, uiHeight,
 *                                                  yuv_fmt, errorcode
 *                                                  filled in
 *   kdrv_videodec_jpeg_close(id)
 *
 * Without a callback the trigger decodes before it returns.  The trigger
 * returns 0 when the picture is queued (or, synchronously, decoded), -1
 * when it cannot be (queue full, or a synchronous decode failed), -2 for
 * an id that is not a decode channel.  See kdrv_jpg/README.md.
 */
#ifndef __KDRV_VIDEODEC_JPEG_H__
#define __KDRV_VIDEODEC_JPEG_H__

#include "kdrv_type.h"

typedef enum {
	KDRV_VDODEC_ID_1,
	KDRV_VDODEC_ID_MAX,
	ENUM_DUMMY4WORD(KDRV_VDODEC_ID)
} KDRV_VDODEC_ID;

typedef enum {
	KDRV_VDODEC_YUV420 = 0,
	KDRV_VDODEC_YUV422,
	ENUM_DUMMY4WORD(KDRV_VDODEC_YUVFMT)
} KDRV_VDODEC_YUVFMT;

typedef struct {
	UINT32 width;
	UINT32 height;
	UINT32 desc_addr;
	UINT32 desc_size;
	UINT32 buf_addr;
	UINT32 buf_size;
	UINT32 display_width;
} KDRV_VDODEC_INIT;

/*
 * One picture (48 bytes).  Addresses are kernel virtual: the vendor
 * translates them itself (fmem_lookup_pa) and syncs their caches.
 */
typedef struct {
	UINT32 bs_addr;		/* 0x00 [r] where the scan starts (jpeg_hdr_addr + header) */
	UINT32 bs_size;		/* 0x04 [w] bytes of the JPEG at jpeg_hdr_addr */
	UINT32 y_addr;		/* 0x08 [w] output Y; CbCr follows at y_addr + W * H */
	UINT32 c_addr;		/* 0x0c [w] not used: CbCr is placed after Y, as the vendor */
	UINT32 raw_size;	/* 0x10 [w] output buffer bytes, >= W * H * 3 / 2 */
	UINT32 jpeg_hdr_addr;	/* 0x14 [w] the JPEG (SOI first) */
	UINT32 uiWidth;		/* 0x18 [r] the picture's width */
	UINT32 uiHeight;	/* 0x1c [r] its height */
	UINT32 yuv_fmt;		/* 0x20 [r] 8: NV12 4:2:0 (the vendor's value) */
	UINT32 errorcode;	/* 0x24 [r] 0, or 0xffff */
	UINT32 fd;		/* 0x28 [w] the caller's, not used */
	UINT32 job_id;		/* 0x2c [w] the caller's, not used */
} KDRV_VDODEC_PARAM;

/* the output's stride and height: W = ALIGN16(width), H = ALIGN16(height) */
#define KDRV_VDODEC_JPEG_ALIGN(x)	(((x) + 15u) & ~15u)

typedef struct {
	UINT32 hdr_bs_addr;
	UINT32 hdr_bs_len;
	UINT32 width;
	UINT32 height;
	UINT32 size;
} KDRV_VDODEC_MEM_INFO;

typedef struct {
	BOOL   present_flag;
	UINT32 sar_width;
	UINT32 sar_height;
	UINT8 matrix_coef;
	UINT8 transfer_characteristics;
	UINT8 colour_primaries;
	UINT8 video_format;
	UINT8 color_range;
	BOOL timing_present_flag;
} KDRV_VDODEC_VUI_INFO;

typedef enum {
	VDODEC_SET_INIT,
	VDODEC_SET_CODEC,
	VDODEC_SET_JPEG_FREQ,
	VDODEC_SET_CLOSE,
	VDODEC_SET_CB_FUNC,		/* 4: KDRV_CALLBACK_FUNC *, NULL clears; the only set kdrv_jpg takes */
	ENUM_DUMMY4WORD(KDRV_VDODEC_SET_PARAM_ID)
} KDRV_VDODEC_SET_PARAM_ID;

typedef enum {
	VDODEC_GET_JPEG_FREQ,		/* every get returns 0, as the vendor */
	VDODEC_GET_MEM_SIZE,
	VDODEC_GET_VUI_INFO,
	VDODEC_GET_JPEG_INFO,
	ENUM_DUMMY4WORD(KDRV_VDODEC_GET_PARAM_ID)
} KDRV_VDODEC_GET_PARAM_ID;

#define KDRV_VDODEC_JPEG_ENGINE		0x3300	/* kdrv_videodec_jpeg_open's engine */

INT32 kdrv_videodec_jpeg_open(UINT32 chip, UINT32 engine);
INT32 kdrv_videodec_jpeg_close(UINT32 handle);
INT32 kdrv_videodec_jpeg_trigger(UINT32 handle, VOID *p_param);
INT32 kdrv_videodec_jpeg_get(UINT32 handle, KDRV_VDODEC_GET_PARAM_ID parm_id, VOID *param);
INT32 kdrv_videodec_jpeg_set(UINT32 handle, KDRV_VDODEC_SET_PARAM_ID parm_id, VOID *param);

/*
 * Not part of the kdrv API: the software decoder's interface inside
 * open_kdrv_jpg (the IJG library port shared with NA51103's
 * open_kdrv_jpgdec, whose jpeg_sw_decode() takes it).  NA51068 has no
 * separate decoder module and no jpeg_register_func().
 */
typedef struct JpgSWDec_s {
	unsigned int img_width;
	unsigned int img_height;
	unsigned int bg_width;
	unsigned int bg_height;
	unsigned int uv_swap;
	unsigned char *jpeg_hdr_addr;
	unsigned int bs_size;
	unsigned char *yuv_addr_va;
	unsigned int raw_size;
	int error_type;
} JpgSWDec;

typedef struct {
	int (*jpg_sw_dec)(JpgSWDec *dec_param);
} JPEG_SW_DEC_FUNC;

#endif
