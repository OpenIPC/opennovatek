// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Host test: hd_videoproc's NA51103 parameters: what the vendor library
 * answers (HD_ERR_NG for what NA51103 has not, the ctrl path), CTRL, the
 * pattern image and selection words on /dev/kflow_vpe, the scaling work
 * buffer (an output's vpe, or every vpe of the chip from the ctrl path),
 * the UV swap at close, the trigger's quality words.
 */
#include <string.h>

#include "fake_sys.h"
#include "hdal.h"
#include "hdal_int.h"
#include "kapi.h"

int main(void)
{
	HD_VIDEOPROC_CTRL ctrl;
	HD_VIDEOPROC_OUT out;
	HD_VIDEOPROC_PATTERN_IMG img;
	HD_VIDEOPROC_PATTERN_SELECT sel;
	HD_VIDEOPROC_SCA_BUF_INFO sca;
	HD_VIDEOPROC_SYSCAPS caps;
	HD_VIDEOPROC_FRC frc;
	HD_PATH_ID p, c = HD_VIDEOPROC_CTRL(0);
	unsigned char z[256];

	fk.mem_state = 1;
	CHECK_EQ(hd_common_init(0), HD_OK);
	CHECK_EQ(hd_videoproc_init(), HD_OK);
	CHECK_EQ(hd_videoproc_open(HD_VIDEOPROC_IN(0, 0), HD_VIDEOPROC_OUT(0, 0), &p), HD_OK);

	/* what NA51103 has not: HD_ERR_NG, set and get */
	memset(z, 0, sizeof(z));
	memset(&frc, 0, sizeof(frc));
	CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_IN_FRC, &frc), HD_ERR_NG);
	CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_OUT_FRC, &frc), HD_ERR_NG);
	CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_FUNC_CONFIG, z), HD_ERR_NG);
	CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_LL_CONFIG, z), HD_ERR_NG);
	CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_SYSINFO, z), HD_ERR_NG);
	CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_SYSCAPS, z), HD_ERR_NG);
	CHECK_EQ(hd_videoproc_get(p, HD_VIDEOPROC_PARAM_SYSINFO, z), HD_ERR_NG);
	CHECK_EQ(hd_videoproc_get(p, HD_VIDEOPROC_PARAM_OUT_FRC, z), HD_ERR_NG);
	CHECK_EQ(hd_videoproc_get(p, HD_VIDEOPROC_PARAM_SYSCAPS, &caps), HD_OK);
	CHECK_EQ(caps.max_w_scaledown_ratio, 8);
	/* the ctrl path: SCA_WK_BUF, and the device's settings; OUT, patterns, masks not */
	memset(&out, 0, sizeof(out));
	CHECK_EQ(hd_videoproc_set(c, HD_VIDEOPROC_PARAM_OUT, &out), HD_ERR_NG);
	memset(&img, 0, sizeof(img));
	img.index = 1;
	CHECK_EQ(hd_videoproc_set(c, HD_VIDEOPROC_PARAM_PATTERN_IMG, &img), HD_ERR_NG);
	CHECK_EQ(hd_videoproc_get(c, HD_VIDEOPROC_PARAM_SCA_WK_BUF, &sca), HD_ERR_NG);

	/* CTRL: DI, 3DNR, SHARP only; ref_path_3dnr not used */
	memset(&ctrl, 0, sizeof(ctrl));
	ctrl.func = HD_VIDEOPROC_FUNC_WDR;
	CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_CTRL, &ctrl), HD_ERR_NG);
	ctrl.func = HD_VIDEOPROC_FUNC_3DNR | HD_VIDEOPROC_FUNC_SHARP;
	ctrl.ref_path_3dnr = p;
	CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_CTRL, &ctrl), HD_OK);
	memset(&ctrl, 0xff, sizeof(ctrl));
	CHECK_EQ(hd_videoproc_get(p, HD_VIDEOPROC_PARAM_CTRL, &ctrl), HD_OK);
	CHECK_EQ(ctrl.func, HD_VIDEOPROC_FUNC_3DNR | HD_VIDEOPROC_FUNC_SHARP);
	CHECK_EQ(ctrl.ref_path_3dnr, 0);

	/* pattern image 2: the flow's slot 1, its size computed */
	memset(&img, 0, sizeof(img));
	img.index = 6;
	CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_PATTERN_IMG, &img), HD_ERR_NG);
	img.index = 2;
	img.image.ddr_id = 0;
	img.image.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
	img.image.dim.w = 320;
	img.image.dim.h = 180;
	img.image.phy_addr[0] = 0x1000;		/* not HDAL memory */
	CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_PATTERN_IMG, &img), HD_ERR_PARAM);
	img.image.phy_addr[0] = 0x11900000;
	CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_PATTERN_IMG, &img), HD_OK);
	CHECK_EQ(fk.pat_img[1].type, 0x10);
	CHECK_EQ(fk.pat_img[1].buf_addr, 0x11900000);
	CHECK_EQ(fk.pat_img[1].buf_size, 320 * 180 * 3 / 2);
	CHECK_EQ(fk.pat_img[1].width, 320);
	CHECK_EQ(fk.pat_img[1].height, 180);
	memset(&img, 0, sizeof(img));
	img.index = 2;
	CHECK_EQ(hd_videoproc_get(p, HD_VIDEOPROC_PARAM_PATTERN_IMG, &img), HD_OK);
	CHECK_EQ(img.index, 1);		/* the vendor's: the flow's index */
	CHECK_EQ(img.image.pxlfmt, HD_VIDEO_PXLFMT_YUV420);
	CHECK_EQ(img.image.dim.w, 320);
	CHECK_EQ(img.image.phy_addr[0], 0x11900000);

	/* a selection: OUT first (its window is what the percentages are of) */
	memset(&sel, 0, sizeof(sel));
	sel.index = 2;
	sel.rect.x = 50;
	sel.rect.w = 50;
	sel.rect.h = 50;
	sel.bg_color_sel = HD_VIDEOPROC_PALETTE_COLOR_RED;
	CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_PATTERN_SELECT, &sel), HD_ERR_NG);
	memset(&out, 0, sizeof(out));
	out.rect.w = out.bg.w = 640;
	out.rect.h = out.bg.h = 360;
	out.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
	CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_OUT, &out), HD_OK);
	CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_PATTERN_SELECT, &sel), HD_OK);
	CHECK_EQ(fk.pat_sel.fd, 0x40000000);
	CHECK_EQ(fk.pat_sel.index, 1);
	CHECK_EQ(fk.pat_sel.x, 50);
	CHECK_EQ(fk.pat_sel.w, 50);
	CHECK_EQ(fk.pat_sel.bg_color_sel, 2);
	CHECK_EQ(fk.pat_sel.crop_en, 0);
	CHECK_EQ(fk.pat_sel.crop_w, 320);	/* no crop: the whole image */
	CHECK_EQ(fk.pat_sel.crop_h, 180);
	/* IN not set: the limits of NVX3 to NVX3 */
	CHECK_EQ(fk.hw_spec.src_fmt, 0x11);
	CHECK_EQ(fk.hw_spec.dst_fmt, 0x11);
	sel.img_crop_enable = HD_VIDEOPROC_PATTERN_CROP_ENABLE;
	sel.img_crop.x = 16;
	sel.img_crop.w = 160;
	sel.img_crop.h = 90;
	CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_PATTERN_SELECT, &sel), HD_OK);
	CHECK_EQ(fk.pat_sel.crop_en, HD_VIDEOPROC_PATTERN_CROP_ENABLE);
	CHECK_EQ(fk.pat_sel.crop_x, 16);
	CHECK_EQ(fk.pat_sel.crop_w, 160);
	/* past 100 %, below the engine's 64 x 64 */
	sel.rect.x = 60;
	CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_PATTERN_SELECT, &sel), HD_ERR_NG);
	sel.rect.x = 0;
	sel.rect.w = 5;
	CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_PATTERN_SELECT, &sel), HD_ERR_NG);
	memset(&sel, 0, sizeof(sel));
	sel.index = 2;
	CHECK_EQ(hd_videoproc_get(p, HD_VIDEOPROC_PARAM_PATTERN_SELECT, &sel), HD_OK);
	CHECK_EQ(sel.index, 2);
	CHECK_EQ(sel.rect.x, 50);
	/* index 0: off */
	memset(&sel, 0, sizeof(sel));
	CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_PATTERN_SELECT, &sel), HD_OK);
	CHECK_EQ(fk.pat_sel.index, VPE_PATTERN_SEL_OFF);
	CHECK_EQ(fk.pat_sel.w, 100);
	sel.index = 1;
	CHECK_EQ(hd_videoproc_get(p, HD_VIDEOPROC_PARAM_PATTERN_SELECT, &sel), HD_OK);
	CHECK_EQ(sel.index, 0);

	/* the scaling work buffer: the output's vpe; the ctrl path: every vpe of the chip */
	memset(&sca, 0, sizeof(sca));
	sca.pbuf_addr = 0x1000;
	CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_SCA_WK_BUF, &sca), HD_ERR_PARAM);
	sca.pbuf_addr = 0x11a00000;
	sca.pbuf_size = 0x10000;
	CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_SCA_WK_BUF, &sca), HD_OK);
	CHECK_EQ(fk.sca_buf.fd, 0x40000000);
	CHECK_EQ(fk.sca_buf.pbuf_addr, 0x11a00000);
	memset(&sca, 0, sizeof(sca));
	CHECK_EQ(hd_videoproc_get(p, HD_VIDEOPROC_PARAM_SCA_WK_BUF, &sca), HD_OK);
	CHECK_EQ(sca.pbuf_size, 0x10000);
	fk.nr_sca_set = 0;
	sca.pbuf_addr = (UINTPTR)0xffffffffu;
	CHECK_EQ(hd_videoproc_set(c, HD_VIDEOPROC_PARAM_SCA_WK_BUF, &sca), HD_OK);
	CHECK_EQ(fk.nr_sca_set, 255);
	CHECK_EQ(fk.sca_buf.fd, 0x400000fe);
	fk.sca_refuse_minor = 7;
	CHECK_EQ(hd_videoproc_set(c, HD_VIDEOPROC_PARAM_SCA_WK_BUF, &sca), HD_ERR_NG);
	fk.sca_refuse_minor = 0;

	/* an unbound push with DI and SHARP: to the output's di, quality words on */
	{
		HD_VIDEO_FRAME in, o;

		ctrl.func = HD_VIDEOPROC_FUNC_DI | HD_VIDEOPROC_FUNC_SHARP;
		CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_CTRL, &ctrl), HD_OK);
		memset(&in, 0, sizeof(in));
		in.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
		in.dim.w = 640;
		in.dim.h = 360;
		in.phy_addr[0] = 0x11900000;
		memset(&o, 0, sizeof(o));
		o.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
		o.dim.w = 640;
		o.dim.h = 360;
		o.phy_addr[0] = 0x11a00000;
		CHECK_EQ(hd_videoproc_push_in_buf(p, &in, &o, 1000), HD_OK);
		CHECK_EQ(fk.trig_vpe.fd >> 24, 0x42);
		CHECK_EQ(fk.trig_vpe.quality_enable, 1);
		CHECK_EQ(fk.trig_vpe.di_mode, 3);
		CHECK_EQ(fk.trig_vpe.dn_mode, 3);
		CHECK_EQ(fk.trig_vpe.shrp_mode, 1);
		ctrl.func = HD_VIDEOPROC_FUNC_SHARP;
		CHECK_EQ(hd_videoproc_set(p, HD_VIDEOPROC_PARAM_CTRL, &ctrl), HD_OK);
		CHECK_EQ(hd_videoproc_push_in_buf(p, &in, &o, 1000), HD_OK);
		CHECK_EQ(fk.trig_vpe.fd >> 24, 0x40);
		CHECK_EQ(fk.trig_vpe.di_mode, 0);
		CHECK_EQ(fk.trig_vpe.shrp_mode, 1);
		CHECK_EQ(fk.trig_vpe.quality_enable, 1);
	}

	/* close: the vpe's UV swap off */
	fk.nr_uv_swap = 0;
	CHECK_EQ(hd_videoproc_close(p), HD_OK);
	CHECK_EQ(fk.nr_uv_swap, 1);
	CHECK_EQ(fk.uv_swap.fd, 0x40000000);
	CHECK_EQ(fk.uv_swap.uv_swap, 0);

	CHECK_EQ(hd_videoproc_uninit(), HD_OK);
	CHECK_EQ(hd_common_uninit(), HD_OK);
	printf("vproc_test: ok (%d failures)\n", test_failures);
	return test_failures != 0;
}
