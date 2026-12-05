// SPDX-License-Identifier: GPL-2.0
/*
 * lcd300mp: the HDAL's LCD310 set-up as the Apps (NA51068's Sofia,
 * NA51103's App) do it, on /dev/hdal_lcd300_0 (open_flcd300-pip loaded
 * with suspend_state=1); shared by both chips' tools:
 *
 *   lcd300mp init <indim> <otype> <gui_paddr> [video_paddr]
 *       LCD300_IOC_SET_MP_INIT: desktop <indim> (enum lcd300_indim), output
 *       <otype> (enum lcd300_otype); plane 1 (the GUI, /dev/fb1) ARGB1555
 *       at the desktop's size in memory at <gui_paddr>, twice for panning;
 *       plane 0 (video) at <video_paddr> if given. The memory is the
 *       caller's (the HDAL's media pool): on the NA51068 boards and in
 *       QEMU the area from 0x065C9000 that Linux does not use; the NA51103
 *       smoke test takes memory past the kernel's (0x0C000000).
 *   lcd300mp get       LCD300_IOC_GET_MP / GET_MP_INIT_DONE
 *   lcd300mp uninit    LCD300_IOC_SET_MP_UNINIT
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <videoout/lcd300.h>

static const unsigned short indim_wh[LCD300_INDIM_MAX][2] = {
	{ 720, 480 }, { 720, 576 }, { 640, 480 }, { 1024, 768 }, { 1280, 1024 },
	{ 1280, 720 }, { 1600, 1200 }, { 2560, 720 }, { 1920, 1080 }, { 2560, 1440 },
	{ 3840, 1080 }, { 3840, 2160 }, { 1440, 900 }, { 1680, 1050 }, { 1920, 1200 },
	{ 800, 600 },
};

int main(int argc, char **argv)
{
	struct lcd300_mp mp;
	int fd, done = -1;

	if (sizeof(mp) != 208) {
		fprintf(stderr, "struct lcd300_mp is %zu bytes, not 208\n", sizeof(mp));
		return 1;
	}
	fd = open("/dev/hdal_lcd300_0", O_RDWR);
	if (fd < 0) {
		perror("/dev/hdal_lcd300_0");
		return 1;
	}
	if (argc >= 5 && !strcmp(argv[1], "init")) {
		int indim = atoi(argv[2]);
		unsigned int w, h;

		if (indim < 0 || indim >= LCD300_INDIM_MAX)
			return 1;
		w = indim_wh[indim][0];
		h = indim_wh[indim][1];
		memset(&mp, 0, sizeof(mp));
		mp.indim = indim;
		mp.otype = atoi(argv[3]);
		mp.plane[1].max_w = w;
		mp.plane[1].max_h = h;
		mp.plane[1].max_bpp = 16;
		mp.plane[1].gui_pan_display = 1;
		mp.plane[1].buf_paddr = strtoul(argv[4], NULL, 0);
		mp.plane[1].buf_len = w * h * 2 * 2;
		if (argc > 5) {
			mp.plane[0].max_w = w;
			mp.plane[0].max_h = h;
			mp.plane[0].max_bpp = 12;
			mp.plane[0].buf_paddr = strtoul(argv[5], NULL, 0);
			mp.plane[0].buf_len = w * h * 3 / 2;
		}
		if (ioctl(fd, LCD300_IOC_SET_MP_INIT, &mp)) {
			perror("LCD300_IOC_SET_MP_INIT");
			return 1;
		}
		printf("mp_init: %ux%u desktop, otype %d, GUI at 0x%lx+0x%x\n", w, h, mp.otype,
		       mp.plane[1].buf_paddr, mp.plane[1].buf_len);
	} else if (argc >= 2 && !strcmp(argv[1], "uninit")) {
		int arg = 0;

		if (ioctl(fd, LCD300_IOC_SET_MP_UNINIT, &arg)) {
			perror("LCD300_IOC_SET_MP_UNINIT");
			return 1;
		}
	} else if (argc >= 2 && !strcmp(argv[1], "get")) {
		if (ioctl(fd, LCD300_IOC_GET_MP_INIT_DONE, &done) || ioctl(fd, LCD300_IOC_GET_MP, &mp)) {
			perror("LCD300_IOC_GET_MP");
			return 1;
		}
		printf("mp_init_done %d indim %d otype %d gui 0x%lx+0x%x\n", done, mp.indim, mp.otype,
		       mp.plane[1].buf_paddr, mp.plane[1].buf_len);
	} else {
		fprintf(stderr, "usage: lcd300mp init <indim> <otype> <gui_paddr> [video_paddr] | get | uninit\n");
		return 2;
	}
	close(fd);
	return 0;
}
