// SPDX-License-Identifier: GPL-2.0
/*
 * vcap_ioctl: exercise /dev/vcap0 (open_vcap316_common) the way the
 * Xiongmai App and HDAL start capture, without hardware effects that need
 * a signal:
 *
 *	vcap_ioctl info		VER, HW_ABILITY, HW_LIMIT
 *	vcap_ioctl vi [vi]	VI_REGISTER (BT.656 4CH mux on XCAPn), VI_GET_INFO,
 *				VI_VPORT_SET/GET_PARAM, VI_CH_SET/GET_NORM,
 *				VI_CH_SET/GET_PARAM, VG_FD_MAKE/CONVERT,
 *				VI_DEREGISTER; a wrong version and an unknown
 *				command fail
 *	vcap_ioctl host		HOST_INIT (VI0 4CH), PALETTE, PATGEN, MASK, MD
 *				and TD commands, HOST_UNINIT
 *
 * Exits non-zero on the first unexpected result.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <kflow_videocapture/vcap_ioctl.h>

static int fd = -1, fails;

#define EXPECT(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "line %d: %s failed (errno %d %s)\n", __LINE__, #cond, errno, \
			strerror(errno)); \
		fails++; \
	} \
} while (0)

#define INIT(s) do { memset(&(s), 0, sizeof(s)); (s).version = VCAP_IOC_VERSION; } while (0)

static int info(void)
{
	struct vcap_ioc_hw_ability_t a;
	struct vcap_ioc_hw_limit_t l;
	unsigned int ver = 0;

	EXPECT(ioctl(fd, VCAP_IOC_VER, &ver) == 0 && ver == VCAP_IOC_VERSION);
	INIT(a);
	EXPECT(ioctl(fd, VCAP_IOC_HW_ABILITY, &a) == 0);
	INIT(l);
	EXPECT(ioctl(fd, VCAP_IOC_HW_LIMIT, &l) == 0);
	printf("version %#x: %u VIs x %u ch, %u scalers (max width %u), %u mask windows, formats %#x\n",
	       ver, a.vi_max, a.vi_ch_max, a.scaler_max, a.scaler_h_size_max, a.mask_win_max,
	       a.dma_out_fmt_ability);
	printf("limits: VI ch w %u..%u align %u, YUV420 w align %u, YUV422 w align %u\n",
	       l.vi_ch.w_min, l.vi_ch.w_max, l.vi_ch.w_align, l.dma.yuv_w_align[0],
	       l.dma.yuv_w_align[1]);
	EXPECT(a.vi_max == 4 && a.scaler_h_size_max == 4088 && l.vi_ch.w_max == 4096);
	return 0;
}

static int vi(int n)
{
	struct vcap_ioc_vi_vport_param_t vp;
	struct vcap_ioc_vi_ch_param_t cp;
	struct vcap_ioc_vi_ch_norm_t nm;
	struct vcap_ioc_vg_fd_t f;
	struct vcap_ioc_vi_id_t id;
	struct vcap_ioc_vi_t v;

	INIT(v);
	v.vi = n;
	v.src = n;
	v.format = VCAP_IOC_VI_FMT_BT656;
	v.tdm = VCAP_IOC_VI_TDM_4CH_MUX;
	v.id_extract = VCAP_IOC_VI_CHID_EAV_SAV;
	v.vport[0].clk_dly = 3;
	EXPECT(ioctl(fd, VCAP_IOC_VI_REGISTER, &v) == 0);
	EXPECT(ioctl(fd, VCAP_IOC_VI_REGISTER, &v) < 0 && errno == EFAULT);	/* once */
	INIT(v);
	v.vi = n;
	EXPECT(ioctl(fd, VCAP_IOC_VI_GET_INFO, &v) == 0 && v.tdm == VCAP_IOC_VI_TDM_4CH_MUX &&
	       v.vport[0].clk_dly == 3);

	INIT(vp);
	vp.vi = n;
	vp.pid = VCAP_IOC_VI_VPORT_PARAM_CLK_DELAY;
	vp.value = 7;
	EXPECT(ioctl(fd, VCAP_IOC_VI_VPORT_SET_PARAM, &vp) == 0);
	vp.value = 0;
	EXPECT(ioctl(fd, VCAP_IOC_VI_VPORT_GET_PARAM, &vp) == 0 && vp.value == 7);

	INIT(nm);
	nm.vi = n;
	nm.ch = 2;
	EXPECT(ioctl(fd, VCAP_IOC_VI_CH_GET_NORM, &nm) == 0 && nm.cap_width == 1280);
	nm.cap_width = nm.org_width = 720;
	nm.cap_height = nm.org_height = 576;
	nm.fps = 25;
	nm.prog = 0;
	nm.format = VCAP_IOC_VI_CH_FMT_BT656;
	EXPECT(ioctl(fd, VCAP_IOC_VI_CH_SET_NORM, &nm) == 0);
	memset(&nm.cap_width, 0, sizeof(nm) - 8);
	EXPECT(ioctl(fd, VCAP_IOC_VI_CH_GET_NORM, &nm) == 0 && nm.cap_width == 720 && !nm.prog);

	INIT(cp);
	cp.vi = n;
	cp.ch = 2;
	cp.pid = VCAP_IOC_VI_CH_PARAM_TIMEOUT_MS;
	EXPECT(ioctl(fd, VCAP_IOC_VI_CH_GET_PARAM, &cp) == 0 && cp.value == 120);	/* 3000/25 */
	cp.pid = VCAP_IOC_VI_CH_PARAM_YC_SWAP;
	cp.value = 2;
	EXPECT(ioctl(fd, VCAP_IOC_VI_CH_SET_PARAM, &cp) == 0);

	INIT(f);
	f.vi = n;
	f.ch = 3;
	f.path = 1;
	EXPECT(ioctl(fd, VCAP_IOC_VG_FD_MAKE, &f) == 0 && f.fd == (0x10000000u | (n * 4 + 3) << 12 | 1));
	f.vi = f.ch = f.path = 0xff;
	EXPECT(ioctl(fd, VCAP_IOC_VG_FD_CONVERT, &f) == 0 && f.vi == n && f.ch == 3 && f.path == 1);

	/* a wrong version is -EFAULT, an unknown 'V' command -ENOTTY */
	cp.version = VCAP_IOC_VERSION ^ 0x100;	/* another build's (0x201 here, 0x303 on NA51068) */
	EXPECT(ioctl(fd, VCAP_IOC_VI_CH_GET_PARAM, &cp) < 0 && errno == EFAULT);
	EXPECT(ioctl(fd, 0x80045609, &cp) < 0 && errno == ENOTTY);

	INIT(id);
	id.vi = n;
	EXPECT(ioctl(fd, VCAP_IOC_VI_DEREGISTER, &id) == 0);
	INIT(v);
	v.vi = n;
	EXPECT(ioctl(fd, VCAP_IOC_VI_GET_INFO, &v) < 0);
	return 0;
}

static int host(void)
{
	struct vcap_ioc_patgen_info_t pi;
	struct vcap_ioc_chip_param_t pp;
	struct vcap_ioc_mask_win_t mw;
	struct vcap_ioc_md_info_t mi;
	struct vcap_ioc_palette_t pal;
	struct vcap_ioc_host_id_t hid;
	struct vcap_ioc_host_t h;

	INIT(pal);
	EXPECT(ioctl(fd, VCAP_IOC_PALETTE_GET_COLOR, &pal) < 0);	/* no device yet */
	INIT(h);
	h.nr_of_vi = 1;
	h.vi[0].mode = VCAP_IOC_VI_MODE_4CH;
	if (ioctl(fd, VCAP_IOC_HOST_INIT, &h) < 0) {
		fprintf(stderr, "HOST_INIT: %s\n", strerror(errno));
		return 1;
	}
	EXPECT(ioctl(fd, VCAP_IOC_HOST_INIT, &h) < 0);			/* once */
	INIT(pal);
	pal.p_id = 2;
	EXPECT(ioctl(fd, VCAP_IOC_PALETTE_GET_COLOR, &pal) == 0 && pal.color_yuv == 0xf05a52);
	pal.color_yuv = 0x123456;
	EXPECT(ioctl(fd, VCAP_IOC_PALETTE_SET_COLOR, &pal) == 0);
	pal.color_yuv = 0;
	EXPECT(ioctl(fd, VCAP_IOC_PALETTE_GET_COLOR, &pal) == 0 && pal.color_yuv == 0x123456);
	INIT(pi);
	EXPECT(ioctl(fd, VCAP_IOC_PATGEN_GET_INFO, &pi) == 0 && pi.norm == 3 && pi.width == 1280);
	INIT(pp);
	pp.pid = VCAP_IOC_PATGEN_PARAM_NORM;
	pp.value = 9;
	EXPECT(ioctl(fd, VCAP_IOC_PATGEN_SET_PARAM, &pp) < 0);
	INIT(mw);
	mw.ch = 1;
	mw.win_idx = 3;
	mw.x_start = 10;
	mw.width = 100;
	mw.height = 50;
	mw.color = 1;
	mw.alpha = 7;
	EXPECT(ioctl(fd, VCAP_IOC_MASK_SET_WIN, &mw) == 0);
	mw.width = 0;
	EXPECT(ioctl(fd, VCAP_IOC_MASK_GET_WIN, &mw) == 0 && mw.width == 100);
	INIT(mi);
	EXPECT(ioctl(fd, VCAP_IOC_MD_GET_INFO, &mi) == 0 && mi.mb_x_size == 16);
	INIT(hid);
	EXPECT(ioctl(fd, VCAP_IOC_HOST_UNINIT, &hid) == 0);
	INIT(pal);
	EXPECT(ioctl(fd, VCAP_IOC_PALETTE_GET_COLOR, &pal) < 0);
	return 0;
}

int main(int argc, char **argv)
{
	const char *cmd = argc > 1 ? argv[1] : "info";

	fd = open("/dev/vcap0", O_RDWR);
	if (fd < 0) {
		perror("/dev/vcap0");
		return 1;
	}
	if (!strcmp(cmd, "info"))
		info();
	else if (!strcmp(cmd, "vi"))
		vi(argc > 2 ? atoi(argv[2]) : 1);
	else if (!strcmp(cmd, "host"))
		fails += host();
	else {
		fprintf(stderr, "usage: vcap_ioctl info | vi [n] | host\n");
		return 2;
	}
	close(fd);
	printf("%s: %s\n", cmd, fails ? "FAILED" : "ok");
	return fails ? 1 : 0;
}
