// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests of what open_h26xenc does differently from NA51103's
 * open_kdrv_venc, whose channel logic it compiles (../h26xenc/venc68_chip.h):
 * the link list (h26xEnc_wrapLLCmd's parts, the 87-word report dump), the
 * register image's extent, the interrupt enables and the sequence / picture
 * bits NA51068's vendor driver leaves out.  The shared logic itself is
 * covered by NA51103's kdrv_venc_test.
 */
#define VENC_CHIP_HDR "../h26xenc/venc68_chip.h"
#include "host.h"
#include "../../na51103/kdrv_venc/venc_bs.c"
#include "../../na51103/kdrv_venc/venc_hdr.c"
#include "../../na51103/kdrv_venc/venc_codec.c"

static u8 ctl[VENC_CTL_SIZE];

static void base_cfg(struct venc_cfg *c, u32 codec)
{
	memset(c, 0, sizeof(*c));
	c->codec = codec;
	c->width = 320;
	c->height = 240;
	c->gop = 25;
	c->profile_idc = 100;
	c->cabac = 1;
	c->init_i_qp = c->init_p_qp = 30;
	c->min_i_qp = c->min_p_qp = 10;
	c->max_i_qp = c->max_p_qp = 45;
	c->frame_rate = 30000;
}

/* set_ll_cmd(op, job, offset, count) as the vendor's */
static u32 cmd(u32 op, u32 job, u32 off, u32 cnt)
{
	return op << 28 | job << 20 | (off / 4) << 8 | cnt;
}

static void test_ll(void)
{
	static u32 img[VENC_IMG_WORDS], ll[VENC_LL_WORDS];
	/* h26xEnc_wrapLLCmd: the command words' indexes and what they say */
	static const struct { u32 at, off, cnt; } part[] = {
		{ 1, 0x020, 146 }, { 148, 0x400, 81 }, { 230, 0x550, 32 },
		{ 263, 0x600, 252 }, { 516, 0x9F0, 57 }, { 574, 0x1000, 138 },
	};
	u32 i, n;

	CHECK_EQ(VENC_IMG_WORDS * 4, 0x1208);	/* h26x_getHwRegSize */
	for (i = 0; i < VENC_IMG_WORDS; i++)
		img[i] = 0x1000 + i;
	n = venc_ll_build(ll, img, 3, 0xabc0, 0x5550);
	CHECK_EQ(n, 717);			/* the vendor's list: a2[0..716] */
	CHECK(n * 4 + VENC_CTL_LL <= VENC_CTL_IMG);
	CHECK_EQ(ll[0], cmd(0, 3, 0, 0));
	for (i = 0; i < 6; i++) {
		CHECK_EQ(ll[part[i].at], cmd(1, 3, part[i].off, part[i].cnt));
		CHECK_EQ(ll[part[i].at + 1], img[(part[i].off - 0x20) / 4]);
		CHECK_EQ(ll[part[i].at + part[i].cnt], img[(part[i].off - 0x20) / 4 + part[i].cnt - 1]);
	}
	CHECK_EQ(ll[713], cmd(2, 3, 0xD14, 87));	/* the report */
	CHECK_EQ(ll[714], 0xabc0);
	CHECK_EQ(ll[715], cmd(15, 3, 0, 0));
	CHECK_EQ(ll[716], 0x5550);
	/* the last image word a list writes: 0x1224, the image's last */
	CHECK_EQ(part[5].off + 4 * (part[5].cnt - 1), VENC_IMG_END - 4);
	CHECK_EQ(VENC_REPORT_WORDS, 87);
}

static void test_image(void)
{
	struct venc_cfg cfg;
	struct venc_ctx c;
	struct venc_io io;
	struct venc_picinfo pi;
	u32 *img = (u32 *)(ctl + VENC_CTL_IMG);
	u32 codec, i, t;

	CHECK_EQ(INT_EN_OPEN, 0x13101301);	/* vendor h26x_open */
	CHECK_EQ(VENC_REG_OFS, 0x3000);
	for (codec = VENC_CODEC_H264; ; codec = VENC_CODEC_H265) {
		base_cfg(&cfg, codec);
		CHECK_EQ(venc_ctx_init(&c, &cfg), 0);
		c.work_pa = 0x10000000;
		memset(&io, 0, sizeof(io));
		io.src_y = 0x20000000;
		io.src_c = 0x20000000 + 320 * 240;
		io.src_y_lofs = io.src_c_lofs = 320;
		io.bs = 0x30000000;
		io.bs_size = 0x40000;
		io.ctl_pa = 0x40000000;
		io.ctl_va = ctl;
		for (i = 0; i < 3; i++) {
			t = venc_next_type(&c);
			CHECK_EQ(venc_prepare(&c, &io, t, 28, &pi), 0);
			/* h264/h265Enc_wrapSeqCfg: no frame time-out interrupt */
			CHECK_EQ(*venc_img_reg(img, VENC_INT_EN), 0x10101301);
			/* ... and the picture's time-out left 0 */
			CHECK_EQ(*venc_img_reg(img, VENC_FRAME_TO) & 0xffffff, 0);
			/* no "first pictures" bit (PIC_CFG 9) */
			CHECK_EQ(*venc_img_reg(img, VENC_PIC) & (1u << 9), 0);
			if (codec == VENC_CODEC_H264)	/* FUNC_CFG0 bit 26 stays 0 */
				CHECK_EQ(*venc_img_reg(img, VENC_FUNC0) & (1u << 26), 0);
			CHECK_EQ(*venc_img_reg(img, VENC_FUNC0) & 1, codec == VENC_CODEC_H264);
			venc_done(&c, t, 1);
		}
		if (codec == VENC_CODEC_H265)
			break;
	}
	/* H.264's wide search range up to 2175 (width < 0x880) */
	base_cfg(&cfg, VENC_CODEC_H264);
	cfg.width = 2176;
	cfg.height = 1088;
	CHECK_EQ(venc_ctx_init(&c, &cfg), 0);
	venc_prepare(&c, &io, venc_next_type(&c), 28, &pi);
	CHECK_EQ((*venc_img_reg(img, VENC_FUNC1) >> 22) & 3, 0);
	cfg.width = 2160;
	CHECK_EQ(venc_ctx_init(&c, &cfg), 0);
	venc_prepare(&c, &io, venc_next_type(&c), 28, &pi);
	CHECK_EQ((*venc_img_reg(img, VENC_FUNC1) >> 22) & 3, 1);
}

/* NA51068's TMNR: h26xEnc_wrapTmnrCfg / InitCfg / FirstFrame / DitherCfg */
static void test_tmnr(void)
{
	static struct venc_tmnr t;
	struct venc_cfg cfg;
	struct venc_ctx c;
	struct venc_io io;
	struct venc_picinfo pi;
	u32 *img = (u32 *)(ctl + VENC_CTL_IMG);
	u32 sz;

	/* h26xEnc_queryTmnrPaBufSize for 320x240 H.264: luma 384 x 240,
	 * chroma half, motion 640, statistics 128 */
	sz = venc_tmnr_size(VENC_CODEC_H264, 320, 240, 0, 0);
	CHECK_EQ(sz, 92160 + 46080 + 640 + 128);
	/* H.265: 5 x 4 CTBs of 4096, motion 20 x 32, statistics 1 x 1 x 64 x 8 */
	CHECK_EQ(venc_tmnr_size(VENC_CODEC_H265, 320, 240, 0, 0),
		 20 * 4096 + 10 * 4096 + 640 + 512);
	memset(&t, 0, sizeof(t));
	venc_tmnr_defaults(&t);
	t.given = t.enable = 1;
	venc_tmnr_place(&t, VENC_CODEC_H264, 320, 240, 0, 0x50000000);
	CHECK_EQ(t.c, 0x50000000 + 92160 * 3 / 4);	/* ref_cmpr: compressed luma */
	CHECK_EQ(t.mot, t.c + 92160 * 3 / 8);
	CHECK_EQ(t.ext, t.mot + 640);

	base_cfg(&cfg, VENC_CODEC_H264);
	CHECK_EQ(venc_ctx_init(&c, &cfg), 0);
	c.tmnr = &t;
	c.work_pa = 0x10000000;
	memset(&io, 0, sizeof(io));
	io.src_y = 0x20000000;
	io.src_c = 0x20000000 + 320 * 240;
	io.src_y_lofs = io.src_c_lofs = 320;
	io.bs = 0x30000000;
	io.bs_size = 0x40000;
	io.ctl_pa = 0x40000000;
	io.ctl_va = ctl;
	CHECK_EQ(venc_prepare(&c, &io, venc_next_type(&c), 28, &pi), 0);
	CHECK_EQ(*venc_img_reg(img, 0x1000),
		 1 | 2 | 1 << 3 | 1 << 4 | 1 << 6 | 2 << 8 | 1 << 12 | 80u << 24);
	CHECK_EQ(*venc_img_reg(img, 0x1004), 0x08080808);
	CHECK_EQ(*venc_img_reg(img, 0x1008), 1 | 2 | 1 << 7 | 7 << 16);	/* first frame */
	CHECK_EQ(*venc_img_reg(img, 0x100C), 8 | 16 << 8 | 16 << 16 | 16u << 24);
	CHECK_EQ(*venc_img_reg(img, 0x1010), 146 | 20 << 16);
	CHECK_EQ(*venc_img_reg(img, 0x1048), 104 | 18 << 16);
	CHECK_EQ(*venc_img_reg(img, 0x1050), 33 | 10 << 16);
	CHECK_EQ(*venc_img_reg(img, 0x108C), 21 | 7 << 16);
	CHECK_EQ(*venc_img_reg(img, 0x10C0), 37 | 19 << 8 | 11 << 16 | 7u << 24);
	CHECK_EQ(*venc_img_reg(img, 0x10CC), 4 << 4 | 32 << 8);
	CHECK_EQ(*venc_img_reg(img, 0x10D0), 0x50000000);
	CHECK_EQ(*venc_img_reg(img, 0x10DC), t.c);
	CHECK_EQ(*venc_img_reg(img, 0x10E4), t.mot);
	CHECK_EQ(*venc_img_reg(img, 0x10E8), t.ext);
	CHECK_EQ(*venc_img_reg(img, 0x10EC), 16 | 16 << 8 | 4 << 16 | 4u << 24);
	CHECK_EQ(*venc_img_reg(img, 0x10F0), 1 << 14 | 1 << 17);
	CHECK_EQ(*venc_img_reg(img, 0x10FC), 4681 | 2996u << 16);
	CHECK_EQ(*venc_img_reg(img, 0x1100), 1864);
	CHECK_EQ(*venc_img_reg(img, 0x1178), 234);
	CHECK_EQ(*venc_img_reg(img, 0x117C), 292 | 227 << 16);
	CHECK_EQ(*venc_img_reg(img, 0x1198), 51 | 37 << 16);
	CHECK_EQ(*venc_img_reg(img, 0x119C), 28 | 35 << 16);
	CHECK_EQ(*venc_img_reg(img, 0x1218), 358);
	CHECK_EQ(*venc_img_reg(img, 0x121C), 2 << 5 | 1 << 8 | 1 << 11);
	/* a seed a picture: dithering and the reference compression's */
	{
		u32 s0 = *venc_img_reg(img, 0x1220);

		CHECK(s0 != 0);
		CHECK_EQ(*venc_img_reg(img, 0x1224), s0);
		CHECK_EQ(*venc_img_reg(img, 0x10F4), (s0 & 0x7fff) << 16);
		CHECK_EQ(*venc_img_reg(img, 0x10F8), s0 & 0xf);
	}
	/* the second picture is not a first frame */
	venc_done(&c, VENC_IDR_SLICE, 1);
	t.cnt++;
	CHECK_EQ(venc_prepare(&c, &io, venc_next_type(&c), 28, &pi), 0);
	CHECK_EQ(*venc_img_reg(img, 0x1008) & (1 << 7), 0);
	CHECK_EQ(*venc_img_reg(img, 0x10F0) & (1 << 14), 0);
	CHECK(*venc_img_reg(img, 0x1220) != 0x9E3779B9u);	/* a new seed */
	/* without reference compression the tables stay out */
	t.ref_cmpr = 0;
	CHECK_EQ(venc_prepare(&c, &io, venc_next_type(&c), 28, &pi), 0);
	CHECK_EQ(*venc_img_reg(img, 0x10FC), 0);
}

/*
 * NA51068's h26xenc.ko sizes (h264/h265Enc_queryPaMemSize(w, h), as
 * h26xenc_start_job takes a reference from the pool and
 * h26xenc_get_mem_size answers), worked out by hand from the binary.
 */
static void test_mem(void)
{
	static const struct { u32 w, h, ref264, ref265; } v[] = {
		{  960, 1080, 1636480, 1634304 },
		{  704,  576,  636032,  634592 },
		{ 1920, 1080, 3272832, 3268480 },
		{ 1280,  720, 1444448, 1538048 },
		{ 2560, 1440, 5774528, 5895488 },
		{  720,  576,  693632,  692192 },
		{  352,  288,  173504,  192448 },
		{  320,  240,  120608,  128384 },
	};
	struct venc_layout l;

	/*
	 * The AHB80N16T-LM-V2 Sofia's pool (libhdal): 16 x 1662976 (960x1080
	 * main frame buffers), 16 x 1269760 (their TMNR, sized with
	 * reference compression, the default), 647168 (704x576 subs, both)
	 */
	CHECK(venc_tmnr_size(VENC_CODEC_H265, 960, 1080, 1, 0) <= 1269760);
	CHECK(venc_tmnr_size(VENC_CODEC_H265, 960, 1080, 0, 0) > 1269760);
	CHECK(venc_tmnr_size(VENC_CODEC_H265, 704, 576, 1, 0) <= 647168);
	unsigned int i, codec;

	for (i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
		CHECK_EQ(venc_ref_size(VENC_CODEC_H264, v[i].w, v[i].h), v[i].ref264);
		CHECK_EQ(venc_ref_size(VENC_CODEC_H265, v[i].w, v[i].h), v[i].ref265);
		CHECK_EQ(venc_vendor_mem_size(v[i].w, v[i].h, 1),
			 v[i].ref264 > v[i].ref265 ? v[i].ref264 : v[i].ref265);
		for (codec = 0; codec < 2; codec++) {
			venc_layout(&l, codec, v[i].w, v[i].h, 1);
			CHECK(l.fb_size <= venc_ref_size(codec, v[i].w, v[i].h));
		}
	}
	/* the AHB80N16T-LM-V2's Sofia: main / sub stream pool buffers */
	for (codec = 0; codec < 2; codec++) {
		CHECK(venc_ref_size(codec, 960, 1080) <= 1662976);
		CHECK(venc_ref_size(codec, 704, 576) <= 647168);
	}
	CHECK_EQ(venc_mem_size(704, 576, 0, 0, 0), 636032);
}

int main(void)
{
	test_mem();
	test_ll();
	test_image();
	test_tmnr();
	TEST_DONE();
}
