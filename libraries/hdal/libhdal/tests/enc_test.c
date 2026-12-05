// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Host test: the encoder. A transcode line (videodec -> videoproc ->
 * videoenc) set up as tools/hdal-enc.c does must give the graph the vendor
 * library gives for the same calls (480x272 H.264, CBR 1 Mbit/s at 10 fps,
 * GOP 15, from a 640x360 H.264 stream at 10 fps; the expected words are
 * what it sent in qemu, run u2vo4); then the bitstream calls against the
 * fake kernel: poll, recv_list, pull / release, a key frame request, a
 * user push and its result, the reference pool.
 */
#include <stddef.h>
#include <string.h>

#include "fake_sys.h"
#include "hdal.h"
#include "kapi.h"

#define G32(off)	(*(uint32_t *)(fk.graph + (off)))
#define W32(b, off)	(*(uint32_t *)((unsigned char *)(b) + (off)))

static HD_PATH_ID dec, proc, enc;

static void set_enc(HD_PATH_ID p, HD_VIDEO_CODEC codec, unsigned int w, unsigned int h)
{
	HD_VIDEOENC_PATH_CONFIG pc;
	HD_VIDEOENC_IN in;
	HD_VIDEOENC_OUT out;
	HD_H26XENC_RATE_CONTROL2 rc;

	memset(&pc, 0, sizeof(pc));
	pc.max_mem.codec_type = codec;
	pc.max_mem.max_dim.w = w;
	pc.max_mem.max_dim.h = h;
	pc.data_pool[0].mode = HD_VIDEOENC_POOL_ENABLE;
	pc.data_pool[0].counts = HD_VIDEOENC_SET_COUNT(3, 0);
	pc.data_pool[1].mode = pc.data_pool[2].mode = pc.data_pool[3].mode = HD_VIDEOENC_POOL_DISABLE;
	CHECK_EQ(hd_videoenc_set(p, HD_VIDEOENC_PARAM_PATH_CONFIG, &pc), HD_OK);
	memset(&in, 0, sizeof(in));
	in.dim.w = w;
	in.dim.h = h;
	in.pxl_fmt = HD_VIDEO_PXLFMT_YUV420;
	CHECK_EQ(hd_videoenc_set(p, HD_VIDEOENC_PARAM_IN, &in), HD_OK);
	memset(&out, 0, sizeof(out));
	out.codec_type = codec;
	out.h26x.gop_num = 15;
	out.h26x.profile = codec == HD_CODEC_TYPE_H265 ? HD_H265E_MAIN_PROFILE : HD_H264E_HIGH_PROFILE;
	out.h26x.level_idc = codec == HD_CODEC_TYPE_H265 ? HD_H265E_LEVEL_5 : HD_H264E_LEVEL_4_1;
	out.h26x.entropy_mode = codec == HD_CODEC_TYPE_H265 ? HD_H265E_CABAC_CODING : HD_H264E_CABAC_CODING;
	out.jpeg.image_quality = 70;
	CHECK_EQ(hd_videoenc_set(p, HD_VIDEOENC_PARAM_OUT_ENC_PARAM, &out), HD_OK);
	memset(&rc, 0, sizeof(rc));
	rc.rc_mode = HD_RC_MODE_CBR;
	rc.cbr.bitrate = 1000000;
	rc.cbr.frame_rate_base = 10;
	rc.cbr.frame_rate_incr = 1;
	rc.cbr.init_i_qp = rc.cbr.init_p_qp = 26;
	rc.cbr.min_i_qp = rc.cbr.min_p_qp = 10;
	rc.cbr.max_i_qp = rc.cbr.max_p_qp = 45;
	rc.cbr.static_time = 4;
	CHECK_EQ(hd_videoenc_set(p, HD_VIDEOENC_PARAM_OUT_RATE_CONTROL2, &rc), HD_OK);
}

static void setup(void)
{
	HD_VIDEODEC_PATH_CONFIG dc;
	HD_VIDEOPROC_DEV_CONFIG pc;
	HD_VIDEOPROC_OUT po;

	CHECK_EQ(hd_common_init(1), HD_OK);
	CHECK_EQ(hd_videodec_init(), HD_OK);
	CHECK_EQ(hd_videoproc_init(), HD_OK);
	CHECK_EQ(hd_videoenc_init(), HD_OK);
	CHECK_EQ(hd_videodec_open(HD_VIDEODEC_IN(0, 0), HD_VIDEODEC_OUT(0, 0), &dec), HD_OK);
	CHECK_EQ(hd_videoproc_open(HD_VIDEOPROC_IN(0, 0), HD_VIDEOPROC_OUT(0, 0), &proc), HD_OK);
	CHECK_EQ(hd_videoenc_open(HD_VIDEOENC_IN(0, 0), HD_VIDEOENC_OUT(0, 0), &enc), HD_OK);
	CHECK_EQ(enc, 0x22000101);
	memset(&dc, 0, sizeof(dc));
	dc.max_mem.codec_type = HD_CODEC_TYPE_H264;
	dc.max_mem.dim.w = 640;
	dc.max_mem.dim.h = 384;
	dc.max_mem.frame_rate = 10;
	dc.max_mem.bs_counts = 8;
	dc.max_mem.max_ref_num = 1;
	dc.max_mem.max_bitrate = 8 * 1024 * 1024;
	dc.data_pool[0].mode = dc.data_pool[1].mode = HD_VIDEODEC_POOL_ENABLE;
	dc.data_pool[0].counts = dc.data_pool[1].counts = HD_VIDEODEC_SET_COUNT(3, 0);
	dc.data_pool[2].mode = dc.data_pool[3].mode = HD_VIDEODEC_POOL_DISABLE;
	CHECK_EQ(hd_videodec_set(dec, HD_VIDEODEC_PARAM_PATH_CONFIG, &dc), HD_OK);
	memset(&pc, 0, sizeof(pc));
	pc.data_pool[0].mode = HD_VIDEOPROC_POOL_ENABLE;
	pc.data_pool[0].counts = HD_VIDEOPROC_SET_COUNT(3, 0);
	pc.data_pool[1].mode = pc.data_pool[2].mode = pc.data_pool[3].mode = HD_VIDEOPROC_POOL_DISABLE;
	CHECK_EQ(hd_videoproc_set(proc, HD_VIDEOPROC_PARAM_DEV_CONFIG, &pc), HD_OK);
	memset(&po, 0, sizeof(po));
	po.rect.w = po.bg.w = 480;
	po.rect.h = po.bg.h = 272;
	po.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
	CHECK_EQ(hd_videoproc_set(proc, HD_VIDEOPROC_PARAM_OUT, &po), HD_OK);
	set_enc(enc, HD_CODEC_TYPE_H264, 480, 272);
	CHECK_EQ(hd_videodec_bind(HD_VIDEODEC_OUT(0, 0), HD_VIDEOPROC_IN(0, 0)), HD_OK);
	CHECK_EQ(hd_videoproc_bind(HD_VIDEOPROC_OUT(0, 0), HD_VIDEOENC_IN(0, 0)), HD_OK);
}

/* the vendor's description for this line (u2vo4): entity records at 0x48, 0x28c, 0x4dc, 0x804, 0xcfc */
static void check_graph(void)
{
	static const struct { unsigned int off, val; } want[] = {
		/* vpe: feature, group, pool 0 (enc_scl_out), data */
		{ 0x4dc + 8 + 4, 0x8605 }, { 0x4dc + 8 + 8, 0xf1000000 },
		{ 0x4dc + 8 + 0xc, 28 }, { 0x4dc + 8 + 0xc + 0x44, 480 }, { 0x4dc + 8 + 0xc + 0x48, 272 },
		{ 0x4dc + 8 + 0xc + 0x4c, 10 }, { 0x4dc + 8 + 0xc + 0x58, 0x10001 },
		{ 0x4dc + 8 + 0xc + 0x64, 0x2fd00 }, { 0x4dc + 8 + 0xc + 0x6c, 30 }, { 0x4dc + 8 + 0xc + 0x70, 3 },
		{ 0x4dc + 0x21c + 0x78, 0x5a000 }, { 0x4dc + 0x21c + 0x80, 0x10 }, { 0x4dc + 0x21c + 0x84, 480 },
		{ 0x4dc + 0x21c + 0x88, 272 }, { 0x4dc + 0x21c + 0xa0, 480 }, { 0x4dc + 0x21c + 0xa4, 272 },
		{ 0x4dc + 0x21c + 0x100, 1 }, { 0x4dc + 0x21c + 0x104, 0x20003 },
		/* h26x: header, pool 0 (enc_out), data */
		{ 0x804 + 8, 5 }, { 0x804 + 8 + 4, 0x201 }, { 0x804 + 8 + 0x1fc, 0x31000000 },
		{ 0x804 + 8 + 0x208, 0x22000101 }, { 0x804 + 8 + 0xc, 29 }, { 0x804 + 8 + 0xc + 0x44, 480 },
		{ 0x804 + 8 + 0xc + 0x48, 272 }, { 0x804 + 8 + 0xc + 0x4c, 10 }, { 0x804 + 8 + 0xc + 0x54, 0x90 },
		{ 0x804 + 8 + 0xc + 0x58, 0x1e001e }, { 0x804 + 8 + 0xc + 0x64, 0x35ad4 },
		{ 0x804 + 8 + 0xc + 0x68, 0x19500 }, { 0x804 + 8 + 0xc + 0x6c, 30 }, { 0x804 + 8 + 0xc + 0x70, 3 },
		{ 0x804 + 8 + 0xc + 0x78, 1 }, { 0x804 + 8 + 0xc + 0x7c, 0 },	/* pool 1: zero */
		{ 0x804 + 0x21c + 0x0, 0 }, { 0x804 + 0x21c + 0x4, 1 }, { 0x804 + 0x21c + 0x8, 10 },
		{ 0x804 + 0x21c + 0xc, 0x1e001e }, { 0x804 + 0x21c + 0x10, VPD_NULL }, { 0x804 + 0x21c + 0xec, 16 },
		{ 0x804 + 0x21c + 0xf0, 480 }, { 0x804 + 0x21c + 0xf4, 272 }, { 0x804 + 0x21c + 0x100, 480 },
		{ 0x804 + 0x21c + 0x104, 272 }, { 0x804 + 0x21c + 0x108, 0x20200120 }, { 0x804 + 0x21c + 0x10c, 0x13 },
		{ 0x804 + 0x21c + 0x110, 1 }, { 0x804 + 0x21c + 0x114, 480 }, { 0x804 + 0x21c + 0x118, 480 },
		{ 0x804 + 0x21c + 0x11c, 0x1fe00 }, { 0x804 + 0x21c + 0x120, 15 },
		{ 0x804 + 0x21c + 0x124, 0xfefe0000 }, { 0x804 + 0x21c + 0x134, 0xfefefe00 },
		{ 0x804 + 0x21c + 0x13c, 100 }, { 0x804 + 0x21c + 0x140, 41 }, { 0x804 + 0x21c + 0x148, 1 },
		{ 0x804 + 0x21c + 0x14c, VPD_NULL }, { 0x804 + 0x21c + 0x164, 1 }, { 0x804 + 0x21c + 0x168, 1000000 },
		{ 0x804 + 0x21c + 0x174, 0x1a0a2d1a }, { 0x804 + 0x21c + 0x178, 0xfefe0a2d },
		{ 0x804 + 0x21c + 0x17c, 4 }, { 0x804 + 0x21c + 0x19c, 0 }, { 0x804 + 0x21c + 0x1a0, VPD_NULL },
		/* dataout */
		{ 0xcfc + 8, 9 }, { 0xcfc + 8 + 0x1fc, 0x71000000 }, { 0xcfc + 8 + 0xc, 35 },
		{ 0xcfc + 8 + 0xc + 0x4c, 30 }, { 0xcfc + 0x21c, VPD_NULL }, { 0xcfc + 0x21c + 0xc, 10 },
		{ 0xcfc + 0x21c + 0x10, 0x10001 },
		/* the line: datain -> decoder -> vpe -> h26x -> dataout */
		{ 0xf30 + 12, 4 }, { 0xf30 + 16, 0x48 }, { 0xf30 + 20, 0x28c }, { 0xf30 + 40, 0x804 },
		{ 0xf30 + 44, 0xcfc },
	};
	unsigned int i;

	if (KAPI_LP64) {
		printf("(LP64: the vendor's layout checks are AArch32 ones; graph contents not compared)\n");
		return;
	}
	CHECK_EQ(fk.graph_len, 3936);
	CHECK_EQ(G32(0x28), 5);	/* entities */
	CHECK_EQ(G32(0x2c), 1);	/* lines */
	CHECK_EQ(G32(0x40), 0xf30);
	for (i = 0; i < sizeof(want) / sizeof(want[0]); i++)
		if (G32(want[i].off) != want[i].val) {
			printf("FAIL graph word %#x = %#x, want %#x\n", want[i].off, G32(want[i].off), want[i].val);
			test_failures++;
		}
	CHECK(!strcmp((char *)fk.graph + 0x4dc + 8 + 0xc + 4, "enc_scl_out_0x40000000"));
	CHECK(!strcmp((char *)fk.graph + 0x804 + 8 + 0xc + 4, "enc_out_0x31000000"));
}

static void check_params(void)
{
	HD_VIDEOENC_SYSCAPS caps;
	HD_VIDEOENC_OUT o;
	HD_H26XENC_RATE_CONTROL rc;
	HD_H26XENC_ROI roi;
	HD_DEVCOUNT dc;

	CHECK_EQ(hd_videoenc_get(enc, HD_VIDEOENC_PARAM_SYSCAPS, &caps), HD_OK);
	CHECK_EQ(caps.max_in_count, 128);
	CHECK_EQ(caps.out_caps[127], HD_VIDEOENC_CAPS_JPEG | HD_VIDEOENC_CAPS_H264 | HD_VIDEOENC_CAPS_H265);
	CHECK_EQ(hd_videoenc_get(enc, HD_VIDEOENC_PARAM_DEVCOUNT, &dc), HD_OK);
	CHECK_EQ(dc.max_dev_count, 1);
	CHECK_EQ(hd_videoenc_get(enc, HD_VIDEOENC_PARAM_OUT_ENC_PARAM, &o), HD_OK);
	CHECK_EQ(o.h26x.gop_num, 15);
	CHECK_EQ(o.jpeg.image_quality, 70);
	/* range checks */
	o.h26x.gop_num = 5000;
	CHECK_EQ(hd_videoenc_set(enc, HD_VIDEOENC_PARAM_OUT_ENC_PARAM, &o), HD_ERR_PARAM);
	memset(&rc, 0, sizeof(rc));
	rc.rc_mode = HD_RC_MODE_FIX_QP;
	rc.fixqp.fix_i_qp = 60;
	CHECK_EQ(hd_videoenc_set(enc, HD_VIDEOENC_PARAM_OUT_RATE_CONTROL, &rc), HD_ERR_PARAM);
	memset(&roi, 0, sizeof(roi));
	roi.st_roi[3].enable = 1;
	roi.st_roi[3].mode = HD_VIDEOENC_QPMODE_DELTA;
	roi.st_roi[3].qp = -40;
	CHECK_EQ(hd_videoenc_set(enc, HD_VIDEOENC_PARAM_OUT_ROI, &roi), HD_ERR_PARAM);
	/* refused as the vendor's */
	CHECK_EQ(hd_videoenc_set(enc, HD_VIDEOENC_PARAM_OUT_ENC_PARAM2, &o), HD_ERR_NG);
}

static void check_bound_io(void)
{
	HD_VIDEOENC_POLL_LIST pl;
	HD_VIDEOENC_RECV_LIST rl;
	HD_VIDEOENC_BS bs;
	HD_H26XENC_REQUEST_IFRAME rq = { TRUE };
	static unsigned char m[456];
	char ubuf[4096];
	uint32_t *k;

	if (KAPI_LP64)
		return;
	/* poll: nothing (errno 4), then ready */
	memset(&pl, 0, sizeof(pl));
	pl.path_id = enc;
	CHECK_EQ(hd_videoenc_poll_list(&pl, 1, 100), HD_ERR_TIMEDOUT);
	CHECK_EQ(W32(fk.poll_objs, 4), 1);	/* graph id */
	CHECK_EQ(W32(fk.poll_objs, 24), 1);	/* VPD_POLL_READ */
	fk.poll_ready = 1;
	CHECK_EQ(hd_videoenc_poll_list(&pl, 1, 100), HD_OK);
	CHECK_EQ(pl.revent.event, TRUE);
	CHECK_EQ(pl.revent.bs_size, 1234);
	CHECK_EQ(pl.revent.frame_type, HD_FRAME_TYPE_I);

	/* recv_list: an IDR picture with SPS / PPS (v2.132 entry: the kernel part at +224) */
	memset(m, 0, sizeof(m));
	k = (uint32_t *)(m + 224 + 20);
	k[3] = 100;			/* length */
	k[5] = 1;			/* H.264 */
	k[6] = 2;			/* I */
	k[16] = 0;
	k[17] = 12;
	k[18] = 0xffffffff;
	k[19] = 20;
	k[37] = 26;
	W32(m, 224 + 208) = 0;		/* retval */
	fk.dout = m;
	memset(&rl, 0, sizeof(rl));
	rl.path_id = enc;
	rl.user_bs.p_user_buf = ubuf;
	rl.user_bs.user_buf_size = sizeof(ubuf);
	CHECK_EQ(hd_videoenc_recv_list(&rl, 1), HD_OK);
	CHECK_EQ(rl.retval, 0);
	CHECK_EQ(rl.user_bs.pack_num, 3);
	CHECK_EQ(rl.user_bs.video_pack[0].pack_type.h264_type, H264_NALU_TYPE_SPS);
	CHECK_EQ(rl.user_bs.video_pack[0].user_buf_addr, (UINTPTR)ubuf);
	CHECK_EQ(rl.user_bs.video_pack[0].size, 12);
	CHECK_EQ(rl.user_bs.video_pack[2].pack_type.h264_type, H264_NALU_TYPE_IDR);
	CHECK_EQ(rl.user_bs.video_pack[2].size, 80);
	CHECK_EQ(rl.user_bs.frame_type, HD_FRAME_TYPE_I);
	CHECK_EQ(rl.user_bs.qp, 26);
	/* recv_list used: pull_out_buf refused on this line until the next start */
	CHECK_EQ(hd_videoenc_pull_out_buf(enc, &bs, 100), HD_ERR_NG);
	CHECK_EQ(hd_videoenc_start(enc), HD_OK);	/* again: a re-apply, mode reset */

	/* pull / release: by address, the kernel's description kept for the release */
	memset(fk.pull, 0, sizeof(fk.pull));
	k = (uint32_t *)(fk.pull + 48);
	k[6] = 0;			/* P */
	k[16] = k[17] = k[18] = 0xffffffff;
	k[19] = 0;
	k[37] = 30;
	W32(fk.pull, 208) = 0;
	W32(fk.pull, 212) = 0x30000000;
	W32(fk.pull, 216) = 500;
	W32(fk.pull, 224 + 4) = 0x77;	/* something of the kernel's, back at release */
	memset(&bs, 0, sizeof(bs));
	CHECK_EQ(hd_videoenc_pull_out_buf(enc, &bs, 0), HD_OK);
	CHECK_EQ(W32(fk.pull_in, 220), 500);	/* wait 0: 500 ms, as the vendor */
	CHECK_EQ(W32(fk.pull_in, 4), 1);	/* the line's graph */
	CHECK_EQ(bs.pack_num, 1);
	CHECK_EQ(bs.video_pack[0].phy_addr, 0x30000000);
	CHECK_EQ(bs.video_pack[0].size, 500);
	CHECK_EQ(bs.video_pack[0].pack_type.h264_type, 1);
	CHECK_EQ(bs.frame_type, HD_FRAME_TYPE_P);
	CHECK_EQ(bs.qp, 30);
	CHECK(bs.p_next != NULL);
	CHECK_EQ(hd_videoenc_release_out_buf(enc, &bs), HD_OK);
	CHECK_EQ(fk.nr_release, 1);
	CHECK_EQ(W32(fk.release, 4), 0x77);
	CHECK_EQ(bs.video_pack[0].phy_addr, 0);

	/* a key frame request reaches the running line at once */
	CHECK_EQ(hd_videoenc_set(enc, HD_VIDEOENC_PARAM_OUT_REQUEST_IFRAME, &rq), HD_OK);
	CHECK_EQ(fk.nr_keyframe, 1);
	CHECK_EQ(W32(fk.keyframe, 4), 1);	/* graph id */
}

static void check_user(void)
{
	HD_PATH_ID p;
	HD_VIDEO_FRAME f;
	HD_VIDEOENC_BS bs;

	if (KAPI_LP64)
		return;
	CHECK_EQ(hd_videoenc_open(HD_VIDEOENC_IN(0, 1), HD_VIDEOENC_OUT(0, 1), &p), HD_OK);
	set_enc(p, HD_CODEC_TYPE_H265, 320, 176);
	memset(&f, 0, sizeof(f));
	f.sign = MAKEFOURCC('V', 'F', 'R', 'M');
	f.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
	f.dim.w = 320;
	f.dim.h = 176;
	f.phy_addr[0] = 0x21000000;
	f.timestamp = 0x1122334455ull;
	memset(&bs, 0, sizeof(bs));
	bs.ddr_id = 0;
	bs.video_pack[0].phy_addr = 0x22000000;
	bs.video_pack[0].size = 0x10000;
	bs.blk = 0x22000000;
	CHECK_EQ(hd_videoenc_push_in_buf(p, &f, &bs, 1000), HD_OK);
	CHECK_EQ(fk.nr_trig_enc, 1);
	CHECK_EQ(W32(fk.trig_enc, 0), 0x31000001);	/* the H.26x fd of port 1 */
	CHECK_EQ(W32(fk.trig_enc, 8), 0x21000000);
	CHECK_EQ(W32(fk.trig_enc, 16), 320 * 176 * 3 / 2);
	CHECK_EQ(W32(fk.trig_enc, 68), 0x22000000);
	CHECK_EQ(W32(fk.trig_enc, 76), 0x10000);
	CHECK_EQ(W32(fk.trig_enc, 124), 0x10);
	CHECK_EQ(W32(fk.trig_enc, 128), 320);
	CHECK_EQ(W32(fk.trig_enc, 132), 176);
	CHECK_EQ(W32(fk.trig_enc, 156), 0x22334455);
	CHECK_EQ(W32(fk.trig_enc, 168), p);
	CHECK_EQ(W32(fk.trig_enc, 248), 2);		/* H.265 */
	CHECK_EQ(W32(fk.trig_enc, 252), 30);
	CHECK_EQ(W32(fk.trig_enc, 256), 0x10001);
	CHECK_EQ(W32(fk.trig_enc, 260), 0x20200120);
	CHECK_EQ(W32(fk.trig_enc, 264), 0x13);		/* buffers, feature, rate control */
	CHECK_EQ(W32(fk.trig_enc, 268), 2);
	CHECK_EQ(W32(fk.trig_enc, 284), 15);		/* gop */
	CHECK_EQ(W32(fk.trig_enc, 352), HD_RC_MODE_CBR);
	CHECK_EQ(W32(fk.trig_enc, 356), 1000000);
	CHECK_EQ(W32(fk.trig_enc, 260 + 464), 1);	/* param_ver */
	CHECK(W32(fk.trig_enc, 736) != 0);		/* the path's queue */
	CHECK_EQ(W32(fk.trig_enc, 740), 0x22000000);

	/* its result */
	memset(fk.recv_enc, 0, sizeof(fk.recv_enc));
	W32(fk.recv_enc, 12) = 1;
	W32(fk.recv_enc, 16) = 0x22000000;
	W32(fk.recv_enc, 28) = 300;
	W32(fk.recv_enc, 32) = 0x22000000;
	W32(fk.recv_enc, 48) = 2;			/* I */
	W32(fk.recv_enc, 52) = 30;			/* sps after the vps */
	W32(fk.recv_enc, 56) = 50;
	W32(fk.recv_enc, 60) = 0;
	W32(fk.recv_enc, 64) = 60;
	memset(&bs, 0, sizeof(bs));
	CHECK_EQ(hd_videoenc_pull_out_buf(p, &bs, 1000), HD_OK);
	CHECK_EQ(bs.pack_num, 4);
	CHECK_EQ(bs.video_pack[0].pack_type.h265_type, H265_NALU_TYPE_VPS);
	CHECK_EQ(bs.video_pack[3].pack_type.h265_type, H265_NALU_TYPE_IDR);
	CHECK_EQ(bs.video_pack[3].phy_addr, 0x22000000 + 60);
	CHECK_EQ(bs.video_pack[3].size, 240);
	CHECK_EQ(bs.blk, 0x22000000);
	/* the application's buffer stays the application's */
	CHECK_EQ(hd_videoenc_release_out_buf(p, &bs), HD_OK);
	CHECK_EQ(hd_videoenc_close(p), HD_OK);
}

int main(void)
{
	HD_COMMON_MEM_INIT_CONFIG mc;

	setup();
	CHECK_EQ(hd_videodec_start(dec), HD_OK);
	CHECK_EQ(hd_videoproc_start(proc), HD_OK);
	CHECK_EQ(fk.nr_set_graph, 0);
	CHECK_EQ(hd_videoenc_start(enc), HD_OK);
	CHECK_EQ(fk.nr_set_graph, 1);
	CHECK_EQ(fk.nr_apply, 1);
	check_graph();
	check_params();
	check_bound_io();
	check_user();
	/* the stop releases the graph */
	CHECK_EQ(hd_videoenc_stop(enc), HD_OK);
	CHECK_EQ(G32(0x28), 0);
	CHECK_EQ(hd_videodec_stop(dec), HD_OK);
	CHECK_EQ(hd_videoproc_stop(proc), HD_OK);
	CHECK_EQ(hd_videodec_unbind(HD_VIDEODEC_OUT(0, 0)), HD_OK);
	CHECK_EQ(hd_videoproc_unbind(HD_VIDEOPROC_OUT(0, 0)), HD_OK);
	CHECK_EQ(hd_videoenc_close(enc), HD_OK);
	CHECK_EQ(hd_videoenc_uninit(), HD_OK);

	/* the reference pool: one encoder buffer a block, not a vpd pool */
	memset(&mc, 0, sizeof(mc));
	mc.pool_info[0].type = HD_COMMON_MEM_COMMON_POOL;
	mc.pool_info[0].blk_size = 0x100000;
	mc.pool_info[0].blk_cnt = 1;
	mc.pool_info[0].start_addr = 0x11800000;
	mc.pool_info[1].type = HD_COMMON_MEM_ENC_REF_POOL;
	mc.pool_info[1].blk_size = 0x200000;
	mc.pool_info[1].blk_cnt = 2;
	mc.pool_info[1].start_addr = 0x11900000;
	CHECK_EQ(hd_common_mem_init(&mc), HD_OK);
	CHECK_EQ(fk.nr_ref, 2);
	CHECK_EQ(fk.ref_bufs[1][2], 0x11b00000);
	CHECK_EQ(fk.ref_bufs[1][3], 0x200000);
	CHECK_EQ(fk.ref_bufs[1][0], fk.ref_bufs[0][0] + 1);
	CHECK_EQ(fk.mem.pool_info[1].size, 0);	/* not in the vpd table */
	printf("enc_test: %s (%d failures)\n", test_failures ? "FAILED" : "ok", test_failures);
	return test_failures != 0;
}
