// SPDX-License-Identifier: GPL-2.0
/*
 * Exerciser for open_flcd200-pip and open_nvt_tve100:
 *   flcd200 init [otype]   SET_MP_INIT as the HDAL does (desk = output size)
 *   flcd200 info           GET_MP_INIT_DONE, GET_MP
 *   flcd200 uninit
 *   flcd200 fb N           LCD200_IOC_* read-backs on /dev/fbN
 *   flcd200 tve cvbs|vga 0|1, flcd200 tve src N
 *   flcd200 bars           plane 1's framebuffer (the GUI, "flcd1" in
 *                          /proc/fb): ARGB1555 colour bars, white .. black,
 *                          in the top half, the rest transparent; then
 *                          shows plane 1 over plane 0 (SET_PLANE_STATE 1)
 */
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <linux/fb.h>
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

/* /dev/fbN of the framebuffer named id in /proc/fb */
static int fb_by_id(const char *id, char *path, size_t n)
{
	char line[64], name[32];
	FILE *f = fopen("/proc/fb", "r");
	int num, ret = -1;

	if (!f)
		return -1;
	while (fgets(line, sizeof(line), f))
		if (sscanf(line, "%d %31s", &num, name) == 2 && !strcmp(name, id)) {
			snprintf(path, n, "/dev/fb%d", num);
			ret = 0;
			break;
		}
	fclose(f);
	return ret;
}

static int bars(void)
{
	static const unsigned short c[8] = {
		0xffff, 0xffe0, 0x83ff, 0x83e0, 0xfc1f, 0xfc00, 0x801f, 0x8000,
	};
	struct fb_var_screeninfo var;
	struct fb_fix_screeninfo fix;
	unsigned char *mem;
	char path[32];
	unsigned int x, y;
	int fd, one = 1;

	if (fb_by_id("flcd1", path, sizeof(path))) {
		fprintf(stderr, "no flcd1 in /proc/fb\n");
		return 1;
	}
	fd = xopen(path);
	if (fd < 0)
		return 1;
	if (ioctl(fd, FBIOGET_VSCREENINFO, &var) || ioctl(fd, FBIOGET_FSCREENINFO, &fix)) {
		perror("FBIOGET_*SCREENINFO");
		return 1;
	}
	if (var.bits_per_pixel != 16) {
		fprintf(stderr, "%s: %u bits a pixel, not ARGB1555\n", path, var.bits_per_pixel);
		return 1;
	}
	mem = mmap(NULL, fix.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (mem == MAP_FAILED) {
		perror("mmap");
		return 1;
	}
	for (y = 0; y < var.yres; y++) {
		unsigned short *l = (unsigned short *)(mem + (var.yoffset + y) * fix.line_length);

		for (x = 0; x < var.xres; x++)
			l[x] = y < var.yres / 2 ? c[x * 8 / var.xres] : 0;
	}
	munmap(mem, fix.smem_len);
	if (ioctl(fd, LCD200_IOC_SET_PLANE_STATE, &one)) {
		perror("SET_PLANE_STATE");
		return 1;
	}
	printf("%s: %ux%u, bars in the top half, plane 1 shown\n", path, var.xres, var.yres);
	close(fd);
	return 0;
}

int main(int argc, char **argv)
{
	if (argc < 2) {
		fprintf(stderr, "usage: flcd200 init [otype]|uninit|info|fb N|bars|"
			"tve cvbs|vga|src V\n");
		return 2;
	}
	if (!strcmp(argv[1], "fb"))
		return argc > 2 ? fb(argv[2]) : 2;
	if (!strcmp(argv[1], "tve"))
		return tve(argc, argv);
	if (!strcmp(argv[1], "bars"))
		return bars();
	return hdal(argc, argv);
}
