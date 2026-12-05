/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* NA51103 chip layer: state and helpers shared by its files. */
#ifndef HDAL_NA51103_H
#define HDAL_NA51103_H

#include <stddef.h>

#include <hdal_chip.h>
#include "kapi.h"

/* an em entity fd of the chip's encoding (hdal_chip.h) */
#define EM_FD(type, chip, engine, minor) \
	(((uint32_t)(type) << 24) | ((uint32_t)(chip) << EM_CHIP_SHIFT) | \
	 ((uint32_t)(engine) << EM_ENGINE_SHIFT) | (uint32_t)(minor))
#define EM_FD_CHIP(fd)		(((uint32_t)(fd) >> EM_CHIP_SHIFT) & 0xfu)
#define EM_FD_ENGINE(fd)	(((uint32_t)(fd) >> EM_ENGINE_SHIFT) & EM_ENGINE_MASK)
#define EM_FD_MINOR(fd)		((uint32_t)(fd) & EM_MINOR_MASK)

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
	int vpd_abi;			/* VPD_ABI_V21xx: the vpd's user ABI (abi.c) */
	int secondary;			/* shares another process's HDAL (hd_common_share_init) */
};

extern struct na51103 g_nvt;

int nvt_env_update(void);

/* the vpd's user ABI (abi.c): found at init; an ioctl of /dev/vpd in it */
int nvt_vpd_abi_detect(void);
const char *nvt_vpd_abi_name(void);
int nvt_vpd_ioctl(unsigned long cmd, void *arg, size_t dump_len);
unsigned int nvt_chip_num(void);
int nvt_pool_exists(unsigned int vpd_type, unsigned int ddr);
int nvt_graph_apply_empty(int id);
void nvt_vout_close(void);

/* /dev/kflow_vpe and an output's vpe em fd (vproc.c) */
int nvt_vpe_dev(void);
int nvt_vpe_entity(unsigned int dev, unsigned int out);

/* the encoder (venc.c) */
HD_RESULT nvt_venc_ref_pool(const HD_COMMON_MEM_POOL_INFO *p, unsigned int chip);
HD_RESULT nvt_venc_info_pool(const HD_COMMON_MEM_POOL_INFO *p, unsigned int chip);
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
