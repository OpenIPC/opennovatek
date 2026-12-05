/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * Open HDAL: 2D graphics (copy, scale, rotate, fill, draw on frames).
 * On NA51103: the SSCA scaler and the AGE engine (src/hd_gfx.c).
 */
#ifndef _HD_GFX_H_
#define _HD_GFX_H_

#include "hd_type.h"
#include "hd_util.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HD_GFX_MAX_PLANE_NUM 3
#define HD_GFX_MAX_MULTI_OUT_NUM 3

typedef UINT32 HD_GFX_HANDLE;

typedef enum _HD_GFX_SCALE_QUALITY {
	HD_GFX_SCALE_QUALITY_NULL = 0,
	HD_GFX_SCALE_QUALITY_BICUBIC,
	HD_GFX_SCALE_QUALITY_BILINEAR,
	HD_GFX_SCALE_QUALITY_NEAREST,
	HD_GFX_SCALE_QUALITY_INTEGRATION,
	HD_GFX_SCALE_QUALITY_MAX,
	ENUM_DUMMY4WORD(HD_GFX_SCALE_QUALITY)
} HD_GFX_SCALE_QUALITY;

typedef enum _HD_GFX_RECT_TYPE {
	HD_GFX_RECT_SOLID = 0,
	HD_GFX_RECT_HOLLOW,
	HD_GFX_RECT_MAX,
	ENUM_DUMMY4WORD(HD_GFX_RECT_TYPE)
} HD_GFX_RECT_TYPE;

typedef enum _HD_GFX_ARITH_OP{
	HD_GFX_ARITH_OP_NULL = 0,
	HD_GFX_ARITH_OP_PLUS,
	HD_GFX_ARITH_OP_MINUS,
	HD_GFX_ARITH_OP_MULTIPLY,
	HD_GFX_ARITH_OP_MAX,
	ENUM_DUMMY4WORD(HD_GFX_ARITH_OP)
} HD_GFX_ARITH_OP;

typedef enum _HD_GFX_OP{
	HD_GFX_OP_NULL = 0,
	HD_GFX_OP_CROP,
	HD_GFX_OP_COPY,
	HD_GFX_OP_SCALE,
	HD_GFX_OP_ROTATE,
	HD_GFX_OP_COLOR_TRANSFORM,
	HD_GFX_OP_DRAW_LINE,
	HD_GFX_OP_DRAW_RECT,
	HD_GFX_OP_ARITHMETIC,
	HD_GFX_OP_AFFINE,
	HD_GFX_OP_MAX,
	ENUM_DUMMY4WORD(HD_GFX_OP)
} HD_GFX_OP;

typedef struct _HD_GFX_IMG_BUF {
	HD_DIM dim;
	HD_VIDEO_PXLFMT format;
	UINTPTR p_phy_addr[HD_GFX_MAX_PLANE_NUM];
	UINT32 lineoffset[HD_GFX_MAX_PLANE_NUM];
	UINT8 ddr_id;
	UINT32 palette[16];
} HD_GFX_IMG_BUF;

typedef struct _HD_GFX_COPY {
	HD_GFX_IMG_BUF src_img;
	HD_GFX_IMG_BUF dst_img;
	HD_IRECT src_region;
	HD_IPOINT dst_pos;
	UINT32 colorkey;
	UINT32 alpha;
} HD_GFX_COPY;

typedef struct _HD_GFX_SCALE {
	HD_GFX_IMG_BUF src_img;
	HD_GFX_IMG_BUF dst_img;
	HD_IRECT src_region;
	HD_IRECT dst_region;
	HD_GFX_SCALE_QUALITY quality;
} HD_GFX_SCALE;

typedef struct _HD_GFX_ROTATE {
	HD_GFX_IMG_BUF src_img;
	HD_GFX_IMG_BUF dst_img;
	HD_IRECT src_region;
	HD_IPOINT dst_pos;
	UINT32 angle;
} HD_GFX_ROTATE;

typedef struct _HD_GFX_COLOR_TRANSFORM {
	HD_GFX_IMG_BUF src_img;
	HD_GFX_IMG_BUF dst_img;
	UINTPTR p_tmp_buf;
	UINT32 tmp_buf_size;
	UINTPTR p_lookup_table[HD_GFX_MAX_PLANE_NUM];
} HD_GFX_COLOR_TRANSFORM;

typedef struct _HD_GFX_DRAW_LINE {
	HD_GFX_IMG_BUF dst_img;
	UINT32 color;
	HD_UPOINT start;
	HD_UPOINT end;
	UINT32 thickness;
} HD_GFX_DRAW_LINE;

typedef struct _HD_GFX_DRAW_RECT {
	HD_GFX_IMG_BUF dst_img;
	UINT32 color;
	HD_IRECT rect;
	HD_GFX_RECT_TYPE type;
	UINT32 thickness;
} HD_GFX_DRAW_RECT;

typedef struct _HD_GFX_ARITHMETIC {
	UINTPTR p_op1;
	UINTPTR p_op2;
	UINTPTR p_out;
	UINT32 size;
	HD_GFX_ARITH_OP operation;
	UINT32 bits;
} HD_GFX_ARITHMETIC;

typedef struct _HD_GFX_AFFINE {
	HD_GFX_IMG_BUF src_img;
	HD_GFX_IMG_BUF dst_img;
	float coeff_a;
	float coeff_b;
	float coeff_c;
	float coeff_d;
	float coeff_e;
	float coeff_f;
} HD_GFX_AFFINE;

HD_RESULT hd_gfx_init(VOID);

HD_RESULT hd_gfx_uninit(VOID);

HD_RESULT hd_gfx_crop_img(HD_GFX_IMG_BUF src_img, HD_IRECT src_region, HD_GFX_IMG_BUF dst_img);

HD_RESULT hd_gfx_copy(HD_GFX_COPY *p_param);

HD_RESULT hd_gfx_scale(HD_GFX_SCALE *p_param);

HD_RESULT hd_gfx_rotate(HD_GFX_ROTATE *p_param);

HD_RESULT hd_gfx_color_transform(HD_GFX_COLOR_TRANSFORM *p_param);

HD_RESULT hd_gfx_draw_line(HD_GFX_DRAW_LINE *p_param);

HD_RESULT hd_gfx_draw_rect(HD_GFX_DRAW_RECT *p_param);

HD_RESULT hd_gfx_begin_job(HD_GFX_HANDLE *p_handle);

HD_RESULT hd_gfx_end_job(HD_GFX_HANDLE handle);

HD_RESULT hd_gfx_cancel_job(HD_GFX_HANDLE handle);

HD_RESULT hd_gfx_add_job(HD_GFX_HANDLE handle, HD_GFX_OP op, void *p_param);

HD_RESULT hd_gfx_add_draw_line_list(HD_GFX_HANDLE handle, HD_GFX_DRAW_LINE param[], UINT32 num);

HD_RESULT hd_gfx_add_draw_rect_list(HD_GFX_HANDLE handle, HD_GFX_DRAW_RECT param[], UINT32 num);

void *hd_gfx_memcpy(UINTPTR dest, const UINTPTR src, size_t n);

HD_RESULT hd_gfx_arithmetic(HD_GFX_ARITHMETIC *p_param);

HD_RESULT hd_gfx_affine(HD_GFX_AFFINE *p_param);

/* fill dst_img's rect with color as it is (no blending, no hollow) */
HD_RESULT hd_gfx_memset(HD_GFX_DRAW_RECT *p_param);

#ifdef __cplusplus
}
#endif

#endif
