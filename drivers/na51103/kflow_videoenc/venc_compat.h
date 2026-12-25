/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_kflow_videoenc: /dev/videoenc as an AArch32 caller lays it out, for
 * the AArch64 kernel's compat_ioctl. Only the structures whose layout
 * differs between the widths (a physical address that is unsigned long in
 * the vendor build) are here; their AArch32 sizes and numbers are the ones
 * kflow_videoenc_h26x.h pins (NVT_ABI_*'s s32). Fixed-width types, so the
 * host tests can check them too.
 */
#ifndef _VENC_COMPAT_H_
#define _VENC_COMPAT_H_

#include <kflow_videoenc/kflow_videoenc_h26x.h>

typedef struct {
	uint8_t type;
	uint32_t width;
	uint32_t height;
	uint32_t pa_addr;
	uint16_t line_offset;
} H26XENC_OSG_GRAP32;

typedef struct {
	uint8_t osg_idx;
	uint8_t enable;
	H26XENC_OSG_GRAP32 st_grap;
	H26XENC_OSG_DISP st_disp;
	H26XENC_OSG_GCAC st_gcac;
} H26XENC_OSG_WIN32;

typedef struct {				/* 0x30 */
	uint32_t fd;
	H26XENC_OSG_WIN32 st_osg_win;
} FD_H26XENC_OSG_WIN32;

typedef struct {				/* 0x14 */
	uint32_t buf_id;
	uint32_t chip_id;
	uint32_t addr_pa;
	uint32_t size;
	uint32_t ddr_no;
} H26XENC_REF_BUFFER_INFO32;

typedef struct {				/* 0x0c */
	uint32_t chip_id;
	uint32_t addr_pa;
	uint32_t size;
} H26XENC_INFO_BUFFER_INFO32;

/* the AArch32 numbers of the commands that carry them */
#define H26X_ENC_IOC_SET_OSG_WIN32		_IOW(H26X_ENC_MAGIC, 131, FD_H26XENC_OSG_WIN32)
#define H26X_ENC_IOC_GET_OSG_WIN32		_IOWR(H26X_ENC_MAGIC, 131, FD_H26XENC_OSG_WIN32)
#define H26X_ENC_IOC_SET_BUFFER_INFO32		_IOW(H26X_ENC_MAGIC, 140, H26XENC_REF_BUFFER_INFO32)
#define H26X_ENC_IOC_GET_BUFFER_INFO32		_IOWR(H26X_ENC_MAGIC, 140, H26XENC_REF_BUFFER_INFO32)
#define H26X_ENC_IOC_RELEASE_BUFFER32		_IOW(H26X_ENC_MAGIC, 141, H26XENC_REF_BUFFER_INFO32)
#define H26X_ENC_IOC_SET_INFO_BUFFER_INFO32	_IOW(H26X_ENC_MAGIC, 150, H26XENC_INFO_BUFFER_INFO32)

/*
 * KFLOW_VIDEOENC_IOC_GET_H26X_PARAM is 0xa8 bytes in both widths (fd,
 * param_id, then the union at 8); only its VG_H26XENC_USR_QP block
 * differs: {enable, u32 qp_map_addr} for an AArch32 caller.
 */
typedef struct {
	uint32_t enable;
	uint32_t qp_map_addr;
} VG_H26XENC_USR_QP32;

#endif /* _VENC_COMPAT_H_ */
