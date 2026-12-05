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

	CHECK_EQ(hd_common_uninit(), HD_OK);
	printf("common_test: %s (%d failures)\n", test_failures ? "FAIL" : "ok", test_failures);
	return test_failures != 0;
}
