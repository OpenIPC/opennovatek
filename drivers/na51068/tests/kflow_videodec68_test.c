// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_kflow_videodec's NA51068 layer
 * (kflow_videodec/vdodec_prop68.c): the SDK layouts the App and kdrv_jpg
 * use, H.26x property parsing (16-aligned sizes, per-codec picture area,
 * NA51068's sub ratios), the output properties (the ratio itself, no
 * fraction, the sub size only when there is one), the JPEG block with
 * kernel virtual addresses and its results, and the hardware spec the
 * 0xc0906466 ioctl returns.
 */
#include <stddef.h>
#include "host.h"
#include "../kflow_videodec/vdodec_prop68.c"

_Static_assert(sizeof(KFLOW_VIDEODEC_HW_SPEC_INFO) == 0x90, "hw spec");
_Static_assert(offsetof(KFLOW_VIDEODEC_HW_SPEC_INFO, h265) == 0x34, "h265 spec");
_Static_assert(offsetof(KFLOW_VIDEODEC_HW_SPEC_INFO, h26x) == 0x68, "h26x spec");
_Static_assert(offsetof(KFLOW_VIDEODEC_HW_SPEC_INFO, jpeg) == 0x6c, "jpeg spec");
_Static_assert(sizeof(VDODEC_BUFFER_INFO) == 16, "buffer info");
_Static_assert(sizeof(KDRV_VDODEC_PARAM) == 0x30, "jpeg param");
_Static_assert(offsetof(KDRV_VDODEC_PARAM, jpeg_hdr_addr) == 0x14, "jpeg hdr");
_Static_assert(offsetof(KDRV_VDODEC_PARAM, errorcode) == 0x24, "jpeg error");
_Static_assert(offsetof(KDRV_VDODEC_PARAM, job_id) == 0x2c, "jpeg job id");

#define IOC(dir, nr, size) (((unsigned int)(dir) << 30) | ((unsigned int)(size) << 16) | ('d' << 8) | (nr))

static struct video_property_t in_p[32], out_p[32];
static struct video_entity_job_t job;

static void job_reset(void)
{
	memset(&job, 0, sizeof(job));
	memset(in_p, 0, sizeof(in_p));
	memset(out_p, 0, sizeof(out_p));
	job.id = 77;
	job.fd = (int)EM_FD(TYPE_DECODER, 0, 0, 5);
	job.in_prop.max_p_num = 32;
	job.in_prop.p = in_p;
	job.out_prop.max_p_num = 32;
	job.out_prop.p = out_p;
	job.in_buf.count = 1;
	job.in_buf.buf[0].addr_pa = 0x10000000;
	job.in_buf.buf[0].addr_va = 0xc8000000;
	job.in_buf.buf[0].size = 0x40000;
	job.out_buf.count = 2;
	job.out_buf.buf[0].ddr_id = 1;
	job.out_buf.buf[0].addr_pa = 0x20000000;
	job.out_buf.buf[0].addr_va = 0xd0000000;
	job.out_buf.buf[0].size = 0x400000;
	job.out_buf.buf[1].ddr_id = 1;
	job.out_buf.buf[1].addr_pa = 0x30000000;
	job.out_buf.buf[1].addr_va = 0xd8000000;
	job.out_buf.buf[1].size = 0x100000;
}

static int prop(int i, unsigned int id, unsigned int v)
{
	in_p[i].id = id;
	in_p[i].value = v;
	return i + 1;
}

static unsigned int out_val(unsigned int id, int *found)
{
	int i;

	*found = 0;
	for (i = 0; i < 32 && out_p[i].id; i++)
		if (out_p[i].id == id) {
			*found = 1;
			return out_p[i].value;
		}
	return 0;
}

static void test_ioctls(void)
{
	CHECK_EQ(KFLOW_VIDEODEC_IOC_GET_HW_SPEC_INFO, IOC(3, 102, 0x90));
	CHECK_EQ(VDODEC_IOCTL_SET_H265D_CABAC_BUF, IOC(1, 130, 16));
	CHECK_EQ(VDODEC_IOCTL_RELEASE_H265D_CABAC_BUF, IOC(1, 131, 16));
	CHECK_EQ(VDODEC_CHIP_MINORS, 64);
	CHECK_EQ(VDODEC_CHIP_JOB_ARRAY, 1024);
	CHECK_EQ(vdodec_vpd_buf_type(4), 0x10);
	CHECK_EQ(vdodec_vpd_buf_type(5), 0);
	CHECK_EQ(vdodec_vpd_buf_type(6), 0);
	CHECK_EQ(vdodec_vpd_buf_type(7), 0x13);
	CHECK_EQ(vdodec_vpd_buf_type(8), 0x14);
	CHECK_EQ(vdodec_vpd_buf_type(10), 0);	/* NA51103: 0x14 */
}

static void test_h26x_parse(void)
{
	KDRV_VDODEC_H26X_PARAM p;
	unsigned int seen, flag = 0;
	int i, r;

	/* H.264 1920x1080: 16-aligned is enough, the area is 1920 x 1088 */
	job_reset();
	i = prop(0, ID_SRC_FMT, 0x92);
	i = prop(i, EM_PROP_BS_LENGTH, 0x1234);
	i = prop(i, VDODEC_ID_YUV_WIDTH_THRD, 1);
	i = prop(i, ID_DST_BG_DIM, 1920 << 16 | 1088);
	i = prop(i, EM_PROP_SUB_YUV, 2);
	memset(&p, 0xee, sizeof(p));
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), 0);
	CHECK_EQ(seen, 7);
	CHECK_EQ(p.bs_size, 0x1234);
	CHECK_EQ(p.hdal_max_ref_num, 3);
	CHECK_EQ(p.sub_yuv_ratio, 2);
	CHECK_EQ(p.out_frame_buffer.addr_pa, 0x20000000);
	CHECK_EQ(p.out_frame_buffer.size, 0x400000);	/* the buffer's */
	CHECK_EQ(p.mbinfo_buffer.addr_pa, 0x20000000 + 1920 * 1088 * 3 / 2);
	CHECK_EQ(p.mbinfo_buffer.size, 1920 * 1088 * 5 / 16);
	CHECK_EQ(p.sub_out_frame_buffer.addr_pa, 0x30000000);
	CHECK_EQ(p.sub_out_frame_buffer.size, 0x100000);
	CHECK_EQ(p.in_bs_buffer2.addr_pa, 0);

	/* 720x576 (720 = 45 * 16): accepted here, refused by NA51103's 64 */
	job_reset();
	i = prop(0, EM_PROP_BS_LENGTH, 100);
	i = prop(i, VDODEC_ID_YUV_WIDTH_THRD, 1);
	i = prop(i, ID_DST_BG_DIM, 720 << 16 | 576);
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), 0);
	CHECK_EQ(p.mbinfo_buffer.addr_pa, 0x20000000 + 720 * 576 * 3 / 2);
	CHECK_EQ(p.sub_out_frame_buffer.addr_pa, 0);
	/* H.265: the area is 64-aligned (768 x 576), mbinfo a sixteenth */
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H265, &flag, &seen), 0);
	CHECK_EQ(p.mbinfo_buffer.addr_pa, 0x20000000 + 768 * 576 * 3 / 2);
	CHECK_EQ(p.mbinfo_buffer.size, 768 * 576 / 16);

	/* the frame and its MB info must fit in out buf 0, below 4 GiB */
	job.out_buf.buf[0].size = 768 * 576 * 3 / 2 + 768 * 576 / 16 - 1;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H265, &flag, &seen), VDODEC_ERR_OUT_SIZE);
	job.out_buf.buf[0].size = 768 * 576 * 3 / 2 + 768 * 576 / 16;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H265, &flag, &seen), 0);
	/*
	 * H.264: the frame alone (the SDK sizes no MB info for it); the
	 * NBD80N32RA-KL's Sofia hands 720x576 H.264 jobs that H.265 buffer
	 */
	job.out_buf.buf[0].size = 691200;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), 0);
	CHECK_EQ(p.out_frame_buffer.size, 691200);
	CHECK_EQ(p.mbinfo_buffer.addr_pa, 0x20000000 + 720 * 576 * 3 / 2);
	/* the room after the frame, not the vendor's 720 * 576 * 5 / 16 */
	CHECK_EQ(p.mbinfo_buffer.size, 691200 - 720 * 576 * 3 / 2);
	job.out_buf.buf[0].size = 0x400000;	/* room for all of it: the vendor's */
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), 0);
	CHECK_EQ(p.mbinfo_buffer.size, 720 * 576 * 5 / 16);
	job.out_buf.buf[0].size = 720 * 576 * 3 / 2;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), 0);
	CHECK_EQ(p.mbinfo_buffer.size, 0);	/* no room: none */
	job.out_buf.buf[0].size = 720 * 576 * 3 / 2 - 1;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), VDODEC_ERR_OUT_SIZE);
	job.out_buf.buf[0].size = 0x400000;
	job.out_buf.buf[0].addr_pa = 0xfffc0000;	/* 256 KiB below 4 GiB */
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H265, &flag, &seen), VDODEC_ERR_OUT_SIZE);
	job.out_buf.buf[0].addr_pa = 0x20000000;
	job.out_buf.buf[0].size = 0x400000;
	/* ALIGN64(65520)^2 is 4 GiB: no 32-bit wrap to an empty frame */
	in_p[2].value = 65520u << 16 | 65520;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H265, &flag, &seen), VDODEC_ERR_OUT_SIZE);
	job.out_buf.buf[0].addr_pa = 0;
	job.out_buf.buf[0].size = 0xffffffff;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H265, &flag, &seen), VDODEC_ERR_OUT_SIZE);
	job.out_buf.buf[0].addr_pa = 0x20000000;
	job.out_buf.buf[0].size = 0x400000;
	/* a zero size */
	in_p[2].value = 0 << 16 | 576;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), VDODEC_ERR_SIZE);
	/* not 16-aligned */
	in_p[2].value = 1000 << 16 | 576;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), VDODEC_ERR_ALIGN);
	in_p[2].value = 720 << 16 | 576;
	/* the ratios: 0, 2, 4, 8, 16 */
	for (r = 0; r <= 64; r++) {
		int ok = r == 0 || r == 2 || r == 4 || r == 8 || r == 16;

		prop(3, EM_PROP_SUB_YUV, r);
		CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen),
			 ok ? 0 : VDODEC_ERR_SUB_RATIO);
	}
	/* a missing required property */
	in_p[3].id = 0;
	in_p[1].id = 0x999;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), VDODEC_ERR_MISSING);
	CHECK_EQ(seen, 5);
}

static void test_h26x_out(void)
{
	KDRV_VDODEC_H26X_CB_DATA r;
	int n, f;

	job_reset();
	memset(&r, 0, sizeof(r));
	r.out_dim.w = 1920;
	r.out_dim.h = 1080;
	r.out_bg_dim.w = 1920;
	r.out_bg_dim.h = 1088;
	r.dst_fmt = 7 | 4 << 8;		/* H.265 16x2, sub YUV420 */
	r.sub_bg_dim.w = 960;
	r.sub_bg_dim.h = 272;
	r.sub_yuv_ratio = 8;
	r.poc = 12;
	n = vdodec_h26x_out_props(&job.out_prop, &r);
	CHECK_EQ(n, 11);
	CHECK_EQ(out_p[0].id, ID_DST_FMT);
	CHECK_EQ(out_p[0].value, 0x10101013);
	CHECK_EQ(out_val(ID_DST_DIM, &f), 1920 << 16 | 1080);
	CHECK_EQ(out_val(ID_DST_BG_DIM, &f), 1920 << 16 | 1088);
	CHECK_EQ(out_val(VDODEC_ID_SUB_BG_DIM, &f), 960 << 16 | 272);
	CHECK(f);
	CHECK_EQ(out_val(EM_PROP_SUB_YUV, &f), 8);	/* the ratio, not 1 */
	out_val(EM_PROP_SUB_YUV_RATIO, &f);
	CHECK(!f);					/* no fraction on NA51068 */
	CHECK_EQ(out_val(EM_PROP_POC_INFO, &f), 12);
	CHECK_EQ(out_val(ID_SRC_FMT, &f), 0x90);
	CHECK_EQ(out_p[n].id, ID_NULL);

	/* no sub copy: no 0x513, 0x500 = 0 */
	job_reset();
	r.sub_bg_dim.w = r.sub_bg_dim.h = 0;
	r.sub_yuv_ratio = 0;
	r.dst_fmt = 4;
	n = vdodec_h26x_out_props(&job.out_prop, &r);
	CHECK_EQ(n, 10);
	CHECK_EQ(out_p[0].value, 0x10);
	out_val(VDODEC_ID_SUB_BG_DIM, &f);
	CHECK(!f);
	CHECK_EQ(out_val(EM_PROP_SUB_YUV, &f), 0);
	CHECK(f);
	CHECK_EQ(vdodec_sub_ratio_fraction(2, (unsigned int *)&n), -1);
}

static void test_jpeg(void)
{
	KDRV_VDODEC_PARAM p;
	int i, f;

	job_reset();
	i = prop(0, ID_SRC_FMT, 0x91);
	i = prop(i, ID_DST_BG_DIM, 640 << 16 | 480);
	memset(&p, 0xee, sizeof(p));
	CHECK_EQ(vdodec_jpeg_parse(&p, &job, NULL), 0);
	CHECK_EQ(p.bs_size, 0x91);			/* the first property, as the vendor */
	CHECK_EQ(p.jpeg_hdr_addr, 0xc8000000u);		/* kernel virtual */
	CHECK_EQ(p.y_addr, 0xd0000000u);
	CHECK_EQ(p.c_addr, 0);
	CHECK_EQ(p.raw_size, 0x400000);
	CHECK_EQ(p.job_id, 77);
	CHECK_EQ(p.fd, (unsigned int)job.fd);
	CHECK_EQ(p.errorcode, 0);
	i = prop(i, EM_PROP_BS_LENGTH, 5000);
	CHECK_EQ(vdodec_jpeg_parse(&p, &job, NULL), 0);
	CHECK_EQ(p.bs_size, 5000);			/* the bitstream size when given */
	/* not 16-aligned: accepted (the vendor warns); no size: refused */
	in_p[1].value = 650 << 16 | 490;
	CHECK_EQ(vdodec_jpeg_parse(&p, &job, NULL), 0);
	in_p[1].value = 0;
	CHECK_EQ(vdodec_jpeg_parse(&p, &job, NULL), VDODEC_ERR_SIZE);
	/* the bitstream must be in in buf 0: the CPU parses it there */
	in_p[1].value = 640 << 16 | 480;
	in_p[2].value = 0x40001;
	CHECK_EQ(vdodec_jpeg_parse(&p, &job, NULL), VDODEC_ERR_SPLIT_BS);
	in_p[2].value = 0x40000;
	CHECK_EQ(vdodec_jpeg_parse(&p, &job, NULL), 0);
	in_p[2].value = 0;
	CHECK_EQ(vdodec_jpeg_parse(&p, &job, NULL), VDODEC_ERR_SPLIT_BS);

	/* the result: the same block filled in by kdrv_jpg */
	memset(&p, 0, sizeof(p));
	p.uiWidth = 650;
	p.uiHeight = 490;
	p.yuv_fmt = 8;
	CHECK_EQ(vdodec_jpeg_out_props(&job.out_prop, &p), 7);
	CHECK_EQ(out_val(ID_DST_FMT, &f), 0x14);
	CHECK_EQ(out_val(ID_DST_DIM, &f), 650 << 16 | 490);
	CHECK_EQ(out_val(ID_DST_BG_DIM, &f), 656 << 16 | 496);
	CHECK_EQ(out_val(ID_YUV_RANGE, &f), 2);
}

static void test_spec(void)
{
	KFLOW_VIDEODEC_HW_SPEC_INFO s;
	const unsigned int *w = (const unsigned int *)&s;
	static const unsigned int want[0x90 / 4] = {
		/* H.264 */
		64, 64, 4096, 4096, 16, 16, 16, 16, 16, 16, 16, 0x10, 0x10,
		/* H.265 */
		64, 64, 4096, 4096, 64, 64, 16, 16, 32, 16, 16, 0x13, 0x10,
		/* bitstream */
		4,
		/* JPEG */
		64, 64, 4096, 4096, 16, 16, 4, 4, 0x14,
	};
	unsigned int i;

	vdodec_fill_hw_spec(&s);
	for (i = 0; i < 0x90 / 4; i++) {
		if (w[i] != want[i])
			fprintf(stderr, "spec word %u (0x%x): %u, want %u\n", i, 4 * i, w[i], want[i]);
		CHECK_EQ(w[i], want[i]);
	}
}

int main(void)
{
	test_ioctls();
	test_h26x_parse();
	test_h26x_out();
	test_jpeg();
	test_spec();
	TEST_DONE();
}
