// SPDX-License-Identifier: GPL-2.0
/*
 * videoenc: exercises /dev/videoenc (open_kflow_videoenc) the way HDAL
 * does: open an H.26x channel's hardware, set and read back OSG windows,
 * the OSG colour transform, mask windows, palette and mosaic, read the
 * engine limits, check the refused JPEG OSG ioctl, close. An OSG picture
 * has to be in the tree's HDAL area (/hdal-memory/media): one at no
 * address, in the kernel's memory or running past the area is refused.
 *
 *   videoenc test [minor]     exit status 0 when every step behaves
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <kflow_videoenc/kflow_videoenc_h26x.h>

#define FD_OF(type, minor)	(((unsigned int)(type) << 24) | ((minor) & 0xfff))

static int fails;
static unsigned int hdal_base = 0x06e00000, hdal_size = 0x1200000;

/* the tree's /hdal-memory/media: reg = <hi lo size>, big endian */
static void read_hdal_area(void)
{
	unsigned char c[12];
	FILE *f = fopen("/proc/device-tree/hdal-memory/media/reg", "rb");

	if (!f)
		return;
	if (fread(c, 1, sizeof(c), f) == sizeof(c)) {
		hdal_base = (unsigned int)c[4] << 24 | c[5] << 16 | c[6] << 8 | c[7];
		hdal_size = (unsigned int)c[8] << 24 | c[9] << 16 | c[10] << 8 | c[11];
	}
	fclose(f);
}

static int io(int dev, unsigned long cmd, void *arg, const char *name, int want_errno)
{
	int r = ioctl(dev, cmd, arg);
	int e = r < 0 ? errno : 0;

	printf("%-28s %s", name, r < 0 ? strerror(e) : "ok");
	if (e != want_errno) {
		printf("  <- expected %s", want_errno ? strerror(want_errno) : "ok");
		fails++;
	}
	printf("\n");
	return r;
}

int main(int argc, char **argv)
{
	unsigned int minor = argc > 2 ? strtoul(argv[2], NULL, 0) : 3;
	unsigned int fd = FD_OF(0x31, minor);
	KFLOW_VIDEOENC_FD_INFO fi = { fd, 0 };
	KFLOW_VIDEOENC_HW_SPEC_INFO spec;
	FD_H26XENC_OSG_RGB2YUV rgb;
	FD_H26XENC_OSG_WIN osg, osg2;
	FD_H26XENC_MASK_WIN mask, mask2;
	FD_H26XENC_MASK_PALETTE_TABLE pal;
	FD_H26XENC_MASK_MOSAIC_BLOCK mos;
	int dev, i;

	if (argc < 2 || strcmp(argv[1], "test")) {
		fprintf(stderr, "usage: %s test [minor]\n", argv[0]);
		return 2;
	}
	read_hdal_area();
	dev = open("/dev/videoenc", O_RDWR);
	if (dev < 0) {
		perror("/dev/videoenc");
		return 1;
	}
	io(dev, KFLOW_VIDEOENC_IOC_FD_OPEN, &fi, "FD_OPEN", 0);

	memset(&spec, 0, sizeof(spec));
	if (!io(dev, KFLOW_VIDEOENC_IOC_GET_HW_SPEC_INFO, &spec, "GET_HW_SPEC_INFO", 0))
		printf("  h264 %ux%u..%ux%u, osg windows %u\n", spec.h264.min_dim.w,
		       spec.h264.min_dim.h, spec.h264.max_dim.w, spec.h264.max_dim.h,
		       spec.h26x.osg_win_max_num);

	memset(&rgb, 0, sizeof(rgb));
	rgb.fd = fd;
	for (i = 0; i < 9; i++)
		rgb.st_osg_rgb2yuv.rgb_to_yuv[i / 3][i % 3] = 10 + i;
	io(dev, H26X_ENC_IOC_SET_OSG_RGB2YUV, &rgb, "SET_OSG_RGB2YUV", 0);

	memset(&osg, 0, sizeof(osg));
	osg.fd = fd;
	osg.st_osg_win.osg_idx = 1;
	osg.st_osg_win.enable = 1;
	osg.st_osg_win.st_grap.type = 0;		/* ARGB1555 */
	osg.st_osg_win.st_grap.width = 64;
	osg.st_osg_win.st_grap.height = 16;
	osg.st_osg_win.st_grap.line_offset = 128;
	osg.st_osg_win.st_disp.pos_x = 16;
	osg.st_osg_win.st_disp.pos_y = 8;
	osg.st_osg_win.st_disp.bg_alpha = 2;
	osg.st_osg_win.st_disp.fg_alpha = 7;
	/* the picture's address: none, the kernel's, past the HDAL area's end: refused */
	osg.st_osg_win.st_grap.pa_addr = 0;
	io(dev, H26X_ENC_IOC_SET_OSG_WIN, &osg, "SET_OSG_WIN at 0", EINVAL);
	osg.st_osg_win.st_grap.pa_addr = 0x8000;
	io(dev, H26X_ENC_IOC_SET_OSG_WIN, &osg, "SET_OSG_WIN in the kernel", EINVAL);
	osg.st_osg_win.st_grap.pa_addr = hdal_base + hdal_size - 1024;	/* 2048 bytes */
	io(dev, H26X_ENC_IOC_SET_OSG_WIN, &osg, "SET_OSG_WIN past the area", EINVAL);
	osg.st_osg_win.st_grap.pa_addr = hdal_base + 0x100000;
	osg.st_osg_win.st_grap.width = 0x2000 + 64;	/* past the engine's 13 bits */
	io(dev, H26X_ENC_IOC_SET_OSG_WIN, &osg, "SET_OSG_WIN width 8256", EINVAL);
	osg.st_osg_win.st_grap.width = 64;
	/* a mask window (mode 1) reads no picture: no address needed */
	osg.st_osg_win.st_grap.pa_addr = 0;
	osg.st_osg_win.st_disp.mode = 1;
	io(dev, H26X_ENC_IOC_SET_OSG_WIN, &osg, "SET_OSG_WIN mask, no picture", 0);
	osg.st_osg_win.st_disp.mode = 0;
	osg.st_osg_win.st_grap.pa_addr = hdal_base + 0x100000;
	io(dev, H26X_ENC_IOC_SET_OSG_WIN, &osg, "SET_OSG_WIN 1", 0);
	memset(&osg2, 0, sizeof(osg2));
	osg2.fd = fd;
	osg2.st_osg_win.osg_idx = 1;
	io(dev, H26X_ENC_IOC_GET_OSG_WIN, &osg2, "GET_OSG_WIN 1", 0);
	if (osg2.st_osg_win.st_grap.width != 64 || osg2.st_osg_win.st_disp.fg_alpha != 7) {
		printf("  OSG window read back wrong\n");
		fails++;
	}
	osg.st_osg_win.osg_idx = 8;
	io(dev, H26X_ENC_IOC_SET_OSG_WIN, &osg, "SET_OSG_WIN 8 (too many)", EINVAL);

	memset(&mask, 0, sizeof(mask));
	mask.fd = fd;
	mask.st_mask_win.mask_idx = 2;
	mask.st_mask_win.enable = 1;
	mask.st_mask_win.alpha = 256;
	mask.st_mask_win.st_pos[0].pos_x = 32;
	mask.st_mask_win.st_pos[0].pos_y = 32;
	mask.st_mask_win.st_pos[1].pos_x = 96;
	mask.st_mask_win.st_pos[1].pos_y = 32;
	mask.st_mask_win.st_pos[2].pos_x = 96;
	mask.st_mask_win.st_pos[2].pos_y = 64;
	mask.st_mask_win.st_pos[3].pos_x = 32;
	mask.st_mask_win.st_pos[3].pos_y = 64;
	io(dev, H26X_ENC_IOC_SET_MASK_WIN, &mask, "SET_MASK_WIN 2", 0);
	memset(&mask2, 0, sizeof(mask2));
	mask2.fd = fd;
	mask2.st_mask_win.mask_idx = 2;
	io(dev, H26X_ENC_IOC_GET_MASK_WIN, &mask2, "GET_MASK_WIN 2", 0);
	if (mask2.st_mask_win.st_pos[2].pos_x != 96) {
		printf("  mask window read back wrong\n");
		fails++;
	}
	memset(&pal, 0, sizeof(pal));
	pal.fd = fd;
	for (i = 0; i < 8; i++) {
		pal.st_mask_pal.pal_y[i] = 16 * i;
		pal.st_mask_pal.pal_cb[i] = 128;
		pal.st_mask_pal.pal_cr[i] = 128;
	}
	io(dev, H26X_ENC_IOC_SET_MASK_PAL, &pal, "SET_MASK_PAL", 0);
	memset(&mos, 0, sizeof(mos));
	mos.fd = fd;
	mos.st_mask_mosaic_block.mosaic_blk_w = 16;
	mos.st_mask_mosaic_block.mosaic_blk_h = 16;
	io(dev, H26X_ENC_IOC_SET_MASK_MOSAIC_SIZE, &mos, "SET_MASK_MOSAIC_SIZE", 0);

	memset(&osg, 0, sizeof(osg));
	osg.fd = FD_OF(0x33, 0);
	io(dev, JPEG_ENC_IOC_SET_OSG_WIN, &osg, "JPEG SET_OSG_WIN (refused)", EINVAL);
	io(dev, _IOWR('e', 199, int), &fi, "unknown command", ENOTTY);

	io(dev, KFLOW_VIDEOENC_IOC_FD_CLOSE, &fi, "FD_CLOSE", 0);
	close(dev);
	printf("videoenc: %d unexpected result(s)\n", fails);
	return fails ? 1 : 0;
}
