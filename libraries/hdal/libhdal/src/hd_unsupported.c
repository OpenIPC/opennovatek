// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Open HDAL: units this library does not implement yet. Every call fails
 * with HD_ERR_NOT_SUPPORT (pointer results: NULL), so applications that only
 * probe for them keep running.
 */
#include "hdal.h"

/* ---- gfx ---- */
HD_RESULT hd_gfx_init(VOID)
{
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_uninit(VOID)
{
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_crop_img(HD_GFX_IMG_BUF src_img, HD_IRECT src_region, HD_GFX_IMG_BUF dst_img)
{
	(void)src_img;
	(void)src_region;
	(void)dst_img;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_copy(HD_GFX_COPY *p_param)
{
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_scale(HD_GFX_SCALE *p_param)
{
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_rotate(HD_GFX_ROTATE *p_param)
{
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_color_transform(HD_GFX_COLOR_TRANSFORM *p_param)
{
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_draw_line(HD_GFX_DRAW_LINE *p_param)
{
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_draw_rect(HD_GFX_DRAW_RECT *p_param)
{
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_begin_job(HD_GFX_HANDLE *p_handle)
{
	(void)p_handle;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_end_job(HD_GFX_HANDLE handle)
{
	(void)handle;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_cancel_job(HD_GFX_HANDLE handle)
{
	(void)handle;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_add_job(HD_GFX_HANDLE handle, HD_GFX_OP op, void *p_param)
{
	(void)handle;
	(void)op;
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_add_draw_line_list(HD_GFX_HANDLE handle, HD_GFX_DRAW_LINE param[], UINT32 num)
{
	(void)handle;
	(void)param;
	(void)num;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_add_draw_rect_list(HD_GFX_HANDLE handle, HD_GFX_DRAW_RECT param[], UINT32 num)
{
	(void)handle;
	(void)param;
	(void)num;
	return HD_ERR_NOT_SUPPORT;
}

void *hd_gfx_memcpy(UINTPTR dest, const UINTPTR src, size_t n)
{
	(void)dest;
	(void)src;
	(void)n;
	return NULL;
}

HD_RESULT hd_gfx_arithmetic(HD_GFX_ARITHMETIC *p_param)
{
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}

HD_RESULT hd_gfx_affine(HD_GFX_AFFINE *p_param)
{
	(void)p_param;
	return HD_ERR_NOT_SUPPORT;
}
