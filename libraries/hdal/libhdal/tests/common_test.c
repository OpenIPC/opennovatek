// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Host test: hd_common: pool table encoding, block handles and pool names,
 * frame sizes, path ids, the version check. Expected values are the
 * NA51103 vendor library's.
 */
#include <string.h>

#include "fake_sys.h"
#include "hdal.h"
#include "hdal_int.h"
#include "kapi.h"

/* a pool's layout, its blocks in use, trigger checks, extended pools, DMA copies */
static void pools_test(void)
{
	HD_COMMON_MEM_LAYOUT_ATTR la[2] = { { 0x10000, 2, 0 }, { 0x20000, 1, 0x8000 } };
	HD_COMMON_MEM_LAYOUT_ATTR bad[2] = { { 0x20000, 1, 0 }, { 0x10000, 2, 0 } };
	HD_COMMON_MEM_BUF_INFO bi[4];
	HD_COMMON_MEM_INIT_CONFIG cfg;
	UINT32 chk[3];
	INT32 nr;
	int i;

	CHECK_EQ(hd_common_pool_layout(HD_COMMON_MEM_DISP_DEC_IN_POOL, 2, bad, 0), HD_ERR_NG);
	la[1].range = 0xb000;	/* more than a third */
	CHECK_EQ(hd_common_pool_layout(HD_COMMON_MEM_DISP_DEC_IN_POOL, 2, la, 0), HD_ERR_NG);
	la[1].range = 0x8000;
	CHECK_EQ(fk.nr_layout, 0);
	CHECK_EQ(hd_common_pool_layout(HD_COMMON_MEM_COMMON_POOL, 2, la, 0), HD_OK);
	CHECK_EQ(fk.nr_layout, 0);	/* the common pool: nothing sent */
	CHECK_EQ(hd_common_pool_layout(HD_COMMON_MEM_DISP_DEC_IN_POOL, 2, la, 0), HD_OK);
	CHECK_EQ(fk.nr_layout, 1);
	CHECK(!strcmp(fk.layout.pool_name, "disp_dec_in_ddr0"));
	CHECK_EQ(fk.layout.layout_attr_nr, 2);
	CHECK_EQ(fk.layout_attr[1].size, 0x20000);
	CHECK_EQ(fk.layout_attr[1].range, 0x8000);
	CHECK_EQ(hd_common_pool_layout(HD_COMMON_MEM_DISP_DEC_IN_POOL, 0, NULL, 1), HD_OK);
	CHECK_EQ(fk.layout.user_del_layout, 1);

	nr = 4;
	CHECK_EQ(hd_common_get_pool_usedbuf_info(HD_COMMON_MEM_USER_BLK, &nr, bi), HD_OK);
	CHECK_EQ(nr, 2);
	CHECK(!strcmp(fk.usedbuf_pool, "user_blk_ddr0"));
	CHECK_EQ(bi[1].phy_addr, 0x12010000);
	CHECK_EQ(bi[1].buf_size, 0x10000);
	nr = 1;
	CHECK_EQ(hd_common_get_pool_usedbuf_info(HD_COMMON_MEM_USER_BLK, &nr, NULL), HD_ERR_NG);
	CHECK_EQ(hd_common_get_pool_usedbuf_info(HD_COMMON_MEM_USER_BLK, NULL, bi), HD_ERR_NG);
	nr = 3;
	CHECK_EQ(hd_common_get_pool_usedbuf_info(HD_COMMON_MEM_COMMON_POOL, &nr, bi), HD_OK);
	CHECK_EQ(nr, 3);

	CHECK_EQ(hd_common_set_chk_trigger_buf(16, 0, 0), HD_ERR_NG);
	CHECK_EQ(hd_common_set_chk_trigger_buf(3, 2, 0), HD_ERR_NG);
	CHECK_EQ(hd_common_set_chk_trigger_buf(3, 1, 0), HD_OK);
	chk[0] = 3;
	CHECK_EQ(hd_common_get_chk_trigger_buf(chk), HD_OK);
	CHECK_EQ(chk[1], 1);
	CHECK_EQ(chk[2], 0);

	/* extended pools */
	CHECK_EQ(common_set_extended_pool(HD_COMMON_MEM_USER_BLK, "X"), HD_ERR_NOT_ALLOW);
	CHECK_EQ(common_set_extended_pool(HD_COMMON_MEM_GFX_POOL, "X"), HD_ERR_NOT_ALLOW);
	CHECK_EQ(common_set_extended_pool(0x30, "HD_COMMON_MEM_ENC_INFO_POOL"), HD_OK);
	CHECK_EQ(common_set_extended_pool(0x31, "OTHER"), HD_OK);
	CHECK_EQ(common_get_extended_pool_type_idx(0x31), 1);
	CHECK_EQ(common_set_extended_pool(0x31, "OTHER2"), HD_OK);	/* renamed in place */
	CHECK_EQ(common_get_extended_pool_type_idx(0x31), 1);
	for (i = 0; i < 8; i++)
		CHECK_EQ(common_set_extended_pool(0x40 + i, "T"), HD_OK);
	CHECK_EQ(common_set_extended_pool(0x48, "T"), HD_ERR_NOT_AVAIL);
	for (i = 0; i < 8; i++)
		CHECK_EQ(common_remove_extended_pool_type(0x40 + i), HD_OK);
	CHECK_EQ(common_remove_extended_pool_type(0x40), HD_OK);	/* the vendor's: the slot keeps the type */
	CHECK_EQ(common_get_extended_pool_type_idx(0x40), 2);
	CHECK_EQ(common_remove_extended_pool_type(0x77), HD_ERR_NOT_FOUND);
	CHECK_EQ(common_get_extended_pool_type_idx(0x77), -1);
	/* mem_init: the encoder's info pool goes to the encoder, the other extended one nowhere */
	fk.mem_init = 0;
	memset(&cfg, 0, sizeof(cfg));
	cfg.pool_info[0].type = HD_COMMON_MEM_COMMON_POOL;
	cfg.pool_info[0].blk_size = 0x100000;
	cfg.pool_info[0].blk_cnt = 1;
	cfg.pool_info[0].start_addr = 0x11800000;
	cfg.pool_info[1].type = 0x30;
	cfg.pool_info[1].blk_size = 0x10000;
	cfg.pool_info[1].blk_cnt = 2;
	cfg.pool_info[1].start_addr = 0x11900000;
	cfg.pool_info[2].type = 0x31;
	cfg.pool_info[2].blk_size = 0x10000;
	cfg.pool_info[2].blk_cnt = 1;
	cfg.pool_info[2].start_addr = 0x11920000;
	cfg.pool_info[3].type = 0x32;	/* not registered: a pool of its own */
	cfg.pool_info[3].blk_size = 0x10000;
	cfg.pool_info[3].blk_cnt = 1;
	cfg.pool_info[3].start_addr = 0x11930000;
	fk.nr_info = 0;
	CHECK_EQ(hd_common_mem_init(&cfg), HD_OK);
	CHECK_EQ(fk.nr_info, 2);
	CHECK_EQ(fk.info_bufs[1].addr_pa, 0x11910000);
	CHECK_EQ(fk.info_bufs[1].size, 0x10000);
	CHECK_EQ(fk.mem.pool_info[1].type, 0x32);
	CHECK_EQ(fk.mem.pool_info[2].size, 0);
	common_remove_extended_pool_type(0x30);
	common_remove_extended_pool_type(0x31);

	/* DMA copy in the (fake) HDAL memory */
	for (i = 0; i < 256; i++)
		fake_mem[i] = (unsigned char)(i * 7);
	CHECK_EQ(hd_common_dmacopy(DDR_ID0, FAKE_MEM_BASE, DDR_ID0, FAKE_MEM_BASE + 0x1000, 256), HD_OK);
	CHECK_EQ(fk.dma[0], 0);
	CHECK_EQ(fk.dma[1], FAKE_MEM_BASE + 0x1000);
	CHECK_EQ(fk.dma[3], FAKE_MEM_BASE);
	CHECK_EQ(fk.dma[4], 256);
	CHECK(!memcmp(fake_mem, fake_mem + 0x1000, 256));
	CHECK_EQ(hd_common_dmacopy(DDR_ID0, FAKE_MEM_BASE, DDR_ID0, FAKE_MEM_BASE + 0x1000, 100), HD_ERR_SYS);
}

/*
 * Two processes sharing one HDAL: the first registers (no share yet), a
 * second with the share flag and a registered pid comes up without the
 * environment update and without releasing graphs.
 */
static void share_test(void)
{
	UINT32 v = 9, shared = 9;
	int env, ioc;

	fk.pids = 0;
	fk.share_flag = 0;
	/* not opened yet: not shared, flag 0 */
	CHECK_EQ(hd_common_get_checkvpd(&v), HD_OK);
	CHECK_EQ(v, 0);
	CHECK_EQ(hd_common_check_pid(0, &shared), HD_OK);
	CHECK_EQ(shared, 0);
	/* the first process */
	CHECK_EQ(hd_common_share_init(1), HD_OK);
	CHECK_EQ(fk.share_flag, 1);
	env = fk.nr_env;
	CHECK_EQ(hd_common_init(0), HD_OK);
	CHECK_EQ(fk.pids, 1);
	CHECK(fk.nr_env > env);			/* a first process updates the environment */
	CHECK_EQ(hd_common_check_pid(0, &shared), HD_OK);
	CHECK_EQ(shared, 1);			/* itself: registered */
	CHECK_EQ(hd_common_uninit(), HD_OK);
	CHECK_EQ(fk.pids, 0);
	/* a second process: another one is registered */
	fk.pids = 1;
	CHECK_EQ(hd_common_share_init(1), HD_OK);
	CHECK_EQ(hd_common_get_checkvpd(&v), HD_OK);
	CHECK_EQ(v, 1);
	env = fk.nr_env;
	ioc = fk.nr_ioctls;
	CHECK_EQ(hd_common_init(0), HD_OK);
	CHECK_EQ(fk.pids, 2);
	CHECK_EQ(fk.nr_env, env);		/* no environment update */
	CHECK(fk.nr_ioctls - ioc < 20);
	CHECK_EQ(hd_common_init(0), HD_OK);	/* nested */
	CHECK_EQ(hd_common_uninit(), HD_OK);
	CHECK_EQ(fk.pids, 2);
	CHECK_EQ(hd_common_uninit(), HD_OK);
	CHECK_EQ(fk.pids, 1);
	/* without the share call a process is a first one */
	fk.share_flag = 0;
	env = fk.nr_env;
	CHECK_EQ(hd_common_init(0), HD_OK);
	CHECK(fk.nr_env > env);
	CHECK_EQ(hd_common_uninit(), HD_OK);
	CHECK_EQ(fk.pids, 1);
}

int main(void)
{
	HD_COMMON_MEM_INIT_CONFIG cfg;
	HD_COMMON_MEM_VB_BLK blk;
	HD_VIDEO_FRAME f;
	char name[48];

	/* gmlib version mismatch: refused */
	fk.version = 0x010d;
	CHECK_EQ(hd_common_init(1), HD_ERR_NG);
	fk.version = 0;
	CHECK_EQ(hd_common_init(1), HD_OK);

	memset(&cfg, 0, sizeof(cfg));
	cfg.pool_info[0].type = HD_COMMON_MEM_COMMON_POOL;
	cfg.pool_info[0].blk_size = 0x200000;
	cfg.pool_info[0].blk_cnt = 3;
	cfg.pool_info[0].start_addr = 0x11800000;
	cfg.pool_info[1].type = HD_COMMON_MEM_DISP0_FB_POOL;
	cfg.pool_info[1].blk_size = 0x800000;
	cfg.pool_info[1].blk_cnt = 1;
	cfg.pool_info[1].start_addr = 0x11e00000;
	cfg.pool_info[2].type = HD_COMMON_MEM_DISP_DEC_IN_POOL;
	cfg.pool_info[2].blk_size = 0x100000;
	cfg.pool_info[2].blk_cnt = 1;
	cfg.pool_info[2].start_addr = 0x12600000;
	cfg.pool_info[2].shared_pool[0] = HD_COMMON_MEM_DISP_DEC_OUT_POOL;
	CHECK_EQ(hd_common_mem_init(&cfg), HD_OK);
	CHECK(fk.mem_init);
	CHECK_EQ(fk.mem.pool_info[0].type, VPD_POOL_COMMON);
	CHECK_EQ(fk.mem.pool_info[0].attr, HD_COMMON_MEM_COMMON_POOL);
	CHECK_EQ(fk.mem.pool_info[0].size, 0x600000);
	CHECK_EQ(fk.mem.pool_info[0].add_to_ms, 1);
	CHECK_EQ(fk.mem.pool_info[0].shared_pool[0], VPD_POOL_END);
	CHECK_EQ(fk.mem.pool_info[1].type, HD_COMMON_MEM_DISP0_FB_POOL);	/* user types kept */
	CHECK_EQ(fk.mem.pool_info[1].add_to_ms, 0);
	CHECK_EQ(fk.mem.pool_info[2].type, VPD_POOL_DISP_DEC_IN);
	CHECK_EQ(fk.mem.pool_info[2].shared_pool[0], VPD_POOL_DISP_DEC_OUT);
	CHECK_EQ(fk.mem.pool_info[2].shared_pool[1], VPD_POOL_END);
	CHECK_EQ(fk.mem.pool_info[3].size, 0);
	CHECK_EQ(fk.mem.ddr_info[1], 0x11800000);
	CHECK_EQ(fk.mem.ddr_info[2], 0x40000000);
	/* misaligned pool start: refused (on a kernel whose pools are not laid yet) */
	fk.mem_init = 0;
	cfg.pool_info[0].start_addr = 0x11800010;
	CHECK_EQ(hd_common_mem_init(&cfg), HD_ERR_NOT_AVAIL);

	/* pool names */
	hd_chip_pool_name(HD_COMMON_MEM_COMMON_POOL, 0, name, sizeof(name));
	CHECK(!strcmp(name, "common_ddr0"));
	hd_chip_pool_name(HD_COMMON_MEM_DISP3_CAP_OUT_POOL, 1, name, sizeof(name));
	CHECK(!strcmp(name, "disp3_cap_out_ddr1"));
	hd_chip_pool_name(HD_COMMON_MEM_USER_BLK, 0, name, sizeof(name));
	CHECK(!strcmp(name, "user_blk_ddr0"));
	hd_chip_pool_name(HD_COMMON_MEM_OSG_POOL, 0, name, sizeof(name));
	CHECK(!strcmp(name, "osg_ddr0"));
	hd_chip_pool_name(HD_COMMON_MEM_GFX_POOL, 0, name, sizeof(name));
	CHECK(!strcmp(name, "Pool_type_104_ddr0"));

	/* block handle = pa | ddr */
	blk = hd_common_mem_get_block(HD_COMMON_MEM_USER_BLK, 4096, DDR_ID1);
	CHECK_EQ(blk, 0x20000001);
	CHECK(!strcmp(fk.last_pool, "user_blk_ddr1"));
	CHECK_EQ(hd_common_mem_blk2pa(blk), 0x20000000);
	CHECK_EQ(hd_common_mem_get_block(HD_COMMON_MEM_USER_BLK, 0, DDR_ID0), HD_COMMON_MEM_VB_INVALID_BLK);
	/* a block not 256-byte aligned cannot carry its DDR: refused and given back */
	fk.ms_alloc_pa = 0x20000080;
	fk.nr_ms_free = 0;
	CHECK_EQ(hd_common_mem_get_block(HD_COMMON_MEM_USER_BLK, 4096, DDR_ID0), HD_COMMON_MEM_VB_INVALID_BLK);
	CHECK_EQ(fk.nr_ms_free, 1);
	fk.ms_alloc_pa = 0;

	/* frame sizes */
	memset(&f, 0, sizeof(f));
	f.sign = MAKEFOURCC('V', 'F', 'R', 'M');
	f.dim.w = 1920;
	f.dim.h = 1080;
	f.pxlfmt = HD_VIDEO_PXLFMT_YUV420;
	CHECK_EQ(hd_common_mem_calc_buf_size(&f), 1920 * 1080 * 3 / 2);
	f.pxlfmt = HD_VIDEO_PXLFMT_YUV422_ONE;
	CHECK_EQ(hd_common_mem_calc_buf_size(&f), 1920 * 1080 * 2);
	f.pxlfmt = HD_VIDEO_PXLFMT_YUV420_MB2;
	CHECK_EQ(hd_common_mem_calc_buf_size(&f), 1920 * 1088 * 3 / 2);

	/* port ids */
	CHECK_EQ(HD_VIDEOPROC_3_OUT_2, 0x24030003);
	CHECK_EQ(HD_VIDEOOUT_0_CTRL, 0x2100ffff);
	CHECK_EQ(HD_AUDIODEC_0_IN_20, HD_AUDIODEC_IN(0, 10));	/* the vendor's quirk, kept */

	pools_test();
	CHECK_EQ(hd_common_uninit(), HD_OK);
	CHECK_EQ(fk.pids, 0);
	share_test();
	printf("common_test: %s (%d failures)\n", test_failures ? "FAIL" : "ok", test_failures);
	return test_failures != 0;
}
