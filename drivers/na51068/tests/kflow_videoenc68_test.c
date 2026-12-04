// SPDX-License-Identifier: GPL-2.0
/*
 * Host test of what NA51068's open_kflow_videoenc builds differently from
 * NA51103's (whose logic it compiles, -DVENC_JPEG_MB): JPEG takes YUV420
 * MB only, as NA51068's kflow_videoenc.ko -- its engine reads the source
 * in MB scan -- with in_fmt KDRV_JPEGYUV_FORMAT_420MB, the chroma after
 * the buffer's width x height, the buffer's width as line offset.
 * OSG window alpha is the engine's 0..255 as given (VENC_OSG_ALPHA_8BIT),
 * not NA51103's 0..7 steps: the AHB80N16T-LM-V2's HDAL sets fg alpha 255.
 */
#define VENC_JPEG_MB 1
#define VENC_OSG_ALPHA_8BIT 1
#include "host.h"
#include "../../na51103/kflow_videoenc/venc_map.c"

int main(void)
{
	struct venc_jpeg_in in;
	struct video_entity_job_t job;
	KDRV_VDOJPGE_PARAM kp;
	const char *why = NULL;
	int clamped = -1;

	CHECK_EQ(venc_osg_alpha(255, &clamped), 255);
	CHECK_EQ(clamped, 0);
	CHECK_EQ(venc_osg_alpha(0, &clamped), 0);
	CHECK_EQ(venc_osg_alpha(7, &clamped), 7);
	CHECK_EQ(venc_osg_alpha(128, &clamped), 128);
	CHECK_EQ(clamped, 0);
	CHECK_EQ(venc_osg_alpha(300, &clamped), 255);
	CHECK_EQ(clamped, 1);

	memset(&in, 0, sizeof(in));
	memset(&job, 0, sizeof(job));
	in.src_dim = 704 << 16 | 576;
	in.src_bg_dim = 704 << 16 | 576;
	job.in_buf.buf[0].addr_pa = 0x1000000;
	job.out_buf.buf[0].addr_pa = 0x2000000;
	job.out_buf.buf[0].size = 0x40000;
	in.src_fmt = 0x12;
	CHECK_EQ(venc_jpeg_param(&in, &job, &kp, &why), 0);
	CHECK_EQ(kp.in_fmt, KDRV_JPEGYUV_FORMAT_420MB);
	CHECK_EQ(kp.y_addr, 0x1000000);
	CHECK_EQ(kp.c_addr, 0x1000000 + 704 * 576);
	CHECK_EQ(kp.y_line_offset, 704);
	CHECK_EQ(kp.src_cmps_en, 0);
	in.src_fmt = 0x10;
	CHECK(venc_jpeg_param(&in, &job, &kp, &why) < 0);
	in.src_fmt = 0x11;
	CHECK(venc_jpeg_param(&in, &job, &kp, &why) < 0);
	TEST_DONE();
}
