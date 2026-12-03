// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_em: property lists and names, the fd slot search,
 * user (trigger) job building and results, the capture property mapping
 * and the pre/postprocess order.
 */
#include "host.h"
#include "../em/em_prop.c"

static struct video_property_t pbuf[64];

static struct video_properties_t props(int max)
{
	struct video_properties_t p = { (unsigned int)max, pbuf };

	memset(pbuf, 0, sizeof(pbuf));
	return p;
}

static void test_fd(void)
{
	CHECK_EQ(EM_FD(0x10, 0, 3, 2), 0x10003002);
	CHECK_EQ(EM_FD(0x20, 1, 0xff, 0xfff), 0x201fffff);
	CHECK_EQ(EM_FD_TYPE(0x201fffffu), 0x20);
	CHECK_EQ(EM_FD_CHIP(0x201fffffu), 1);
	CHECK_EQ(EM_FD_ENGINE(0x201fffffu), 0xff);
	CHECK_EQ(EM_FD_MINOR(0x201fffffu), 0xfff);
}

static void test_slots(void)
{
	char used[1024];
	int i;

	memset(used, 0, sizeof(used));
	/* 1 chip, 2 engines, 8 minors: automatic fds use minors 7..3, engine 0 first */
	CHECK_EQ(em_fd_slot(used, 1, 2, 8, 0, -1, -1), 7);
	used[7] = 1;
	CHECK_EQ(em_fd_slot(used, 1, 2, 8, 0, -1, -1), 6);
	for (i = 3; i < 8; i++)
		used[i] = 1;
	CHECK_EQ(em_fd_slot(used, 1, 2, 8, 0, -1, -1), 15);	/* engine 1, minor 7 */
	CHECK_EQ(em_fd_slot(used, 1, 2, 8, 0, 0, -1), -1);	/* engine 0 auto range full */
	CHECK_EQ(em_fd_slot(used, 1, 2, 8, 0, 1, -1), 15);
	CHECK_EQ(em_fd_slot(used, 1, 2, 8, 0, 0, 2), 2);	/* fixed minor below the auto range */
	CHECK_EQ(em_fd_slot(used, 1, 2, 8, 0, 0, 3), -1);	/* taken */
	CHECK_EQ(em_fd_slot(used, 1, 2, 8, 0, -1, 2), -2);
	CHECK_EQ(em_fd_slot(used, 1, 2, 8, 0, 2, 0), -1);	/* engine out of range */
	CHECK_EQ(em_fd_slot(used, 1, 2, 8, 0, 0, 8), -1);
	CHECK_EQ(em_fd_slot(used, 1, 2, 8, 1, 0, 0), -1);	/* chip out of range */
	CHECK_EQ(em_fd_slot(used, 0, 2, 8, 0, 1, 0), 8);	/* chips 0 counts as 1 */
	/* fewer than 5 minors: all of them are automatic */
	memset(used, 0, sizeof(used));
	CHECK_EQ(em_fd_slot(used, 2, 1, 2, 1, -1, -1), 3);
	/* capture geometry: 16 engines x 4 minors, fd of channel 5 path 2 */
	CHECK_EQ(em_fd_slot(used, 1, 16, 4, 0, 5, 2), 22);
}

static void test_props(void)
{
	struct video_properties_t p = props(4), q;
	struct video_property_t qbuf[2];

	CHECK_EQ(em_props_count(&p), 0);
	CHECK_EQ(em_props_add(&p, 0, 1, 0x102, 0x07800438), 1);
	CHECK_EQ(em_props_add(&p, 1, 2, 0x102, 0x02d00240), 2);
	CHECK_EQ(em_props_add(&p, 2, 0, 0x103, EM_PROPERTY_NULL_VALUE), 2);	/* skipped */
	CHECK_EQ(em_props_add(&p, 2, 0, 0x100, 0x10), 3);
	CHECK_EQ(em_props_count(&p), 3);
	CHECK_EQ(em_props_value(&p, 0x102, 0), 0x07800438);	/* pch 0: any */
	CHECK_EQ(em_props_value(&p, 0x102, 2), 0x02d00240);
	CHECK_EQ(em_props_value(&p, 0x103, 0), EM_PROPERTY_NULL_VALUE);
	CHECK(em_props_find(&p, 0x100, -1) == &pbuf[2]);
	CHECK_EQ(em_props_add(&p, 4, 0, 1, 1), -1);
	/* a full list has no terminator: count stops at max_p_num */
	CHECK_EQ(em_props_add(&p, 3, 0, 1, 1), 4);
	CHECK_EQ(em_props_count(&p), 4);
	q.max_p_num = 2;
	q.p = qbuf;
	CHECK_EQ(em_props_copy(&q, &p), -1);
	p.max_p_num = 8;
	em_props_end(&p, 2);
	CHECK_EQ(em_props_copy(&q, &p), 2);
	CHECK_EQ(qbuf[1].value, 0x02d00240);
	/* word 0 is pch | id << 8, as the entities read it */
	{
		unsigned int w0;

		memcpy(&w0, &pbuf[0], 4);
		CHECK_EQ(w0, 0x10201);
	}
}

/* every property name usr_proc sends (usr_proc/usr_build.c) */
static const char *const usr_names[] = {
	"au_block_size", "au_buf_length", "au_buf_offset", "au_channel_bmp", "au_channel_bmp2",
	"au_enc_type", "au_frame_samples", "au_resample_ratio", "au_sample_bits", "au_sample_rate",
	"au_tracks", "bitrate", "bitstream_size", "buf_size", "cap_extend_h", "cap_extend_v",
	"cap_feature", "dec_out_mode", "didn_mode", "disp1_dim", "disp1_xy", "dst_bg_dim",
	"dst_dim", "dst_dim2", "dst_fmt", "dst_xy", "dst_xy2", "feature", "flip_rotate",
	"fps_ratio", "frame_rate_base", "frame_rate_incr", "h26x_param_addr", "hole_dim",
	"hole_xy", "image_quality", "jpeg_vbr_mode", "max_qp_value", "max_ref_num",
	"min_qp_value", "osg_param_1", "poc_info", "pps_buf_addr_pa", "pps_buf_size", "qp_value",
	"ref_frame_addr_pa", "ref_frame_addr_size", "ref_frame_addr_va", "side_info_ofs",
	"side_info_size", "slice_type", "sps_buf_addr_pa", "sps_buf_size", "src_bg_dim",
	"src_dim", "src_dim2", "src_fmt", "src_frame_rate", "src_type", "src_xy", "src_xy2",
	"sub_ratio_thld", "sub_yuv", "vpe_feature", "vps_buf_addr_pa", "vps_buf_size",
	"yuv_width_threshold",
};

static void test_names(void)
{
	char name[EM_QUERY_NAME_LEN];
	int i, j;

	for (i = 0; i < ARRAY_LEN(usr_names); i++)
		if (!em_prop_id(usr_names[i])) {
			fprintf(stderr, "usr_proc name %s unknown\n", usr_names[i]);
			test_failures++;
		}
	/* ids of the vendor table, including the Xiongmai additions */
	CHECK_EQ(em_prop_id("src_fmt"), 0x001);
	CHECK_EQ(em_prop_id("src_frame_rate"), 0x008);
	CHECK_EQ(em_prop_id("src_frm_rate"), 0x008);
	CHECK_EQ(em_prop_id("dup_dst_bg_dim"), 0x108);
	CHECK_EQ(em_prop_id("cap_feature"), 0x200);
	CHECK_EQ(em_prop_id("md_region_va_low"), 0x30c);
	CHECK_EQ(em_prop_id("buf_size"), 0x405);
	CHECK_EQ(em_prop_id("buf_sz"), 0x405);
	CHECK_EQ(em_prop_id("ts_user_flag"), 0x40c);
	CHECK_EQ(em_prop_id("side_info_ofs"), 0x514);
	CHECK_EQ(em_prop_id("dec_out_mode"), 0x516);
	CHECK_EQ(em_prop_id("sub_yuv_frac"), 0x517);
	CHECK_EQ(em_prop_id("bitstream_size"), 0x700);
	CHECK_EQ(em_prop_id("stream_sz"), 0x700);
	CHECK_EQ(em_prop_id("h26x_param_addr"), 0x810);
	CHECK_EQ(em_prop_id("slice_offset0"), 0x820);
	CHECK_EQ(em_prop_id("aq"), 0x905);
	CHECK_EQ(em_prop_id("jpeg_vbr_mode"), 0x908);
	CHECK_EQ(em_prop_id("frame_rate_incr"), 0x90c);
	CHECK_EQ(em_prop_id("au_buf_length"), 0xc06);
	CHECK_EQ(em_prop_id("au_dec_type"), 0xc0f);
	CHECK_EQ(em_prop_id("fdt_global_1"), 0xe00);
	CHECK_EQ(em_prop_id("no_such_property"), 0);
	CHECK_EQ(em_prop_id(""), 0);
	/* short names come back from ids, every id has one name */
	CHECK_EQ(em_prop_name(0x200, name), 1);
	CHECK(!strcmp(name, "cap_feat"));
	CHECK_EQ(em_prop_name(0x700, name), 1);
	CHECK(!strcmp(name, "stream_sz"));
	CHECK_EQ(em_prop_name(0x123, name), -1);
	for (i = 0; i < ARRAY_LEN(names); i++) {
		CHECK_EQ(em_prop_id(names[i].name), names[i].id);
		for (j = i + 1; j < ARRAY_LEN(names); j++)
			CHECK(names[i].id != names[j].id);
	}
	for (i = 0; i < ARRAY_LEN(aliases); i++)
		CHECK(prop_name(aliases[i].id) != NULL);
	CHECK(!strcmp(em_type_name(TYPE_AU_GRAB), "au_grab"));
}

static struct video_user_work_t work;
static struct video_entity_job_t job;
static struct video_property_t in_p[MAX_PROCESS_PROPERTIES + 32], out_p[MAX_PROCESS_PROPERTIES],
	buf_p[MAX_PROCESS_PROPERTIES];

static void param(int i, const char *name, unsigned int pch, unsigned int value)
{
	strcpy(work.in_param[i].name, name);
	work.in_param[i].pch = pch;
	work.in_param[i].value = value;
}

static void job_reset(void)
{
	memset(&work, 0, sizeof(work));
	memset(&job, 0, sizeof(job));
	memset(in_p, 0x55, sizeof(in_p));
	memset(out_p, 0, sizeof(out_p));
	memset(buf_p, 0x55, sizeof(buf_p));
	job.in_prop.max_p_num = MAX_PROCESS_PROPERTIES;
	job.in_prop.p = in_p;
	job.out_prop.max_p_num = MAX_PROCESS_PROPERTIES;
	job.out_prop.p = out_p;
	job.out_buf.buf[0].buf_prop.p = buf_p;
}

static void test_user_build(void)
{
	int unknown, extra;

	job_reset();
	work.type = TYPE_VPE;
	work.fd = EM_FD(TYPE_VPE, 0, 0, 3);
	work.in_ddr_id = 1;
	work.in_addr_pa = 0x10000000;
	work.in_addr_va = 0xc0000000;
	work.out_addr_pa = 0x20000000;
	work.out_size = 0x1000;
	work.out_addr_pa2 = 0x30000000;
	param(0, "src_fmt", 0, 0x20);
	param(1, "src_bg_dim", 0, (1920 << 16) | 1080);
	param(2, "dst_fmt", 0, 0x10);
	param(3, "dst_bg_dim", 0, (720 << 16) | 576);
	param(4, "bogus_name", 0, 7);
	param(5, "dup_dst_bg_dim", 3, (360 << 16) | 288);
	param(6, "h26x_param_addr", 0, 0);
	CHECK_EQ(em_user_build_job(&work, &job, &extra, &unknown), 6);
	CHECK_EQ(unknown, 1);
	CHECK_EQ(work.in_param[1].id, 0x004);
	CHECK_EQ(work.in_param[4].id, 0);
	CHECK_EQ(in_p[0].id, 0x001);
	CHECK_EQ(in_p[3].id, 0x103);
	CHECK_EQ(in_p[4].id, 0x108);		/* the unknown one is left out */
	CHECK_EQ(in_p[4].pch, 3);
	CHECK_EQ(in_p[5].value, (unsigned int)(unsigned long)&extra);
	CHECK_EQ(in_p[6].id, 0);
	CHECK_EQ(em_props_count(&job.in_prop), 6);
	/* buffers */
	CHECK_EQ(job.in_buf.count, 1);
	CHECK_EQ(job.in_buf.buf[0].mtype, TYPE_FIX_MEM);
	CHECK_EQ(job.in_buf.buf[0].btype, 0x20);
	CHECK_EQ(job.in_buf.buf[0].ddr_id, 1);
	CHECK_EQ(job.in_buf.buf[0].addr_pa, 0x10000000);
	CHECK_EQ(job.in_buf.buf[0].addr_va, 0xc0000000);
	CHECK_EQ(job.in_buf.buf[0].width, 1920);
	CHECK_EQ(job.in_buf.buf[0].height, 1080);
	CHECK_EQ(job.in_buf.buf[0].size, 2 * 1920 * 1080);	/* no in_size: 2 bytes a pixel */
	CHECK_EQ(job.out_buf.buf[0].btype, 0x10);
	CHECK_EQ(job.out_buf.buf[0].size, 0x1000);
	CHECK_EQ(job.out_buf.buf[0].width, 720);
	CHECK_EQ(job.out_buf.buf[0].buf_prop.max_p_num, MAX_PROCESS_PROPERTIES);
	CHECK_EQ(buf_p[0].id, 0);
	CHECK_EQ(job.out_buf.buf[1].addr_pa, 0x30000000);
	CHECK_EQ(job.out_buf.buf[1].width, 360);
	CHECK_EQ(job.out_buf.buf[1].size, 2 * 360 * 288);

	/* nothing usable: -1 */
	job_reset();
	param(0, "nope", 0, 1);
	CHECK_EQ(em_user_build_job(&work, &job, NULL, &unknown), -1);
	/* without extra data h26x_param_addr keeps the user's value */
	job_reset();
	param(0, "h26x_param_addr", 0, 0x1234);
	CHECK_EQ(em_user_build_job(&work, &job, NULL, NULL), 1);
	CHECK_EQ(in_p[0].value, 0x1234);
	/* more than fit: cut at max_p_num */
	job_reset();
	job.in_prop.max_p_num = 2;
	param(0, "src_fmt", 0, 1);
	param(1, "dst_fmt", 0, 2);
	param(2, "dst_dim", 0, 3);
	CHECK_EQ(em_user_build_job(&work, &job, NULL, NULL), 2);
}

static void out_add(int i, int id, int pch, unsigned int v)
{
	out_p[i].id = (unsigned int)id;
	out_p[i].pch = (unsigned int)pch;
	out_p[i].value = v;
}

static void test_user_fill_out(void)
{
	int i;

	/* encoder: names for the known results, id only for others */
	job_reset();
	work.type = TYPE_H26X_ENC;
	out_add(0, 0x700, 0, 12345);
	out_add(1, 0x809, 0, 2);
	out_add(2, 0x701, 0, 77);
	out_add(3, 0x853, 0, 30);
	CHECK_EQ(em_user_fill_out(&work, &job), 4);
	CHECK(!strcmp(work.out_param[0].name, "bitstream_size"));
	CHECK_EQ(work.out_param[0].id, 0x700);
	CHECK_EQ(work.out_param[0].value, 12345);
	CHECK(!strcmp(work.out_param[1].name, "slice_type"));
	CHECK_EQ(work.out_param[2].name[0], 0);
	CHECK_EQ(work.out_param[2].id, 0x701);
	CHECK(!strcmp(work.out_param[3].name, "qp_value"));
	CHECK(!strcmp(work.out_param[4].name, "null"));
	CHECK_EQ(work.out_param[4].id, 0);
	CHECK_EQ(work.out_param[4].value, EM_PROPERTY_NULL_VALUE);

	/* decoder: only its results */
	job_reset();
	work.type = TYPE_DECODER;
	out_add(0, 0x100, 0, 0x10);
	out_add(1, 0x401, 0, 9);
	out_add(2, 0x517, 0, 0x10002);
	CHECK_EQ(em_user_fill_out(&work, &job), 2);
	CHECK(!strcmp(work.out_param[1].name, "sub_yuv_frac"));

	/* audio grab: per channel */
	job_reset();
	work.type = TYPE_AU_GRAB;
	out_add(0, 0xc05, 3, 0x100);
	out_add(1, 0xc06, 3, 0x200);
	CHECK_EQ(em_user_fill_out(&work, &job), 2);
	CHECK_EQ(work.out_param[1].pch, 3);
	CHECK(!strcmp(work.out_param[1].name, "au_buf_length"));

	/* other types: nothing but the end mark */
	job_reset();
	work.type = TYPE_VPE;
	out_add(0, 0x102, 0, 1);
	CHECK_EQ(em_user_fill_out(&work, &job), 0);
	CHECK(!strcmp(work.out_param[0].name, "null"));

	/* too many for out_param */
	job_reset();
	work.type = TYPE_JPEG_ENC;
	for (i = 0; i < MAX_PROCESS_PROPERTIES; i++)
		out_add(i, 0x830 + (i % 5), 0, (unsigned int)i);
	CHECK_EQ(em_user_fill_out(&work, &job), -1);
}

static void test_cap(void)
{
	struct video_data_cap_t d;
	struct video_properties_t p = props(16), in, out, bp;	/* the vendor's capture size */
	struct video_property_t ib[8], ob[8], bb[8];

	memset(&d, 0, sizeof(d));
	d.src_xy = 0x00100020;
	d.src_dim = (1920 << 16) | 1080;
	d.src_bg_dim = (1920 << 16) | 1080;
	d.dst_fmt = 0x20;
	d.dst_bg_dim = (1920 << 16) | 1080;
	d.dst_dim = (960 << 16) | 540;
	d.buf_size = 0x200000;
	d.target_frame_rate = 25;
	d.fps_ratio = EM_PROPERTY_NULL_VALUE;	/* not set: left out */
	d.cap_feature = 0x100;
	d.flip_rotate = 0x20;
	d.md_offset = 0x1000;
	CHECK_EQ(sizeof(d), 0x4c);
	/* 16 properties and the end mark */
	CHECK_EQ(em_cap_build_property(&d, 5, &p), -1);
	p = props(17);
	CHECK_EQ(em_cap_build_property(&d, 5, &p), 16);
	CHECK_EQ(pbuf[0].id, ID_SRC_XY);
	CHECK_EQ(pbuf[0].pch, 5);
	CHECK_EQ(pbuf[3].id, ID_DST_FMT);
	CHECK_EQ(pbuf[4].id, ID_DST_BG_DIM);	/* vendor order: bg dim before xy */
	CHECK_EQ(pbuf[10].id, ID_SRC_TYPE);	/* fps_ratio skipped */
	CHECK_EQ(pbuf[10].value, 2);
	CHECK_EQ(pbuf[11].id, ID_CAP_FEATURE);
	CHECK_EQ(pbuf[15].id, ID_MD_OFFSET);
	CHECK_EQ(pbuf[15].value, 0x1000);
	/* 16 entries and the end mark do not fit in 16 */
	d.fps_ratio = 0x10001;
	p = props(17);
	CHECK_EQ(em_cap_build_property(&d, 0, &p), -1);
	p = props(18);
	CHECK_EQ(em_cap_build_property(&d, 0, &p), 17);

	/* what a finished capture job passes on */
	memset(ib, 0, sizeof(ib));
	memset(ob, 0, sizeof(ob));
	in.max_p_num = 8;
	in.p = ib;
	out.max_p_num = 8;
	out.p = ob;
	bp.max_p_num = 8;
	bp.p = bb;
	ib[0].pch = 4; ib[0].id = ID_SRC_XY; ib[0].value = 1;
	ib[1].pch = 4; ib[1].id = ID_DST_DIM; ib[1].value = 2;
	ib[2].pch = 4; ib[2].id = ID_CAP_FEATURE; ib[2].value = 3;
	ib[3].pch = 4; ib[3].id = ID_SRC_TYPE; ib[3].value = 2;
	ob[0].id = ID_SRC_FRAME_RATE; ob[0].value = 30;
	ob[1].id = ID_FRAME_INTERLACE; ob[1].value = 1;
	ob[2].id = ID_FLIP_STATUS; ob[2].value = 2;
	ob[3].id = ID_BUF_CLEAN; ob[3].value = 1;
	ob[4].id = ID_YUV_RANGE; ob[4].value = 0;
	CHECK_EQ(em_cap_merge_buf_out(&in, &out, &bp), 7);
	CHECK_EQ(bb[0].id, ID_DST_DIM);
	CHECK_EQ(bb[2].id, ID_SRC_TYPE);
	CHECK_EQ(bb[3].id, ID_FRAME_INTERLACE);
	CHECK_EQ(bb[3].pch, 4);			/* outputs get the input's channel */
	CHECK_EQ(bb[6].id, ID_YUV_RANGE);
	CHECK_EQ(bb[7].id, 0);
	bp.max_p_num = 7;
	CHECK_EQ(em_cap_merge_buf_out(&in, &out, &bp), -1);
}

static void test_order(void)
{
	int prio[] = { 0, 1, 0, 2, 1 }, order[5];

	em_process_order(prio, 5, order);
	CHECK_EQ(order[0], 3);
	CHECK_EQ(order[1], 1);
	CHECK_EQ(order[2], 4);
	CHECK_EQ(order[3], 0);
	CHECK_EQ(order[4], 2);
	em_process_order(prio, 0, order);
}

int main(void)
{
	test_fd();
	test_slots();
	test_props();
	test_names();
	test_user_build();
	test_user_fill_out();
	test_cap();
	test_order();
	TEST_DONE();
}
