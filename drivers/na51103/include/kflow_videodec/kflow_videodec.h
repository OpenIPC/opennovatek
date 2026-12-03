/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Video decoder flow (vendor kflow_videodec.ko, open_kflow_videodec.ko
 * here): the /dev/vdodec_ioctl interface and the exported JPEG query.
 *
 * Structures follow the NA51068 HDAL SDK's GPL header kflow_videodec.h
 * with the Xiongmai NA51103 build's differences: four format words per
 * H.26x codec in the hardware spec (0xa0 bytes in all), and ioctl 132 is
 * a per-channel "user info" query here, not SET_RC_TMP_BS_BUF. Numbers
 * checked against kflow_videodec.ko v1.30 (NBD) / v1.31 (AHB) and the
 * stock App, which uses 0xc0a06466, 0x40106482, 0x40106483 and 0x40086484.
 * Plain C types: the header also builds on the host.
 */
#ifndef _KFLOW_VIDEODEC_KFLOW_VIDEODEC_H_
#define _KFLOW_VIDEODEC_KFLOW_VIDEODEC_H_

#define VDODEC_DEV_NAME		"vdodec_ioctl"	/* misc device, /dev/vdodec_ioctl */
#define VDODEC_MAGIC		'd'

typedef struct {
	unsigned int w;
	unsigned int h;
} vdodec_dim_t;

typedef struct {			/* 15 words */
	vdodec_dim_t min_dim;
	vdodec_dim_t max_dim;
	vdodec_dim_t first_align;	/* first (main) buffer dimension alignment */
	vdodec_dim_t extra_align;	/* extra (sub) buffer dimension alignment */
	unsigned int first_out_buf_addr_align;
	unsigned int extra_out_buf_addr_align;
	unsigned int mbinfo_buf_addr_align;
	unsigned int out_buf_fmt[4];	/* vpd buffer types; the vendor's use of each is unknown */
} VDODEC_H26X_SPEC;

typedef struct {			/* 0xa0 bytes */
	VDODEC_H26X_SPEC h264;		/* 0x00 */
	VDODEC_H26X_SPEC h265;		/* 0x3c */
	struct {
		unsigned int in_bs_buf_addr_align;	/* 0x78 */
	} h26x;
	struct {			/* 0x7c */
		vdodec_dim_t min_dim;
		vdodec_dim_t max_dim;
		vdodec_dim_t align;
		unsigned int in_bs_buf_addr_align;
		unsigned int out_buf_addr_align;
		unsigned int out_buf_fmt;
	} jpeg;
} KFLOW_VIDEODEC_HW_SPEC_INFO;

/* VDODEC_IOCTL_SET/RELEASE_H265D_CABAC_BUF */
typedef struct {			/* 16 bytes */
	unsigned int chip_id;
	unsigned int addr_pa;
	unsigned int size;
	unsigned int ddr_no;
} VDODEC_BUFFER_INFO;

/* VDODEC_IOCTL_GET_USER_INFO: fd in, then out: word 0 is 0, word 1 the
 * channel's last value of property 0x40c */
typedef struct {			/* 8 bytes */
	unsigned int fd;
	unsigned int value;
} VDODEC_USER_INFO;

/* module parameters; NA51068 SDK only, not handled by this build */
typedef struct {
	int max_chn;
	int max_support_vps;
	int max_support_sps;
	int max_support_pps;
	unsigned int max_width;
	unsigned int max_height;
	unsigned int support_tile;
} VDODEC_MOD_PARAM;

/* _IOWR('d', 102, 0xa0) */
#define KFLOW_VIDEODEC_IOC_GET_HW_SPEC_INFO	0xc0a06466u
/* _IOW('d', 128 / 129, VDODEC_MOD_PARAM): accepted, nothing done (vendor too) */
#define VDODEC_IOCTL_INIT_MODULE_PARAM		0x401c6480u
#define VDODEC_IOCTL_UNINIT_MODULE_PARAM	0x401c6481u
/* _IOW('d', 130 / 131, VDODEC_BUFFER_INFO) */
#define VDODEC_IOCTL_SET_H265D_CABAC_BUF	0x40106482u
#define VDODEC_IOCTL_RELEASE_H265D_CABAC_BUF	0x40106483u
/* _IOW('d', 132, VDODEC_USER_INFO), though it writes the struct back */
#define VDODEC_IOCTL_GET_USER_INFO		0x40086484u

/* max channels the ioctl accepts */
#define VDODEC_MAX_CHIP		4
#define VDODEC_MAX_ENGINE	1
#define VDODEC_MAX_MINOR	0x80

/*
 * Exported: kflow_videodec_jpeg_get(fd, KFLOW_VDODEC_JPEG_GET_SHIFT, &q)
 * opens the fd's JPEG decoder channel if needed and asks kdrv_jpg
 * (kdrv_videodec_jpeg_get id 1) for the shift offset of a JPEG header.
 */
#define KFLOW_VDODEC_JPEG_GET_SHIFT	0

typedef struct {
	unsigned int in[3];		/* passed to kdrv_jpg as is */
	unsigned int out;		/* its answer */
} KFLOW_VDODEC_JPEG_SHIFT;

#ifdef __KERNEL__
int kflow_videodec_jpeg_get(unsigned int fd, int param_id, void *param);
#endif

#endif
