// SPDX-License-Identifier: GPL-2.0
/*
 * di_ioctl: exercise /dev/kflow_di (open_kflow_di or the vendor's
 * kflow_di.ko) the way the HDAL does: the hardware limits of every format
 * pair, then the GMM, TMNR and DIE parameters of one channel (the defaults,
 * set, read back), and a channel out of range.
 *
 *   di_ioctl [fd]     fd: the em fd of the channel, default 0x42000000
 *
 * Prints what it reads (to compare the open module with the vendor's);
 * exit status 0 if every read-back matches.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <kflow_videoprocess/di_ioctl.h>

static int fails;

#define EXPECT(cond) do { \
	if (!(cond)) { \
		printf("  FAIL: %s\n", #cond); \
		fails++; \
	} \
} while (0)

static int xioctl(int dev, unsigned long cmd, void *arg, const char *name)
{
	int r = ioctl(dev, cmd, arg);

	if (r < 0) {
		printf("  %s (0x%08lx): %s\n", name, cmd, strerror(errno));
		fails++;
	}
	return r;
}

static void hw_dump(int dev)
{
	static const unsigned int dst[] = { 0x20, 0x21, 0x10, 0x11, 0x22, 0x12 };
	unsigned int f, d;
	di_hw_info_t hw;

	for (f = 0; f < 2; f++)
		for (d = 0; d < sizeof(dst) / sizeof(dst[0]); d++) {
			memset(&hw, 0, sizeof(hw));
			hw.feature = f;
			hw.src_fmt = 0x20;
			hw.dst_fmt = dst[d];
			if (ioctl(dev, DI_IOC_GET_HW_SPEC_INFO, &hw) < 0) {
				printf("hw f%u dst 0x%02x: %s\n", f, dst[d], strerror(errno));
				continue;
			}
			printf("hw f%u dst 0x%02x: src %ux%u..%ux%u align %u/%u/%u/%u/%u/%u, "
			       "dst %ux%u..%ux%u align %u/%u/%u/%u/%u/%u\n", f, dst[d],
			       hw.src.min_w, hw.src.min_h, hw.src.max_w, hw.src.max_h,
			       hw.src.bg_w, hw.src.bg_h, hw.src.x, hw.src.y, hw.src.w, hw.src.h,
			       hw.dst.min_w, hw.dst.min_h, hw.dst.max_w, hw.dst.max_h,
			       hw.dst.bg_w, hw.dst.bg_h, hw.dst.x, hw.dst.y, hw.dst.w, hw.dst.h);
		}
}

int main(int argc, char **argv)
{
	int32_t fd = argc > 1 ? (int32_t)strtoul(argv[1], NULL, 0) : 0x42000000;
	fd_di_en_info_t en = { fd, 0 };
	fd_di_gmm_param_t gmm = { .fd = fd };
	fd_di_tmnr_param_t tmnr = { .fd = fd };
	fd_di_die_param_t die = { .fd = fd }, die2;
	const uint32_t *w;
	unsigned int i;
	int dev;

	dev = open("/dev/kflow_di", O_RDWR);
	if (dev < 0) {
		perror("/dev/kflow_di");
		return 1;
	}
	hw_dump(dev);

	/* GMM */
	if (xioctl(dev, DI_IOC_GET_GMM_ENABLE, &en, "GET_GMM_ENABLE") >= 0)
		printf("gmm enable %d\n", en.enable);
	if (xioctl(dev, DI_IOC_GET_GMM_INFO, &gmm, "GET_GMM_INFO") >= 0)
		printf("gmm alpha %u one_min_alpha %u init %u tb %u sigma %u tg %u prune %d\n",
		       gmm.param.gmm_alpha, gmm.param.gmm_one_min_alpha, gmm.param.gmm_init_val,
		       gmm.param.gmm_tb, gmm.param.gmm_sigma, gmm.param.gmm_tg,
		       gmm.param.gmm_prune);
	en.enable = 1;
	xioctl(dev, DI_IOC_SET_GMM_ENABLE, &en, "SET_GMM_ENABLE");
	en.enable = 7;
	if (xioctl(dev, DI_IOC_GET_GMM_ENABLE, &en, "GET_GMM_ENABLE") >= 0)
		EXPECT(en.enable == 1);
	gmm.param.gmm_alpha = 64;
	gmm.param.gmm_one_min_alpha = 32768 - 64;
	xioctl(dev, DI_IOC_SET_GMM_INFO, &gmm, "SET_GMM_INFO");
	memset(&gmm.param, 0, sizeof(gmm.param));
	if (xioctl(dev, DI_IOC_GET_GMM_INFO, &gmm, "GET_GMM_INFO") >= 0)
		EXPECT(gmm.param.gmm_alpha == 64 && gmm.param.gmm_one_min_alpha == 32704);

	/* TMNR */
	if (xioctl(dev, DI_IOC_GET_TMNR_ENABLE, &en, "GET_TMNR_ENABLE") >= 0)
		printf("tmnr enable %d\n", en.enable);
	if (xioctl(dev, DI_IOC_GET_TMNR_INFO, &tmnr, "GET_TMNR_INFO") >= 0) {
		printf("tmnr");
		for (i = 0; i < sizeof(tmnr.param); i++)
			printf(" %u", ((uint8_t *)&tmnr.param)[i]);
		printf("\n");
	}
	tmnr.param.y_var = 33;
	tmnr.param.dpr_en = 1;
	xioctl(dev, DI_IOC_SET_TMNR_INFO, &tmnr, "SET_TMNR_INFO");
	memset(&tmnr.param, 0, sizeof(tmnr.param));
	if (xioctl(dev, DI_IOC_GET_TMNR_INFO, &tmnr, "GET_TMNR_INFO") >= 0)
		EXPECT(tmnr.param.y_var == 33 && tmnr.param.dpr_en == 1);
	en.enable = 1;
	xioctl(dev, DI_IOC_SET_TMNR_ENABLE, &en, "SET_TMNR_ENABLE");
	en.enable = 7;
	if (xioctl(dev, DI_IOC_GET_TMNR_ENABLE, &en, "GET_TMNR_ENABLE") >= 0)
		EXPECT(en.enable == 1);

	/* DIE */
	if (xioctl(dev, DI_IOC_GET_DIE_INFO, &die, "GET_DIE_INFO") >= 0) {
		printf("die");
		for (w = (const uint32_t *)&die.param, i = 0; i < sizeof(die.param) / 4; i++)
			printf(" %u", w[i]);
		printf("\n");
	}
	die.param.md_th = 12;
	die.param.ch1_last_row_status_ctrl = 2;
	xioctl(dev, DI_IOC_SET_DIE_INFO, &die, "SET_DIE_INFO");
	die2.fd = fd;
	if (xioctl(dev, DI_IOC_GET_DIE_INFO, &die2, "GET_DIE_INFO") >= 0)
		EXPECT(!memcmp(&die, &die2, sizeof(die)));

	/* a minor out of range */
	en.fd = (fd & 0xff000000) | 0xfff;
	printf("minor 0xfff: %d\n", ioctl(dev, DI_IOC_GET_GMM_ENABLE, &en));
	/* an unknown command */
	printf("unknown cmd: %d\n", ioctl(dev, _IOW('x', 99, uint32_t), &en));

	close(dev);
	printf("di_ioctl: %s\n", fails ? "FAILED" : "ok");
	return fails ? 1 : 0;
}
