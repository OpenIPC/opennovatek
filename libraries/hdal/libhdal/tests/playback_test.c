// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Host test: a 4-window playback set up through the API (as
 * tools/hdal-play.c does) must give the graph description the vendor
 * library gives for the same calls. The expected numbers are what the
 * vendor NA51103 library sent to the kernel for this configuration
 * (640x368 H.264, 8 bitstream buffers, 8 Mbit/s, 10 fps; 1920x1080 display).
 */
#include <string.h>

#include "fake_sys.h"
#include "hdal.h"
#include "kapi.h"

#define U32(off)	(*(uint32_t *)(fk.graph + (off)))

static HD_PATH_ID dec[4], proc[4], out[4], ctrl;

static void setup(void)
{
	HD_VIDEOOUT_SYSCAPS caps;
	unsigned int i;

	CHECK_EQ(hd_common_init(1), HD_OK);
	CHECK_EQ(hd_videodec_init(), HD_OK);
	CHECK_EQ(hd_videoproc_init(), HD_OK);
	CHECK_EQ(hd_videoout_init(), HD_OK);
	CHECK_EQ(hd_videoout_open(0, (HD_OUT_ID)HD_VIDEOOUT_0_CTRL, &ctrl), HD_OK);
	CHECK_EQ(hd_videoout_get(ctrl, HD_VIDEOOUT_PARAM_SYSCAPS, &caps), HD_OK);
	CHECK_EQ(caps.input_dim.w, 1920);
	CHECK_EQ(caps.input_dim.h, 1080);
	CHECK_EQ(caps.fps, 60);
	for (i = 0; i < 4; i++) {
		HD_VIDEODEC_PATH_CONFIG dc;
		HD_VIDEOPROC_DEV_CONFIG pc;
		HD_VIDEOPROC_OUT po;
		HD_VIDEOOUT_WIN_ATTR w;

		CHECK_EQ(hd_videodec_open(HD_VIDEODEC_IN(0, i), HD_VIDEODEC_OUT(0, i), &dec[i]), HD_OK);
		CHECK_EQ(hd_videoproc_open(HD_VIDEOPROC_IN(i, 0), HD_VIDEOPROC_OUT(i, 0), &proc[i]), HD_OK);
		CHECK_EQ(hd_videoout_open(HD_VIDEOOUT_IN(0, i), HD_VIDEOOUT_OUT(0, 0), &out[i]), HD_OK);
		CHECK_EQ(dec[i], 0x23000000 | (i + 1) << 8 | (i + 1));
		memset(&dc, 0, sizeof(dc));
		dc.max_mem.codec_type = HD_CODEC_TYPE_H264;
		dc.max_mem.dim.w = 640;
		dc.max_mem.dim.h = 368;
		dc.max_mem.frame_rate = 10;
		dc.max_mem.bs_counts = 8;
		dc.max_mem.max_ref_num = 1;
		dc.max_mem.max_bitrate = 8 * 1024 * 1024;
		dc.data_pool[0].mode = dc.data_pool[1].mode = HD_VIDEODEC_POOL_ENABLE;
		dc.data_pool[0].counts = dc.data_pool[1].counts = HD_VIDEODEC_SET_COUNT(3, 0);
		dc.data_pool[2].mode = dc.data_pool[3].mode = HD_VIDEODEC_POOL_DISABLE;
		CHECK_EQ(hd_videodec_set(dec[i], HD_VIDEODEC_PARAM_PATH_CONFIG, &dc), HD_OK);
		memset(&pc, 0, sizeof(pc));
		pc.data_pool[0].mode = HD_VIDEOPROC_POOL_ENABLE;
		pc.data_pool[0].counts = HD_VIDEOPROC_SET_COUNT(3, 0);
		pc.data_pool[1].mode = pc.data_pool[2].mode = pc.data_pool[3].mode = HD_VIDEOPROC_POOL_DISABLE;
		CHECK_EQ(hd_videoproc_set(proc[i], HD_VIDEOPROC_PARAM_DEV_CONFIG, &pc), HD_OK);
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
		CHECK_EQ(hd_videodec_bind(HD_VIDEODEC_OUT(0, i), HD_VIDEOPROC_IN(i, 0)), HD_OK);
		CHECK_EQ(hd_videoproc_bind(HD_VIDEOPROC_OUT(i, 0), HD_VIDEOOUT_IN(0, i)), HD_OK);
	}
}

static void check_graph(void)
{
	/* offsets of the entity records in the vendor's description */
	static const unsigned int din0 = 0x48, dec0 = 0x28c, vpe0 = 0x4dc, osg = 0x804, disp = 0xa34;
	unsigned int e;

	CHECK_EQ(fk.nr_set_graph, 1);
	CHECK_EQ(fk.graph_len, 9320);
	CHECK_EQ(U32(0x28), 14);		/* entities */
	CHECK_EQ(U32(0x2c), 4);			/* lines */
	CHECK_EQ(U32(0x3c), 0x48);
	CHECK_EQ(U32(0x40), 0x23bc);
	/* datain 0 */
	e = din0 + 8;
	CHECK_EQ(U32(e), VPD_DIN_ENTITY);
	CHECK_EQ(U32(e + 4), 0x9);
	CHECK_EQ(U32(e + 8), 0xfe);
	CHECK_EQ(U32(e + 0x1fc), 0x70000000);
	CHECK_EQ(U32(e + 0x208), 0x23000101);
	CHECK(!strcmp((char *)fk.graph + e + 0xc + 4, "disp_dec_in_0x70000000"));
	CHECK_EQ(U32(e + 0xc + 0x44), 640);
	CHECK_EQ(U32(e + 0xc + 0x48), 368);
	CHECK_EQ(U32(e + 0xc + 0x64), 0xdd196);	/* size */
	CHECK_EQ(U32(e + 0xc + 0x68), 0x21c00);	/* window */
	CHECK_EQ(U32(e + 0xc + 0x6c), 80);
	CHECK_EQ(U32(e + 0xc + 0x70), 8);
	/* decoder 0 */
	e = dec0 + 8;
	CHECK_EQ(U32(e), VPD_DEC_ENTITY);
	CHECK_EQ(U32(e + 0x1fc), 0x20000000);
	CHECK_EQ(U32(e + 0xc + 0x64), 0x5dc00);
	CHECK_EQ(U32(e + 0xc + 0x7c + 0x64), 0x16800);
	CHECK_EQ(U32(e + 0xc + 0x6c), 30);
	CHECK_EQ(U32(e + 0xc + 0x70), 3);
	CHECK_EQ(U32(e + 532 + 0x18), 0x10);	/* dst_fmt */
	CHECK_EQ(U32(e + 532 + 0x20), 2);	/* sub_yuv_ratio */
	CHECK_EQ(U32(e + 532 + 0x28), 1);	/* H.264 */
	/* vpe 0 */
	e = vpe0 + 8;
	CHECK_EQ(U32(e), VPD_VPE_1_ENTITY);
	CHECK_EQ(U32(e + 4), 0x2c75);
	CHECK_EQ(U32(e + 8), 0x02010000);
	CHECK_EQ(U32(e + 0x1fc), 0x40000000);
	CHECK(!strcmp((char *)fk.graph + e + 0xc + 4, "disp0_in"));
	CHECK_EQ(U32(e + 0xc + 0x4c), 60);
	CHECK_EQ(U32(e + 0xc + 0x64), 0x2f7600);
	CHECK_EQ(U32(e + 532 + 0x78), 0x56400);	/* buf_size */
	CHECK_EQ(U32(e + 532 + 0x84), 1920);
	CHECK_EQ(U32(e + 532 + 0x98 + 8), 960);	/* dst_rect.w */
	CHECK_EQ(U32(e + 532 + 0x104), 0x20003);
	/* the fourth window's vpe */
	CHECK_EQ(U32(0x2094 + 8 + 0x1fc), 0x40000003);
	CHECK_EQ(U32(0x2094 + 8 + 532 + 0x98), 960);
	CHECK_EQ(U32(0x2094 + 8 + 532 + 0x9c), 540);
	/* osg and display */
	CHECK_EQ(U32(osg + 8 + 0x1fc), 0x41000000);
	CHECK_EQ(U32(osg + 8 + 0xc + 0x5c), 1);	/* is_duplicate */
	CHECK_EQ(U32(osg + 8 + 532 + 0x10), 0x3efefefe);
	CHECK_EQ(U32(disp + 8 + 4), 0x104);
	CHECK_EQ(U32(disp + 8 + 0x1fc), 0x60000000);
	CHECK_EQ(U32(disp + 8 + 532 + 0x30), 30);
	/* lines: line 0 has 4 links, the others 3 (osg -> display only once) */
	CHECK_EQ(U32(0x23bc), VPD_LINE_MAGIC);
	CHECK_EQ(U32(0x23bc + 12), 4);
	CHECK_EQ(U32(0x23bc + 16), din0);
	CHECK_EQ(U32(0x23bc + 20), dec0);
	CHECK_EQ(U32(0x23ec + 8), 1);
	CHECK_EQ(U32(0x23ec + 12), 3);
	CHECK_EQ(fk.apply_mask, 1 << 1);
}

int main(void)
{
	HD_VIDEODEC_SEND_LIST l[4];
	static char bs[1000];
	unsigned int i;

	setup();
	CHECK_EQ(hd_videodec_start_list(dec, 4), HD_OK);
	CHECK_EQ(hd_videoproc_start_list(proc, 4), HD_OK);
	CHECK_EQ(fk.nr_set_graph, 0);		/* lines incomplete: nothing yet */
	/*
	 * a start the kernel refuses leaves the displays' paths stopped: a
	 * later start of the videoprocs alone completes no line
	 */
	fk.fail_set_graph = 1;
	CHECK(hd_videoout_start_list(out, 4) != HD_OK);
	CHECK_EQ(fk.fail_set_graph, 0);
	CHECK_EQ(hd_videoproc_stop_list(proc, 4), HD_OK);
	CHECK_EQ(hd_videoproc_start_list(proc, 4), HD_OK);
	CHECK_EQ(fk.nr_set_graph, 0);
	CHECK_EQ(hd_videoout_start_list(out, 4), HD_OK);
	if (KAPI_LP64)
		printf("(LP64: the vendor's layout checks are AArch32 ones; graph contents not compared)\n");
	else
		check_graph();

	memset(l, 0, sizeof(l));
	for (i = 0; i < 4; i++) {
		l[i].path_id = dec[i];
		l[i].user_bs.p_bs_buf = bs;
		l[i].user_bs.bs_buf_size = 100 + i;
	}
	CHECK_EQ(hd_videodec_send_list(l, 4, 500), HD_OK);
	CHECK_EQ(fk.din_nr, 4);
	CHECK_EQ(fk.din[2].din.channel_fd.line_idx, 2);
	CHECK_EQ(fk.din[2].din.channel_fd.id, 1);
	CHECK_EQ(fk.din[2].din.bs_len, 102);
	CHECK_EQ(fk.din[2].din.time_align_by_user, 0);

	/* restart: a running path started again rebuilds the graph under the same id */
	CHECK_EQ(hd_videoout_start_list(out, 4), HD_OK);
	CHECK_EQ(fk.nr_set_graph, KAPI_LP64 ? 2 : 2);
	/* stop: an empty description with the same id */
	CHECK_EQ(hd_videodec_stop_list(dec, 4), HD_OK);
	CHECK_EQ(fk.graph_len, (int)sizeof(vpd_graph_t));
	CHECK_EQ(*(int *)(fk.graph + offsetof(vpd_graph_t, id)), 1);
	CHECK_EQ(hd_videoproc_stop_list(proc, 4), HD_OK);
	CHECK_EQ(hd_videoout_stop_list(out, 4), HD_OK);
	CHECK_EQ(fk.nr_set_graph, 3);
	for (i = 0; i < 4; i++) {
		CHECK_EQ(hd_videodec_unbind(HD_VIDEODEC_OUT(0, i)), HD_OK);
		CHECK_EQ(hd_videoproc_unbind(HD_VIDEOPROC_OUT(i, 0)), HD_OK);
		CHECK_EQ(hd_videodec_close(dec[i]), HD_OK);
		CHECK_EQ(hd_videoproc_close(proc[i]), HD_OK);
		CHECK_EQ(hd_videoout_close(out[i]), HD_OK);
	}
	CHECK_EQ(hd_videoout_close(ctrl), HD_OK);
	CHECK_EQ(hd_videodec_uninit(), HD_OK);
	CHECK_EQ(hd_videoproc_uninit(), HD_OK);
	CHECK_EQ(hd_videoout_uninit(), HD_OK);
	CHECK_EQ(hd_common_uninit(), HD_OK);
	printf("playback_test: %s (%d failures)\n", test_failures ? "FAIL" : "ok", test_failures);
	return test_failures != 0;
}
