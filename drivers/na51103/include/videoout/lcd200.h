/* SPDX-License-Identifier: GPL-2.0 */
/*
 * LCD210 (the SDK's "lcd200"): the second display controller of NA51103
 * (lcd2@f0820000), feeding the TV encoder (CVBS) or the VGA DAC.
 *
 * User-space ABI of open_flcd200-pip (vendor kflow_videoout/lcd210/
 * flcd200-pip.ko): the ioctls on its framebuffers (/dev/fbN) and on
 * /dev/hdal_lcd200_0, with the vendor's numbers and layouts (the NA51068
 * SDK's lcd200_v3/lcd200_fb.h and lcd200_api.h, checked against the
 * NA51103 module: sizes are in the command words). Also the API that
 * open_flcd200-common exports (lcd200_drv_*), which forwards to the ops
 * open_flcd200-pip registers.
 *
 * Both widths: the vendor's AArch64 flcd200-pip (2.0.39, NBD80N36RA-KL-V3)
 * is the same source compiled LP64; its physical addresses are unsigned
 * long, so the structures carrying them grow. Sizes in the comments are
 * AArch32 / AArch64, as its handlers copy them (pinned in lcd200_pip.c).
 */
#ifndef _VIDEOOUT_LCD200_H_
#define _VIDEOOUT_LCD200_H_

#include <linux/ioctl.h>

/* desk_res: the size the planes are composed at */
typedef enum lcd200_indim {
	LCD200_INDIM_NTSC = 0,
	LCD200_INDIM_PAL,
	LCD200_INDIM_640x480,
	LCD200_INDIM_1024x768,
	LCD200_INDIM_1280x1024,
	LCD200_INDIM_720P,
	LCD200_INDIM_1600x1200,
	LCD200_INDIM_1920x1080,
	LCD200_INDIM_2560x1440,
	LCD200_INDIM_64x64,
	LCD200_INDIM_MAX,
	LCD200_INDIM_DUMMY = 0x10000000,
} lcd200_drv_indim_t;

typedef enum lcd200_otype {
	LCD200_OTYPE_CVBS_NTSC = 0,
	LCD200_OTYPE_CVBS_PAL,
	LCD200_OTYPE_VGA_1024x768x60,
	LCD200_OTYPE_VGA_1280x720x60,
	LCD200_OTYPE_VGA_1280x1024x60,
	LCD200_OTYPE_VGA_1600x1200x60,
	LCD200_OTYPE_VGA_1920x1080x60,
	LCD200_OTYPE_HDMI_720x480x60,
	LCD200_OTYPE_HDMI_720x576x50,
	LCD200_OTYPE_HDMI_1024x768x60,
	LCD200_OTYPE_HDMI_1280x720x60,
	LCD200_OTYPE_HDMI_1280x1024x60,
	LCD200_OTYPE_HDMI_1600x1200x60,
	LCD200_OTYPE_HDMI_1920x1080x60,
	LCD200_OTYPE_HDMI_2560x1440x30,
	LCD200_OTYPE_1080P,
	LCD200_OTYPE_64x64,
	LCD200_OTYPE_MAX,
	LCD200_OTYPE_DUMMY = 0x10000000,
} lcd200_drv_otype_t;

typedef enum lcd200_infmt {
	LCD200_INFMT_YUV422,
	LCD200_INFMT_ARGB8888,
	LCD200_INFMT_RGB888,
	LCD200_INFMT_RGB565,
	LCD200_INFMT_ARGB1555,
	LCD200_INFMT_RGB1BPP,
	LCD200_INFMT_RGB2BPP,
	LCD200_INFMT_RGB4BPP,
	LCD200_INFMT_RGB8BPP,
	LCD200_INFMT_MAX,
	LCD200_INFMT_DUMMY = 0x10000000,
} lcd200_drv_infmt_t;

typedef struct lcd200_ckey {		/* 20 bytes */
	int fb_idx;
	int enable;
	int ckey_r;
	int ckey_g;
	int ckey_b;
} lcd200_drv_ckey_t;

typedef struct lcd200_palette {		/* 8 bytes */
	int index;			/* 1..255 (0 is the transparent entry) */
	int rgb565;
} lcd200_drv_palette_t;

typedef struct lcd200_sysinfo {		/* 20 bytes */
	int fps;
	int idim_xres;
	int idim_yres;
	int odim_xres;
	int odim_yres;
} lcd200_drv_sysinfo_t;

typedef enum lcd200_dispdev {
	HDMI_LCD200_RGB = 0x1,
	VGA_LCD200_RGB = 0x10,
	EXT0_LCD200_RGB = 0x100,
	EXT0_LCD200_BT1120 = 0x200,
	EXT1_LCD200_RGB0 = 0x1000,
	EXT1_LCD200_BT1120 = 0x2000,
	CVBS_LCD200 = 0x10000,
	DISPDEV_LCD200_DUMMY = 0x10000000,
} lcd200_drv_dispdev_t;

#define LCD200_EDID_TABLE_MAX	20

typedef struct lcd200_edid {		/* 84 bytes */
	int otype[LCD200_EDID_TABLE_MAX];	/* lcd200_drv_otype_t */
	int valid_num;
} lcd200_drv_edid_t;

typedef struct lcd200_mp {		/* 168 / 184 bytes: SET_MP_INIT */
	int indim;			/* lcd200_drv_indim_t */
	int otype;			/* lcd200_drv_otype_t */
	int fb0_fb1_buf_share;
	int homology;			/* set: do not register to videograph */
	struct {
		int max_w;
		int max_h;
		int max_bpp;
		int gui_pan_display;
		unsigned long buf_paddr;	/* 0: the driver allocates */
		unsigned int buf_len;
		int reserved[5];
	} plane[3];
	int reserved[5];
} lcd200_drv_mp_t;

typedef struct lcd200_iq {		/* 32 bytes */
	int brightness;			/* -127..127 */
	struct {
		unsigned int k0, k1;	/* 0..15 */
		unsigned int threshold0, threshold1;	/* 0..255 */
	} sharpness;
	struct {
		unsigned int contrast;	/* 1..31 */
	} contrast;
	struct {
		int cos_val;		/* -32..32 */
		int sin_val;
	} hue;
} lcd200_drv_iq_t;

/* SET_IOCURSOR's argument: a struct fb_cursor as the kernel lays it out */
struct lcd200_fb_cursor {			/* 72 / 104 bytes */
	unsigned short set, enable, rop, pad;
	unsigned long mask;			/* user pointer, unused */
	unsigned short hot_x, hot_y;		/* ignored, as the vendor's */
	struct {				/* struct fb_image */
		unsigned int dx, dy, width, height, fg_color, bg_color;
		unsigned char depth;
		unsigned long data;		/* user pointer */
		struct {			/* struct fb_cmap */
			unsigned int start, len;
			unsigned long red, green, blue, transp;	/* user pointers to u16 */
		} cmap;
	} image;
};

struct lcd200_indim_otype {
	int indim;
	int otype;
};

struct lcd200_layer_mapping {
	int layerid[3];
};

struct lcd200_blending {
	int blend_h;			/* 0..255 */
	int blend_l;
};

struct lcd200_wbaddr_ex {		/* 64 / 96 bytes */
	int enable;
	int wb_lx, wb_ty, wb_rx, wb_by;
	int wb_width, wb_height;
	unsigned long wb_ba[5];
	unsigned int piece_buffer_sz;
	unsigned int num_of_piece;
	unsigned long share_mem_ba;
	unsigned int share_mem_sz;
};

/*
 * The write-back's x/y offset (the AArch64 vendor's 2.0.39, which the
 * 64-bit App calls): SET_WB_XY_OFT takes 7 ints, of which the vendor keeps
 * words 3..6 for shifting the shown write-back picture while its
 * cvbs_start_oft_en (module parameter, or its kernel export) is set;
 * GET_WB_XY_OFT_EN returns that. SET_BOOTLOGO_STATE (an int) sets its
 * bootlogo_state parameter.
 */
struct lcd200_wb_xy_oft {			/* 28 bytes */
	int v[7];
};

#define LCD200_IOC_MAGIC		'h'
/* on the framebuffers */
#define LCD200_IOC_GET_EDID		_IOR(LCD200_IOC_MAGIC, 1, struct lcd200_edid)
#define LCD200_IOC_SET_EDID		_IOW(LCD200_IOC_MAGIC, 2, unsigned int)
/* the number says unsigned int; the vendor copies an unsigned long (8 bytes in AArch64) */
#define LCD200_IOC_GET_FBPADDR		_IOR(LCD200_IOC_MAGIC, 3, unsigned int)
#define LCD200_IOC_GET_INDIM_OTYPE	_IOR(LCD200_IOC_MAGIC, 4, struct lcd200_indim_otype)
#define LCD200_IOC_SET_INDIM_OTYPE	_IOW(LCD200_IOC_MAGIC, 5, struct lcd200_indim_otype)
/*
 * The hardware cursor: the argument is a pointer to a 32-bit struct
 * fb_cursor (72 bytes; struct lcd200_fb_cursor32), as the vendor's
 * dev_cursor() and the SDK's test_lcd_cur use it: 32x32, depth 2, a colour
 * map from index 1 (up to 3).
 */
#define LCD200_IOC_SET_IOCURSOR		_IOW(LCD200_IOC_MAGIC, 7, unsigned int)
#define LCD200_IOC_SET_COLOR_KEY	_IOW(LCD200_IOC_MAGIC, 12, struct lcd200_ckey)
#define LCD200_IOC_GET_INFMT		_IOR(LCD200_IOC_MAGIC, 14, unsigned int)
#define LCD200_IOC_SET_INFMT		_IOW(LCD200_IOC_MAGIC, 15, unsigned int)
#define LCD200_IOC_GET_PLANE_STATE	_IOR(LCD200_IOC_MAGIC, 20, int)	/* pip mode 0..2 */
#define LCD200_IOC_SET_PLANE_STATE	_IOW(LCD200_IOC_MAGIC, 21, int)
#define LCD200_IOC_GET_LAYER_MAPPING	_IOR(LCD200_IOC_MAGIC, 24, struct lcd200_layer_mapping)
#define LCD200_IOC_SET_LAYER_MAPPING	_IOW(LCD200_IOC_MAGIC, 25, struct lcd200_layer_mapping)
#define LCD200_IOC_GET_BLENDING		_IOR(LCD200_IOC_MAGIC, 28, struct lcd200_blending)
#define LCD200_IOC_SET_BLENDING		_IOW(LCD200_IOC_MAGIC, 29, struct lcd200_blending)
#define LCD200_IOC_SET_PALETTE		_IOW(LCD200_IOC_MAGIC, 30, struct lcd200_palette)
#define LCD200_IOC_GET_INFO		_IOR(LCD200_IOC_MAGIC, 31, struct lcd200_sysinfo)
#define LCD200_IOC_SET_DISPDEV		_IOW(LCD200_IOC_MAGIC, 32, int)
#define LCD200_IOC_SET_CHIPSTATE	_IOW(LCD200_IOC_MAGIC, 33, int)
#define LCD200_IOC_GET_IQ		_IOR(LCD200_IOC_MAGIC, 40, struct lcd200_iq)
#define LCD200_IOC_SET_IQ		_IOW(LCD200_IOC_MAGIC, 41, struct lcd200_iq)
#define LCD200_IOC_SET_WBADDR_EX	_IOW(LCD200_IOC_MAGIC, 51, struct lcd200_wbaddr_ex)
#define LCD200_IOC_SET_BOOTLOGO_STATE	_IOW(LCD200_IOC_MAGIC, 50, int)
#define LCD200_IOC_SET_WB_XY_OFT	_IOW(LCD200_IOC_MAGIC, 52, struct lcd200_wb_xy_oft)
#define LCD200_IOC_GET_WB_XY_OFT_EN	_IOR(LCD200_IOC_MAGIC, 53, int)
/* on /dev/hdal_lcd200_0 */
#define LCD200_IOC_SET_MP_INIT		_IOW(LCD200_IOC_MAGIC, 35, struct lcd200_mp)
#define LCD200_IOC_SET_MP_UNINIT	_IOW(LCD200_IOC_MAGIC, 36, int)
#define LCD200_IOC_GET_MP_INIT_DONE	_IOR(LCD200_IOC_MAGIC, 37, int)
/* declared with an int, copies the whole struct lcd200_mp (vendor) */
#define LCD200_IOC_GET_MP		_IOR(LCD200_IOC_MAGIC, 38, int)

/*
 * The AArch32 layouts of the structures that differ, for 32-bit callers
 * of the AArch64 kernel (compat_ioctl; nvt_compat.h): addresses and user
 * pointers 32 bits; the commands are the AArch32 build's numbers.
 */
typedef struct lcd200_mp32 {		/* 168 bytes */
	int indim;
	int otype;
	int fb0_fb1_buf_share;
	int homology;
	struct {
		int max_w;
		int max_h;
		int max_bpp;
		int gui_pan_display;
		unsigned int buf_paddr;
		unsigned int buf_len;
		int reserved[5];
	} plane[3];
	int reserved[5];
} lcd200_drv_mp32_t;

struct lcd200_fb_cursor32 {		/* 72 bytes: a 32-bit struct fb_cursor */
	unsigned short set, enable, rop, pad;
	unsigned int mask;
	unsigned short hot_x, hot_y;
	struct {
		unsigned int dx, dy, width, height, fg_color, bg_color;
		unsigned char depth;
		unsigned int data;
		struct {
			unsigned int start, len;
			unsigned int red, green, blue, transp;
		} cmap;
	} image;
};

struct lcd200_wbaddr_ex32 {		/* 64 bytes */
	int enable;
	int wb_lx, wb_ty, wb_rx, wb_by;
	int wb_width, wb_height;
	unsigned int wb_ba[5];
	unsigned int piece_buffer_sz;
	unsigned int num_of_piece;
	unsigned int share_mem_ba;
	unsigned int share_mem_sz;
};

#define LCD200_IOC_SET_MP_INIT32	_IOW(LCD200_IOC_MAGIC, 35, struct lcd200_mp32)	/* 0x40a86823 */
#define LCD200_IOC_SET_WBADDR_EX32	_IOW(LCD200_IOC_MAGIC, 51, struct lcd200_wbaddr_ex32)	/* 0x40406833 */

#ifdef __KERNEL__
#include <linux/types.h>

/* what open_flcd200-pip registers with open_flcd200-common */
typedef struct _lcd200_cmn_ops {
	int (*set_deskres_otype)(int chip_idx, lcd200_drv_indim_t in_dim, lcd200_drv_otype_t otype);
	int (*get_deskres_otype)(int chip_idx, lcd200_drv_indim_t *in_dim, lcd200_drv_otype_t *otype);
	int (*set_deskres)(int chip_idx, lcd200_drv_indim_t in_dim);
	int (*get_deskres)(int chip_idx, lcd200_drv_indim_t *in_dim);
	int (*set_otype)(int chip_idx, lcd200_drv_otype_t otype);
	int (*get_otype)(int chip_idx, lcd200_drv_otype_t *otype);
	int (*get_plane_paddr)(int chip_idx, int plane, phys_addr_t *paddr, u32 *vaddr);
	int (*set_plane_paddr)(int chip_idx, int plane, phys_addr_t paddr);
	int (*set_infmt)(int chip_idx, int plane, lcd200_drv_infmt_t infmt);
	int (*get_infmt)(int chip_idx, int plane, lcd200_drv_infmt_t *infmt);
	int (*set_ckey)(int chip_idx, lcd200_drv_ckey_t *ckey);
	int (*set_chanstate)(int chip_idx, u32 pip_mode);
	int (*get_chanstate)(int chip_idx, u32 *pip_mode);
	int (*set_layermapping)(int chip_idx, int layer0_id, int layer1_id, int layer2_id);
	int (*get_layermapping)(int chip_idx, int *layer0_id, int *layer1_id, int *layer2_id);
	int (*set_blend)(int chip_idx, u32 blend_h, u32 blend_l);
	int (*get_blend)(int chip_idx, u32 *blend_h, u32 *blend_l);
	int (*set_argb1555)(int chip_idx, int chan, int alpha0_val, int alpha1_val);
	int (*get_argb1555)(int chip_idx, int chan, int *alpha0_val, int *alpha1_val);
	int (*set_palette)(int chip_idx, int pal_idx, int pal_val);
	int (*get_sysinfo)(int chip_idx, lcd200_drv_sysinfo_t *sysinfo);
	int (*set_srcfps)(int chip_idx, int fps);
	int (*get_edid)(int chip_idx, lcd200_drv_edid_t *edid);
	int (*get_iq)(int chip_idx, lcd200_drv_iq_t *iq);
	int (*set_iq)(int chip_idx, lcd200_drv_iq_t *iq);
	int (*set_mp_init)(int chip_idx, lcd200_drv_mp_t *mp, int mp_len);
	int (*set_mp_uninit)(int chip_idx);
	int (*set_dispdev)(int chip_idx, unsigned int dispdev_bmap);
} lcd200_cmn_ops_t;

#define LCD200_MAX_CHIP		1

int lcd200_cmn_register_ops(u32 chip_idx, lcd200_cmn_ops_t *ops);
int lcd200_cmn_deregister_ops(u32 chip_idx);

/* each returns -ENODEV while no ops are registered, else what the op returns */
int lcd200_drv_set_deskres_otype(int chip_idx, lcd200_drv_indim_t in_dim, lcd200_drv_otype_t otype);
int lcd200_drv_get_deskres_otype(int chip_idx, lcd200_drv_indim_t *in_dim, lcd200_drv_otype_t *otype);
int lcd200_drv_set_deskres(int chip_idx, lcd200_drv_indim_t in_dim);
int lcd200_drv_get_deskres(int chip_idx, lcd200_drv_indim_t *in_dim);
int lcd200_drv_set_otype(int chip_idx, lcd200_drv_otype_t otype);
int lcd200_drv_get_otype(int chip_idx, lcd200_drv_otype_t *otype);
int lcd200_drv_get_plane_paddr(int chip_idx, int plane, phys_addr_t *paddr, u32 *vaddr);
int lcd200_drv_set_plane_paddr(int chip_idx, int plane, phys_addr_t paddr);
int lcd200_drv_set_infmt(int chip_idx, int plane, lcd200_drv_infmt_t infmt);
int lcd200_drv_get_infmt(int chip_idx, int plane, lcd200_drv_infmt_t *infmt);
int lcd200_drv_set_ckey(int chip_idx, lcd200_drv_ckey_t *ckey);
int lcd200_drv_set_chanstate(int chip_idx, unsigned int pip_mode);
int lcd200_drv_get_chanstate(int chip_idx, unsigned int *pip_mode);
int lcd200_drv_set_layermapping(int chip_idx, int layer0_id, int layer1_id, int layer2_id);
int lcd200_drv_get_layermapping(int chip_idx, int *layer0_id, int *layer1_id, int *layer2_id);
int lcd200_drv_set_blend(int chip_idx, unsigned int blend_h, unsigned int blend_l);
int lcd200_drv_get_blend(int chip_idx, unsigned int *blend_h, unsigned int *blend_l);
int lcd200_drv_set_argb1555(int chip_idx, int chan, int alpha0_val, int alpha1_val);
int lcd200_drv_get_argb1555(int chip_idx, int chan, int *alpha0_val, int *alpha1_val);
int lcd200_drv_set_palette(int chip_idx, lcd200_drv_palette_t *palette);
int lcd200_drv_get_sysinfo(int chip_idx, lcd200_drv_sysinfo_t *sysinfo);
int lcd200_drv_set_srcfps(int chip_idx, int fps);
int lcd200_drv_get_edid(int chip_idx, lcd200_drv_edid_t *edid);
int lcd200_drv_get_iq(int chip_idx, lcd200_drv_iq_t *iq);
int lcd200_drv_set_iq(int chip_idx, lcd200_drv_iq_t *iq);
int lcd200_drv_set_mp_init(int chip_idx, lcd200_drv_mp_t *mp, int mp_len);
int lcd200_drv_set_mp_uninit(int chip_idx);
int lcd200_drv_set_dispdev(int chip_idx, unsigned int dispdev_bmap);

/* /proc/flcd200 (open_flcd200-common's), for the other two modules' files */
struct proc_dir_entry *flcd200_proc_root(void);
#endif

#endif /* _VIDEOOUT_LCD200_H_ */
