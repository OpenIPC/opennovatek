/* SPDX-License-Identifier: GPL-2.0 */
/*
 * LCD310 (the SDK's "LCD300"; vendor flcd300-{common,drv,pip}.ko, open
 * open_flcd300-*.ko here): the user-space ABI.
 *
 * - /dev/fb0../dev/fb2: the three planes of LCD310 #0 (fb0 video, fb1 GUI,
 *   fb2 cursor as the NVR firmware uses them). Their ioctls are the
 *   LCD300_IOC_* below ('g'), next to the standard fbdev ones.
 * - /dev/hdal_lcd300_0: the HDAL's module-parameter interface
 *   (LCD300_IOC_SET_MP_INIT and friends, the pixel clock).
 *
 * Numbers and layouts are the vendor's: the NA51068 SDK's lcd300_fb.h and
 * lcd300_api.h, checked against the NA51103 flcd300-pip.ko's handler (the
 * sizes in its ioctl numbers) and the codes the stock App uses. Plain C
 * types: tools include it too.
 *
 * Both widths: the vendor's AArch64 build (NBD80N36RA-KL-V3, flcd300-pip
 * 2.1.31) is the same source compiled LP64, so the physical addresses it
 * declares unsigned long (buffers, write-back) are 8 bytes there and the
 * structures carrying them grow; the sizes in the comments are AArch32 /
 * AArch64, as its handlers copy them (pinned in flcd300_pip.c).
 */
#ifndef _VIDEOOUT_LCD300_H_
#define _VIDEOOUT_LCD300_H_

#ifdef __KERNEL__
#include <linux/ioctl.h>
#else
#include <sys/ioctl.h>
#endif

/* desktop (input) resolution */
enum lcd300_indim {
	LCD300_INDIM_NTSC = 0,
	LCD300_INDIM_PAL,
	LCD300_INDIM_640x480,
	LCD300_INDIM_1024x768,
	LCD300_INDIM_1280x1024,
	LCD300_INDIM_720P,
	LCD300_INDIM_1600x1200,
	LCD300_INDIM_2560x720,
	LCD300_INDIM_1920x1080,
	LCD300_INDIM_2560x1440,
	LCD300_INDIM_3840x1080,
	LCD300_INDIM_3840x2160,
	LCD300_INDIM_1440x900,
	LCD300_INDIM_1680x1050,
	LCD300_INDIM_1920x1200,
	LCD300_INDIM_800x600,
	LCD300_INDIM_MAX,
};

/*
 * output type: the interface and its timing. The numbers are the vendor's
 * flcd300-pip's (its otype -> lcd_codec output id table), as the Apps pass
 * them in LCD300_IOC_SET_MP_INIT / FB SET_INDIM_OTYPE. NA51103's (49 types)
 * has VGA 720x480 at 2, so its HDMI 1280x1024 is 13 (output 50) and HDMI
 * 1080p60 15 (output 51); NA51068's (flcd300-pip 2.1.24, 34 types) has not
 * (12 and 14) and ends at the BT.656 pair.
 */
enum lcd300_otype {
	LCD300_OTYPE_CVBS_NTSC = 0,
	LCD300_OTYPE_CVBS_PAL,
#ifndef CHIP_NA51068
	LCD300_OTYPE_VGA_720x480x60,		/* NA51103 2: output 31 */
#endif
	LCD300_OTYPE_VGA_800x600x60,
	LCD300_OTYPE_VGA_1024x768x60,
	LCD300_OTYPE_VGA_1280x720x60,
	LCD300_OTYPE_VGA_1280x1024x60,
	LCD300_OTYPE_VGA_1600x1200x60,
	LCD300_OTYPE_VGA_1920x1080x60,
	LCD300_OTYPE_HDMI_720x480x60,		/* NA51103 9: output 42 */
	LCD300_OTYPE_HDMI_720x576x50,
	LCD300_OTYPE_HDMI_1024x768x60,
	LCD300_OTYPE_HDMI_1280x720x60,
	LCD300_OTYPE_HDMI_1280x1024x60,		/* NA51103 13: output 50 */
	LCD300_OTYPE_HDMI_1600x1200x60,
	LCD300_OTYPE_HDMI_1920x1080x60,		/* NA51103 15: output 51 */
	LCD300_OTYPE_HDMI_2560x1440x30,
	LCD300_OTYPE_HDMI_3840x2160x30,
	LCD300_OTYPE_HDMI_2560x1440x60,
	LCD300_OTYPE_VGA_1440x900x60,
	LCD300_OTYPE_VGA_1680x1050x60,
	LCD300_OTYPE_VGA_1920x1200x60,
	LCD300_OTYPE_HDMI_1440x900x60,
	LCD300_OTYPE_HDMI_1680x1050x60,
	LCD300_OTYPE_HDMI_1920x1200x60,
	LCD300_OTYPE_1080P,		/* BT.1120 1080p60 (output 45) */
	LCD300_OTYPE_HDMI_1920x1080x50,
	LCD300_OTYPE_HDMI_3840x2160x25,
	LCD300_OTYPE_HDMI_1280x720x50,		/* output 81 */
	LCD300_OTYPE_HDMI_1920x1080x24,
	LCD300_OTYPE_HDMI_1920x1080x25,
	LCD300_OTYPE_HDMI_1920x1080x30,
	LCD300_OTYPE_HDMI_800x600x60,
	LCD300_OTYPE_BT656_1280x720x30,
	LCD300_OTYPE_BT656_1280x720x25,
#ifndef CHIP_NA51068
	/* NA51103's: BT.1120 for external encoders (CP9022, TP2910), none on these boards */
	LCD300_OTYPE_BT1120_720P60,		/* 35: output 70 */
	LCD300_OTYPE_BT1120_720P25,
	LCD300_OTYPE_BT1120_720P30,
	LCD300_OTYPE_BT1120_1080P60,
	LCD300_OTYPE_BT1120_1024x768,
	LCD300_OTYPE_BT1120_1280x1024,
	LCD300_OTYPE_BT1120_1600x1200,
	LCD300_OTYPE_HDMI_3840x2160x60,		/* 42: output 98 */
	LCD300_OTYPE_VIRTUAL_64x64,
	LCD300_OTYPE_VGA_1024x600x60,		/* 44: output 100 */
	LCD300_OTYPE_BT1120_720P25_V2,
	LCD300_OTYPE_BT1120_720P30_V2,
	LCD300_OTYPE_BT1120_1080P50,
	LCD300_OTYPE_OUTPUT_102,		/* 48: output 102, not in the table */
#endif
	LCD300_OTYPE_MAX,
};

/* plane input format */
enum lcd300_infmt {
	LCD300_INFMT_YUV422 = 0,
	LCD300_INFMT_YUV422_DPCM,
	LCD300_INFMT_YUV422_SCE,
	LCD300_INFMT_YUV420,
	LCD300_INFMT_YUV420_DPCM,
	LCD300_INFMT_YUV420_SCE,
	LCD300_INFMT_ARGB8888,
	LCD300_INFMT_ARGB8888_RLE,
	LCD300_INFMT_RGB888,
	LCD300_INFMT_RGB888_RLE,
	LCD300_INFMT_RGB565,
	LCD300_INFMT_RGB565_RLE,
	LCD300_INFMT_ARGB1555,
	LCD300_INFMT_ARGB1555_RLE,
	LCD300_INFMT_ARGB5551,
	LCD300_INFMT_ARGB5551_RLE,
	LCD300_INFMT_RGB1BPP,
	LCD300_INFMT_RGB2BPP,
	LCD300_INFMT_RGB4BPP,
	LCD300_INFMT_RGB8BPP,
	LCD300_INFMT_MAX,
};

/* lcd300_drv_set_dispdev() bits: where LCD310's outputs go */
#define HDMI_LCD300_RGB0	0x1
#define HDMI_LCD300_RGB1	0x2
#define VGA_LCD300_RGB0		0x10
#define VGA_LCD300_RGB1		0x20
#define EXT0_LCD300_RGB0	0x100
#define EXT0_LCD300_RGB1	0x200
#define EXT0_LCD300_BT1120	0x400
#define EXT1_LCD300_RGB0	0x1000
#define EXT1_LCD300_RGB1	0x2000
#define EXT1_LCD300_BT1120	0x4000

#define LCD300_PLANES		3
#define LCD300_EDID_TABLE_MAX	20

struct lcd300_edid {				/* 84 bytes */
	int otype[LCD300_EDID_TABLE_MAX];	/* enum lcd300_otype */
	int valid_num;
};

struct lcd300_indim_otype {			/* 8 bytes */
	int indim;
	int otype;
};

struct lcd300_ckey {				/* 20 bytes */
	int fb_idx;
	int enable;
	int ckey_r, ckey_g, ckey_b;
};

struct lcd300_alpha_argb1555 {			/* 8 bytes */
	int alpha0_value;
	int alpha1_value;
};

struct lcd300_plane_state {			/* 12 bytes */
	int plane_state[LCD300_PLANES];
};

struct lcd300_layer_mapping {			/* 12 bytes: the layer of each plane */
	int layerid[LCD300_PLANES];
};

struct lcd300_blending {			/* 12 bytes, 0..255 */
	int blend[LCD300_PLANES];
};

struct lcd300_palette {				/* 8 bytes */
	int index;				/* 0..255 */
	int rgb565;
};

struct lcd300_sysinfo {				/* 20 bytes */
	int fps;
	int idim_xres, idim_yres;
	int odim_xres, odim_yres;
};

struct lcd300_chan_scale {			/* 28 bytes */
	int plane_idx;
	int src_width, src_height;
	int dst_width, dst_height;
	int desk_x, desk_y;
};

struct lcd300_iq {				/* 84 bytes */
	int brightness;				/* -127..127 */
	struct {
		int state;
		int strength;			/* 0..1023 */
	} ce;
	struct {
		int state;
		int hpf0_5x5_gain;
		int hpf1_5x5_gain;
	} sharpness;
	struct {
		unsigned int contrast;		/* 0..255 */
		unsigned int contrast_mode;
	} contrast;
	struct {
		unsigned int hue_sat_enable;
		unsigned int saturation[6];
		int hue[6];
	} hue_sat;
};

/*
 * LCD300_IOC_SET_IOCURSOR's argument, despite the command's int size: a
 * pointer to a struct fb_cursor as the kernel lays it out (72 bytes in
 * AArch32, 104 in AArch64: the vendor's copies that); Sofia sends set = FB_CUR_SETPOS with the position, and set = 0
 * with enable 1 / 0 to show / hide it. The vendor's hardware cursor:
 * image 64x64 at 4 bits a pixel, its mask the same, colour map up to 15
 * entries (only the low byte of each component).
 */
struct lcd300_fb_cursor {			/* 72 / 104 bytes */
	unsigned short set, enable, rop, pad;
	unsigned long mask;			/* user pointer */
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

struct lcd300_fhd_wb {				/* 32 / 40 bytes */
	int enable;
	int wb_lx, wb_ty, wb_rx, wb_by;
	int wb_width, wb_height;
	unsigned long wb_ba;
};

/*
 * LCD300_IOC_SET_WRITEBACK, XM's NA51103 build (52 / 56 bytes): what its
 * pip_set_writeback() copies into the write-back setting (the vendor
 * flcd300-drv's write_back_t: words 1, 2 unused, 3 and 4 two control
 * bits it passes through, 11 the format: 0 YUV 4:2:2, 1 4:2:0, 2 SCE).
 */
struct lcd300_write_back_xm {			/* 52 / 56 bytes */
	int enable;
	int reserved[2];
	int ctrl3, ctrl4;
	int wb_lx, wb_ty, wb_rx, wb_by;
	int wb_width, wb_height;
	int fmt;
	unsigned long wb_paddr;
};

/*
 * XM's write-back jobs (LCD300_IOC_WB_52 queues one, LCD300_IOC_WB_53
 * takes a finished one): the vendor's pip ioctl and set_wb_action() map
 * the 44 / 48 bytes so. A job with valid 0 is not queued; WB_53 returns
 * { width, height, 0.., paddr, 0.. } of the oldest finished job.
 */
struct lcd300_wb_job {				/* 44 / 48 bytes */
	int width, height;			/* the buffer */
	int ctrl3;				/* passed through (struct lcd300_write_back_xm) */
	int reserved;
	int fmt;				/* 0 YUV 4:2:2, 1 4:2:0 */
	int valid;
	unsigned long paddr;
	int wb_lx, wb_ty, wb_rx, wb_by;
};

/* NA51068 (the SDK's lcd300_fb.h): the whole desktop into width x height, 4:2:2 (AArch32 only) */
struct lcd300_write_back {			/* 16 bytes */
	int width;
	int height;
	int state;				/* 0 disabled, 1 enabled */
	unsigned int paddr;
};

struct lcd300_hue_sat {				/* 28 bytes */
	int hue_sat_enable;
	unsigned int hue_sat[6];
};

struct lcd300_ygamma {				/* 196 bytes */
	int gamma_state;
	unsigned int index[16];
	unsigned int y_gm[32];
};

struct lcd300_wbaddr_ex {			/* 64 / 96 bytes */
	int enable;
	int wb_lx, wb_ty, wb_rx, wb_by;
	int wb_width, wb_height;
	unsigned long wb_ba[5];
	unsigned int piece_buffer_sz;
	unsigned int num_of_piece;
	unsigned long share_mem_ba;
	unsigned int share_mem_sz;
};

/* the monitor's modes, as /dev/hdmi20's HDMI_IOC_GET_EDID fills it */
#define MAX_EDID_NU 256
struct edid_info {				/* 0x1408 bytes */
	unsigned int is_valid[MAX_EDID_NU];	/* 0x000 */
	unsigned int w[MAX_EDID_NU];		/* 0x400 */
	unsigned int h[MAX_EDID_NU];		/* 0x800 */
	unsigned char refresh_rate[MAX_EDID_NU];	/* 0xc00 */
	unsigned char is_progress[MAX_EDID_NU];	/* 0xd00 */
	unsigned int aspect_rate[MAX_EDID_NU];	/* 0xe00 ratio_w << 16 | ratio_h */
	unsigned int bEdidValid;		/* 0x1200 */
	unsigned int u32Edidlength;		/* 0x1204 */
	unsigned char u8Edid[512];		/* 0x1208 */
};

/* the HDAL's module parameters (208 / 272 bytes) */
struct lcd300_mp {
	int indim;				/* enum lcd300_indim */
	int otype;				/* enum lcd300_otype */
	struct {
		int max_w, max_h, max_bpp;
		int gui_rld_enable;
		int gui_pan_display;
		unsigned long buf_paddr;	/* the plane's memory, from the caller */
		unsigned int buf_len;
		unsigned long rle_buf_paddr;
		unsigned int rle_buf_len;
		int rle_buf_ratio;
		int src_width, src_height;
		int reserved[3];
	} plane[LCD300_PLANES];
	int reserved[5];
};

#define LCD300_IOC_MAGIC	'g'

/* on /dev/fbN */
#define LCD300_IOC_GET_EDID		_IOR(LCD300_IOC_MAGIC, 1, struct lcd300_edid)
#define LCD300_IOC_SET_EDID		_IOW(LCD300_IOC_MAGIC, 2, unsigned int)
/* the number says unsigned int; the vendor copies an unsigned long (8 bytes in AArch64) */
#define LCD300_IOC_GET_FBPADDR		_IOR(LCD300_IOC_MAGIC, 3, unsigned int)
#define LCD300_IOC_GET_INDIM_OTYPE	_IOR(LCD300_IOC_MAGIC, 4, struct lcd300_indim_otype)
#define LCD300_IOC_SET_INDIM_OTYPE	_IOW(LCD300_IOC_MAGIC, 5, struct lcd300_indim_otype)
#define LCD300_IOC_SET_IOCURSOR		_IOW(LCD300_IOC_MAGIC, 7, unsigned int)
#define LCD300_IOC_RLE_FORCE_REFRESH	_IOW(LCD300_IOC_MAGIC, 8, unsigned int)
#define LCD300_IOC_RLE_SET_INTVAL	_IOW(LCD300_IOC_MAGIC, 9, unsigned int)
#define LCD300_IOC_RLE_GET_INTVAL	_IOR(LCD300_IOC_MAGIC, 10, unsigned int)
#define LCD300_IOC_SET_COLOR_KEY	_IOW(LCD300_IOC_MAGIC, 12, struct lcd300_ckey)
#define LCD300_IOC_GET_INFMT		_IOR(LCD300_IOC_MAGIC, 14, unsigned int)
#define LCD300_IOC_SET_INFMT		_IOW(LCD300_IOC_MAGIC, 15, unsigned int)
#define LCD300_IOC_GET_ALPHA_ARGB1555	_IOR(LCD300_IOC_MAGIC, 16, struct lcd300_alpha_argb1555)
/* _IOR, not _IOW, in the vendor's header: the number is what counts */
#define LCD300_IOC_SET_ALPHA_ARGB1555	_IOR(LCD300_IOC_MAGIC, 17, struct lcd300_alpha_argb1555)
#define LCD300_IOC_GET_PLANE_STATE	_IOR(LCD300_IOC_MAGIC, 20, struct lcd300_plane_state)
#define LCD300_IOC_SET_PLANE_STATE	_IOW(LCD300_IOC_MAGIC, 21, struct lcd300_plane_state)
#define LCD300_IOC_SET_WRITEBACK	_IOW(LCD300_IOC_MAGIC, 22, struct lcd300_write_back_xm)
/* NA51068's flcd300-pip (the SDK's struct lcd300_write_back): 16 bytes */
#define LCD300_IOC_SET_WRITEBACK16	_IOW(LCD300_IOC_MAGIC, 22, struct lcd300_write_back)
#define LCD300_IOC_GET_LAYER_MAPPING	_IOR(LCD300_IOC_MAGIC, 24, struct lcd300_layer_mapping)
#define LCD300_IOC_SET_LAYER_MAPPING	_IOW(LCD300_IOC_MAGIC, 25, struct lcd300_layer_mapping)
#define LCD300_IOC_GET_BLENDING		_IOR(LCD300_IOC_MAGIC, 28, struct lcd300_blending)
#define LCD300_IOC_SET_BLENDING		_IOW(LCD300_IOC_MAGIC, 29, struct lcd300_blending)
#define LCD300_IOC_SET_PALETTE		_IOW(LCD300_IOC_MAGIC, 30, struct lcd300_palette)
#define LCD300_IOC_GET_INFO		_IOR(LCD300_IOC_MAGIC, 31, struct lcd300_sysinfo)
#define LCD300_IOC_SET_DISPDEV		_IOW(LCD300_IOC_MAGIC, 32, int)
#define LCD300_IOC_GET_CHSCALE		_IOWR(LCD300_IOC_MAGIC, 38, struct lcd300_chan_scale)
#define LCD300_IOC_SET_CHSCALE		_IOW(LCD300_IOC_MAGIC, 39, struct lcd300_chan_scale)
#define LCD300_IOC_GET_IQ		_IOR(LCD300_IOC_MAGIC, 40, struct lcd300_iq)
#define LCD300_IOC_SET_IQ		_IOW(LCD300_IOC_MAGIC, 41, struct lcd300_iq)
#define LCD300_IOC_GET_FHD_WB		_IOR(LCD300_IOC_MAGIC, 42, struct lcd300_fhd_wb)
#define LCD300_IOC_SET_FHD_WB		_IOW(LCD300_IOC_MAGIC, 43, struct lcd300_fhd_wb)
#define LCD300_IOC_GET_HUESAT		_IOR(LCD300_IOC_MAGIC, 44, struct lcd300_hue_sat)
#define LCD300_IOC_SET_HUESAT		_IOW(LCD300_IOC_MAGIC, 45, struct lcd300_hue_sat)
#define LCD300_IOC_GET_YGAMMA		_IOR(LCD300_IOC_MAGIC, 46, struct lcd300_ygamma)
#define LCD300_IOC_SET_YGAMMA		_IOW(LCD300_IOC_MAGIC, 47, struct lcd300_ygamma)
#define LCD300_IOC_SET_VGADAC_STATE	_IOW(LCD300_IOC_MAGIC, 48, int)
#define LCD300_IOC_GET_DEVICE_CAPABILITY _IOR(LCD300_IOC_MAGIC, 49, struct edid_info)
#define LCD300_IOC_SET_WBADDR_EX	_IOW(LCD300_IOC_MAGIC, 50, struct lcd300_wbaddr_ex)
#define LCD300_IOC_GET_WBADDR_EX	_IOR(LCD300_IOC_MAGIC, 51, struct lcd300_wbaddr_ex)
/* XM's write-back jobs: queue one; take a finished one (copied out, waits up to 1 s) */
#define LCD300_IOC_WB_52		_IOW(LCD300_IOC_MAGIC, 52, struct lcd300_wb_job)
#define LCD300_IOC_WB_53		_IOW(LCD300_IOC_MAGIC, 53, struct lcd300_wb_job)
/* copies out four ints, the vendor's constant { 80, 80, 80, 0 } */
#define LCD300_IOC_WB_56		_IOW(LCD300_IOC_MAGIC, 56, int[4])

/*
 * The output window (the AArch64 vendor's flcd300-pip 2.1.31, which the
 * 64-bit App calls; not in 2.1.27): the desktop shown in x, y, w, h of
 * the screen, for the LCD lcd_idx (others: ignored). The vendor's
 * set_mixer_scaleout_info() turns it into the margins of its output
 * scaler.
 */
struct lcd300_scaleout {			/* 20 bytes */
	int x, w;
	int y, h;
	int lcd_idx;
};
#define LCD300_IOC_SET_SCALEOUT		_IOW(LCD300_IOC_MAGIC, 61, struct lcd300_scaleout)

/* on /dev/hdal_lcd300_0 */
#define LCD300_IOC_SET_MP_INIT		_IOW(LCD300_IOC_MAGIC, 35, struct lcd300_mp)
#define LCD300_IOC_SET_MP_UNINIT	_IOW(LCD300_IOC_MAGIC, 36, int)
#define LCD300_IOC_GET_MP		_IOR(LCD300_IOC_MAGIC, 37, struct lcd300_mp)
#define LCD300_IOC_GET_MP_INIT_DONE	_IOR(LCD300_IOC_MAGIC, 38, int)
#define LCD300_IOC_SET_CLK		_IOWR(LCD300_IOC_MAGIC, 54, int)	/* kHz in, kHz set out */
#define LCD300_IOC_GET_CLK		_IOR(LCD300_IOC_MAGIC, 55, int)

/*
 * The AArch32 layouts of the structures that differ, for 32-bit callers
 * of the AArch64 kernel (compat_ioctl; nvt_compat.h): the same fields,
 * addresses and user pointers 32 bits. Plain C, so the host tests check
 * them too; the commands are the AArch32 build's numbers.
 */
struct lcd300_mp32 {				/* 208 bytes */
	int indim;
	int otype;
	struct {
		int max_w, max_h, max_bpp;
		int gui_rld_enable;
		int gui_pan_display;
		unsigned int buf_paddr;
		unsigned int buf_len;
		unsigned int rle_buf_paddr;
		unsigned int rle_buf_len;
		int rle_buf_ratio;
		int src_width, src_height;
		int reserved[3];
	} plane[LCD300_PLANES];
	int reserved[5];
};

struct lcd300_fhd_wb32 {			/* 32 bytes */
	int enable;
	int wb_lx, wb_ty, wb_rx, wb_by;
	int wb_width, wb_height;
	unsigned int wb_ba;
};

struct lcd300_write_back_xm32 {			/* 52 bytes */
	int enable;
	int reserved[2];
	int ctrl3, ctrl4;
	int wb_lx, wb_ty, wb_rx, wb_by;
	int wb_width, wb_height;
	int fmt;
	unsigned int wb_paddr;
};

struct lcd300_wb_job32 {			/* 44 bytes */
	int width, height;
	int ctrl3;
	int reserved;
	int fmt;
	int valid;
	unsigned int paddr;
	int wb_lx, wb_ty, wb_rx, wb_by;
};

struct lcd300_wbaddr_ex32 {			/* 64 bytes */
	int enable;
	int wb_lx, wb_ty, wb_rx, wb_by;
	int wb_width, wb_height;
	unsigned int wb_ba[5];
	unsigned int piece_buffer_sz;
	unsigned int num_of_piece;
	unsigned int share_mem_ba;
	unsigned int share_mem_sz;
};

struct lcd300_fb_cursor32 {			/* 72 bytes: a 32-bit struct fb_cursor */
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

#define LCD300_IOC_SET_MP_INIT32	_IOW(LCD300_IOC_MAGIC, 35, struct lcd300_mp32)	/* 0x40d06723 */
#define LCD300_IOC_GET_MP32		_IOR(LCD300_IOC_MAGIC, 37, struct lcd300_mp32)	/* 0x80d06725 */
#define LCD300_IOC_SET_WRITEBACK32	_IOW(LCD300_IOC_MAGIC, 22, struct lcd300_write_back_xm32)
#define LCD300_IOC_GET_FHD_WB32		_IOR(LCD300_IOC_MAGIC, 42, struct lcd300_fhd_wb32)
#define LCD300_IOC_SET_FHD_WB32		_IOW(LCD300_IOC_MAGIC, 43, struct lcd300_fhd_wb32)
#define LCD300_IOC_SET_WBADDR_EX32	_IOW(LCD300_IOC_MAGIC, 50, struct lcd300_wbaddr_ex32)
#define LCD300_IOC_GET_WBADDR_EX32	_IOR(LCD300_IOC_MAGIC, 51, struct lcd300_wbaddr_ex32)
#define LCD300_IOC_WB_52_32		_IOW(LCD300_IOC_MAGIC, 52, struct lcd300_wb_job32)
#define LCD300_IOC_WB_53_32		_IOW(LCD300_IOC_MAGIC, 53, struct lcd300_wb_job32)

#endif /* _VIDEOOUT_LCD300_H_ */
