// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_vpd's NA51068 ABI layer (vpd/vpd68_conv.c): the
 * SDK sizes, field moves between the layouts, the 64-byte rate control
 * block, and graph descriptions re-laid for NA51103's entity sizes (then
 * accepted by the shared graph check, links pointing at the same entities).
 */
#include "host.h"
#include "../../na51103/vpd/vpd_lib.c"
#include "../vpd/vpd68_conv.c"

static unsigned char gbuf[16384], obuf[16384];
static unsigned int glen, last_head, last_line;
static unsigned int work[VPD68_GRAPH_WORK_WORDS];

static void put32(unsigned char *b, unsigned int offs, unsigned int v)
{
	memcpy(b + offs, &v, 4);
}

static unsigned int get32(const unsigned char *b, unsigned int offs)
{
	unsigned int v;

	memcpy(&v, b + offs, 4);
	return v;
}

static void g_start(unsigned int type)
{
	vpd_graph_t *g = (vpd_graph_t *)gbuf;

	memset(gbuf, 0, sizeof(gbuf));
	glen = sizeof(vpd_graph_t);
	last_head = last_line = 0;
	g->type = type;
	g->len = glen;
}

/* an entity with NA51068 data size; returns its head offset */
static unsigned int g_entity(unsigned int type, unsigned int sn, void **data)
{
	vpd_graph_t *g = (vpd_graph_t *)gbuf;
	unsigned int head = glen;
	vpd_entity_t *e = (vpd_entity_t *)(gbuf + head + VPD_ENTITY_HEAD_LEN);

	put32(gbuf, head, VPD_ENTITY_MAGIC_NUM);
	e->type = type;
	e->sn = sn;
	e->pool[0].type = VPD_END_POOL;
	if (last_head)
		put32(gbuf, last_head + 4, head);
	else
		g->entity_offs = head;
	last_head = head;
	glen = head + VPD_ENTITY_HEAD_LEN + sizeof(vpd_entity_t) + vpd68_entity_data_size(type);
	if (data)
		*data = e + 1;
	g->entity_nr++;
	g->len = glen;
	return head;
}

static void g_line(unsigned int idx, int n, const unsigned int *in, const unsigned int *out)
{
	vpd_graph_t *g = (vpd_graph_t *)gbuf;
	unsigned int head = glen;
	int i;

	put32(gbuf, head, VPD_LINE_MAGIC_NUM);
	put32(gbuf, head + 8, idx);
	put32(gbuf, head + 12, n);
	for (i = 0; i < n; i++) {
		put32(gbuf, head + 16 + i * 8, in[i]);
		put32(gbuf, head + 20 + i * 8, out[i]);
	}
	if (g->line_offs)
		put32(gbuf, last_line + 4, head);
	else
		g->line_offs = head;
	last_line = head;
	glen = head + 16 + n * 8;
	g->line_nr++;
	g->len = glen;
}

static const vpd_entity_t *oent(unsigned int head)
{
	return (const vpd_entity_t *)(obuf + head + VPD_ENTITY_HEAD_LEN);
}

static void test_sizes(void)
{
	/* the ioctl numbers the NA51068 App issues */
	CHECK_EQ(USR68_PROC_TRIGGER_VPE, 0xC128550A);
	CHECK_EQ(USR68_PROC_TRIGGER_DECODE, 0xC1A0550B);
	CHECK_EQ(USR68_PROC_TRIGGER_CAPTURE, 0xC0C0550E);
	CHECK_EQ(USR68_PROC_TRIGGER_OSG, 0xC078550F);
	CHECK_EQ(USR68_PROC_TRIGGER_ADV_ENCODE, 0xC2C05511);
	CHECK_EQ(USR68_PROC_RECV_DATA_VPE, 0xC018551F);
	CHECK_EQ(USR68_PROC_RECV_DATA_DEC, 0xC0505520);
	CHECK_EQ(USR68_PROC_RECV_DATA_ADV_ENC, 0xC0905521);
	CHECK_EQ(VPD68_GET_PLATFORM_INFO, 0xB2105634);
	CHECK_EQ(VPD68_UPDATE_PLATFORM_INFO, 0x72105635);
	/* chip_num: libhdal reads it at 0x31ee (NA51103: 0x2066), 82 bytes into the common tail */
	CHECK_EQ(VPD68_SYS_INFO_TAIL_OFF + 82, 0x31ee);
	CHECK_EQ(6652 + (int)sizeof(((vpd_sys_info_t *)0)->rest) - VPD68_SYS_INFO_TAIL + 82, 0x2066);
	CHECK_EQ(VPD68_GET_SYS_SPEC_INFO, 0x8078563D);
	CHECK_EQ(VPD68_GET_VG_BUFFER, 0xC0E05616);
	CHECK_EQ(VPD68_RELEASE_OUT_BUFFER, 0xC0E05619);
	CHECK_EQ(VPD68_SET_MEM_INIT, 0x5000564A);	/* as the boards' Sofia issues them */
	CHECK_EQ(VPD68_GET_POOL_INFO, 0xC020564C);
	CHECK_EQ(VPD68_SDK_SET_MEM_INIT, 0x5600564A);	/* the NT9832x SDK's libhdal */
	CHECK_EQ(VPD68_SDK_GET_POOL_INFO, 0xC02C564C);
	CHECK_EQ(VPD68_CLEAR_ALL_BLK, 0xC004564E);
#if !NVT_ABI_64	/* NA51068 is AArch32: the host (LP64) has longer NA51103 structures */
	CHECK_EQ(USR68_MS_ALLOC_BUFFER, 0xC0404D01);
#endif
	CHECK_EQ(GS68_IOC_GET_LEFT_FRAMES, 0xC0104701);
	/* where NA51103 has the same number, nothing is converted */
#if !NVT_ABI_64
	CHECK_EQ(USR68_PROC_RECV_DATA_OSG, USR_PROC_RECV_DATA_OSG);
#endif
	CHECK(USR68_PROC_TRIGGER_VPE != USR_PROC_TRIGGER_VPE);
}

static void test_common(void)
{
	usr68_buffer_info_t b68 = { 1, 0x1000, 0x2000, 300, 0x3000, 0x4000, 400, "pool" }, r68;
	usr_buffer_info_t b;
	usr68_video_frame_info_t f68 = { 0x10, { 1920, 1080 }, 7, 2, 123456789ULL, 2, 3 }, rf;
	usr_video_frame_info_t f;

	usr68_to_buffer_info(&b68, &b);
	CHECK_EQ(b.addr_pa2, 0x3000);
	CHECK_EQ(b.size2, 400);
	CHECK_EQ(b.reserved, 0);
	CHECK(!strcmp(b.pool_name, "pool"));
	memset(&r68, 0, sizeof(r68));
	usr68_from_buffer_info(&b, &r68);
	CHECK(!memcmp(&r68, &b68, sizeof(r68)));

	usr68_to_frame_info(&f68, &f);
	CHECK_EQ(f.dim.w, 1920);
	CHECK_EQ(f.poc_info, 7);
	CHECK_EQ(f.src_fmt, 2);
	CHECK_EQ(f.timestamp, 123456789ULL);
	CHECK_EQ(f.pathid, 3);
	CHECK_EQ(f.dec_out_mode, 0);
	memset(&rf, 0, sizeof(rf));
	usr68_from_frame_info(&f, &rf);
	CHECK(!memcmp(&rf, &f68, sizeof(rf)));
}

static void test_h26x(void)
{
	h26x68_param_set s;
	h26x_param_set d;
	unsigned int i;

	for (i = 0; i < sizeof(s.raw); i++)
		s.raw[i] = (unsigned char)(i * 7 + 1);
	h26x68_to_param(&s, &d);
	/* up to and with the SDK's rate control block: as is */
	CHECK(!memcmp(&d, s.raw, H26X_RC_OFFSET + H26X68_RC_SIZE));
	/* NA51103's 16 extra bytes are zero */
	for (i = H26X_RC_OFFSET + H26X68_RC_SIZE; i < H26X_RC_OFFSET + sizeof(VG_H26XENC_RATE_CONTROL); i++)
		CHECK_EQ(((unsigned char *)&d)[i], 0);
	/*
	 * the rest moved by 16 (NA51068 is AArch32 only: in LP64, as on this
	 * host, NA51103's set has a pointer-sized QP map address from usr_qp on)
	 */
#if !NVT_ABI_64
	CHECK(!memcmp(&d.usr_qp, s.raw + H26X_RC_OFFSET + H26X68_RC_SIZE, sizeof(d.usr_qp)));
	CHECK_EQ(d.param_ver, get32(s.raw, H26X68_PARAM_SIZE - 4));
#endif
}

static void test_triggers(void)
{
	usr68_proc_trigger_vpe_t v68;
	usr_proc_trigger_vpe_t v;
	usr68_proc_trigger_adv_encode_t e68;
	usr_proc_trigger_adv_encode_t e;
	usr68_proc_trigger_capture_t c68;
	usr_proc_trigger_capture_t c;
	usr_proc_dec_cb_info_t dcb;
	usr68_proc_dec_cb_info_t dcb68;
	usr_proc_lcd_cb_info_t lcb;
	usr68_proc_lcd_cb_info_t lcb68;

	memset(&v68, 0, sizeof(v68));
	v68.fd = 0x40000001;
	v68.out_frame_buffer.addr_pa = 0x9000000;
	v68.out_frame_info.dim.w = 704;
	v68.scale.dst_rect.w = 352;
	v68.quality.di_mode = 1;
	v68.queue_handle = 0x1234;
	v68.p_next = 0xbeef;
	v68.vpe_num = 3;
	v68.sub_ratio_thld = 9;
	usr68_to_vpe(&v68, &v);
	CHECK_EQ(v.fd, 0x40000001);
	CHECK_EQ(v.out_frame_buffer.addr_pa, 0x9000000);
	CHECK_EQ(v.out_frame_info.dim.w, 704);
	CHECK_EQ(v.scale.dst_rect.w, 352);
	CHECK_EQ(v.quality.di_mode, 1);
	CHECK_EQ(v.queue_handle, 0x1234);
	CHECK_EQ(v.p_next, 0xbeef);
	CHECK_EQ(v.vpe_num, 3);
	CHECK_EQ(v.sub_ratio_thld, 9);
	CHECK_EQ(v.side_info_size, 0);

	memset(&c68, 0, sizeof(c68));
	c68.scale.enable = 1;
	c68.ext_manual_v = 5;
	c68.dst_bg_dim.h = 576;
	c68.p_user_data = 0x77;
	usr68_to_capture(&c68, &c);
	CHECK_EQ(c.scale.enable, 1);
	CHECK_EQ(c.ext_manual_v, 5);
	CHECK_EQ(c.cap_method, 0);
	CHECK_EQ(c.dst_bg_dim.h, 576);
	CHECK_EQ(c.p_user_data, 0x77);

	memset(&e68, 0, sizeof(e68));
	e68.enc_type = VPUSR_ENC_TYPE_JPEG;
	e68.src_framerate = 25;
	e68.fps_ratio = 0x00010001;
	e68.jpeg.rc_mode = VPUSR_RC_MODE_VBR68;
	e68.jpeg.init_quality = 70;
	e68.jpeg.bitrate = 2048;
	e68.jpeg.src_dim.w = 1280;
	e68.queue_handle = 9;
	usr68_to_encode(&e68, &e);
	CHECK_EQ(e.jpeg.param.image_quality, 70);
	CHECK_EQ(e.jpeg.param.bitrate, 2048);
	CHECK_EQ(e.jpeg.param.src_dim.w, 1280);
	CHECK_EQ(e.jpeg.param.vbr_mode, 1);
	CHECK_EQ(e.jpeg.param.frame_rate_base, 25);
	CHECK_EQ(e.jpeg_fps_ratio, 0x00010001);
	CHECK_EQ(e.queue_handle, 9);
	e.out_bs_length = 4321;
	e.out_slice_type = 2;
	usr68_from_encode(&e, &e68);
	CHECK_EQ(e68.out_bs_length, 4321);
	CHECK_EQ(e68.out_slice_type, 2);

	memset(&dcb, 0, sizeof(dcb));
	dcb.status = 1;
	dcb.buf_type = 0x10;
	dcb.buf_type2 = 0x11;
	dcb.addr_pa2 = 0x5000;
	dcb.ddr_id = 1;
	dcb.p_user_data = 0x99;
	dcb.timestamp = 1ULL << 40;
	usr68_from_dec_cb(&dcb, &dcb68);
	CHECK_EQ(dcb68.buf_type, 0x10);
	CHECK_EQ(dcb68.addr_pa2, 0x5000);
	CHECK_EQ(dcb68.ddr_id, 1);
	CHECK_EQ(dcb68.p_user_data, 0x99);
	CHECK_EQ(dcb68.timestamp, 1ULL << 40);

	memset(&lcb, 0, sizeof(lcb));
	lcb.queue_handle = 3;
	lcb.addr_pa = 0x6000;
	lcb.wait_ms = 10;
	lcb.status = -15;
	lcb.p_user_data = 0x42;
	usr68_from_lcd_cb(&lcb, &lcb68);
	CHECK_EQ(lcb68.wait_ms, 10);
	CHECK_EQ(lcb68.addr_pa, 0x6000);
	CHECK_EQ(lcb68.status, -15);
	CHECK_EQ(lcb68.p_user_data, 0x42);
}

static void test_graph(void)
{
	vpd68_dec_entity_t *dec;
	vpd68_mjpege_entity_t *mj;
	vpd_disp_entity_t *disp;
	unsigned int h_dec, h_mj, h_disp, h_dout, in[2], out[2];
	const vpd_dec_entity_t *odec;
	const vpd_mjpege_entity_t *omj;
	const vpd_disp_entity_t *odisp;
	int len, n;
	unsigned int line, eo;

	g_start(GRAPH_DISPLAY);
	h_dec = g_entity(VPD_DEC_ENTITY_TYPE, 0x20000001, (void **)&dec);
	h_disp = g_entity(VPD_DISP_ENTITY_TYPE, 0x60000000, (void **)&disp);
	h_mj = g_entity(VPD_MJPEGE_ENTITY_TYPE, 0x33000002, (void **)&mj);
	h_dout = g_entity(VPD_DOUT_ENTITY_TYPE, 0x71000003, NULL);
	dec->pch = 5;
	dec->codec_type = 2;
	dec->max_ref_num = 3;
	disp->lcd_vch = 1;
	disp->src_rect.w = 1920;
	mj->rc.mode = VPUSR_RC_MODE_CBR68;
	mj->rc.quality = 50;
	mj->rc.src_frame_rate = 30;
	mj->rc.fps_ratio = 0x00010002;	/* 1/2 */
	mj->restart_interval = 4;
	in[0] = h_dec; out[0] = h_disp;
	g_line(0, 1, in, out);
	in[0] = h_dec; out[0] = h_mj;
	in[1] = h_mj; out[1] = h_dout;
	g_line(1, 2, in, out);

	len = vpd68_graph_out_len(gbuf, glen, work);
	/* dec +8, mjpege +4: the description grows by 12 */
	CHECK_EQ(len, (int)glen + 12);
	CHECK_EQ(vpd68_to_graph(gbuf, glen, obuf, sizeof(obuf), work), len);
	n = vpd_graph_check(obuf, len, 4096);
	CHECK_EQ(n, 4);

	eo = ((vpd_graph_t *)obuf)->entity_offs;
	CHECK_EQ(eo, h_dec);
	CHECK_EQ(oent(eo)->type, VPD_DEC_ENTITY_TYPE);
	odec = (const vpd_dec_entity_t *)(oent(eo) + 1);
	CHECK_EQ(odec->pch, 5);
	CHECK_EQ(odec->codec_type, 2);
	CHECK_EQ(odec->max_ref_num, 3);
	CHECK_EQ(odec->dec_out_mode, 0);
	eo = get32(obuf, eo + 4);
	CHECK_EQ(eo, h_disp + 8);
	odisp = (const vpd_disp_entity_t *)(oent(eo) + 1);
	CHECK_EQ(odisp->lcd_vch, 1);
	CHECK_EQ(odisp->src_rect.w, 1920);
	eo = get32(obuf, eo + 4);
	CHECK_EQ(eo, h_mj + 8);
	omj = (const vpd_mjpege_entity_t *)(oent(eo) + 1);
	CHECK_EQ(omj->rc.quality, 50);
	CHECK_EQ(omj->rc.vbr_mode, 0);
	CHECK_EQ(omj->rc.frame_rate_base, 30);
	CHECK_EQ(omj->rc.frame_rate_incr, 2);
	CHECK_EQ(omj->restart_interval, 4);
	eo = get32(obuf, eo + 4);
	CHECK_EQ(eo, h_dout + 12);
	CHECK_EQ(oent(eo)->type, VPD_DOUT_ENTITY_TYPE);
	CHECK_EQ(get32(obuf, eo + 4), 0);

	/* the links follow the entities */
	line = ((vpd_graph_t *)obuf)->line_offs;
	CHECK_EQ(get32(obuf, line), VPD_LINE_MAGIC_NUM);
	CHECK_EQ(get32(obuf, line + 16), h_dec);
	CHECK_EQ(get32(obuf, line + 20), h_disp + 8);
	line = get32(obuf, line + 4);
	CHECK_EQ(get32(obuf, line + 8), 1);
	CHECK_EQ(get32(obuf, line + 16), h_dec);
	CHECK_EQ(get32(obuf, line + 20), h_mj + 8);
	CHECK_EQ(get32(obuf, line + 24), h_mj + 8);
	CHECK_EQ(get32(obuf, line + 28), h_dout + 12);
	CHECK_EQ(get32(obuf, line + 4), 0);

	/* a line link near 4 GiB (mapped past the entities, +12) ends the walk */
	line = ((vpd_graph_t *)gbuf)->line_offs;
	put32(gbuf, line + 4, 0xfffffff0);
	CHECK_EQ(vpd68_to_graph(gbuf, glen, obuf, sizeof(obuf), work), len);
	CHECK_EQ(get32(obuf, ((vpd_graph_t *)obuf)->line_offs + 4), 0xfffffffc);
	((vpd_graph_t *)gbuf)->line_offs = 0xfffffff0;
	CHECK_EQ(vpd68_to_graph(gbuf, glen, obuf, sizeof(obuf), work), len);
	CHECK_EQ(((vpd_graph_t *)obuf)->line_offs, 0xfffffffc);

	/* a broken chain is refused */
	put32(gbuf, h_disp + 4, h_dec);
	CHECK(vpd68_graph_out_len(gbuf, glen, work) < 0);
}

static void test_pools_dout(void)
{
	vpd68_pool_size_info_t p68 = { 1, VPD_ENC_OUT_POOL, 0x100000, 0x8000000, 0x1000, 256,
				       { 29 }, 1 }, r68;
	vpd_pool_size_info_t p;
	vpd_dout_bs_t bs;
	vpd68_dout_bs_t bs68;
	vpd_get_copy_dout_t g;
	vpd68_get_copy_dout_t g68;
	vpd68_put_copy_din_t d68;
	vpd_put_copy_din_t d;

	vpd68_to_pool_info(&p68, &p);
	CHECK_EQ(p.attr, 0);
	CHECK_EQ(p.size, 0x100000);
	CHECK_EQ(p.shared_pool[0], 29);
	CHECK_EQ(p.shared_pool[1], VPD_END_POOL);
	CHECK_EQ(p.shared_pool[4], VPD_END_POOL);
	CHECK_EQ(p.add_to_ms, 1);
	memset(&r68, 0, sizeof(r68));
	vpd68_from_pool_info(&p, &r68);
	CHECK(!memcmp(&r68, &p68, sizeof(r68)));

	memset(&bs, 0, sizeof(bs));
	bs.bs_va = 0xc0001000;
	bs.bs_len = 5000;
	bs.bitstream_type = 2;
	bs.timestamp = 77;
	bs.sps_offset = 4;
	bs.intra_16_mb_num = 11;
	bs.merge_cu_num = 23;
	bs.motion_ratio = 6;
	vpd68_from_dout_bs(&bs, &bs68);
	CHECK_EQ(bs68.bs_va, 0xc0001000);
	CHECK_EQ(bs68.bs_len, 5000);
	CHECK_EQ(bs68.bitstream_type, 2);
	CHECK_EQ(bs68.timestamp, 77);
	CHECK_EQ(bs68.sps_offset, 4);
	CHECK_EQ(bs68.mb_cu[0], 11);
	CHECK_EQ(bs68.mb_cu[12], 23);
	CHECK_EQ(bs68.motion_ratio, 6);

	memset(&g68, 0, sizeof(g68));
	g68.channel_fd.id = 2;
	g68.bs_buf = 0x10000;
	g68.bs_buf_len = 4096;
	vpd68_to_get_copy_dout(&g68, &g);
	CHECK_EQ(g.channel_fd.id, 2);
	CHECK_EQ(g.bs_buf, 0x10000);
	CHECK_EQ(g.bs_buf_len, 4096);
	g.retval = -2;
	g.bs = bs;
	vpd68_from_get_copy_dout(&g, &g68);
	CHECK_EQ(g68.priv[0], -2);
	CHECK_EQ(g68.dout_buf.bs.bs_len, 5000);
	CHECK_EQ(g68.bs_buf, 0x10000);

	memset(&d68, 0, sizeof(d68));
	d68.bs_len = 900;
	d68.din_buf.bs.va = 0xd000;
	d68.din_buf.bs.size = 2000;
	d68.ap_timestamp = 555;
	d68.user_flag = 3;
	vpd68_to_put_copy_din(&d68, &d);
	CHECK_EQ(d.bs_len, 900);
	CHECK_EQ(d.din_buf.va, 0xd000);
	CHECK_EQ(d.din_buf.total, 2000);
	CHECK_EQ(d.din_buf.ap_timestamp, 555);
	CHECK_EQ(d.din_buf.user_flag, 3);
	d.din_buf.fail_job_count = 2;
	vpd68_from_put_copy_din(&d, &d68);
	CHECK_EQ(d68.din_buf.bs.fail_job_count, 2);
}

static unsigned int au_le32(const unsigned char *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (unsigned int)p[3] << 24;
}

/* /proc/audio/au_info into the platform info's audio part, as the vendor */
static void test_au_info(void)
{
	static unsigned char si[VPD68_SYS_INFO_SIZE];
	char text[] =
		"|[Description]\n"
		"|  sample rate bit[6:0]: 8k/16k/22.05k/32k/44.1k/48k\n"
		"|  sample size bit[1:0]: 8bit/16bit\n"
		"|  channels bit[1:0]: mono/stereo\n"
		"|\n"
		"|In/Out vch# chip# ssp# Group SampleRate SampleSize Channels EncType Description\n"
		"-----------------------------------------------------------------------\n"
		"      0    0     0     0     0       0x04       0x02     0x01    0x07 Record\n"
		"      0    1     0     0     0       0x04       0x02     0x01    0x07 Record\n"
		"      0    2     0     4     0       0x40       0x02     0x02    0x07 ADDA301\n"
		"      1    0     0     0     0       0x04       0x02     0x01    0x07 Front-End DAC\n"
		"      1    1     1     7     0       0x40       0x02     0x02    0x27 HDMI\n"
		"\n";
	const unsigned char *g = si + VPD68_AU_GRAB_OFF, *r = si + VPD68_AU_RENDER_OFF;

	memset(si, 0x55, sizeof(si));
	vpd68_au_info_build(si, text);
	CHECK(au_le32(g) == 0 && au_le32(g + 4) == 2048 && au_le32(g + 8) == 4);
	CHECK(au_le32(g + 12) == 2 && au_le32(g + 16) == 1 && au_le32(g + 20) == 7);
	CHECK(au_le32(g + 24) == 0 && au_le32(g + 28) == 0 && au_le32(g + 68) == 0);
	CHECK(!strcmp((const char *)g + 32, "Record"));
	CHECK(au_le32(g + 84) == 1 && au_le32(g + 84 + 68) == 1);
	/* a new SSP: the next group, its index from 0 */
	g += 2 * 84;
	CHECK(au_le32(g) == 2 && au_le32(g + 24) == 4 && au_le32(g + 28) == 1 &&
	      au_le32(g + 68) == 0 && au_le32(g + 16) == 2);
	CHECK((au_le32(si + VPD68_AU_GRAB_OFF + 3 * 84) & 0x3ff) == 0x3ff);
	CHECK(au_le32(si + VPD68_AU_GRAB_OFF + 3 * 84 + 4) == 0);
	CHECK(au_le32(r) == 0 && au_le32(r + 8) == 4 && !strcmp((const char *)r + 32, "Front-End DAC"));
	CHECK(au_le32(r + 84) == (1 | 1 << 10) && au_le32(r + 84 + 24) == 7 &&
	      au_le32(r + 84 + 28) == 1 && au_le32(r + 84 + 20) == 7);
	CHECK((au_le32(r + 2 * 84) & 0x3ff) == 0x3ff);
	CHECK((au_le32(si + VPD68_AU_RENDER_OFF + 31 * 84) & 0x3ff) == 0x3ff);
	/* nothing there: all unused */
	text[0] = 0;
	vpd68_au_info_build(si, text);
	CHECK((au_le32(si + VPD68_AU_GRAB_OFF) & 0x3ff) == 0x3ff && au_le32(si + VPD68_AU_GRAB_OFF + 4) == 0);
}

/* VPD_UPDATE_ENTITY_SETTING: the SDK's header (graph id, then the channel) into NA51103's */
static void test_clr_win(void)
{
	vpd68_clr_win_t s;
	vpd_clr_win_t d;

	memset(&s, 0, sizeof(s));
	s.in_width = 64;
	s.in_height = 32;
	s.in_fmt = 0x10;
	s.in_buf = 0x1234000;
	s.lcd_vch = 0;
	s.out_x = 960;
	s.out_y = 540;
	s.out_width = 960;
	s.out_height = 540;
	s.mode = 1;
	vpd68_to_clr_win(&s, &d);
	CHECK(offsetof(vpd68_clr_win_t, mode) == 36 && offsetof(vpd68_clr_win_t, channel_fd) == 44);
	CHECK(d.in_width == 64 && d.in_height == 32 && d.in_fmt == 0x10 && d.in_buf == 0x1234000);
	CHECK(d.out_x == 960 && d.out_height == 540 && d.mode == 1 && d.lcd_vch == 0);
}

static void test_update_head(void)
{
	vpd_update_entity_t u;
	unsigned int w[6] = { 0x10001, 2, 0x10001, 0, 0, 0 };

	memset(&u, 0x5a, sizeof(u));
	memcpy((char *)&u + offsetof(vpd_update_entity_t, channel_fd), w, sizeof(w));
	vpd68_to_update_head(&u);
	CHECK(u.channel_fd.line_idx == 2 && u.channel_fd.id == 0x10001 && u.id == 0x10001);
	CHECK(u.channel_fd.entity_fd == 0 && u.channel_fd.gs_ver_id == 0 && u.magic == 0x5a5a5a5a);
}

int main(void)
{
	test_sizes();
	test_common();
	test_h26x();
	test_triggers();
	test_graph();
	test_pools_dout();
	test_au_info();
	test_update_head();
	test_clr_win();
	TEST_DONE();
}
