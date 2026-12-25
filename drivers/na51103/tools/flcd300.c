// SPDX-License-Identifier: GPL-2.0
/*
 * Exerciser for open_flcd300-pip and open_nvt_hdmi20:
 *   flcd300 info [fbdev]          fb geometry and LCD300_IOC_GET_* answers
 *   flcd300 bars [fbdev]          draw colour bars into the plane (mmap)
 *   flcd300 selftest [fbdev]      the ioctls, checked
 *   flcd300 hdal                  /dev/hdal_lcd300_0: MP_INIT_DONE, clock
 *   flcd300 edid                  /dev/hdmi20: the monitor's modes
 *   flcd300 mode <indim> <otype> [fbdev]  LCD300_IOC_SET_INDIM_OTYPE
 *   flcd300 cursor <x> <y> <ms> [fbdev]   the hardware cursor (SET_IOCURSOR with
 *                                 a struct fb_cursor, as Sofia): a 16x16 red
 *                                 square with a white border at (x, y) for ms,
 *                                 "=== shot hdcursor" meanwhile; then hidden
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <videoout/hdmi20.h>
#include <videoout/lcd300.h>

static int fails;

#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static int open_dev(const char *path)
{
	int fd = open(path, O_RDWR);

	if (fd < 0)
		printf("%s: %s\n", path, strerror(errno));
	return fd;
}

static int info(const char *dev)
{
	struct fb_var_screeninfo v;
	struct fb_fix_screeninfo f;
	struct lcd300_indim_otype io;
	struct lcd300_sysinfo si;
	struct lcd300_plane_state ps;
	unsigned long pa = 0;
	unsigned int infmt = 0;
	int fd = open_dev(dev);

	if (fd < 0)
		return 1;
	if (!ioctl(fd, FBIOGET_FSCREENINFO, &f) && !ioctl(fd, FBIOGET_VSCREENINFO, &v))
		printf("%s: %s %ux%u (virtual %ux%u) %u bpp, line %u, mem 0x%lx+0x%x\n", dev, f.id,
		       v.xres, v.yres, v.xres_virtual, v.yres_virtual, v.bits_per_pixel,
		       f.line_length, f.smem_start, f.smem_len);
	if (!ioctl(fd, LCD300_IOC_GET_INDIM_OTYPE, &io))
		printf("  indim %d otype %d\n", io.indim, io.otype);
	if (!ioctl(fd, LCD300_IOC_GET_INFO, &si))
		printf("  %d fps, desktop %dx%d, output %dx%d\n", si.fps, si.idim_xres,
		       si.idim_yres, si.odim_xres, si.odim_yres);
	if (!ioctl(fd, LCD300_IOC_GET_PLANE_STATE, &ps))
		printf("  planes %d %d %d\n", ps.plane_state[0], ps.plane_state[1],
		       ps.plane_state[2]);
	if (!ioctl(fd, LCD300_IOC_GET_FBPADDR, &pa) && !ioctl(fd, LCD300_IOC_GET_INFMT, &infmt))
		printf("  paddr 0x%08lx infmt %u\n", pa, infmt);
	close(fd);
	return 0;
}

static int bars(const char *dev)
{
	static const unsigned int rgb[8] = {
		0xFFFFFF, 0xFFFF00, 0x00FFFF, 0x00FF00, 0xFF00FF, 0xFF0000, 0x0000FF, 0x000000,
	};
	struct fb_var_screeninfo v;
	struct fb_fix_screeninfo f;
	unsigned char *m;
	unsigned int x, y;
	int fd = open_dev(dev);

	if (fd < 0)
		return 1;
	if (ioctl(fd, FBIOGET_FSCREENINFO, &f) || ioctl(fd, FBIOGET_VSCREENINFO, &v) ||
	    !f.smem_len) {
		printf("%s: no memory behind it\n", dev);
		close(fd);
		return 1;
	}
	m = mmap(NULL, f.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (m == MAP_FAILED) {
		printf("mmap: %s\n", strerror(errno));
		close(fd);
		return 1;
	}
	for (y = 0; y < v.yres; y++)
		for (x = 0; x < v.xres; x++) {
			unsigned int c = rgb[x * 8 / v.xres];
			unsigned char *p = m + y * f.line_length + x * v.bits_per_pixel / 8;

			if (v.bits_per_pixel == 32) {
				*(unsigned int *)p = 0xFF000000 | c;
			} else if (v.bits_per_pixel == 16) {
				unsigned int r = c >> 19 & 0x1F, g = c >> 11 & 0x1F, b = c >> 3 & 0x1F;

				*(unsigned short *)p = v.green.length == 6 ?
					(r << 11 | (c >> 10 & 0x3F) << 5 | b) :
					(0x8000 | r << 10 | g << 5 | b);
			}
		}
	munmap(m, f.smem_len);
	printf("%s: bars drawn, %ux%u %u bpp\n", dev, v.xres, v.yres, v.bits_per_pixel);
	close(fd);
	return 0;
}

static int selftest(const char *dev)
{
	struct lcd300_plane_state ps, ps2;
	struct lcd300_layer_mapping lm = { { 0, 1, 2 } }, lm2;
	struct lcd300_blending bl = { { 255, 200, 255 } }, bl2;
	struct lcd300_alpha_argb1555 al = { 0, 255 }, al2;
	struct lcd300_edid e;
	struct lcd300_iq iq;
	struct lcd300_wbaddr_ex wx;
	struct lcd300_fhd_wb fw;
	struct lcd300_write_back w16;
	struct lcd300_wb_job job;
	int v4[4];
	unsigned int u;
	int fd = open_dev(dev);

	if (fd < 0)
		return 1;
	CHECK(!ioctl(fd, LCD300_IOC_GET_PLANE_STATE, &ps));
	CHECK(!ioctl(fd, LCD300_IOC_SET_PLANE_STATE, &ps));
	CHECK(!ioctl(fd, LCD300_IOC_GET_PLANE_STATE, &ps2) && !memcmp(&ps, &ps2, sizeof(ps)));
	CHECK(!ioctl(fd, LCD300_IOC_SET_LAYER_MAPPING, &lm));
	CHECK(!ioctl(fd, LCD300_IOC_GET_LAYER_MAPPING, &lm2) && !memcmp(&lm, &lm2, sizeof(lm)));
	lm.layerid[0] = 7;
	CHECK(ioctl(fd, LCD300_IOC_SET_LAYER_MAPPING, &lm) < 0 && errno == EINVAL);
	CHECK(!ioctl(fd, LCD300_IOC_SET_BLENDING, &bl));
	CHECK(!ioctl(fd, LCD300_IOC_GET_BLENDING, &bl2) && bl2.blend[1] == 200);
	bl.blend[1] = 255;
	CHECK(!ioctl(fd, LCD300_IOC_SET_BLENDING, &bl));
	CHECK(!ioctl(fd, LCD300_IOC_SET_ALPHA_ARGB1555, &al));
	CHECK(!ioctl(fd, LCD300_IOC_GET_ALPHA_ARGB1555, &al2) && al2.alpha1_value == 255);
	CHECK(!ioctl(fd, LCD300_IOC_GET_INFMT, &u));
	CHECK(!ioctl(fd, LCD300_IOC_GET_EDID, &e) && e.valid_num >= 0);
	CHECK(!ioctl(fd, LCD300_IOC_GET_IQ, &iq));
	CHECK(iq.contrast.contrast == 128 && iq.ce.state == 1 && iq.ce.strength == 20);
	CHECK(!ioctl(fd, LCD300_IOC_SET_IQ, &iq));
	iq.contrast.contrast = 300;			/* out of range */
	CHECK(ioctl(fd, LCD300_IOC_SET_IQ, &iq) < 0 && errno == EINVAL);
	{
		struct lcd300_hue_sat hs, hs2;
		struct lcd300_ygamma yg, yg2;

		CHECK(!ioctl(fd, LCD300_IOC_GET_HUESAT, &hs) && hs.hue_sat[0] == 128);
		hs.hue_sat_enable = 1;
		hs.hue_sat[2] = 64;
		CHECK(!ioctl(fd, LCD300_IOC_SET_HUESAT, &hs));
		CHECK(!ioctl(fd, LCD300_IOC_GET_HUESAT, &hs2) && hs2.hue_sat_enable == 1 &&
		      hs2.hue_sat[2] == 64);
		hs.hue_sat_enable = 0;
		hs.hue_sat[2] = 128;
		CHECK(!ioctl(fd, LCD300_IOC_SET_HUESAT, &hs));
		/* the vendor's curve: on, segment 0 split 3 (8 points) from point 0 */
		CHECK(!ioctl(fd, LCD300_IOC_GET_YGAMMA, &yg) && yg.gamma_state == 1 &&
		      yg.index[0] == 0x300 && yg.y_gm[31] == 0xfff);
		CHECK(!ioctl(fd, LCD300_IOC_SET_YGAMMA, &yg));
		CHECK(!ioctl(fd, LCD300_IOC_GET_YGAMMA, &yg2) && !memcmp(&yg, &yg2, sizeof(yg)));
		yg.y_gm[0] = 0x1000;			/* 12 bits */
		CHECK(ioctl(fd, LCD300_IOC_SET_YGAMMA, &yg) < 0 && errno == EINVAL);
	}
	/* the write-back's ABI: refusals and off (the selftests write frames) */
	memset(&wx, 0, sizeof(wx));
	CHECK(!ioctl(fd, LCD300_IOC_SET_WBADDR_EX, &wx));	/* off */
	wx.enable = 1;
	wx.wb_width = 720;
	wx.wb_height = 480;
	wx.num_of_piece = 2;			/* the vendor's 3..5 */
	CHECK(ioctl(fd, LCD300_IOC_SET_WBADDR_EX, &wx) < 0 && errno == EINVAL);
	CHECK(!ioctl(fd, LCD300_IOC_GET_WBADDR_EX, &wx) && !wx.enable);
	memset(&fw, 0, sizeof(fw));
	fw.enable = 1;
	fw.wb_width = 720;
	fw.wb_height = 480;			/* no memory: refused, as the vendor */
	CHECK(ioctl(fd, LCD300_IOC_SET_FHD_WB, &fw) < 0 && errno == EFAULT);
	fw.enable = 0;
	CHECK(!ioctl(fd, LCD300_IOC_SET_FHD_WB, &fw));
	CHECK(!ioctl(fd, LCD300_IOC_GET_FHD_WB, &fw) && !fw.enable && fw.wb_width == 720);
	memset(&w16, 0, sizeof(w16));
	CHECK(!ioctl(fd, LCD300_IOC_SET_WRITEBACK16, &w16));	/* state 0: off */
	w16.state = 1;
	CHECK(ioctl(fd, LCD300_IOC_SET_WRITEBACK16, &w16) < 0 && errno == EINVAL);
	/* XM's write-back jobs: the constant, nothing finished, an invalid job */
	memset(v4, 0, sizeof(v4));
	CHECK(!ioctl(fd, LCD300_IOC_WB_56, v4) && v4[0] == 80 && v4[2] == 80 && !v4[3]);
	CHECK(ioctl(fd, LCD300_IOC_WB_53, &job) < 0 && errno == ENOENT);
	memset(&job, 0, sizeof(job));
	CHECK(!ioctl(fd, LCD300_IOC_WB_52, &job));		/* valid 0: not queued */
	job.valid = 1;
	CHECK(ioctl(fd, LCD300_IOC_WB_52, &job) < 0 && errno == EINVAL);
	CHECK(ioctl(fd, _IO('g', 99)) < 0 && errno == ENOTTY);
	close(fd);
	printf("selftest %s: %d failure(s)\n", dev, fails);
	return !!fails;
}

static int hdal(void)
{
	int fd = open_dev("/dev/hdal_lcd300_0"), done = -1, clk = -1;
	struct lcd300_mp mp;

	if (fd < 0)
		return 1;
	CHECK(!ioctl(fd, LCD300_IOC_GET_MP_INIT_DONE, &done));
	CHECK(!ioctl(fd, LCD300_IOC_GET_CLK, &clk));
	CHECK(!ioctl(fd, LCD300_IOC_GET_MP, &mp));
	CHECK(sizeof(mp) == 208);
	printf("hdal_lcd300_0: mp_init_done %d, pixel clock %d kHz\n", done, clk);
	close(fd);
	return !!fails;
}

static int edid(void)
{
	static struct edid_info e;
	unsigned char svd[32];
	int fd = open_dev("/dev/hdmi20"), i;

	if (fd < 0)
		return 1;
	CHECK(sizeof(e) == 0x1408);
	CHECK(!ioctl(fd, HDMI_IOC_GET_EDID, &e));
	CHECK(!ioctl(fd, HDMI_IOC_GET_SVD, svd));
	printf("hdmi20: EDID %u bytes, %s\n", e.u32Edidlength, e.bEdidValid ? "valid" : "none");
	for (i = 0; i < MAX_EDID_NU && e.is_valid[i]; i++)
		printf("  %ux%u%c%u\n", e.w[i], e.h[i], e.is_progress[i] ? 'p' : 'i',
		       e.refresh_rate[i]);
	close(fd);
	return !!fails;
}

/* the hardware cursor through SET_IOCURSOR, the way Sofia and the SDK sample drive it */
static int cursor(int x, int y, int ms, const char *dev)
{
	static unsigned char img[2048], mask[2048];
	unsigned short red[2] = { 0xff, 0xff }, green[2] = { 0, 0xff }, blue[2] = { 0, 0xff };
	struct lcd300_fb_cursor c;
	int fd = open_dev(dev), i, j;

	if (fd < 0)
		return 1;
	CHECK(sizeof(c) == (sizeof(long) == 8 ? 104 : 72));
	/* 4 bits a pixel, the first in the high nibble: value 1 inside, 2 the border */
	memset(img, 0, sizeof(img));
	memset(mask, 0xff, sizeof(mask));
	for (j = 0; j < 16; j++)
		for (i = 0; i < 16; i++) {
			int v = i == 0 || j == 0 || i == 15 || j == 15 ? 2 : 1;

			img[j * 32 + i / 2] |= v << (i & 1 ? 0 : 4);
		}
	memset(&c, 0, sizeof(c));
	c.set = 0x01 | 0x02 | 0x08 | 0x10;		/* image, position, colour map, shape */
	c.enable = 1;
	c.mask = (unsigned long)mask;
	c.image.dx = x;
	c.image.dy = y;
	c.image.width = c.image.height = 64;
	c.image.depth = 4;
	c.image.data = (unsigned long)img;
	c.image.cmap.len = 2;
	c.image.cmap.red = (unsigned long)red;
	c.image.cmap.green = (unsigned long)green;
	c.image.cmap.blue = (unsigned long)blue;
	CHECK(!ioctl(fd, LCD300_IOC_SET_IOCURSOR, &c));
	c.image.width = 32;				/* only 64x64x4 */
	CHECK(ioctl(fd, LCD300_IOC_SET_IOCURSOR, &c) < 0 && errno == EINVAL);
	/* Sofia's moves: set = FB_CUR_SETPOS, enable 1 */
	memset(&c, 0, sizeof(c));
	c.set = 0x02;
	c.enable = 1;
	c.image.dx = x;
	c.image.dy = y;
	CHECK(!ioctl(fd, LCD300_IOC_SET_IOCURSOR, &c));
	printf("=== shot hdcursor\n");
	fflush(stdout);
	usleep(ms * 1000);
	memset(&c, 0, sizeof(c));			/* hidden: set 0, enable 0 */
	CHECK(!ioctl(fd, LCD300_IOC_SET_IOCURSOR, &c));
	close(fd);
	return !!fails;
}

int main(int argc, char **argv)
{
	const char *cmd = argc > 1 ? argv[1] : "info";

	if (!strcmp(cmd, "info"))
		return info(argc > 2 ? argv[2] : "/dev/fb1");
	if (!strcmp(cmd, "bars"))
		return bars(argc > 2 ? argv[2] : "/dev/fb1");
	if (!strcmp(cmd, "selftest"))
		return selftest(argc > 2 ? argv[2] : "/dev/fb1");
	if (!strcmp(cmd, "hdal"))
		return hdal();
	if (!strcmp(cmd, "edid"))
		return edid();
	if (!strcmp(cmd, "mode") && argc > 3) {
		struct lcd300_indim_otype io = { atoi(argv[2]), atoi(argv[3]) };
		int fd = open_dev(argc > 4 ? argv[4] : "/dev/fb1"), ret;

		if (fd < 0)
			return 1;
		ret = ioctl(fd, LCD300_IOC_SET_INDIM_OTYPE, &io);
		printf("mode %d %d: %s\n", io.indim, io.otype, ret ? strerror(errno) : "ok");
		close(fd);
		return !!ret;
	}
	if (!strcmp(cmd, "cursor") && argc > 4)
		return cursor(atoi(argv[2]), atoi(argv[3]), atoi(argv[4]),
			      argc > 5 ? argv[5] : "/dev/fb1");
	fprintf(stderr, "usage: flcd300 info|bars|selftest [fbdev] | hdal | edid | mode <indim> <otype> [fbdev] | cursor <x> <y> <ms> [fbdev]\n");
	return 2;
}
