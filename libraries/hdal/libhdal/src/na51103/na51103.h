/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* NA51103 chip layer: state and helpers shared by its files. */
#ifndef HDAL_NA51103_H
#define HDAL_NA51103_H

#include "kapi.h"

struct na51103 {
	int vpd_fd, ms_fd, logvg_fd, vdodec_fd;
	vpd_sys_info_t info;		/* platform information, refreshed by nvt_env_update */
	vpd_sys_spec_info_t spec;	/* the QP -> bitstream-ratio tables */
	struct {
		uintptr_t start, end;
	} ddr[8];
	int ddr_valid;
	int module_init_done;
	unsigned char vdec_spec[160];	/* KFLOW_VIDEODEC_HW_SPEC_INFO */
	int vdec_spec_valid;
};

extern struct na51103 g_nvt;

int nvt_env_update(void);
unsigned int nvt_chip_num(void);
int nvt_pool_exists(unsigned int vpd_type, unsigned int ddr);
int nvt_graph_apply_empty(int id);
void nvt_vout_close(void);

/* the encoder (venc.c) */
HD_RESULT nvt_venc_ref_pool(const HD_COMMON_MEM_POOL_INFO *p, unsigned int chip);
#define NVT_H26X_PARAM_SIZE	468
void nvt_venc_h26x_params(unsigned char *b, const struct hd_enc_cfg *c, UINT32 w, UINT32 h, HD_VIDEO_PXLFMT fmt);

/* platform information of display lcd */
const vpd_lcd_sys_info_t *nvt_lcd(unsigned int lcd);
static inline unsigned int nvt_lcd_fps(unsigned int lcd)
{
	return (nvt_lcd(lcd)->word[0] & 0xffff) >> 7;
}

/* HDAL pixel format -> vpd buffer type */
unsigned int nvt_buf_type(HD_VIDEO_PXLFMT fmt);
HD_VIDEO_PXLFMT nvt_pxlfmt(unsigned int buf_type);
UINT32 nvt_buf_type_size(unsigned int w, unsigned int h, unsigned int buf_type);

#endif
