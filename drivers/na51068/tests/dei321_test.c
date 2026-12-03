// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_dei321_drv: the configuration's fields to list
 * commands, against what the vendor's dei321_drv.ko put in its list for
 * the same job (recorded under qemu-bench's engine trace, di_selftest's
 * every-field job), the formats from the job types, linking, utilization.
 */
#include "host.h"
#include "../dei321_drv/dei321_logic.h"

/* the vendor's list for di_selftest's st_cfg_all(seed 1): register, value */
static const u32 vendor_all[][2] = {
	{ 0x004, 0x00000555 },
	{ 0x008, 0x00000116 },
	{ 0x030, 0x00000ae5 },
	{ 0x034, 0xe8c39e79 },
	{ 0x038, 0x7c57320d },
	{ 0x03c, 0x10ebc6a1 },
	{ 0x040, 0xa47f5a35 },
	{ 0x044, 0x3813eec9 },
	{ 0x048, 0xcca7825d },
	{ 0x04c, 0x603b16f1 },
	{ 0x050, 0x0000fa85 },
	{ 0x054, 0xd8633e19 },
	{ 0x058, 0x00036641 },
	{ 0x070, 0x941ffad5 },
	{ 0x074, 0x2200fdd8 },
	{ 0x078, 0x1bb691c7 },
	{ 0x07c, 0x946f4a25 },
	{ 0x080, 0x08030eb9 },
	{ 0x084, 0x0c97024d },
	{ 0x088, 0x002b06e1 },
	{ 0x08c, 0x44bf0a75 },
	{ 0x0a0, 0x00000053 },
	{ 0x0a4, 0x000202aa },
	{ 0x0a8, 0x007e5934 },
	{ 0x0ac, 0x0000c803 },
	{ 0x0b0, 0x003712ed },
	{ 0x0b4, 0x0000815c },
	{ 0x0b8, 0x3a150002 },
	{ 0x0bc, 0x0ea9845f },
	{ 0x0c0, 0x003d18f3 },
	{ 0x0c4, 0x00000702 },
	{ 0x0c8, 0x00000f00 },
	{ 0x110, 0x14af0a65 },
	{ 0x114, 0x08431ef9 },
	{ 0x118, 0x1cd7128d },
	{ 0x11c, 0x106b0621 },
	{ 0x120, 0x04ff1ab5 },
	{ 0x124, 0x18930e49 },
	{ 0x128, 0x0c2702dd },
	{ 0x12c, 0x00bb1671 },
	{ 0x130, 0x144f0a05 },
	{ 0x134, 0x08e31e99 },
	{ 0x138, 0x1c77122d },
	{ 0x13c, 0x100b06c1 },
	{ 0x150, 0x07c00000 },
	{ 0x154, 0x07c10000 },
	{ 0x158, 0x07c20000 },
	{ 0x15c, 0x07c30000 },
	{ 0x160, 0x07c40000 },
	{ 0x164, 0x07c50000 },
	{ 0x168, 0x07c60000 },
	{ 0x16c, 0x07c70000 },
	{ 0x170, 0x07c80000 },
	{ 0x174, 0x07c90000 },
	{ 0x178, 0x07ca0000 },
	{ 0x17c, 0x07cb0000 },
	{ 0x190, 0x00000039 },
};

static void cfg_all(struct dei321_config_s *c, u8 seed)
{
	u8 *p = (u8 *)&c->glb_ctl;
	size_t i;

	memset(c, 0, sizeof(*c));
	c->src_type = SRC_TYPE_YUV422_INTER;
	c->des_type = DES_TYPE_YUV420_YC;
	c->ref_type = REF_TYPE_YUV422_INTER;
	for (i = 0; i < offsetof(struct dei321_config_s, job_status) -
		    offsetof(struct dei321_config_s, glb_ctl); i++)
		p[i] = (u8)(seed + i * 37);
	for (i = 0; i < sizeof(c->dma_param) / 4; i++)
		((u32 *)&c->dma_param)[i] = 0x07c00000 + i * 0x10000;
}

static void test_layout(void)
{
	if (sizeof(void *) == 4) {	/* the ARM layout; pointers grow on a 64-bit host */
		CHECK_EQ(sizeof(struct dei321_config_s), 276);
		CHECK_EQ(offsetof(struct dei321_job_list_s, callback), 8);
		CHECK_EQ(offsetof(struct dei321_job_list_s, drv_job_list), 20);
	}
	CHECK_EQ(offsetof(struct dei321_config_s, glb_ctl), 12);
	CHECK_EQ(offsetof(struct dei321_config_s, gmm_param), 32);
	CHECK_EQ(offsetof(struct dei321_config_s, tmnr_param), 80);
	CHECK_EQ(offsetof(struct dei321_config_s, di_param), 118);
	CHECK_EQ(offsetof(struct dei321_config_s, roi_param), 160);
	CHECK_EQ(offsetof(struct dei321_config_s, dma_param), 208);
	CHECK_EQ(offsetof(struct dei321_config_s, boundary_param), 256);
	CHECK_EQ(offsetof(struct dei321_config_s, job_status), 260);
	CHECK_EQ(offsetof(struct dei321_config_s, config_list), 264);
}

static void test_vendor_list(void)
{
	struct dei321_config_s c;
	u32 cmd[DEI321_JOB_CMDS * 2];
	unsigned int n, i;

	cfg_all(&c, 1);
	dei321_set_formats(&c);
	n = dei321_job_cmds(&c, cmd);
	CHECK_EQ(n, 2 * (sizeof(vendor_all) / sizeof(vendor_all[0])));
	CHECK(n + 2 <= DEI321_JOB_CMDS * 2);
	for (i = 0; i < n / 2 && i < sizeof(vendor_all) / sizeof(vendor_all[0]); i++) {
		CHECK_EQ(cmd[2 * i + 1], DEI321_CMD_WRITE(vendor_all[i][0]));
		if (vendor_all[i][0] == 0x0c8)	/* the vendor's FCS bits: not copied */
			continue;
		if (cmd[2 * i] != vendor_all[i][1])
			fprintf(stderr, "reg 0x%03x: 0x%08x, vendor 0x%08x\n", vendor_all[i][0],
				cmd[2 * i], vendor_all[i][1]);
		CHECK_EQ(cmd[2 * i], vendor_all[i][1]);
	}
}

static void test_formats(void)
{
	static const u8 want[DES_TYPE_MAX][3] = {
		{ 0, 0, 0 }, { 2, 0, 0 }, { 0, 0, 1 }, { 0, 1, 0 }, { 2, 1, 0 }, { 0, 1, 1 },
	};
	struct dei321_config_s c;
	u32 cmd[DEI321_JOB_CMDS * 2];
	int t;

	for (t = 0; t < DES_TYPE_MAX; t++) {
		memset(&c, 0, sizeof(c));
		c.des_type = t;
		c.src_type = SRC_TYPE_YUV422_INTER;
		dei321_set_formats(&c);
		CHECK_EQ(c.glb_ctl.des_format, want[t][0]);
		CHECK_EQ(c.glb_ctl.des_yuv420, want[t][1]);
		CHECK_EQ(c.glb_ctl.dst_yc_compression_en, want[t][2]);
		CHECK_EQ(c.glb_ctl.src_format, 1);
		dei321_job_cmds(&c, cmd);
		/* 0x008: the vendor's list for the three types di_selftest uses */
		if (t == 0)
			CHECK_EQ(cmd[2], 0x04);
		if (t == 2)
			CHECK_EQ(cmd[2], 0x06);
		if (t == 4)
			CHECK_EQ(cmd[2], 0x184);
	}
	/* out-of-range types leave the fields alone */
	memset(&c, 0, sizeof(c));
	c.src_type = 7;
	c.des_type = 9;
	c.glb_ctl.src_format = 3;
	c.glb_ctl.des_format = 1;
	dei321_set_formats(&c);
	CHECK_EQ(c.glb_ctl.src_format, 3);
	CHECK_EQ(c.glb_ctl.des_format, 1);
}

/* a kflow_di job as the vendor's put it in a list (D1, PMMB on) */
static void test_kflow_job(void)
{
	struct dei321_config_s c;
	u32 cmd[DEI321_JOB_CMDS * 2];
	unsigned int n, i;

	memset(&c, 0, sizeof(c));
	c.src_type = SRC_TYPE_YUV422_INTER;
	c.ref_type = REF_TYPE_YUV422_INTER;
	c.glb_ctl.spdi_en = 1;
	c.glb_ctl.ch0_en = 1;
	c.glb_ctl.pmmb_en = 1;
	c.di_param.top_motion_en = c.di_param.bot_motion_en = c.di_param.auto_th_en = 1;
	c.di_param.strong_md_en = c.di_param.mmb_en = c.di_param.smb_en = 1;
	c.di_param.emb_en = c.di_param.lmb_en = c.di_param.corner_detect_en = 1;
	c.di_param.di_gmm_motion_en = 1;
	c.di_param.strong_edge = 40;
	c.di_param.strong_md_th = 40;
	c.di_param.md_th = 10;
	c.di_param.line_admit = 4;
	c.di_param.lmb_th = 6;
	c.di_param.mmb_th = 16;
	c.di_param.smb_th = 4;
	c.di_param.emb_th = 8;
	c.di_param.ela_h_th = 60;
	c.di_param.ela_l_th = 20;
	c.di_param.mmb_scene_change_en = 1;
	c.di_param.mmb_scene_change_th = 1080;
	dei321_set_formats(&c);
	n = dei321_job_cmds(&c, cmd);
	CHECK_EQ(n, 114);
	for (i = 0; i < n; i += 2) {
		switch (cmd[i + 1] & 0xfff) {
		case 0x004: CHECK_EQ(cmd[i], 0x10a); break;
		case 0x008: CHECK_EQ(cmd[i], 0x14); break;
		case 0x0a4: CHECK_EQ(cmd[i], 0x3ff); break;
		case 0x0a8: CHECK_EQ(cmd[i], 0x000a2828); break;
		case 0x0ac: CHECK_EQ(cmd[i], 0x604); break;
		case 0x0b0: CHECK_EQ(cmd[i], 0x00080410); break;
		case 0x0b4: CHECK_EQ(cmd[i], 0x143c); break;
		case 0x0b8: CHECK_EQ(cmd[i], 0x04380004); break;
		}
	}
}

static void test_link(void)
{
	u32 c[2];

	dei321_job_link(c, 0x04d80200);
	CHECK_EQ(c[0], 0xd8020000);
	CHECK_EQ(c[1], 0x20000004);
	dei321_job_link(c, 0);
	CHECK_EQ(c[0], 1);
	CHECK_EQ(c[1], 0);
}

static void test_util(void)
{
	struct dei321_util u = { 0 };

	dei321_util_fire(&u, 1000);
	dei321_util_done(&u, 1100, 100);	/* 1 s of a window: not closed */
	CHECK_EQ(u.percent, 0);
	CHECK_EQ(u.busy, 100);
	dei321_util_fire(&u, 1400);
	dei321_util_done(&u, 1500, 100);	/* 5 s, 2 s busy */
	CHECK_EQ(u.percent, 40);
	CHECK_EQ(u.win_start, 0);
}

int main(void)
{
	test_layout();
	test_vendor_list();
	test_formats();
	test_kflow_job();
	test_link();
	test_util();
	TEST_DONE();
}
