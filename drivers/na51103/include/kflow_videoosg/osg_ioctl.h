/* SPDX-License-Identifier: GPL-2.0 */
/*
 * /dev/kflow_osg ABI (open_kflow_osg.ko, in place of the vendor's
 * kflow_videoosg/kflow_osg.ko v3.0.3.000), also the arguments of the
 * exported osg_module_set()/osg_module_get().
 *
 * Ported from the NA51068 HDAL SDK's GPL header
 * k_flow/include/kflow_videoosg/osg_ioctl.h (Novatek). Checked against the
 * NA51103 binary: the structure sizes encoded in the ioctl numbers are the
 * SDK's (12, 256, 60, 12 bytes; window entries 56 bytes), but driver
 * init/uninit are commands 203 and 204 with a 16-byte argument here, not
 * the SDK's IOCTL_OSG_INIT_DRIVER. Plain C types: for the kernel, the
 * tools and the host tests.
 *
 * Both widths: the vendor's AArch64 kflow_osg (3.0.5.000, NBD80N36RA-KL-V3)
 * is the same source compiled LP64: the window lists' pointers and the
 * graphic's physical address are pointer-wide there, so the list headers
 * are 16 bytes, a graphic window 72 (osg_graph_set_multi_win: width at
 * 0x0c, pa_addr 8 bytes at 0x18, colour key at 0x38), and INIT's size field
 * says 8. Sizes below: AArch32 / AArch64 (pinned in osg_main.c).
 */
#ifndef _KFLOW_VIDEOOSG_OSG_IOCTL_H_
#define _KFLOW_VIDEOOSG_OSG_IOCTL_H_

#include <kwrap/ioctl.h>

#define OSG_IOC_MAGIC		'K'
#define OSG_DEV_NAME		"kflow_osg"

#define OSG_GRAPH_PALETTE_MAX_NUM	16
#define OSG_GRAPH_COLORKEY_MAX_NUM	16
#define OSG_MASK_PALETTE_MAX_NUM	16

/* return values of the set/get functions (the ioctls return -EFAULT, -EINVAL) */
#define OSG_E_OK		0
#define OSG_E_IN_PARAM		(-2)
#define OSG_E_HW_LIMIT		(-3)
#define OSG_E_ERROR		(-99)

typedef enum {
	OSG_ALIGN_TOP_LEFT = 0,
	OSG_ALIGN_TOP_CENTER,
	OSG_ALIGN_TOP_RIGHT,
	OSG_ALIGN_BOTTOM_LEFT,
	OSG_ALIGN_BOTTOM_CENTER,
	OSG_ALIGN_BOTTOM_RIGHT,
	OSG_ALIGN_CENTER,
} align_type_t;

typedef enum {
	OSG_ROT_0 = 0,
	OSG_ROT_270,
	OSG_ROT_90,
	OSG_ROT_MAX
} osg_rotate_mode;

typedef enum {
	OSG_OP_GRAPH = 0,
	OSG_OP_MASK,
	OSG_OP_MOSAIC,
	OSG_OP_MAX
} osg_op_mode;

typedef struct {
	int a, r, g, b;
} osg_color_argb_t;

typedef struct {
	int y0, y1, cb, cr;
} osg_color_ycbcr_t;

/* ---- graphic windows (56 / 72 bytes each) ---- */

struct osg_grap {
	unsigned char type;		/* 0 argb1555, 1 argb8888, 2/3/4 1/2/4-bit palette */
	unsigned int width;
	unsigned int height;
	unsigned long pa_addr;		/* graphic physical address */
	unsigned int source_img_ddr_id;
};

struct osg_disp {
	unsigned int pos_x;
	unsigned int pos_y;
	unsigned char bg_alpha;		/* 0..7 */
	unsigned char fg_alpha;		/* 0..7 */
	align_type_t align_type;
};

struct osg_colorkey {
	unsigned int enable;
	unsigned int ref_alpha;
	unsigned int pal_sel;		/* colour key table entry, 0..15 */
};

struct osg_window_info_t {
	unsigned char enable;		/* 0x00 */
	unsigned int osg_idx;		/* 0x04 0..max_win-1 */
	struct osg_grap st_grap;	/* 0x08 */
	struct osg_disp st_disp;	/* 0x1c / 0x28 */
	struct osg_colorkey colorkey;	/* 0x2c / 0x38 */
};

struct multi_osg_window_info_t {	/* 12 / 16 bytes */
	unsigned int fd;		/* entity fd, type 0x41 */
	int num_osg_window;		/* 1..max_win */
	struct osg_window_info_t *osg_window_info;
};

/* ---- mask / mosaic windows (56 bytes each) ---- */

struct osg_mask_mosaic_win_pos_t {
	unsigned int pos_x;
	unsigned int pos_y;
};

struct osg_mosaic_blk_size_t {
	unsigned char w;		/* 8, 16, 32, 64 */
	unsigned char h;		/* = w */
};

struct osg_mask_mosaic_win_t {
	unsigned char enable;		/* 0x00 */
	unsigned char mosaic_en;	/* 0x01 0 mask, 1 mosaic */
	unsigned int mask_idx;		/* 0x04 0..max_win-1 */
	struct osg_mask_mosaic_win_pos_t st_pos[4];	/* 0x08 TL, TR, BR, BL */
	align_type_t align_type;	/* 0x28 */
	unsigned int alpha;		/* 0x2c 0..255, mapped to 0..7 */
	unsigned char line_hit_opt;	/* 0x30 mask: 0 solid, 1 hollow */
	unsigned char pal_sel;		/* 0x31 mask palette entry */
	unsigned char mask_border_sz;	/* 0x32 0..3: 2/4/6/8 pixels */
	struct osg_mosaic_blk_size_t mosaic_blk_sz;	/* 0x33 */
};

struct multi_osg_mask_mosaic_win_info_t {	/* 12 / 16 bytes */
	unsigned int fd;
	int num_osg_mask_mosaic;
	struct osg_mask_mosaic_win_t *st_mask_mosaic_win;
};

/* ---- tables (256 bytes each) ---- */

struct osg_graph_palette_table_t {
	osg_color_argb_t tbl[OSG_GRAPH_PALETTE_MAX_NUM];
};

struct osg_graph_colorkey_table_t {
	osg_color_argb_t tbl[OSG_GRAPH_COLORKEY_MAX_NUM];
};

struct osg_mask_palette_table_t {
	osg_color_ycbcr_t tbl[OSG_MASK_PALETTE_MAX_NUM];
};

/* ---- hardware limits (60 / 12 bytes) ---- */

typedef struct {
	unsigned int w, h;
} osg_spec_dim_t;

typedef struct {
	unsigned int w, h;
} osg_spec_align_dim_t;

typedef struct {
	unsigned int x, y, w, h;
} osg_spec_align_rect_t;

typedef struct {
	/* in */
	osg_op_mode op;			/* 0x00 */
	unsigned int tar_type;		/* 0x04 target buffer type (em/vpd buf type) */
	osg_rotate_mode src_rot;	/* 0x08 */
	unsigned int src_y;		/* 0x0c mosaic only */
	unsigned int src_msc_sz;	/* 0x10 mosaic only: 8, 16, 32, 64 */
	/* out */
	osg_spec_dim_t tar_max_dim;	/* 0x14 */
	osg_spec_dim_t src_max_dim;	/* 0x1c */
	osg_spec_align_dim_t tar_align_lv;	/* 0x24 */
	osg_spec_align_rect_t src_align_lv;	/* 0x2c */
} KFLOW_OSG_HW_SPEC_INFO;

typedef struct {
	osg_op_mode op;			/* in */
	unsigned int tar_type;		/* in */
	unsigned int src_rot_supt;	/* out: 1 if the target can take rotated graphics */
} KFLOW_OSG_HW_SPEC_ROT;

/* IOCTL_OSG_INIT / osg_module_init(): 16 bytes */
struct osg_init_param_t {
	int parameter_size;		/* must be 16 */
	unsigned int chip;		/* low 16 bits used */
	unsigned int eng;
	unsigned int minor;
};

#define IOCTL_OSG_SET_MULTI_WINDOW		_VOS_IOWR(OSG_IOC_MAGIC, 2, struct multi_osg_window_info_t)		/* 0xc00c4b02 */
#define IOCTL_OSG_SET_MULTI_MASK		_VOS_IOWR(OSG_IOC_MAGIC, 3, struct multi_osg_mask_mosaic_win_info_t)	/* 0xc00c4b03 */
#define IOCTL_OSG_SET_GRAPH_PALETTE_TABLE	_VOS_IOWR(OSG_IOC_MAGIC, 4, struct osg_graph_palette_table_t)	/* 0xc1004b04 */
#define IOCTL_OSG_SET_GRAPH_COLORKEY_TABLE	_VOS_IOWR(OSG_IOC_MAGIC, 5, struct osg_graph_colorkey_table_t)	/* 0xc1004b05 */
#define IOCTL_OSG_SET_MASK_PALETTE_TABLE	_VOS_IOWR(OSG_IOC_MAGIC, 6, struct osg_mask_palette_table_t)	/* 0xc1004b06 */

#define IOCTL_OSG_GET_MULTI_WINDOW		_VOS_IOWR(OSG_IOC_MAGIC, 102, struct multi_osg_window_info_t)	/* 0xc00c4b66 */
#define IOCTL_OSG_GET_MULTI_MASK		_VOS_IOWR(OSG_IOC_MAGIC, 103, struct multi_osg_mask_mosaic_win_info_t)	/* 0xc00c4b67 */
#define IOCTL_OSG_GET_GRAPH_PALETTE_TABLE	_VOS_IOWR(OSG_IOC_MAGIC, 104, struct osg_graph_palette_table_t)	/* 0xc1004b68 */
#define IOCTL_OSG_GET_GRAPH_COLORKEY_TABLE	_VOS_IOWR(OSG_IOC_MAGIC, 105, struct osg_graph_colorkey_table_t)	/* 0xc1004b69 */
#define IOCTL_OSG_GET_MASK_PALETTE_TABLE	_VOS_IOWR(OSG_IOC_MAGIC, 106, struct osg_mask_palette_table_t)	/* 0xc1004b6a */

#define IOCTL_OSG_GET_HW_SPEC_INFO		_VOS_IOWR(OSG_IOC_MAGIC, 201, KFLOW_OSG_HW_SPEC_INFO)	/* 0xc03c4bc9 */
#define IOCTL_OSG_GET_HW_SPEC_ROT		_VOS_IOWR(OSG_IOC_MAGIC, 202, KFLOW_OSG_HW_SPEC_ROT)	/* 0xc00c4bca */

/* NA51103: the vendor's size field says a pointer (4 / 8 bytes); the 16 it points to are copied */
#define IOCTL_OSG_INIT				_VOS_IOW(OSG_IOC_MAGIC, 203, unsigned long)	/* 0x40044bcb / 0x40084bcb */
#define IOCTL_OSG_UNINIT			_VOS_IO(OSG_IOC_MAGIC, 204)		/* 0x00004bcc */

/*
 * The AArch32 layouts, for 32-bit callers of the AArch64 kernel
 * (compat_ioctl; nvt_compat.h): the list headers' pointer and a graphic
 * window's address 32 bits. Mask windows, tables, the HW spec and the
 * init parameters are laid out alike.
 */
struct osg_window_info32_t {		/* 56 bytes */
	unsigned char enable;
	unsigned int osg_idx;
	struct {
		unsigned char type;
		unsigned int width;
		unsigned int height;
		unsigned int pa_addr;
		unsigned int source_img_ddr_id;
	} st_grap;
	struct osg_disp st_disp;
	struct osg_colorkey colorkey;
};

struct multi_osg_window_info32_t {	/* 12 bytes */
	unsigned int fd;
	int num_osg_window;
	unsigned int osg_window_info;	/* struct osg_window_info32_t * */
};

struct multi_osg_mask_mosaic_win_info32_t {	/* 12 bytes */
	unsigned int fd;
	int num_osg_mask_mosaic;
	unsigned int st_mask_mosaic_win;	/* struct osg_mask_mosaic_win_t * */
};

#define IOCTL_OSG_SET_MULTI_WINDOW32	_VOS_IOWR(OSG_IOC_MAGIC, 2, struct multi_osg_window_info32_t)	/* 0xc00c4b02 */
#define IOCTL_OSG_SET_MULTI_MASK32	_VOS_IOWR(OSG_IOC_MAGIC, 3, struct multi_osg_mask_mosaic_win_info32_t)
#define IOCTL_OSG_GET_MULTI_WINDOW32	_VOS_IOWR(OSG_IOC_MAGIC, 102, struct multi_osg_window_info32_t)
#define IOCTL_OSG_GET_MULTI_MASK32	_VOS_IOWR(OSG_IOC_MAGIC, 103, struct multi_osg_mask_mosaic_win_info32_t)
#define IOCTL_OSG_INIT32		_VOS_IOW(OSG_IOC_MAGIC, 203, unsigned int)	/* 0x40044bcb */

#ifdef __KERNEL__
/* exported by open_kflow_osg; arg is a kernel pointer to the ioctl's structure */
int osg_module_init(void *param);	/* struct osg_init_param_t * or NULL */
int osg_module_uninit(void);
int osg_module_set(unsigned int cmd, unsigned long arg);
int osg_module_get(unsigned int cmd, unsigned long arg);
#endif

#endif /* _KFLOW_VIDEOOSG_OSG_IOCTL_H_ */
