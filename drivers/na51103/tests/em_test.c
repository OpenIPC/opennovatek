// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_em: property lists and names, the fd slot search,
 * user (trigger) job building and results, the capture property mapping
 * the pre/postprocess order, and the per-type property handling
 * (em_type_prop.c).
 */
#include "host.h"
#include <nvt_abi.h>
#include "../em/em_prop.c"
#include "../em/em_type_prop.c"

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

/* the host is LP64: the AArch64 names (the address in two halves) */
#if NVT_ABI_64
#define H26X_ADDR_NAME	"h26x_param_addr_l"
#else
#define H26X_ADDR_NAME	"h26x_param_addr"
#endif

/* every property name usr_proc sends (usr_proc/usr_build.c) */
static const char *const usr_names[] = {
	"au_block_size", "au_buf_length", "au_buf_offset", "au_channel_bmp", "au_channel_bmp2",
	"au_enc_type", "au_frame_samples", "au_resample_ratio", "au_sample_bits", "au_sample_rate",
	"au_tracks", "bitrate", "bitstream_size", "buf_size", "cap_extend_h", "cap_extend_v",
	"cap_feature", "dec_out_mode", "didn_mode", "disp1_dim", "disp1_xy", "dst_bg_dim",
	"dst_dim", "dst_dim2", "dst_fmt", "dst_xy", "dst_xy2", "feature", "flip_rotate",
	"fps_ratio", "frame_rate_base", "frame_rate_incr", H26X_ADDR_NAME, "hole_dim",
	"hole_xy", "image_quality", "jpeg_vbr_mode", "max_qp_value", "max_ref_num",
	"min_qp_value", "osg_param_1", "poc_info", "pps_buf_addr_pa", "pps_buf_size", "qp_value",
	"ref_frame_addr_pa", "ref_frame_addr_size", "ref_frame_addr_va", "side_info_ofs",
	"side_info_size", "slice_type", "sps_buf_addr_pa", "sps_buf_size", "src_bg_dim",
	"src_dim", "src_dim2", "src_fmt", "src_frame_rate", "src_type", "src_xy", "src_xy2",
	"sub_ratio_thld", "sub_yuv", "vpe_feature", "vps_buf_addr_pa", "vps_buf_size",
	"yuv_width_threshold",
#if NVT_ABI_64
	"vpe_slice",	/* the aarch64 usr_proc's VPE triggers */
#endif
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
	CHECK_EQ(em_prop_id(H26X_ADDR_NAME), 0x810);
#if NVT_ABI_64
	CHECK_EQ(em_prop_id("h26x_param_addr_h"), 0x811);
	CHECK_EQ(em_prop_id("vpe_slice"), 0x30e);	/* the aarch64 em.ko's */
#else
	CHECK_EQ(em_prop_id("vpe_slice"), 0);	/* not in the AArch32 em.ko */
#endif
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
	param(6, H26X_ADDR_NAME, 0, 0);
	CHECK_EQ(em_user_build_job(&work, &job, &extra, &unknown), 6);
	CHECK_EQ(unknown, 1);
	CHECK_EQ(work.in_param[1].id, 0x004);
	CHECK_EQ(work.in_param[4].id, 0);
	CHECK_EQ(in_p[0].id, 0x001);
	CHECK_EQ(in_p[3].id, 0x103);
	CHECK_EQ(in_p[4].id, 0x108);		/* the unknown one is left out */
	CHECK_EQ(in_p[4].pch, 3);
	CHECK_EQ(in_p[5].value, (unsigned int)(uintptr_t)&extra);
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
	param(0, H26X_ADDR_NAME, 0, 0x1234);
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

/* ---- per-type handling (em_type_prop.c) ---- */

#define NV EM_PROPERTY_NULL_VALUE
#define WH(w, h) (((unsigned int)(w) << 16) | (h))

struct tlist {
	struct video_property_t e[48];
	struct video_properties_t l;
};

static struct video_properties_t *tl(struct tlist *t, int max)
{
	memset(t, 0, sizeof(*t));
	t->l.max_p_num = (unsigned int)max;
	t->l.p = t->e;
	return &t->l;
}

static void tadd(struct tlist *t, int pch, int id, unsigned int v)
{
	int n = em_props_count(&t->l);

	t->e[n].pch = (unsigned int)pch;
	t->e[n].id = (unsigned int)id;
	t->e[n].value = v;
	t->e[n + 1].id = 0;
}

static void nv_fill(void *d, size_t sz)
{
	unsigned int *w = d;
	size_t i;

	for (i = 0; i < sz / 4; i++)
		w[i] = NV;
}

static void test_type_layouts(void)
{
	CHECK_EQ(sizeof(struct video_data_cap_t), 0x4c);
	CHECK_EQ(sizeof(struct video_data_decode_t), 0x30);
	/* the parameter set inside is 12 bytes longer in LP64 (vendor64 em: 0x240) */
	CHECK_EQ(sizeof(struct video_data_h26x_enc_t), NVT_ABI(0x234, 0x240));
	CHECK_EQ(offsetof(struct video_data_h26x_enc_t, hdal_params), 0x60);
	CHECK_EQ(offsetof(struct video_data_h26x_enc_t, hdal_params.param_ver), NVT_ABI(0x230, 0x23c));
	CHECK_EQ(sizeof(struct video_data_jpeg_e_t), 0x3c);
	CHECK_EQ(sizeof(struct vpe_pch_param), 140);
	CHECK_EQ(sizeof(struct video_data_vpe_t), 0x124);
	CHECK_EQ(sizeof(struct video_data_di_t), 0x2c);
	CHECK_EQ(sizeof(struct video_data_osg_t), 0xc);
	CHECK_EQ(sizeof(struct video_data_display0_t), 0x20);
	CHECK_EQ(sizeof(struct video_data_adec_t), 0x24);
	CHECK_EQ(sizeof(struct video_data_aenc_t), 0x338);
	CHECK_EQ(sizeof(struct video_data_datain_t), 0x1c);
	CHECK_EQ(sizeof(struct video_data_dataout_t), 0x14);
	CHECK_EQ(sizeof(struct video_data_ivs_t), 0x24);
	CHECK_EQ(sizeof(struct video_data_dnr_t), 0x8);
	CHECK_EQ(sizeof(struct em_spec_buf_align_level), 60);
	CHECK_EQ(sizeof(struct em_spec_info_codec), 0x30);
	CHECK_EQ(sizeof(struct em_spec_info_decode), 0x90);
	CHECK_EQ(sizeof(struct em_spec_info_cap), 0x34);
	CHECK_EQ(sizeof(struct em_spec_info_vpe), 0x4c);
	CHECK_EQ(sizeof(struct em_spec_info_lcd), 0x14);
	CHECK_EQ(sizeof(struct em_spec_info_osg), 0x28);
	CHECK_EQ(sizeof(struct em_spec_info_di), 0x28);
	CHECK_EQ(sizeof(struct em_spec_info_au), 0x144);
	CHECK_EQ(sizeof(struct entity_buffer_info_t), 0x180);
	/* the steps of the vendor's table */
	CHECK_EQ(em_type_steps(TYPE_ENCODER), 0);
	CHECK(em_type_steps(TYPE_H26X_ENC) & EM_T_SIGNAL);
	CHECK(!(em_type_steps(TYPE_DATAOUT) & EM_T_MERGE));
	CHECK(!(em_type_steps(TYPE_AU_RENDER) & EM_T_MERGE));
	CHECK(em_type_steps(TYPE_OSG) & EM_T_DATA);
	CHECK_EQ(em_type_steps(0x55), 0);
}

static void test_type_build(void)
{
	struct tlist t;
	struct video_properties_t *p;

	/* decoder: its own channel, vendor order */
	{
		struct video_data_decode_t d;

		nv_fill(&d, sizeof(d));
		d.pch = 3;
		d.dst_bg_dim = WH(1920, 1088);
		d.dst_fmt = 0x10;
		d.src_fmt = 0x90;
		d.sub_yuv_frac = 0x10004;
		p = tl(&t, 32);
		CHECK_EQ(em_build_property(TYPE_DECODER, &d, 7, 0, p), 4);
		CHECK_EQ(t.e[0].id, ID_DST_BG_DIM);
		CHECK_EQ(t.e[0].pch, 3);
		CHECK_EQ(t.e[1].id, ID_DST_FMT);
		CHECK_EQ(t.e[2].id, ID_SRC_FMT);
		CHECK_EQ(t.e[3].id, ID_SUB_YUV_FRAC);
		CHECK_EQ(t.e[4].id, 0);
	}
	/* h26x: plain properties, or the parameter set */
	{
		struct video_data_h26x_enc_t d;

		nv_fill(&d, 0x60);
		memset(&d.hdal_params, 0, sizeof(d.hdal_params));
		d.pch = 1;
		d.src_fmt = 0x10;
		d.src_dim = WH(1280, 720);
		d.idr_interval = 50;
		d.bitrate = 2048;
		d.checksum = 1;			/* not a property */
		p = tl(&t, 32);
		CHECK_EQ(em_build_property(TYPE_H26X_ENC, &d, 9, 0, p), 4);
		CHECK_EQ(t.e[1].id, ID_SRC_DIM);
		CHECK_EQ(t.e[2].id, ID_IDR_INTERVAL);
		CHECK_EQ(t.e[3].id, ID_BITRATE);
		CHECK_EQ(t.e[3].pch, 1);
		d.hdal_params.ver = VIDEOENC_PARAM_H_VER;
		p = tl(&t, 32);
		CHECK_EQ(em_build_property(TYPE_H26X_ENC, &d, 9, 0, p), NVT_ABI(3, 4));
		CHECK_EQ(t.e[2].id, ID_H26X_PARAM_ADDR);
		CHECK_EQ(t.e[2].value, (unsigned int)(uintptr_t)&d.hdal_params);
#if NVT_ABI_64
		CHECK_EQ(t.e[3].id, ID_H26X_PARAM_ADDR2);
		CHECK_EQ(t.e[3].value, (unsigned int)((uintptr_t)&d.hdal_params >> 32));
#endif
		CHECK_EQ(d.hdal_params.param_ver, 9);
	}
	/* jpeg: this build's order */
	{
		struct video_data_jpeg_e_t d;

		nv_fill(&d, sizeof(d));
		d.pch = 0;
		d.enc_feature = 1;		/* not a property */
		d.flip_rotate = 0;
		d.qp_value = 60;
		d.frame_rate_incr = 1;
		p = tl(&t, 32);
		CHECK_EQ(em_build_property(TYPE_JPEG_ENC, &d, 1, 0, p), 3);
		CHECK_EQ(t.e[0].id, ID_FLIP_ROTATE);
		CHECK_EQ(t.e[1].id, ID_QP_VALUE);
		CHECK_EQ(t.e[2].id, ID_FRAME_RATE_INCR);
	}
	/* vpe: the first set channel entry; flip_rotate only when non-zero */
	{
		struct video_data_vpe_t d;

		nv_fill(&d, sizeof(d));
		d.max_pch_index = 1;
		d.pch_param[1].pch = 2;
		d.pch_param[1].src_fmt = 0x10;
		d.pch_param[1].dst_dim = WH(640, 360);
		d.pch_param[1].flip_rotate = 0;
		d.pch_param[1].sub_ratio_thld = WH(1, 2);
		d.pch_param[1].crop_xy = 0;	/* not a property */
		p = tl(&t, 32);
		CHECK_EQ(em_build_property(TYPE_VPE, &d, 1, 0, p), 3);
		CHECK_EQ(t.e[0].id, ID_SRC_FMT);
		CHECK_EQ(t.e[0].pch, 2);
		CHECK_EQ(t.e[1].id, ID_DST_DIM);
		CHECK_EQ(t.e[2].id, ID_SUB_RATIO_THLD);
		d.max_pch_index = NV;
		p = tl(&t, 32);
		CHECK_EQ(em_build_property(TYPE_VPE, &d, 1, 0, p), 0);
	}
	/* di: didn_mode only when set; nothing without max_pch_index */
	{
		struct video_data_di_t d;

		nv_fill(&d, sizeof(d));
		d.max_pch_index = 0;
		d.pch_param.pch = 0;
		d.pch_param.src_fmt = 0x20;
		d.pch_param.dst_dim = WH(720, 480);
		d.pch_param.didn_mode = 0;
		p = tl(&t, 32);
		CHECK_EQ(em_build_property(TYPE_DI, &d, 1, 0, p), 2);
		CHECK_EQ(t.e[1].id, ID_DST_DIM);
	}
	/* audio grab: one au_type_len per channel; lengths must agree */
	{
		static struct video_data_aenc_t d;

		nv_fill(&d, sizeof(d));
		d.sample_rate = 8000;
		d.max_pch_index = 1;
		d.pch_param[0].pch = 0;
		d.pch_param[0].buf_length = 640;
		d.pch_param[0].enctype_buflen = 0x10280;
		d.pch_param[1].pch = 1;
		d.pch_param[1].buf_length = 640;
		d.pch_param[1].enctype_buflen = 0x40280;
		p = tl(&t, 32);
		CHECK_EQ(em_build_property(TYPE_AU_GRAB, &d, 1, 0, p), 3);
		CHECK_EQ(t.e[0].id, ID_AU_TYPE_BUFLEN);
		CHECK_EQ(t.e[1].pch, 1);
		CHECK_EQ(t.e[1].value, 0x40280);
		CHECK_EQ(t.e[2].id, ID_AU_SAMPLE_RATE);
		d.pch_param[1].buf_length = 320;
		p = tl(&t, 32);
		CHECK_EQ(em_build_property(TYPE_AU_GRAB, &d, 1, 0, p), -1);
	}
	/* datain: src_xy 0 always, side info only with a size */
	{
		struct video_data_datain_t d;

		nv_fill(&d, sizeof(d));
		d.pch = 0;
		d.dim = WH(320, 240);
		d.side_info_offset = 0x100;
		d.side_info_size = 0;
		p = tl(&t, 32);
		CHECK_EQ(em_build_property(TYPE_DATAIN, &d, 1, 0, p), 2);
		CHECK_EQ(t.e[0].id, ID_SRC_XY);
		CHECK_EQ(t.e[0].value, 0);
		d.side_info_size = 0x40;
		p = tl(&t, 32);
		CHECK_EQ(em_build_property(TYPE_DATAIN, &d, 1, 0, p), 4);
	}
	/* osg/ivs: data back from properties (em_set_property) */
	{
		struct video_data_osg_t o;
		struct video_data_ivs_t v;

		nv_fill(&o, sizeof(o));
		o.src_fmt = 0x31;
		o.osg_param_1 = 7;
		p = tl(&t, 32);
		CHECK_EQ(em_build_property(TYPE_OSG, &o, 1, 0, p), 2);
		CHECK_EQ(t.e[1].id, ID_OSG_PARAM_1);
		memset(&o, 0, sizeof(o));
		em_build_data(TYPE_OSG, &o, p);
		CHECK_EQ(o.src_fmt, 0x31);
		CHECK_EQ(o.osg_param_1, 7);
		memset(&v, 0, sizeof(v));
		p = tl(&t, 32);
		tadd(&t, 0, ID_IVS_TYPE, 3);
		tadd(&t, 0, ID_SRC_BG_DIM, WH(64, 64));
		em_build_data(TYPE_IVS, &v, p);
		CHECK_EQ(v.ivs_type, 3);
		CHECK_EQ(v.src_bg_dim, WH(64, 64));
	}
	/* 3dnr: none; the generic encoder and unknown types: no builder */
	p = tl(&t, 32);
	CHECK_EQ(em_build_property(TYPE_3DNR, &t, 1, 0, p), 0);
	CHECK_EQ(em_build_property(TYPE_ENCODER, &t, 1, 0, p), -2);
	/* too small a list */
	{
		struct video_data_display0_t d;

		nv_fill(&d, sizeof(d));
		d.src_fmt = 0x20;
		d.src_dim = WH(1920, 1080);
		p = tl(&t, 1);
		CHECK_EQ(em_build_property(TYPE_DISPLAY0, &d, 1, 0, p), -1);
		p = tl(&t, 2);			/* full: no end mark needed */
		CHECK_EQ(em_build_property(TYPE_DISPLAY0, &d, 1, 0, p), 2);
		p = tl(&t, 3);
		CHECK_EQ(em_build_property(TYPE_DISPLAY2, &d, 1, 0, p), 2);
		CHECK_EQ(t.e[2].id, 0);
	}
}

static void test_type_prepare(void)
{
	struct tlist in, ver, up;
	struct em_prepare c;

	memset(&c, 0, sizeof(c));
	c.in = tl(&in, 32);
	c.ver = tl(&ver, 32);
	c.up = tl(&up, 32);

	/* h26x: flip/src_type/interlace/timestamps from upstream, then the version */
	tadd(&up, 0, ID_DST_DIM, WH(1920, 1080));
	tadd(&up, 0, ID_FLIP_STATUS, 1);
	tadd(&up, 0, ID_TIMESTAMP_L, 0x1234);
	tadd(&ver, 0, ID_SRC_FMT, 0x10);
	tadd(&ver, 0, ID_BITRATE, 1024);
	CHECK_EQ(em_prepare_job_in(TYPE_H26X_ENC, &c), 4);
	CHECK_EQ(in.e[0].id, ID_FLIP_STATUS);
	CHECK_EQ(in.e[1].id, ID_TIMESTAMP_L);
	CHECK_EQ(in.e[2].id, ID_SRC_FMT);
	CHECK_EQ(in.e[4].id, 0);

	/* jpeg: the upstream picture size becomes src_dim, ahead of the version's */
	tl(&in, 32);
	tl(&ver, 32);
	tadd(&ver, 0, ID_SRC_FMT, 0x10);
	tadd(&ver, 0, ID_SRC_DIM, WH(640, 480));
	CHECK_EQ(em_prepare_job_in(TYPE_JPEG_ENC, &c), 4);
	CHECK_EQ(in.e[0].id, ID_SRC_DIM);
	CHECK_EQ(in.e[0].value, WH(1920, 1080));
	CHECK_EQ(in.e[1].id, ID_FLIP_STATUS);
	CHECK_EQ(em_props_value(c.in, ID_SRC_DIM, 0), WH(1920, 1080));
	CHECK_EQ(c.warn, 0);
	up.e[0].value = WH(1921, 1080);
	tl(&in, 32);
	em_prepare_job_in(TYPE_JPEG_ENC, &c);
	CHECK(c.warn & EM_W_ALIGN);

	/* decode: timestamps and bitstream size pass; others reported */
	tl(&in, 32);
	tl(&up, 32);
	tl(&ver, 32);
	tadd(&up, 2, ID_TIMESTAMP_H, 1);
	tadd(&up, 2, ID_SRC_DIM, 5);
	tadd(&up, 2, ID_BITSTREAM_SIZE, 999);
	tadd(&up, 2, ID_DST_FMT, 0x10);
	tadd(&up, 3, ID_TIMESTAMP_H, 2);	/* another channel */
	tadd(&ver, 2, ID_DST_FMT, 0x10);
	CHECK_EQ(em_prepare_job_in(TYPE_DECODER, &c), 3);
	CHECK_EQ(in.e[0].id, ID_TIMESTAMP_H);
	CHECK_EQ(in.e[1].id, ID_BITSTREAM_SIZE);
	CHECK_EQ(in.e[2].id, ID_DST_FMT);
	CHECK(c.warn & EM_W_UNEXPECTED);
	CHECK_EQ(c.first_bad_id, ID_DST_FMT);

	/* di: upstream dst_dim expands into the version's sizes */
	tl(&in, 32);
	tl(&up, 32);
	tl(&ver, 32);
	tadd(&ver, 0, ID_SRC_FMT, 0x20);
	tadd(&ver, 0, ID_SRC_BG_DIM, WH(720, 576));
	tadd(&ver, 0, ID_DST_BG_DIM, WH(720, 576));
	tadd(&up, 1, ID_FRAME_INTERLACE, 1);
	tadd(&up, 1, ID_DST_BG_DIM, WH(720, 576));
	tadd(&up, 1, ID_DST_DIM, WH(720, 288));
	CHECK_EQ(em_prepare_job_in(TYPE_DI, &c), 8);
	CHECK_EQ(in.e[0].id, ID_FRAME_INTERLACE);
	CHECK_EQ(in.e[1].id, ID_DST_DIM);
	CHECK_EQ(in.e[1].pch, 1);
	CHECK_EQ(in.e[2].id, ID_SRC_FMT);
	CHECK_EQ(in.e[2].value, 0x20);
	CHECK_EQ(in.e[4].id, ID_SRC_DIM);
	CHECK_EQ(in.e[4].value, 0);		/* missing in the version: 0 */
	CHECK_EQ(in.e[7].id, ID_DIDN_MODE);
	/* without dst_dim: the version as it is */
	tl(&in, 32);
	tl(&up, 32);
	CHECK_EQ(em_prepare_job_in(TYPE_DI, &c), 3);
	/* an unexpected upstream property fails the job */
	tadd(&up, 0, ID_SUB_YUV, 1);
	tl(&in, 32);
	CHECK_EQ(em_prepare_job_in(TYPE_DI, &c), -1);

	/* dataout: src_type becomes the input size; collisions reported */
	tl(&in, 32);
	tl(&up, 32);
	tl(&ver, 32);
	tadd(&ver, 4, ID_IDENTIFIER, 0x55);
	tadd(&ver, 4, ID_SLICE_TYPE, 2);
	tadd(&up, 1, ID_SRC_TYPE, 0);
	tadd(&up, 1, ID_DST_DIM, 1);
	tadd(&up, 1, ID_SLICE_TYPE, 0);
	tadd(&up, 1, ID_TIMESTAMP_H, 9);
	c.in_buf_size = 0x8000;
	CHECK_EQ(em_prepare_job_in(TYPE_DATAOUT, &c), 5);
	CHECK_EQ(in.e[0].pch, 0);		/* version properties on channel 0 */
	CHECK_EQ(in.e[2].id, ID_BITSTREAM_SIZE);
	CHECK_EQ(in.e[2].value, 0x8000);
	CHECK_EQ(in.e[3].id, ID_SLICE_TYPE);
	CHECK(c.warn & EM_W_COLLISION);
	/* raw data: no size from src_type */
	ver.e[1].value = EM_SLICE_TYPE_RAW;
	tl(&in, 32);
	CHECK_EQ(em_prepare_job_in(TYPE_DATAOUT, &c), 4);
	/*
	 * a bound AArch64 H.264 encode's dataout job: the encoder's 31 buffer
	 * properties (parameter address in 0x810 and 0x811) and the version's
	 * frame rate fill the 32-entry list exactly
	 */
	{
		static const unsigned short ids[] = {
			0x409, 0x40a, 0x003, 0x810, 0x811, 0x809, 0x700, 0x814, 0x812, 0x813,
			0x815, 0x816, 0x833, 0x830, 0x831, 0x832, 0x834, 0x840, 0x841, 0x842,
			0x843, 0x844, 0x845, 0x846, 0x847, 0x850, 0x851, 0x852, 0x853, 0x854,
			0x855 };
		static struct tlist bi, bu, bv;
		struct em_prepare d;
		unsigned int k;

		memset(&d, 0, sizeof(d));
		d.in = tl(&bi, 32);
		d.up = tl(&bu, 32);
		d.ver = tl(&bv, 32);
		d.in_buf_size = 0x8000;
		tadd(&bv, 0, ID_SRC_FRAME_RATE, 10);
		for (k = 0; k < N_OF(ids); k++)
			tadd(&bu, 0, ids[k], k);
		CHECK_EQ(em_prepare_job_in(TYPE_DATAOUT, &d), 32);
		CHECK_EQ(d.warn, 0);
		CHECK_EQ(em_props_count(&bi.l), 32);
		CHECK_EQ(bi.e[0].id, ID_SRC_FRAME_RATE);
		CHECK_EQ(bi.e[31].id, 0x855);
		CHECK_EQ(bi.e[32].id, 0);		/* nothing written past the list */
		d.in = tl(&bi, 31);
		CHECK_EQ(em_prepare_job_in(TYPE_DATAOUT, &d), -1);	/* one too many */
		CHECK_EQ(bi.e[31].id, 0);
	}

	/* audio render: the version, then everything upstream */
	tl(&in, 32);
	CHECK_EQ(em_prepare_job_in(TYPE_AU_RENDER, &c), 6);
	CHECK_EQ(in.e[2].id, ID_SRC_TYPE);

	/* overflow */
	tl(&in, 3);
	CHECK_EQ(em_prepare_job_in(TYPE_AU_RENDER, &c), -1);
	/* 3dnr: no input properties */
	tl(&in, 32);
	CHECK_EQ(em_prepare_job_in(TYPE_3DNR, &c), 0);
}

static void test_type_vpe(void)
{
	static struct video_data_vpe_t d;
	struct tlist in, ver, up;
	struct em_prepare c;
	unsigned int xy, dim;

	/* window math */
	CHECK_EQ(em_vpe_ratio(WH(100, 50), WH(801, 451), WH(1920, 1080), WH(3840, 1080), &xy,
			      &dim), 0);
	CHECK_EQ(xy, WH(200, 50));
	CHECK_EQ(dim, WH(1602, 451));
	CHECK_EQ(em_vpe_ratio(1, 2, WH(1920, 0), 0, &xy, &dim), -1);
	CHECK_EQ(em_vpe_ratio(WH(8, 8), WH(16, 16), WH(32, 32), 0, &xy, &dim), 0);
	CHECK_EQ(dim, WH(16, 16));		/* no target: the background itself */
	CHECK_EQ(em_vpe_align(WH(1602, 451), 8, 2, 1), WH(1600, 450));
	CHECK_EQ(em_vpe_align(WH(10, 10), 8, 2, 1), WH(64, 64));
	CHECK_EQ(em_vpe_align(WH(11, 11), 2, 2, 0), WH(10, 10));
	CHECK_EQ(em_vpe_align(WH(9000, 9000), 1, 3, 0), WH(8192, 8192));
	CHECK_EQ(em_vpe_use_sub_yuv(WH(640, 360), WH(1920, 1088), 2, 3), 1);
	CHECK_EQ(em_vpe_use_sub_yuv(WH(1283, 720), WH(1920, 1088), 2, 3), 0);

	nv_fill(&d, sizeof(d));
	d.max_pch_index = 1;
	d.pch_param[0].pch = 0;
	d.pch_param[0].dst_dim = WH(640, 360);
	d.pch_param[0].flip_rotate = 0;
	memset(&c, 0, sizeof(c));
	c.in = tl(&in, 32);
	c.ver = tl(&ver, 32);
	c.up = tl(&up, 32);
	c.drv = &d;

	/* from a decoder: its sub picture for a small target */
	tadd(&up, 0, ID_DST_FMT, 0x10 | 0x13 << 8);
	tadd(&up, 0, ID_DST_DIM, WH(1920, 1080));
	tadd(&up, 0, ID_DST_BG_DIM, WH(1920, 1088));
	tadd(&up, 0, ID_SRC_TYPE, 0);
	tadd(&up, 0, ID_SUB_YUV, 1);
	tadd(&up, 0, ID_FLIP_STATUS, 0);	/* zero: not passed */
	tadd(&up, 0, ID_YUV_RANGE, 2);
	tadd(&up, 3, ID_TIMESTAMP_H, 5);
	tadd(&ver, 0, ID_DST_DIM, WH(640, 360));
	tadd(&ver, 0, ID_SUB_RATIO_THLD, 0);	/* zero: default, not passed */
	CHECK_EQ(em_prepare_job_in(TYPE_VPE, &c), 11);
	CHECK_EQ(in.e[0].id, ID_YUV_RANGE);
	CHECK_EQ(in.e[0].value, 1);
	CHECK_EQ(in.e[1].id, ID_TIMESTAMP_H);
	CHECK_EQ(in.e[1].pch, 3);
	CHECK_EQ(in.e[2].id, ID_DST_DIM);
	CHECK_EQ(em_props_value(c.in, ID_SUB_RATIO_THLD, 0), WH(2, 3));
	CHECK_EQ(em_props_value(c.in, ID_SUB_YUV, 0), 1);
	CHECK_EQ(em_props_value(c.in, ID_SRC_FMT, 0), 0x1310);
	CHECK_EQ(em_props_value(c.in, ID_SRC_BG_DIM, 0), WH(1920, 1088));
	CHECK_EQ(em_props_value(c.in, ID_SRC_XY, 0), 0);
	CHECK_EQ(em_props_value(c.in, ID_SRC_DIM, 0), WH(1920, 1080));
	CHECK_EQ(em_props_value(c.in, ID_SRC_DIM2, 0), WH(1920, 1080));
	/* a large target: the main picture */
	d.pch_param[0].dst_dim = WH(1920, 1080);
	tl(&in, 32);
	em_prepare_job_in(TYPE_VPE, &c);
	CHECK_EQ(em_props_value(c.in, ID_SUB_YUV, 0), 0);

	/* from capture: the version's source window scaled to the real picture */
	tl(&in, 32);
	tl(&up, 32);
	tl(&ver, 32);
	tadd(&up, 0, ID_SRC_TYPE, 2);
	tadd(&up, 0, ID_DST_DIM, WH(1920, 1080));
	tadd(&up, 0, ID_CAP_FEATURE, 0x400);	/* side by side: twice as wide */
	d.pch_param[0].src_fmt = 0x20;
	d.pch_param[0].src_bg_dim = WH(1920, 1080);
	d.pch_param[0].src_xy = WH(100, 50);
	d.pch_param[0].src_dim = WH(801, 451);
	CHECK_EQ(em_prepare_job_in(TYPE_VPE, &c), 6);
	CHECK_EQ(em_props_value(c.in, ID_SRC_FMT, 0), 0x20);
	CHECK_EQ(em_props_value(c.in, ID_SRC_XY, 0), WH(200, 50));
	CHECK_EQ(em_props_value(c.in, ID_SRC_DIM, 0), WH(1600, 450));
	CHECK_EQ(em_props_value(c.in, ID_SRC_BG_DIM, 0), WH(1920, 1080));
	/* the second window (none set) is the whole picture, clamped to the background */
	CHECK_EQ(em_props_value(c.in, ID_SRC_DIM2, 0), WH(1920, 1080));
	CHECK_EQ(c.warn, 0);
	/* a zero background: nothing computed */
	d.pch_param[0].src_bg_dim = WH(0, 1080);
	tl(&in, 32);
	CHECK_EQ(em_prepare_job_in(TYPE_VPE, &c), 0);
	CHECK(c.warn & EM_W_CROP);
	/* no channel-0 entry: the version's properties as they are */
	d.pch_param[0].pch = 1;
	tadd(&ver, 1, ID_DST_FMT, 0x10);
	tl(&in, 32);
	CHECK_EQ(em_prepare_job_in(TYPE_VPE, &c), 1);
	CHECK_EQ(in.e[0].id, ID_DST_FMT);
}

static void test_type_merge(void)
{
	struct tlist in, out, bp;
	unsigned int flags;

	tl(&in, 32);
	tl(&out, 32);
	tadd(&in, 2, ID_TIMESTAMP_H, 1);
	tadd(&in, 2, ID_FLOW_CONTROL, 0x11);
	tadd(&in, 2, ID_DST_FMT, 0x10);
	tadd(&out, 0, ID_DST_DIM, WH(1920, 1080));
	tadd(&out, 0, ID_POC_INFO, 3);
	tadd(&out, 0, ID_SUB_YUV, 1);
	/* decoder: timestamps from in, picture properties from out on in's channel */
	tl(&bp, 32);
	tadd(&bp, 0, ID_BUF_CLEAN, 1);		/* replaced */
	CHECK_EQ(em_merge_buf_out(TYPE_DECODER, &in.l, &out.l, &bp.l, &flags), 3);
	CHECK_EQ(flags, EM_MERGE_CB_NOT_PUT_NEXT);
	CHECK_EQ(bp.e[0].id, ID_TIMESTAMP_H);
	CHECK_EQ(bp.e[1].id, ID_DST_DIM);
	CHECK_EQ(bp.e[1].pch, 2);
	CHECK_EQ(bp.e[2].id, ID_SUB_YUV);
	/* h26x: selected inputs, then all outputs */
	tl(&bp, 32);
	CHECK_EQ(em_merge_buf_out(TYPE_H26X_ENC, &in.l, &out.l, &bp.l, &flags), 4);
	CHECK_EQ(flags, 0);
	/* jpeg/ivs/audio grab/vpe append to what is there */
	tl(&bp, 32);
	tadd(&bp, 0, ID_BUF_CLEAN, 1);
	tadd(&out, 0, ID_BITSTREAM_SIZE, 1000);
	tadd(&out, 0, ID_CHECKSUM, 0xabcd);
	CHECK_EQ(em_merge_buf_out(TYPE_JPEG_ENC, &in.l, &out.l, &bp.l, &flags), 3);
	CHECK_EQ(bp.e[1].id, ID_BITSTREAM_SIZE);
	CHECK_EQ(bp.e[1].pch, 2);
	CHECK_EQ(em_merge_buf_out(TYPE_IVS, &in.l, &out.l, &bp.l, &flags), 4);
	CHECK_EQ(em_merge_buf_out(TYPE_AU_GRAB, &in.l, &out.l, &bp.l, &flags), 5);
	CHECK_EQ(bp.e[4].id, ID_SLICE_TYPE);
	CHECK_EQ(bp.e[4].value, EM_SLICE_TYPE_AUDIO_BS);
	/* vpe: inputs not there yet, and frame_interlace */
	tl(&bp, 32);
	tadd(&bp, 0, ID_TIMESTAMP_H, 7);
	tadd(&in, 0, ID_TIMESTAMP_L, 8);
	tadd(&out, 0, ID_FRAME_INTERLACE, 1);
	CHECK_EQ(em_merge_buf_out(TYPE_VPE, &in.l, &out.l, &bp.l, &flags), 3);
	CHECK_EQ(bp.e[0].value, 7);
	CHECK_EQ(bp.e[1].id, ID_TIMESTAMP_L);
	CHECK_EQ(bp.e[2].id, ID_FRAME_INTERLACE);
	/* display, dataout, audio render: nothing */
	tl(&bp, 32);
	CHECK_EQ(em_merge_buf_out(TYPE_DISPLAY0, &in.l, &out.l, &bp.l, &flags), 0);
	/* overflow */
	tl(&bp, 2);
	CHECK_EQ(em_merge_buf_out(TYPE_H26X_ENC, &in.l, &out.l, &bp.l, &flags), -1);
}

static void test_type_misc(void)
{
	struct video_property_t p[3];
	struct entity_buffer_info_t info;
	struct tlist in, out, ver;
	unsigned int used[2];
	struct em_spec_info_codec codec;
	struct em_spec_info_vpe vpe;
	struct em_spec_info_decode dec;

	memset(p, 0, sizeof(p));
	p[0].pch = 4;
	em_h26x_pre_param(p, 1, 0x1000);
	CHECK_EQ(p[0].id, ID_FORCE_INTRA);
	CHECK_EQ(p[0].pch, 4);
	CHECK_EQ(p[0].value, 1);
	CHECK_EQ(p[1].id, ID_SRC_OUT_BUF_PA);
	CHECK_EQ(p[1].value, 0x1000);
	CHECK_EQ(p[2].id, 0);
	em_adec_pre_param(p, 40);
	CHECK_EQ(p[0].id, ID_AU_VIDEO_LATENCY);
	CHECK_EQ(p[1].id, 0);
	em_used_size(100, 60, used);
	CHECK_EQ(used[0], 60);
	CHECK_EQ(used[1], 40);
	em_used_size(10, 60, used);
	CHECK_EQ(used[0], 10);
	CHECK_EQ(used[1], 0);

	/* buffer layout: one plane */
	tl(&in, 32);
	tl(&out, 32);
	tl(&ver, 32);
	tadd(&in, 0, ID_SRC_DIM, WH(1280, 720));
	tadd(&ver, 0, ID_SRC_FMT, 0x10);
	CHECK_EQ(em_buffer_info(TYPE_H26X_ENC, 0, &in.l, &out.l, &ver.l, &info), 1);
	CHECK_EQ(info.width[0], 1280);
	CHECK_EQ(info.height[0], 720);
	CHECK_EQ(info.fmt[0], 0x10);
	CHECK_EQ(em_buffer_info(TYPE_H26X_ENC, 1, &in.l, &out.l, &ver.l, &info), 0);
	tadd(&out, 0, ID_DST_BG_DIM, WH(1920, 1088));
	tadd(&ver, 0, ID_DST_FMT, 0x13);
	CHECK_EQ(em_buffer_info(TYPE_DECODER, 1, &in.l, &out.l, &ver.l, &info), 1);
	CHECK_EQ(info.height[0], 1088);
	CHECK_EQ(info.fmt[0], 0x13);
	/* capture output: one plane per channel with buf_offset */
	tl(&in, 32);
	tl(&ver, 32);
	tadd(&in, 0, ID_DST_DIM, WH(704, 576));
	tadd(&in, 1, ID_DST_BG_DIM, WH(352, 288));
	tadd(&ver, 0, ID_DST_FMT, 0x20);
	tadd(&ver, 0, ID_BUF_OFFSET, 0);
	tadd(&ver, 1, ID_DST_FMT, 0x20);
	tadd(&ver, 1, ID_BUF_OFFSET, 0x80000);
	CHECK_EQ(em_buffer_info(TYPE_CAPTURE, 1, &in.l, &out.l, &ver.l, &info), 1);
	CHECK_EQ(info.offset[1], 0x80000);
	CHECK_EQ(info.width[0], 704);
	CHECK_EQ(info.fmt[1], 0x20);

	/* spec tables */
	CHECK_EQ(em_type_spec(TYPE_H26X_ENC, &codec), 0);
	CHECK_EQ(codec.min_dim.w, 320);
	CHECK(EM_SPEC_IS_TYPE_SUPPORT(codec.type_support, 0x11));
	CHECK(!EM_SPEC_IS_TYPE_SUPPORT(codec.type_support, 0x12));
	CHECK_EQ(em_type_spec(TYPE_VPE, &vpe), 0);
	CHECK(EM_SPEC_IS_TYPE_SUPPORT(vpe.in_type_support, 0x15));
	CHECK(EM_SPEC_IS_TYPE_SUPPORT(vpe.pattern_in_type_support, 0x20));
	CHECK_EQ(em_type_spec(TYPE_DECODER, &dec), 0);
	CHECK(EM_SPEC_IS_TYPE_SUPPORT(dec.jpegd.type_support, 0x20));
	CHECK_EQ(em_type_spec(TYPE_DECODER, NULL), -1);
	CHECK_EQ(em_type_spec(TYPE_DATAIN, &vpe), -2);
	CHECK_EQ(em_align_levels[1].type, 0x20);
	CHECK_EQ(em_align_levels[8].rt_src_bg_level.h, 64);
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
	test_type_layouts();
	test_type_build();
	test_type_prepare();
	test_type_vpe();
	test_type_merge();
	test_type_misc();
	TEST_DONE();
}
