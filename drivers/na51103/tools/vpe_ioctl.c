// SPDX-License-Identifier: GPL-2.0
/*
 * vpe_ioctl: exercises /dev/kflow_vpe the way the HDAL in App does
 * (VPE_IOC_*), on the board or in qemu-bench.
 *
 *   vpe_ioctl            run the checks, print "vpe_ioctl: N checks, M failed"
 *   vpe_ioctl hw <src> <dst> [rot]
 *                        print VPE_IOC_GET_HW_SPEC_INFO for vpd buffer types
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <kflow_videoprocess/vpe_ioctl.h>

#define VPE_FD(engine, minor)	(0x40000000u | (engine) << 12 | (minor))

static int checks, failures;

#define CHECK(cond) do { \
	checks++; \
	if (!(cond)) { \
		failures++; \
		fprintf(stderr, "vpe_ioctl: line %d: %s failed (errno %d)\n", __LINE__, #cond, errno); \
	} \
} while (0)

static void print_hw(const vpe_hw_info_t *h)
{
	printf("src %#x valid %u: %ux%u..%ux%u align bg %u/%u x %u y %u w %u h %u\n",
	       h->src_fmt, h->src_valid, h->src.min_w, h->src.min_h, h->src.max_w, h->src.max_h,
	       h->src.bg_w, h->src.bg_h, h->src.x, h->src.y, h->src.w, h->src.h);
	printf("dst %#x valid %u: %ux%u..%ux%u align bg %u/%u x %u y %u w %u h %u hole %u %u %u %u\n",
	       h->dst_fmt, h->dst_valid, h->dst.min_w, h->dst.min_h, h->dst.max_w, h->dst.max_h,
	       h->dst.bg_w, h->dst.bg_h, h->dst.x, h->dst.y, h->dst.w, h->dst.h, h->dst.hole_x,
	       h->dst.hole_y, h->dst.hole_w, h->dst.hole_h);
}

int main(int argc, char **argv)
{
	vpe_hw_info_t hw;
	palette_config_t pal;
	fd_en_info_t en;
	fd_sharpen_param_t shp;
	fd_sca_yuv_range_t range;
	fd_sca_uv_swap_t uv;
	sca_info_set_t sca;
	mask_win_t mw;
	fd_tmnr_sta_info_t sta;
	int32_t rel;
	int d;

	d = open("/dev/kflow_vpe", O_RDWR);
	if (d < 0) {
		perror("/dev/kflow_vpe");
		return 1;
	}
	if (argc >= 4 && !strcmp(argv[1], "hw")) {
		memset(&hw, 0, sizeof(hw));
		hw.src_fmt = strtoul(argv[2], NULL, 0);
		hw.dst_fmt = strtoul(argv[3], NULL, 0);
		hw.feature = argc > 4 ? strtoul(argv[4], NULL, 0) : 0;
		if (ioctl(d, VPE_IOC_GET_HW_SPEC_INFO, &hw) < 0) {
			perror("VPE_IOC_GET_HW_SPEC_INFO");
			return 1;
		}
		print_hw(&hw);
		return 0;
	}

	memset(&hw, 0, sizeof(hw));
	hw.src_fmt = 0x10;
	hw.dst_fmt = 0x10;
	CHECK(ioctl(d, VPE_IOC_GET_HW_SPEC_INFO, &hw) == 0);
	CHECK(hw.src_valid == 1 && hw.dst_valid == 1);
	CHECK(hw.src.min_w == 64 && hw.src.max_w == 8192 && hw.src.bg_w == 16);
	print_hw(&hw);

	memset(&pal, 0, sizeof(pal));
	pal.idx = 3;
	pal.pal_config_y = 0xa0;
	pal.pal_config_cb = 0x11;
	pal.pal_config_cr = 0x22;
	CHECK(ioctl(d, VPE_IOC_SET_PALETTE_INFO, &pal) == 0);
	memset(&pal, 0, sizeof(pal));
	pal.idx = 3;
	CHECK(ioctl(d, VPE_IOC_GET_PALETTE_INFO, &pal) == 0);
	CHECK(pal.pal_config_y == 0xa0 && pal.pal_config_cr == 0x22);
	pal.idx = 9;
	CHECK(ioctl(d, VPE_IOC_SET_PALETTE_INFO, &pal) < 0 && errno == EINVAL);

	en.fd = VPE_FD(0, 7);
	en.enable = 1;
	CHECK(ioctl(d, VPE_IOC_SET_SHARPEN_ENABLE, &en) == 0);
	en.enable = 0;
	CHECK(ioctl(d, VPE_IOC_GET_SHARPEN_ENABLE, &en) == 0 && en.enable == 1);
	memset(&shp, 0, sizeof(shp));
	shp.fd = VPE_FD(0, 7);
	CHECK(ioctl(d, VPE_IOC_GET_SHARPEN_INFO, &shp) == 0 && shp.param.edge_weight_gain == 175);
	shp.param.flat_sharp_str = 9;
	CHECK(ioctl(d, VPE_IOC_SET_SHARPEN_INFO, &shp) == 0);
	rel = VPE_FD(0, 7);
	CHECK(ioctl(d, VPE_IOC_SET_SHARPEN_REL_FD, &rel) == 0);
	en.enable = 1;
	CHECK(ioctl(d, VPE_IOC_GET_SHARPEN_ENABLE, &en) == 0 && en.enable == 0);
	en.fd = 0x41000000;		/* an OSG fd */
	CHECK(ioctl(d, VPE_IOC_SET_SHARPEN_ENABLE, &en) < 0 && errno == EINVAL);

	range.fd = VPE_FD(0, 1);
	range.yuv_range = VPE_RANGE_PC2TV;
	CHECK(ioctl(d, VPE_IOC_SET_SCA_YUV_RANGE, &range) == 0);
	range.yuv_range = 0;
	CHECK(ioctl(d, VPE_IOC_GET_SCA_YUV_RANGE, &range) == 0 &&
	      range.yuv_range == VPE_RANGE_PC2TV);
	range.yuv_range = VPE_RANGE_DISABLE;
	CHECK(ioctl(d, VPE_IOC_SET_SCA_YUV_RANGE, &range) == 0);
	uv.fd = VPE_FD(0, 1);
	uv.uv_swap = 0;
	CHECK(ioctl(d, VPE_IOC_GET_SCA_UV_SWAP, &uv) == 0 && uv.uv_swap == 0);

	memset(&sca, 0, sizeof(sca));
	CHECK(ioctl(d, VPE_IOC_GET_SCA_INFO, &sca) == 0 && sca.sca_param[0].sca_ceffH[3] == 64);

	memset(&mw, 0, sizeof(mw));
	mw.fd = VPE_FD(0, 2);
	mw.mask_idx = 1;
	mw.enable = 1;
	mw.point[2].x = 100;
	CHECK(ioctl(d, VPE_IOC_SET_MASK_WIN_INFO, &mw) == 0);
	memset(&mw.point, 0, sizeof(mw.point));
	CHECK(ioctl(d, VPE_IOC_GET_MASK_WIN_INFO, &mw) == 0 && mw.point[2].x == 100);

	memset(&sta, 0, sizeof(sta));
	sta.fd = VPE_FD(0, 2);
	CHECK(ioctl(d, VPE_IOC_GET_TMNR_STA_INFO, &sta) < 0);	/* no handler, as the vendor */

	close(d);
	printf("vpe_ioctl: %d checks, %d failed\n", checks, failures);
	return failures != 0;
}
