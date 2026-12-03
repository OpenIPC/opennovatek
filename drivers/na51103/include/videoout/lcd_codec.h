/* SPDX-License-Identifier: GPL-2.0 */
/*
 * lcd_codec (vendor kdrv_videoout/lcd_codec/lcd_codec.ko; open_lcd_codec.ko
 * here): the meeting point of the display controllers' "pip" drivers
 * (open_flcd300-pip, open_flcd200-pip) and the output encoders behind them
 * (open_nvt_hdmi20, open_nvt_tve100).
 *
 * An encoder registers a codec_driver_t per output type it drives, the
 * codec id being the vendor's output_type_t number (OUTPUT_TYPE_NTSC_0 = 0,
 * OUTPUT_TYPE_VGA_1024x768_8 = 8, the HDMI ones 40..99: see
 * lcd310_logic.h). A display registers a codec_setup_t for each output it
 * feeds (LCD310 feeds HDMI and VGA at once) whose device.output_type names
 * the codec, with tunnel_data a videoout_dev_info_t describing the mode.
 * probe(private) runs at registration; when a driver and a display meet
 * (in either order) lcd_codec calls enc_proc_init() and
 * setting(tunnel_data). A display that changes mode calls
 * codec_pip_new_device() again with the same setup (setting() again), or
 * with a new output_type (off the old codec, onto the new one).
 *
 * The structures are the vendor's (NA51068 SDK lcd_codec/codec.h), kept so
 * that the layout seen by every module of this group stays the same as the
 * stock modules'.
 */
#ifndef _VIDEOOUT_LCD_CODEC_H_
#define _VIDEOOUT_LCD_CODEC_H_

#ifdef __KERNEL__
#include <linux/list.h>
#include <linux/types.h>
#endif

#define CODEC_MAKE_ID(x, y)	((x) * 10000 + (y))
#define CODEC_NAME_LEN		30

enum lcdc {
	LCDC_300 = 0,		/* LCD310 (the SDK's "lcd300") */
	LCDC_210,		/* LCD210 (the SDK's "lcd200") */
	LCDC_NONE
};

#define CODEC_MAX_LCD		2	/* lcd_idx 0..1 per controller type */

typedef enum {
	VOUT_RES_320x240	= 1,
	VOUT_RES_720x480	= 2,
	VOUT_RES_NTSC		= VOUT_RES_720x480,
	VOUT_RES_720x576	= 3,
	VOUT_RES_PAL		= VOUT_RES_720x576,
	VOUT_RES_640x480	= 4,
	VOUT_RES_800x600	= 5,
	VOUT_RES_1024x768	= 6,
	VOUT_RES_1280x720	= 7,
	VOUT_RES_1280x1024	= 8,
	VOUT_RES_1600x1200	= 9,
	VOUT_RES_1680x1050	= 10,
	VOUT_RES_1920x1080	= 11,
	VOUT_RES_3840x2160	= 12,
	VOUT_RES_2560x1440	= 13,
} video_out_res_t;

/* the kind of output (videoout_dev_info_t.video_out_type) */
typedef enum {
	VOUT_TYPE_TV	= 0,
	VOUT_TYPE_VGA	= 1,
	VOUT_TYPE_HDMI	= 2,
} video_out_type_t;

typedef enum videoout_source {
	VOUT_SOURCE_LCD210_0 = 0,
	VOUT_SOURCE_LCD210_1 = 1,	/* TV out only */
	VOUT_SOURCE_LCD310_0 = 2,
	VOUT_SOURCE_LCD310_1 = 3,
} videoout_source_t;

typedef enum videoout_mode {
	VOUT_MODE_YCBCR444	= 0,
	VOUT_MODE_RGB888	= 1,
} videoout_mode_t;

typedef enum videoout_fps {
	VOUT_FPS_25	= 0,
	VOUT_FPS_30	= 1,
	VOUT_FPS_50	= 2,
	VOUT_FPS_60	= 3,
	VOUT_FPS_12	= 4,
	VOUT_FPS_15	= 5,
	VOUT_FPS_18	= 6,
} videoout_fps_t;

/*
 * tunnel_data from a display to its encoder: the vendor's six fields,
 * then the exact timing (the vendor's encoders looked it up by
 * video_out_res, which has no entry for several of the modes LCD310 runs)
 */
typedef struct videoout_dev_info {
	video_out_type_t	video_out_type;
	video_out_res_t		video_out_res;
	videoout_source_t	video_out_source;
	videoout_mode_t		video_out_mode;
	videoout_fps_t		video_out_fps;
	unsigned long		pixclock;	/* Hz */
	unsigned short		width, height;	/* active picture */
	unsigned char		fps;		/* frames per second */
	unsigned char		vic;		/* CEA-861 VIC, 0 for a VESA timing */
	unsigned char		aspect;		/* AVI picture aspect: 0 none, 1 4:3, 2 16:9 */
	unsigned char		reserved;
} videoout_dev_info_t;

typedef struct {			/* 0x3c bytes */
	unsigned int codec_id;		/* 0x00 an output_type_t number */
	char name[CODEC_NAME_LEN + 1];	/* 0x04 */
	int (*probe)(void *private);	/* 0x24 at registration; < 0 refuses it */
	void (*setting)(void *tunnel_data);	/* 0x28 each time a display (re)configures */
	int (*enc_proc_init)(void);	/* 0x2c when a display first meets the codec */
	void (*enc_proc_remove)(void);	/* 0x30 */
	void (*remove)(void *private);	/* 0x34 */
	void *private;			/* 0x38 */
} codec_driver_t;

typedef struct {
	unsigned int output_type;	/* a codec_id */
	void *tunnel_data;		/* a videoout_dev_info_t * */
} codec_device_t;

#ifdef __KERNEL__
typedef struct {
	codec_driver_t driver;		/* 0x00 */
	codec_device_t device;		/* 0x3c */
	struct list_head list;		/* 0x44 */
} codec_setup_t;

/* 0, or -1 (no name, id already registered, probe failed) */
int codec_driver_register(codec_driver_t *driver);
int codec_driver_deregister(codec_driver_t *driver);
/* 0, or -1 (bad index, the codec is in use by another display) */
int codec_pip_new_device(unsigned char lcd_idx, codec_setup_t *setup, enum lcdc lcdc_idx);
int codec_pip_remove_device(unsigned char lcd_idx, codec_setup_t *setup, enum lcdc lcdc_idx);
/* the output_type a display registered, or -1 */
int codec_get_output_type(int lcd_idx, enum lcdc lcdc_idx);
/* /proc/flcd_codec, for the encoders' own entries */
struct proc_dir_entry *codec_get_rootproc(void);

/* kept for the vendor's symbol list; open_lcd_codec does this at load */
int codec_middleware_init(void);
void codec_middle_exit(void);
int codec_proc_init(void);
void codec_proc_remove(void);
#endif

#endif /* _VIDEOOUT_LCD_CODEC_H_ */
