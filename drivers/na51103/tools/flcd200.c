// SPDX-License-Identifier: GPL-2.0
/*
 * Exerciser for open_flcd200-pip and open_nvt_tve100:
 *   flcd200 init [otype]   SET_MP_INIT as the HDAL does (desk = output size)
 *   flcd200 info           GET_MP_INIT_DONE, GET_MP
 *   flcd200 uninit
 *   flcd200 fb N           LCD200_IOC_* read-backs on /dev/fbN
 *   flcd200 tve cvbs|vga 0|1, flcd200 tve src N
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <videoout/lcd200.h>
#include <videoout/tve100.h>

static int xopen(const char *p)
{
	int fd = open(p, O_RDWR);

	if (fd < 0)
		perror(p);
	return fd;
}

static int hdal(int argc, char **argv)
{
	int fd = xopen("/dev/hdal_lcd200_0"), v = 0, i;
	lcd200_drv_mp_t mp;

	if (fd < 0)
		return 1;
	if (!strcmp(argv[1], "init")) {
		int otype = argc > 2 ? atoi(argv[2]) : LCD200_OTYPE_CVBS_NTSC;
		static const int indim[] = { LCD200_INDIM_NTSC, LCD200_INDIM_PAL,
					     LCD200_INDIM_1024x768, LCD200_INDIM_720P,
					     LCD200_INDIM_1280x1024, LCD200_INDIM_1600x1200,
					     LCD200_INDIM_1920x1080 };

		memset(&mp, 0, sizeof(mp));
		mp.indim = otype >= 0 && otype < 7 ? indim[otype] : 0;
		mp.otype = otype;
		for (i = 0; i < 3; i++) {
			mp.plane[i].max_w = 720;
			mp.plane[i].max_h = 576;
			mp.plane[i].max_bpp = 16;
		}
		if (ioctl(fd, LCD200_IOC_SET_MP_INIT, &mp)) {
			perror("SET_MP_INIT");
			return 1;
		}
		printf("mp init: indim %d otype %d\n", mp.indim, mp.otype);
	} else if (!strcmp(argv[1], "uninit")) {
		if (ioctl(fd, LCD200_IOC_SET_MP_UNINIT, &v)) {
			perror("SET_MP_UNINIT");
			return 1;
		}
	} else {
		if (ioctl(fd, LCD200_IOC_GET_MP_INIT_DONE, &v) ||
		    ioctl(fd, LCD200_IOC_GET_MP, &mp)) {
			perror("GET_MP");
			return 1;
		}
		printf("init done %d, indim %d otype %d, plane0 %dx%d\n", v, mp.indim, mp.otype,
		       mp.plane[0].max_w, mp.plane[0].max_h);
	}
	return 0;
}

static int fb(const char *n)
{
	char path[32];
	struct lcd200_indim_otype io;
	lcd200_drv_sysinfo_t si;
	lcd200_drv_edid_t e;
	unsigned int pa, fmt;
	int fd;

	snprintf(path, sizeof(path), "/dev/fb%s", n);
	fd = xopen(path);
	if (fd < 0)
		return 1;
	if (ioctl(fd, LCD200_IOC_GET_FBPADDR, &pa) || ioctl(fd, LCD200_IOC_GET_INFMT, &fmt) ||
	    ioctl(fd, LCD200_IOC_GET_INDIM_OTYPE, &io) || ioctl(fd, LCD200_IOC_GET_INFO, &si) ||
	    ioctl(fd, LCD200_IOC_GET_EDID, &e)) {
		perror("LCD200_IOC_GET_*");
		return 1;
	}
	printf("%s: paddr 0x%x infmt %u indim %d otype %d desk %dx%d out %dx%d@%d, %d modes\n",
	       path, pa, fmt, io.indim, io.otype, si.idim_xres, si.idim_yres, si.odim_xres,
	       si.odim_yres, si.fps, e.valid_num);
	return 0;
}

static int tve(int argc, char **argv)
{
	struct tve_dev_ioct io;
	unsigned long cmd;
	int fd;

	if (argc < 4)
		return 2;
	fd = xopen("/dev/tve100");
	if (fd < 0)
		return 1;
	cmd = !strcmp(argv[2], "cvbs") ? TV_DEV_SET_EN :
	      !strcmp(argv[2], "vga") ? VGA_DEV_SET_EN : VGA_DEV_SET_SRC;
	io.data = atoi(argv[3]);
	if (ioctl(fd, cmd, &io)) {
		perror("tve100 ioctl");
		return 1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: flcd200 init [otype]|uninit|info|fb N|tve cvbs|vga|src V\n");
		return 2;
	}
	if (!strcmp(argv[1], "fb"))
		return argc > 2 ? fb(argv[2]) : 2;
	if (!strcmp(argv[1], "tve"))
		return tve(argc, argv);
	return hdal(argc, argv);
}
