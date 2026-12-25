// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_kflow_videodec: codec detection, H.26x / JPEG
 * property parsing into the kdrv parameters (buffer sizes as the vendor
 * computes them), output properties from kdrv results, the hardware spec
 * as the vendor's ioctl returns it, and the layouts kdrv and user space
 * depend on.
 */
#include <stddef.h>
#include "host.h"
#include <nvt_abi.h>
#include "../kflow_videodec/vdodec_prop.c"

/* AArch32 numbers, then the vendor AArch64 build's (x86-64 lays it out the same) */
NVT_ABI_SIZE(KDRV_VDODEC_BUFFER_INFO, 0x10, 0x20);
NVT_ABI_SIZE(KDRV_VDODEC_H26X_PARAM, 0x70, 0xc0);
NVT_ABI_OFFSET(KDRV_VDODEC_H26X_PARAM, in_bs_buffer, 0x18, 0x18);
NVT_ABI_OFFSET(KDRV_VDODEC_H26X_PARAM, out_frame_buffer, 0x28, 0x38);
NVT_ABI_OFFSET(KDRV_VDODEC_H26X_PARAM, mbinfo_buffer, 0x48, 0x78);
NVT_ABI_OFFSET(KDRV_VDODEC_H26X_PARAM, sub_out_frame_buffer, 0x58, 0x98);
NVT_ABI_OFFSET(KDRV_VDODEC_H26X_PARAM, yuv_width_thrd, 0x68, 0xb8);
NVT_ABI_OFFSET(KDRV_VDODEC_H26X_PARAM, sub_yuv_ratio, 0x6c, 0xbc);
NVT_ABI_OFFSET(KDRV_VDODEC_H26X_PARAM, sub_out_pack, 0x6e, 0xbe);
NVT_ABI_OFFSET(KDRV_VDODEC_H26X_DATA, result, 0x70, 0xc0);
NVT_ABI_OFFSET(KDRV_VDODEC_H265_CABAC_BUF, chip_id, 0x10, 0x20);
_Static_assert(offsetof(KDRV_VDODEC_H26X_CB_DATA, frame_id) == 0x20, "frame_id");
_Static_assert(offsetof(KDRV_VDODEC_H26X_CB_DATA, status) == 0x32, "status");
/* the enc group's KDRV_VDOJPGD_PARAM (include/kdrv_videojpeg/kdrv_videodec_jpeg.h): ours in AArch64 */
NVT_ABI_OFFSET(KDRV_VDOJPGD_PARAM, job_id, 0x48, 0x54);
NVT_ABI_SIZE(KDRV_VDOJPGD_SHIFT, 0x10, 0x20);
NVT_ABI_OFFSET(KDRV_VDOJPGD_SHIFT, offset, 0xc, 0x18);
NVT_ABI_SIZE(KDRV_VDOJPGD_WORKBUF, 0xc, 0x10);
NVT_ABI_OFFSET(KDRV_VDOJPGD_WORKBUF, addr_pa, 0x8, 0x8);
/* user space */
_Static_assert(sizeof(KFLOW_VIDEODEC_HW_SPEC_INFO) == 0xa0, "hw spec");
NVT_ABI_SIZE(VDODEC_BUFFER_INFO, 16, 24);
NVT_ABI_OFFSET(VDODEC_BUFFER_INFO, size, 8, 16);
_Static_assert(sizeof(VDODEC_USER_INFO) == 8, "user info");
_Static_assert(sizeof(VDODEC_MOD_PARAM) == 0x1c, "mod param");

/* _IOC(dir, 'd', nr, size) as user space builds them */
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
	job.in_buf.buf[0].ddr_id = 0;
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
	job.out_buf.buf[1].size = 0x100000;
}

static int prop(int i, unsigned int id, unsigned int v)
{
	in_p[i].id = id;
	in_p[i].value = v;
	return i + 1;
}

static void test_codec(void)
{
	job_reset();
	CHECK_EQ(vdodec_job_codec(&job), -1);
	prop(0, ID_SRC_FMT, 0x92);
	CHECK_EQ(vdodec_job_codec(&job), VDODEC_CODEC_H264);
	prop(0, ID_SRC_FMT, 0x1293);	/* low byte only */
	CHECK_EQ(vdodec_job_codec(&job), VDODEC_CODEC_H265);
	prop(0, ID_SRC_FMT, 0x91);
	CHECK_EQ(vdodec_job_codec(&job), VDODEC_CODEC_JPEG);
	prop(0, ID_SRC_FMT, 0x90);
	CHECK_EQ(vdodec_job_codec(&job), -1);
	prop(0, ID_SRC_FMT, 0x94);
	CHECK_EQ(vdodec_job_codec(&job), -1);
	CHECK_EQ(vdodec_codec_engine(VDODEC_CODEC_H264), 0x3100);
	CHECK_EQ(vdodec_codec_engine(VDODEC_CODEC_H265), 0x3200);
	CHECK_EQ(vdodec_codec_engine(VDODEC_CODEC_JPEG), 0x3300);
	CHECK_EQ(vdodec_vpd_buf_type(4), 0x10);
	CHECK_EQ(vdodec_vpd_buf_type(7), 0x13);
	CHECK_EQ(vdodec_vpd_buf_type(10), 0x14);
	CHECK_EQ(vdodec_vpd_buf_type(3), 0);
	CHECK_EQ(vdodec_vpd_buf_type(11), 0);
}

static void test_h26x_parse(void)
{
	KDRV_VDODEC_H26X_PARAM p;
	unsigned int seen, flag = 0;
	int i;

	/* 1920x1088 (bg 1920 x 1088 is 64-aligned: 1920 = 30*64, 1088 = 17*64) */
	job_reset();
	i = prop(0, ID_SRC_FMT, 0x92);
	i = prop(i, EM_PROP_BS_LENGTH, 0x1234);
	i = prop(i, VDODEC_ID_YUV_WIDTH_THRD, 1280);
	i = prop(i, ID_DST_BG_DIM, 1920 << 16 | 1088);
	i = prop(i, VDODEC_ID_USER_FLAG, 9);
	memset(&p, 0xee, sizeof(p));
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), 0);
	CHECK_EQ(seen, 7);
	CHECK_EQ(flag, 9);
	CHECK_EQ(p.bs_size, 0x1234);
	CHECK_EQ(p.yuv_width_thrd, 1280);
	CHECK_EQ(p.hdal_max_ref_num, 3);
	CHECK_EQ(p.hdal_rec_bg_dim, 1920 << 16 | 1088);
	CHECK_EQ(p.sub_yuv_ratio, 0);
	CHECK_EQ(p.in_bs_buffer.addr_pa, 0x10000000);
	CHECK_EQ((unsigned int)p.in_bs_buffer.addr_va, 0xc8000000u);
	CHECK_EQ(p.in_bs_buffer.size, 0x40000);
	CHECK_EQ(p.out_frame_buffer.ddr_id, 1);
	CHECK_EQ(p.out_frame_buffer.addr_pa, 0x20000000);
	CHECK_EQ(p.out_frame_buffer.size, 1920 * 1088 * 3 / 2);
	CHECK_EQ(p.mbinfo_buffer.ddr_id, 1);
	CHECK_EQ(p.mbinfo_buffer.addr_pa, 0x20000000 + 1920 * 1088 * 3 / 2);
	CHECK_EQ(p.mbinfo_buffer.size, 1920 * 1088 * 5 / 16);
	CHECK_EQ(p.sub_out_frame_buffer.addr_pa, 0);

	/* the frame must fit in out buf 0 (also with sizes past 32 bits) */
	job.out_buf.buf[0].size = 1920 * 1088 * 3 / 2 - 1;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), VDODEC_ERR_OUT_SIZE);
	job.out_buf.buf[0].size++;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), 0);
	/*
	 * A frame-only buffer: no room for MB info, none said to h26xdec
	 * (H.264 writes it only with disable_mv_wo=0, and only into this).
	 */
	CHECK_EQ(p.mbinfo_buffer.size, 0);
	/* H.265 always writes its MB info: a frame-only buffer is refused */
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H265, &flag, &seen), VDODEC_ERR_OUT_SIZE);
	job.out_buf.buf[0].size += 1920 * 1088 / 16 - 1;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H265, &flag, &seen), VDODEC_ERR_OUT_SIZE);
	job.out_buf.buf[0].size++;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H265, &flag, &seen), 0);
	CHECK_EQ(p.mbinfo_buffer.size, 1920 * 1088 / 16);
	/* H.264 in it: the room there, less than the background's w*h*5/16 */
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), 0);
	CHECK_EQ(p.mbinfo_buffer.size, 1920 * 1088 / 16);
	/* the NBD80N32RA-KL-V3 App: 4096x2176 frames with w*h/16 after them */
	in_p[3].value = 4096 << 16 | 2176;
	job.out_buf.buf[0].size = 13926400;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), 0);
	CHECK_EQ(p.mbinfo_buffer.addr_pa, 0x20000000 + 4096 * 2176 * 3 / 2);
	CHECK_EQ(p.mbinfo_buffer.size, 4096 * 2176 / 16);
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H265, &flag, &seen), 0);
	CHECK_EQ(p.mbinfo_buffer.size, 4096 * 2176 / 16);
	in_p[3].value = 1920 << 16 | 1088;
	in_p[3].value = 0xffc0ffc0u;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), VDODEC_ERR_OUT_SIZE);
	job.out_buf.buf[0].size = 0xffffffffu;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), VDODEC_ERR_OUT_SIZE);
	in_p[3].value = 1920 << 16 | 1088;
	job.out_buf.buf[0].size = 0x400000;

	/* H.265: mbinfo is w*h/16 */
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H265, &flag, &seen), 0);
	CHECK_EQ(p.mbinfo_buffer.size, 1920 * 1088 / 16);

	/* sub copy and ref num */
	i = prop(i, VDODEC_ID_SUB_YUV_RATIO, 2);
	i = prop(i, VDODEC_ID_MAX_REF_NUM, 5);
	i = prop(i, VDODEC_ID_SUB_PACK, 0x100);
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), 0);
	CHECK_EQ(p.sub_yuv_ratio, 2);
	CHECK_EQ(p.hdal_max_ref_num, 5);
	CHECK_EQ(p.sub_out_frame_buffer.addr_pa, 0x30000000);
	CHECK_EQ(p.sub_out_frame_buffer.size, 0x100000);
	CHECK_EQ(p.sub_out_pack, 1);
	in_p[i - 1].value = 0x200;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), 0);
	CHECK_EQ(p.sub_out_pack, 0);

	/* unsupported ratio, misalignment, missing property, wrong codec */
	in_p[i - 3].value = 5;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), VDODEC_ERR_SUB_RATIO);
	in_p[i - 3].value = 64;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), 0);
	in_p[3].value = 1920 << 16 | 1080;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), VDODEC_ERR_ALIGN);
	in_p[3].value = 1920 << 16 | 1088;
	in_p[2].id = 0x502;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), VDODEC_ERR_MISSING);
	CHECK_EQ(seen, 5);
	in_p[2].id = VDODEC_ID_YUV_WIDTH_THRD;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_JPEG, &flag, &seen), VDODEC_ERR_CODEC);

	/* a bitstream longer than its buffer: AHB continues it in in buf 1 */
	in_p[1].value = 0x50000;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), VDODEC_ERR_SPLIT_BS);
	job.in_buf.buf[1].addr_pa = 0x3000000;
	job.in_buf.buf[1].addr_va = 0xc3000000;
	job.in_buf.buf[1].size = 0x50000 - job.in_buf.buf[0].size;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), 0);
	CHECK_EQ(p.in_bs_buffer2.addr_pa, 0x3000000);
	CHECK_EQ(p.in_bs_buffer2.size, 0x50000 - job.in_buf.buf[0].size);
	job.in_buf.buf[1].size--;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), VDODEC_ERR_SPLIT_BS);
	job.in_buf.buf[1].addr_pa = 0;
	job.in_buf.buf[1].size = 0;

	/* max_p_num 0: read to the first id 0, as the vendor does */
	in_p[1].value = 0x100;
	job.in_prop.max_p_num = 0;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), 0);
	job.in_prop.p = NULL;
	CHECK_EQ(vdodec_h26x_parse(&p, &job, VDODEC_CODEC_H264, &flag, &seen), VDODEC_ERR_NO_PROP);
}

static void test_jpeg_parse(void)
{
	KDRV_VDOJPGD_PARAM p;
	unsigned int flag = 0;
	int i;

	job_reset();
	i = prop(0, EM_PROP_BS_LENGTH, 4321);	/* the first property's value is the size */
	i = prop(i, ID_SRC_FMT, 0x91);
	memset(&p, 0, sizeof(p));
	CHECK_EQ(vdodec_jpeg_parse(&p, &job, &flag), VDODEC_ERR_SIZE);
	i = prop(i, ID_DST_BG_DIM, 640 << 16 | 480);
	CHECK_EQ(vdodec_jpeg_parse(&p, &job, &flag), 0);
	CHECK_EQ(p.bs_size[0], 4321);
	CHECK_EQ(p.job_id, 77);
	CHECK_EQ(p.bs_addr[0], 0x10000000);
	CHECK_EQ(p.bs_addr_va, 0xc8000000u);
	CHECK_EQ(p.dst_ddr_id, 1);
	CHECK_EQ(p.y_addr, 0x20000000);
	CHECK_EQ(p.y_addr_va, 0xd0000000u);
	CHECK_EQ(p.raw_size, 0x400000);
	/* misaligned: only warned by the vendor, the job goes on */
	in_p[2].value = 650 << 16 | 470;
	CHECK_EQ(vdodec_jpeg_parse(&p, &job, &flag), 0);
	/* longer than in buf 0 with an in buf 1: two segments (AHB) */
	in_p[0].value = job.in_buf.buf[0].size + 100;
	CHECK_EQ(vdodec_jpeg_parse(&p, &job, &flag), VDODEC_ERR_SPLIT_BS);	/* no in buf 1 */
	job.in_buf.buf[1].addr_pa = 0x3000000;
	job.in_buf.buf[1].size = 99;
	CHECK_EQ(vdodec_jpeg_parse(&p, &job, &flag), VDODEC_ERR_SPLIT_BS);	/* too short */
	job.in_buf.buf[1].size = 100;
	CHECK_EQ(vdodec_jpeg_parse(&p, &job, &flag), 0);
	CHECK_EQ(p.bs_size[0], job.in_buf.buf[0].size);
	CHECK_EQ(p.bs_size[1], 100);
	CHECK_EQ(p.bs_addr[1], 0x3000000);
	job.in_buf.buf[1].addr_pa = 0;
	/* no BS_LENGTH: the first property's value (NBD) */
	in_p[0].id = ID_SRC_FMT;
	in_p[0].value = 0x91;
	CHECK_EQ(vdodec_jpeg_parse(&p, &job, &flag), 0);
	CHECK_EQ(p.bs_size[0], 0x91);
	in_p[0].value = 0;					/* an empty bitstream */
	CHECK_EQ(vdodec_jpeg_parse(&p, &job, &flag), VDODEC_ERR_SPLIT_BS);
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

static void test_out_props(void)
{
	KDRV_VDODEC_H26X_CB_DATA r;
	KDRV_VDOJPGD_RESULT j;
	unsigned int v;
	int f, n;

	job_reset();
	memset(&r, 0, sizeof(r));
	r.out_dim.w = 1920;
	r.out_dim.h = 1080;
	r.out_bg_dim.w = 1920;
	r.out_bg_dim.h = 1088;
	r.dst_fmt = 4 | 4 << 8;
	r.frame_id = 77;
	r.poc = 6;
	r.yuv_range = 1;
	r.frame_interlace = 0;
	out_p[0].pch = 3;
	n = vdodec_h26x_out_props(&job.out_prop, &r);
	CHECK_EQ(n, 10);
	CHECK_EQ(out_p[10].id, 0);
	CHECK_EQ(out_p[0].pch, 3);	/* pch is kept */
	CHECK_EQ(out_p[0].id, ID_DST_FMT);
	CHECK_EQ(out_p[0].value, 0x1010);
	CHECK_EQ(out_val(ID_DST_XY, &f), 0);
	CHECK(f);
	CHECK_EQ(out_val(ID_DST_BG_DIM, &f), 1920 << 16 | 1088);
	CHECK_EQ(out_val(ID_DST_DIM, &f), 1920 << 16 | 1080);
	CHECK_EQ(out_val(EM_PROP_SUB_YUV, &f), 0);
	CHECK(f);
	out_val(EM_PROP_SUB_YUV_RATIO, &f);
	CHECK(!f);
	CHECK_EQ(out_val(ID_SRC_FMT, &f), 0x90);
	CHECK_EQ(out_val(ID_SRC_TYPE, &f), 0);
	CHECK(f);
	CHECK_EQ(out_val(EM_PROP_POC_INFO, &f), 6);
	CHECK_EQ(out_val(ID_YUV_RANGE, &f), 1);

	/* with the sub copy */
	r.sub_yuv_ratio = 2;
	r.sub_bg_dim.w = 960;
	r.sub_bg_dim.h = 544;
	n = vdodec_h26x_out_props(&job.out_prop, &r);
	CHECK_EQ(n, 12);
	CHECK_EQ(out_p[4].id, VDODEC_ID_SUB_BG_DIM);
	CHECK_EQ(out_p[4].value, 960 << 16 | 544);
	CHECK_EQ(out_val(EM_PROP_SUB_YUV_RATIO, &f), 0x10002);
	CHECK_EQ(out_val(EM_PROP_SUB_YUV, &f), 1);

	CHECK_EQ(vdodec_sub_ratio_fraction(3, &v), 0);
	CHECK_EQ(v, 0x10003);
	CHECK_EQ(vdodec_sub_ratio_fraction(4, &v), 0);
	CHECK_EQ(v, 0x10004);
	CHECK_EQ(vdodec_sub_ratio_fraction(32, &v), 0);
	CHECK_EQ(v, 0xa0010);
	CHECK_EQ(vdodec_sub_ratio_fraction(64, &v), 0);
	CHECK_EQ(v, 0xc0010);
	CHECK_EQ(vdodec_sub_ratio_fraction(8, &v), -1);
	CHECK_EQ(vdodec_sub_ratio_fraction(16, &v), -1);

	r.sub_yuv_ratio = 8;
	CHECK_EQ(vdodec_h26x_out_props(&job.out_prop, &r), VDODEC_ERR_SUB_RATIO);
	r.sub_yuv_ratio = 2;
	r.sub_bg_dim.h = 0;
	CHECK_EQ(vdodec_h26x_out_props(&job.out_prop, &r), VDODEC_ERR_SIZE);
	r.sub_yuv_ratio = 0;
	job.out_prop.max_p_num = 5;	/* too short a list */
	CHECK(vdodec_h26x_out_props(&job.out_prop, &r) < 0);

	job_reset();
	memset(&j, 0, sizeof(j));
	j.width = 640;
	j.height = 480;
	j.bg_width = 640;
	j.bg_height = 480;
	j.dst_fmt = 4;
	CHECK_EQ(vdodec_jpeg_out_props(&job.out_prop, &j), 7);
	CHECK_EQ(out_val(ID_DST_FMT, &f), 0x10);
	CHECK_EQ(out_val(ID_DST_DIM, &f), 640 << 16 | 480);
	CHECK_EQ(out_val(ID_DST_BG_DIM, &f), 640 << 16 | 480);
	CHECK_EQ(out_val(ID_YUV_RANGE, &f), 2);
	CHECK_EQ(out_p[7].id, 0);
}

static void test_spec(void)
{
	KFLOW_VIDEODEC_HW_SPEC_INFO s;
	const unsigned int *w = (const unsigned int *)&s;
	/* the 40 words the vendor ioctl copies out */
	static const unsigned int want[40] = {
		64, 64, 5120, 4096, 64, 64, 32, 2, 128, 16, 128, 0, 0x10, 0x11, 0x10,
		64, 64, 5120, 4096, 64, 64, 32, 2, 128, 16, 128, 0, 0x11, 0x13, 0x10,
		128,
		16, 16, 0xfff0, 0xfff0, 64, 16, 4, 4, 0x10,
	};
	int i;

	vdodec_fill_hw_spec(&s);
	for (i = 0; i < 40; i++)
		CHECK_EQ(w[i], want[i]);
}

static void test_ioctl(void)
{
	CHECK_EQ(KFLOW_VIDEODEC_IOC_GET_HW_SPEC_INFO, IOC(3, 102, sizeof(KFLOW_VIDEODEC_HW_SPEC_INFO)));
	CHECK_EQ(VDODEC_IOCTL_INIT_MODULE_PARAM, IOC(1, 128, sizeof(VDODEC_MOD_PARAM)));
	CHECK_EQ(VDODEC_IOCTL_UNINIT_MODULE_PARAM, IOC(1, 129, sizeof(VDODEC_MOD_PARAM)));
	CHECK_EQ(VDODEC_IOCTL_SET_H265D_CABAC_BUF, IOC(1, 130, sizeof(VDODEC_BUFFER_INFO)));
	CHECK_EQ(VDODEC_IOCTL_RELEASE_H265D_CABAC_BUF, IOC(1, 131, sizeof(VDODEC_BUFFER_INFO)));
	CHECK_EQ(VDODEC_IOCTL_GET_USER_INFO, IOC(1, 132, sizeof(VDODEC_USER_INFO)));
	CHECK_EQ(VDODEC_IOCTL_SET_H265D_CABAC_BUF, NVT_ABI(0x40106482, 0x40186482));
	CHECK_EQ(VDODEC_IOCTL_SET_JPEG_WK_BUF, NVT_ABI(0x40106485, 0x40186485));
	CHECK_EQ(VDODEC_IOCTL_RELEASE_JPEG_WK_BUF, NVT_ABI(0x40106486, 0x40186486));

	CHECK_EQ(vdodec_user_info_check(EM_FD(TYPE_DECODER, 0, 0, 31)), 0);
	CHECK_EQ(vdodec_user_info_check(EM_FD(TYPE_DECODER, 0, 1, 0x80)), 0);
	CHECK(vdodec_user_info_check(EM_FD(TYPE_DECODER, 0, 2, 0)) < 0);
	CHECK(vdodec_user_info_check(EM_FD(TYPE_DECODER, 0, 0, 0x81)) < 0);
	CHECK(vdodec_user_info_check(EM_FD(TYPE_DECODER, 5, 0, 0)) < 0);
}

int main(void)
{
	test_codec();
	test_h26x_parse();
	test_jpeg_parse();
	test_out_props();
	test_spec();
	test_ioctl();
	TEST_DONE();
}
