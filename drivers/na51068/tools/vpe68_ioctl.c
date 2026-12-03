// SPDX-License-Identifier: GPL-2.0
/*
 * vpe68_ioctl: /dev/kflow_vpe as Sofia's HDAL uses it (NA51068, the SDK's
 * ioctl ABI). Prints what every get returns (defaults, then after a set),
 * and VPE_IOC_GET_HW_SPEC_INFO for every source / destination format pair:
 * run it on the vendor's kflow_vpe and on open_kflow_vpe and compare.
 *   vpe68_ioctl [fd]          (fd: the em fd of a minor, default 0x40000000)
 * Exits non-zero if a command that must work fails.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <kflow_videoprocess/vpe_ioctl.h>

static int dev, fails;

static int io(const char *name, unsigned long cmd, void *arg, int must)
{
	int r = ioctl(dev, cmd, arg);

	if (r && must) {
		printf("%s: %s FAILED\n", name, strerror(errno));
		fails++;
	}
	return r;
}

static void dump(const char *name, const void *p, size_t n)
{
	const unsigned char *b = p;
	size_t i;

	printf("%s:", name);
	for (i = 0; i < n; i++)
		printf(" %02x", b[i]);
	printf("\n");
}

#define GET(cmd, var) do { if (!io(#cmd, cmd, &(var), 1)) dump(#cmd, &(var), sizeof(var)); } while (0)

int main(int argc, char **argv)
{
	int fd = argc > 1 ? (int)strtoul(argv[1], NULL, 0) : 0x40000000;
	static const unsigned int fmts[] = { 0x10, 0x11, 0x12, 0x13, 0x14, 0x20, 0x21, 0x22, 0x00 };
	unsigned int i, k, f;
	int r;

	dev = open("/dev/kflow_vpe", O_RDWR);
	if (dev < 0) {
		perror("/dev/kflow_vpe");
		return 1;
	}

	/* the defaults of an fd */
	{
		fd_en_info_t en = { fd, 0 };
		fd_pipe_mode_t pm = { fd, 0 };
		fd_sharpen_param_t shp = { .fd = fd };
		fd_edgesmooth_param_t es = { .fd = fd };
		fd_mrnr_param_t mrnr = { .fd = fd };
		fd_tmnr_param_t tmnr = { .fd = fd };
		fd_sca_yuv_range_t yr = { fd, 0 };
		fd_sca_buf_info_t wk = { .fd = fd };
		sca_info_set_t sca = { .fd = fd };

		GET(VPE_IOC_GET_PIPE_MODE, pm);
		GET(VPE_IOC_GET_MRNR_ENABLE, en);
		en.enable = 0;
		GET(VPE_IOC_GET_TMNR_ENABLE, en);
		en.enable = 0;
		GET(VPE_IOC_GET_SHARPEN_ENABLE, en);
		en.enable = 0;
		GET(VPE_IOC_GET_MD_ENABLE, en);
		GET(VPE_IOC_GET_SHARPEN_INFO, shp);
		GET(VPE_IOC_GET_EDGE_SMOOTH_INFO, es);
		GET(VPE_IOC_GET_MRNR_INFO, mrnr);
		GET(VPE_IOC_GET_TMNR_INFO, tmnr);
		GET(VPE_IOC_GET_SCA_YUV_RANGE, yr);
		/* the vendor answers -EPERM until a working buffer is set */
		if (!io("VPE_IOC_GET_SCA_WK_BUF", VPE_IOC_GET_SCA_WK_BUF, &wk, 0))
			dump("VPE_IOC_GET_SCA_WK_BUF", &wk, sizeof(wk));
		else
			printf("VPE_IOC_GET_SCA_WK_BUF: errno %d\n", errno);
		GET(VPE_IOC_GET_SCA_INFO, sca);
	}
	for (i = 0; i < 8; i++) {
		palette_config_t p = { .idx = i };
		char n[32];

		snprintf(n, sizeof(n), "palette %u", i);
		if (!io("VPE_IOC_GET_PALETTE_INFO", VPE_IOC_GET_PALETTE_INFO, &p, 1))
			dump(n, &p, sizeof(p));
	}

	/* sets, read back */
	{
		fd_en_info_t en = { fd, 1 };
		fd_sharpen_param_t shp = { .fd = fd };
		palette_config_t p = { 3, 1, 2, 3 }, q = { .idx = 3 };
		fd_sca_yuv_range_t yr = { fd, VPE_RANGE_PC2TV };
		mask_win_t mw = { fd, 2, 1, VPE_MASK_INSIDE, { { 10, 10 }, { 100, 10 }, { 100, 50 }, { 10, 50 } } };
		mask_param_t mp = { fd, 2, 0, VPE_MASK_BITMAP_NONE, 128, 3 };
		pat_img_sel_info_t ps = { .fd = fd, .index = VPE_PATTERN_SEL_DISABLE };

		io("SET_MRNR_ENABLE", VPE_IOC_SET_MRNR_ENABLE, &en, 1);
		en.enable = 0;
		GET(VPE_IOC_GET_MRNR_ENABLE, en);
		io("GET_SHARPEN_INFO", VPE_IOC_GET_SHARPEN_INFO, &shp, 1);
		shp.param.edge_sharp_str1 = 33;
		io("SET_SHARPEN_INFO", VPE_IOC_SET_SHARPEN_INFO, &shp, 1);
		memset(&shp.param, 0, sizeof(shp.param));
		GET(VPE_IOC_GET_SHARPEN_INFO, shp);
		io("SET_PALETTE_INFO", VPE_IOC_SET_PALETTE_INFO, &p, 1);
		GET(VPE_IOC_GET_PALETTE_INFO, q);
		io("SET_SCA_YUV_RANGE", VPE_IOC_SET_SCA_YUV_RANGE, &yr, 1);
		yr.yuv_range = 0;
		GET(VPE_IOC_GET_SCA_YUV_RANGE, yr);
		yr.yuv_range = VPE_RANGE_DISABLE;
		io("SET_SCA_YUV_RANGE", VPE_IOC_SET_SCA_YUV_RANGE, &yr, 1);
		io("SET_MASK_WIN_INFO", VPE_IOC_SET_MASK_WIN_INFO, &mw, 1);
		io("SET_MASK_PARAM_INFO", VPE_IOC_SET_MASK_PARAM_INFO, &mp, 1);
		mw.enable = 0;
		io("SET_MASK_WIN_INFO", VPE_IOC_SET_MASK_WIN_INFO, &mw, 1);
		io("SET_PATTERN_SEL", VPE_IOC_SET_PATTERN_SEL, &ps, 1);
		en.enable = 0;
		io("SET_MRNR_ENABLE", VPE_IOC_SET_MRNR_ENABLE, &en, 1);
		p.idx = 3;
		p.pal_config_y = 41;
		p.pal_config_cb = 240;
		p.pal_config_cr = 110;
		io("SET_PALETTE_INFO", VPE_IOC_SET_PALETTE_INFO, &p, 1);
	}

	/* the hardware's limits and alignments, every format pair, with and without rotation */
	for (k = 0; k < 2; k++)
		for (i = 0; i < sizeof(fmts) / sizeof(fmts[0]); i++)
			for (f = 0; f < sizeof(fmts) / sizeof(fmts[0]); f++) {
				vpe_hw_info_t h;
				char n[48];

				memset(&h, 0, sizeof(h));
				h.feature = k;
				h.src_fmt = fmts[i];
				h.dst_fmt = fmts[f];
				snprintf(n, sizeof(n), "hw rot%u %#x->%#x", k, fmts[i], fmts[f]);
				errno = 0;
				r = ioctl(dev, VPE_IOC_GET_HW_SPEC_INFO, &h);
				printf("%s: returns %d errno %d\n", n, r, r < 0 ? errno : 0);
				if (r >= 0)
					dump(n, &h, sizeof(h));
			}
	close(dev);
	printf("vpe68_ioctl: %d failures\n", fails);
	return fails != 0;
}
