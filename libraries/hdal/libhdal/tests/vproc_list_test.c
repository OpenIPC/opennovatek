// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Host test: videoproc lines fed by hd_videoproc_send_list() (nothing bound
 * into the videoproc, its output bound to a display window) and
 * hd_videoproc_poll_list(). The expected graph is what the vendor NA51103
 * library sent for the same calls (tools/hdal-play -L send -n 4: 640x360
 * YUV420 pictures in four 960x540 windows of a 1920x1080 display).
 */
#include <errno.h>
#include <string.h>

#include "fake_sys.h"
#include "hdal.h"
#include "kapi.h"

#define U32(off)	(*(uint32_t *)(fk.graph + (off)))

static HD_PATH_ID proc[4], out[4], ctrl;

static void setup(void)
{
	unsigned int i;

	CHECK_EQ(hd_common_init(1), HD_OK);
	CHECK_EQ(hd_videoproc_init(), HD_OK);
	CHECK_EQ(hd_videoout_init(), HD_OK);
	CHECK_EQ(hd_videoout_open(0, (HD_OUT_ID)HD_VIDEOOUT_0_CTRL, &ctrl), HD_OK);
	for (i = 0; i < 4; i++) {
		HD_VIDEOPROC_DEV_CONFIG pc;
		HD_VIDEOPROC_IN pin;
		HD_VIDEOPROC_OUT po;
		HD_VIDEOOUT_WIN_ATTR w;

		CHECK_EQ(hd_videoproc_open(HD_VIDEOPROC_IN(i, 0), HD_VIDEOPROC_OUT(i, 0), &proc[i]), HD_OK);
		CHECK_EQ(hd_videoout_open(HD_VIDEOOUT_IN(0, i), HD_VIDEOOUT_OUT(0, 0), &out[i]), HD_OK);
		memset(&pc, 0, sizeof(pc));
		pc.data_pool[0].mode = HD_VIDEOPROC_POOL_ENABLE;
		pc.data_pool[0].counts = HD_VIDEOPROC_SET_COUNT(3, 0);
		pc.data_pool[1].mode = pc.data_pool[2].mode = pc.data_pool[3].mode = HD_VIDEOPROC_POOL_DISABLE;
		CHECK_EQ(hd_videoproc_set(proc[i], HD_VIDEOPROC_PARAM_DEV_CONFIG, &pc), HD_OK);
		memset(&pin, 0, sizeof(pin));
		pin.dim.w = 640;
		pin.dim.h = 360;
		pin.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
		pin.frc = HD_VIDEO_FRC_RATIO(1, 1);
		CHECK_EQ(hd_videoproc_set(proc[i], HD_VIDEOPROC_PARAM_IN, &pin), HD_OK);
		memset(&po, 0, sizeof(po));
		po.rect.x = (i % 2) * 960;
		po.rect.y = (i / 2) * 540;
		po.rect.w = 960;
		po.rect.h = 540;
		po.bg.w = 1920;
		po.bg.h = 1080;
		po.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
		CHECK_EQ(hd_videoproc_set(proc[i], HD_VIDEOPROC_PARAM_OUT, &po), HD_OK);
		memset(&w, 0, sizeof(w));
		w.visible = 1;
		w.rect = po.rect;
		CHECK_EQ(hd_videoout_set(out[i], HD_VIDEOOUT_PARAM_IN_WIN_ATTR, &w), HD_OK);
		CHECK_EQ(hd_videoproc_bind(HD_VIDEOPROC_OUT(i, 0), HD_VIDEOOUT_IN(0, i)), HD_OK);
	}
}

/* the vendor's graph: per line datain, vpe; one osg and display */
static void check_graph(void)
{
	static const unsigned int din0 = 0x48, vpe0 = 0x28c, din1 = 0xa38, vpe3 = 0x1754;
	unsigned int e;

	CHECK_EQ(fk.nr_set_graph, 1);
	CHECK_EQ(fk.graph_len, 6920);
	CHECK_EQ(U32(0x28), 10);		/* entities */
	CHECK_EQ(U32(0x2c), 4);			/* lines */
	CHECK_EQ(U32(0x40), 0x1a7c);
	e = din0 + 8;
	CHECK_EQ(U32(e), VPD_DIN_ENTITY);
	CHECK_EQ(U32(e + 4), 0x80009);
	CHECK_EQ(U32(e + 0x1fc), 0x700000a0);
	CHECK_EQ(U32(e + 0x208), 0x24000101);
	CHECK(!strcmp((char *)fk.graph + e + 0xc + 4, "disp_dec_out_0x700000a0"));
	CHECK_EQ(U32(e + 0xc), VPD_POOL_DISP_DEC_OUT);
	CHECK_EQ(U32(e + 0xc + 0x44), 640);
	CHECK_EQ(U32(e + 0xc + 0x48), 368);
	CHECK_EQ(U32(e + 0xc + 0x64), 0x54600);	/* size */
	CHECK_EQ(U32(e + 0xc + 0x6c), 30);
	CHECK_EQ(U32(din1 + 8 + 0x1fc), 0x700000a1);
	e = vpe0 + 8;
	CHECK_EQ(U32(e), VPD_VPE_1_ENTITY);
	CHECK_EQ(U32(e + 4), 0x2c75);
	CHECK_EQ(U32(e + 0x1fc), 0x40000000);
	CHECK_EQ(U32(e + 532 + 0x78), 0x54600);	/* buf_size */
	CHECK_EQ(U32(vpe3 + 8 + 0x1fc), 0x40000003);
	CHECK_EQ(U32(vpe3 + 8 + 532 + 0x98), 960);	/* dst_rect.x */
	CHECK_EQ(U32(0x1a7c + 12), 3);		/* line 0: din -> vpe -> osg -> display */
	CHECK_EQ(U32(0x1a7c + 16), din0);
	CHECK_EQ(U32(0x1a7c + 20), vpe0);
}

int main(void)
{
	HD_VIDEOPROC_SEND_LIST l[4];
	HD_VIDEOPROC_POLL_LIST p[2];
	static unsigned char yuv[640 * 360 * 3 / 2];
	unsigned int i;

	setup();
	/* not started: no line, send_list has no line to feed */
	memset(l, 0, sizeof(l));
	l[0].path_id = proc[0];
	l[0].user_bs.p_bs_buf = (CHAR *)yuv;
	l[0].user_bs.bs_buf_size = sizeof(yuv);
	CHECK_EQ(hd_videoproc_send_list(l, 1, 500), HD_ERR_PATH);
	CHECK_EQ(hd_videoproc_start_list(proc, 4), HD_OK);
	CHECK_EQ(fk.nr_set_graph, 0);
	CHECK_EQ(hd_videoout_start_list(out, 4), HD_OK);
	if (KAPI_LP64)
		printf("(LP64: the vendor's layout checks are AArch32 ones; graph contents not compared)\n");
	else
		check_graph();

	for (i = 0; i < 4; i++) {
		l[i].path_id = proc[i];
		l[i].user_bs.p_bs_buf = (CHAR *)yuv;
		l[i].user_bs.bs_buf_size = sizeof(yuv);
		l[i].retval = -1;
	}
	CHECK_EQ(hd_videoproc_send_list(l, 4, 500), HD_OK);
	CHECK_EQ(fk.din_nr, 4);
	CHECK_EQ(fk.din[3].din.channel_fd.line_idx, 3);
	CHECK_EQ(fk.din[3].din.channel_fd.id, 1);
	CHECK_EQ(fk.din[3].din.bs_len, sizeof(yuv));
	CHECK_EQ(l[3].retval, 0);
	/* the same path twice in one call */
	l[1].path_id = proc[0];
	CHECK_EQ(hd_videoproc_send_list(l, 2, 500), HD_ERR_NG);

	/* poll_list: argument checks */
	CHECK_EQ(hd_videoproc_poll_list(NULL, 1, 0), HD_ERR_PARAM);
	memset(p, 0, sizeof(p));
	p[0].path_id = 0x12345678;
	CHECK_EQ(hd_videoproc_poll_list(p, 1, 0), HD_ERR_PATH);
	CHECK_EQ(hd_videoproc_poll_list(p, 0, 100), HD_ERR_PARAM);	/* nothing to poll */
	CHECK_EQ(hd_videoproc_poll_list(p, 0, -1), HD_ERR_PARAM);
	p[0].path_id = proc[1];
	p[1].path_id = proc[2];
	/* nothing yet (the kernel times out): the pulls' waits stay within wait_ms */
	fk.vg_errno = 15;
	i = fk.nr_vg_get;
	CHECK_EQ(hd_videoproc_poll_list(p, 1, 0), HD_ERR_TIMEDOUT);
	CHECK_EQ(fk.nr_vg_get, (int)i + 1);
	CHECK_EQ(fk.vg_get.timeout_ms, 0);		/* not "no limit" */
	CHECK_EQ(hd_videoproc_poll_list(p, 2, 30), HD_ERR_TIMEDOUT);
	CHECK(fk.vg_get.timeout_ms >= 0 && fk.vg_get.timeout_ms <= 20);
	/* a pull that fails is reported, not waited on (even without a limit) */
	fk.vg_errno = EIO;
	CHECK_EQ(hd_videoproc_poll_list(p, 1, -1), HD_ERR_SYS);
	CHECK_EQ(hd_videoproc_poll_list(p, 2, 500), HD_ERR_SYS);
	fk.vg_errno = 0;
	/* a running line: the scaler's next picture is taken, and the next pull is it */
	fk.vg_reply.buf.addr_pa = 0x12340000;
	CHECK_EQ(hd_videoproc_poll_list(p, 2, 500), HD_OK);
	CHECK_EQ(p[0].revent.event, TRUE);
	{
		HD_VIDEO_FRAME f;
		int gets = fk.nr_vg_get;

		memset(&f, 0, sizeof(f));
		CHECK_EQ(hd_videoproc_pull_out_buf(proc[1], &f, 0), HD_OK);
		CHECK_EQ(fk.nr_vg_get, gets);		/* no second kernel pull */
		CHECK_EQ(f.phy_addr[0], 0x12340000);
		CHECK_EQ(hd_videoproc_release_out_buf(proc[1], &f), HD_OK);
	}
	/* proc[2]'s polled picture goes back at stop */
	i = fk.nr_vg_rel;
	CHECK_EQ(hd_videoproc_stop_list(proc, 4), HD_OK);
	CHECK(fk.nr_vg_rel >= (int)i + (p[1].revent.event ? 1 : 0));
	CHECK_EQ(hd_videoout_stop_list(out, 4), HD_OK);
	for (i = 0; i < 4; i++) {
		CHECK_EQ(hd_videoproc_unbind(HD_VIDEOPROC_OUT(i, 0)), HD_OK);
		CHECK_EQ(hd_videoproc_close(proc[i]), HD_OK);
		CHECK_EQ(hd_videoout_close(out[i]), HD_OK);
	}
	CHECK_EQ(hd_videoout_close(ctrl), HD_OK);
	CHECK_EQ(hd_videoproc_uninit(), HD_OK);
	CHECK_EQ(hd_videoout_uninit(), HD_OK);
	CHECK_EQ(hd_common_uninit(), HD_OK);
	printf("vproc_list_test: %s (%d failures)\n", test_failures ? "FAIL" : "ok", test_failures);
	return test_failures != 0;
}
