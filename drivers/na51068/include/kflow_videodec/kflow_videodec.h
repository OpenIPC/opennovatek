/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Video decoder flow, NA51068 (vendor kflow_videodec.ko 0x01000F00,
 * open_kflow_videodec.ko here): /dev/vdodec_ioctl. Overrides NA51103's
 * header of the same name: the NT9832x SDK's GPL kflow_videodec.h is the
 * ABI here (the App's hd_videodec issues 0xc0906466 with 0x90 bytes; its
 * hd_common sets the H.265 work buffers with 0x40106482). Names are
 * NA51103's so the shared sources build on both. Plain C types: the
 * header also builds on the host.
 */
#ifndef _KFLOW_VIDEODEC_KFLOW_VIDEODEC_H_
#define _KFLOW_VIDEODEC_KFLOW_VIDEODEC_H_

#define VDODEC_DEV_NAME		"vdodec_ioctl"	/* misc device, /dev/vdodec_ioctl */
#define VDODEC_MAGIC		'd'

typedef struct {
	unsigned int w;
	unsigned int h;
} vdodec_dim_t;

typedef struct {			/* 13 words */
	vdodec_dim_t min_dim;
	vdodec_dim_t max_dim;
	vdodec_dim_t first_align;	/* first (main) buffer dimension alignment */
	vdodec_dim_t extra_align;	/* extra (sub) buffer dimension alignment */
	unsigned int first_out_buf_addr_align;
	unsigned int extra_out_buf_addr_align;
	unsigned int mbinfo_buf_addr_align;
	unsigned int out_buf_fmt[2];	/* first_out_buf_fmt, extra_out_buf_fmt (vpd types) */
} VDODEC_H26X_SPEC;

typedef struct {			/* 0x90 bytes */
	VDODEC_H26X_SPEC h264;		/* 0x00 */
	VDODEC_H26X_SPEC h265;		/* 0x34 */
	struct {
		unsigned int in_bs_buf_addr_align;	/* 0x68 */
	} h26x;
	struct {			/* 0x6c */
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

/*
 * NA51103's VDODEC_IOCTL_GET_USER_INFO; not in the NA51068 vendor module,
 * answered here all the same (fd in; out word 0 is 0, word 1 the
 * channel's last value of property 0x40c)
 */
typedef struct {			/* 8 bytes */
	unsigned int fd;
	unsigned int value;
} VDODEC_USER_INFO;

/* module parameters (SDK): not handled, by the vendor either */
typedef struct {
	int max_chn;
	int max_support_vps;
	int max_support_sps;
	int max_support_pps;
	unsigned int max_width;
	unsigned int max_height;
	unsigned int support_tile;
} VDODEC_MOD_PARAM;

/* _IOWR('d', 102, 0x90) */
#define KFLOW_VIDEODEC_IOC_GET_HW_SPEC_INFO	0xc0906466u
/* _IOW('d', 128 / 129, VDODEC_MOD_PARAM): accepted, nothing done */
#define VDODEC_IOCTL_INIT_MODULE_PARAM		0x401c6480u
#define VDODEC_IOCTL_UNINIT_MODULE_PARAM	0x401c6481u
/* _IOW('d', 130 / 131, VDODEC_BUFFER_INFO) */
#define VDODEC_IOCTL_SET_H265D_CABAC_BUF	0x40106482u
#define VDODEC_IOCTL_RELEASE_H265D_CABAC_BUF	0x40106483u
/* the SDK's 132 is SET_RC_TMP_BS_BUF (never issued); NA51103's user info here */
#define VDODEC_IOCTL_GET_USER_INFO		0x40086484u

/* channel tables: 4 chips x 64 minors, as the vendor's */
#define VDODEC_MAX_CHIP		4
#define VDODEC_MAX_ENGINE	1
#define VDODEC_MAX_MINOR	0x80

#endif
