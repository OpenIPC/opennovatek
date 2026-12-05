// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * hdal-common: the hd_common calls NA51103 has, one by one, every result
 * printed ("R name value..."), to compare two HDAL libraries on one board:
 * pools and blocks, DMA copies checked by the CPU, a pool's own layout and
 * its blocks in use, the extended pools (the encoder's info pool), the
 * trigger buffer checks, and two processes sharing one HDAL.
 *
 *   hdal-common -i -s -w 30     first process: lay the pools (-i), share
 *                               (-s: hd_common_share_init(1) first), run the
 *                               tests, write two block addresses to
 *                               /tmp/hdal-common.pa, wait up to 30 s for a
 *                               second process to mark the user block
 *   hdal-common -c              second process: share_init(1), init (it
 *                               should share), read the first's user block
 *                               and the common block it filled, copy it by
 *                               DMA into a block of its own, mark the user
 *                               block, show the pool's blocks in use, exit
 *   hdal-common -c -n           the same without share_init (a process of
 *                               its own: it releases the first's graphs)
 *   -q                          fewer lines
 *
 * Only the public API is used.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include "hdal.h"

#define KB		1024u
#define PA_FILE		"/tmp/hdal-common.pa"
#define ENC_INFO_TYPE	0x30	/* an extended pool type (libvendor_media registers its own) */
#define OTHER_TYPE	0x31

static struct {
	int init, share, child, noshare, quiet;
	unsigned int wait_s;
} opt;

#define R(name, fmt, ...)	printf("R %s " fmt "\n", name, ##__VA_ARGS__)

struct nvtmem_hdal_base {
	uintptr_t ddr_id[8];
	uintptr_t base[8];
	unsigned long size[8];
};
#define NVTMEM_GET_DTS_HDAL_BASE	_IOR('M', 8, struct nvtmem_hdal_base)

static const struct {
	HD_COMMON_MEM_POOL_TYPE type;
	UINT32 blk_kb, cnt;
} pools[] = {
	{ HD_COMMON_MEM_COMMON_POOL, 1024, 4 },
	{ HD_COMMON_MEM_DISP0_IN_POOL, 512, 1 },	/* the pool whose layout is set */
	{ (HD_COMMON_MEM_POOL_TYPE)ENC_INFO_TYPE, 64, 2 },
	{ (HD_COMMON_MEM_POOL_TYPE)OTHER_TYPE, 64, 1 },
	{ HD_COMMON_MEM_USER_BLK, 4096, 1 },
};

static int lay_pools(void)
{
	HD_COMMON_MEM_INIT_CONFIG cfg;
	struct nvtmem_hdal_base hb;
	UINTPTR next;
	unsigned int i;
	int fd;

	memset(&hb, 0, sizeof(hb));
	fd = open("/dev/nvtmem0", O_RDWR);
	if (fd < 0 || ioctl(fd, NVTMEM_GET_DTS_HDAL_BASE, &hb) < 0) {
		printf("hdal-common: no HDAL memory base: %s\n", strerror(errno));
		return -1;
	}
	close(fd);
	next = hb.base[0];
	memset(&cfg, 0, sizeof(cfg));
	for (i = 0; i < sizeof(pools) / sizeof(pools[0]); i++) {
		cfg.pool_info[i].type = pools[i].type;
		cfg.pool_info[i].blk_size = pools[i].blk_kb * KB;
		cfg.pool_info[i].blk_cnt = pools[i].cnt;
		cfg.pool_info[i].ddr_id = DDR_ID0;
		cfg.pool_info[i].start_addr = next;
		next += (UINTPTR)pools[i].blk_kb * KB * pools[i].cnt;
	}
	R("mem_init", "%d", hd_common_mem_init(&cfg));
	return 0;
}

static void ext_pools(void)
{
	char name[16];
	int i;

	R("ext_set_hdal_type", "%d", common_set_extended_pool(HD_COMMON_MEM_USER_BLK, "X"));
	R("ext_set_enc_info", "%d", common_set_extended_pool(ENC_INFO_TYPE, "HD_COMMON_MEM_ENC_INFO_POOL"));
	R("ext_set_other", "%d", common_set_extended_pool(OTHER_TYPE, "OTHER_POOL"));
	R("ext_idx", "%d %d %d", common_get_extended_pool_type_idx(ENC_INFO_TYPE),
	  common_get_extended_pool_type_idx(OTHER_TYPE), common_get_extended_pool_type_idx(0x40));
	/* fill the table: 8 more fit, the 11th does not */
	for (i = 0; i < 9; i++) {
		snprintf(name, sizeof(name), "T%d", i);
		R("ext_set_fill", "%d %d", 0x40 + i, common_set_extended_pool(0x40 + i, name));
	}
	for (i = 0; i < 9; i++)
		common_remove_extended_pool_type(0x40 + i);
	R("ext_remove_missing", "%d", common_remove_extended_pool_type(0x40));
}

static void *map(UINTPTR pa, UINT32 size)
{
	return hd_common_mem_mmap(HD_COMMON_MEM_MEM_TYPE_CACHE, pa, size);
}

/* a DMA copy of src into dst (len bytes, both mapped), checked by the CPU */
static int dma_check(const char *name, UINTPTR src, void *src_va, UINTPTR dst, void *dst_va, UINT32 len)
{
	HD_RESULT r;
	int same;

	hd_common_mem_flush_cache(src_va, len);
	memset(dst_va, 0x5a, len);
	hd_common_mem_flush_cache(dst_va, len);
	r = hd_common_dmacopy(DDR_ID0, src, DDR_ID0, dst, len);
	hd_common_mem_cache_sync(dst_va, len, HD_COMMON_MEM_DMA_FROM_DEVICE);
	same = !memcmp(src_va, dst_va, len);
	R(name, "%d same %d", r, same);
	return same;
}

static void pool_tests(void)
{
	HD_COMMON_MEM_POOL_INFO pi;
	HD_COMMON_MEM_LAYOUT_ATTR la[2] = { { 64 * KB, 2, 0 }, { 128 * KB, 1, 0 } };
	HD_COMMON_MEM_LAYOUT_ATTR bad[2] = { { 128 * KB, 1, 0 }, { 64 * KB, 2, 0 } };
	HD_COMMON_MEM_BUF_INFO bi[8];
	HD_COMMON_MEM_VB_BLK b[3];
	UINTPTR pa[2];
	UINT32 sz, chk[3], *va[2], i;
	INT32 nr;

	memset(&pi, 0, sizeof(pi));
	pi.type = HD_COMMON_MEM_COMMON_POOL;
	R("pool_config_common", "%d size %u cnt %u", hd_common_mem_get(HD_COMMON_MEM_PARAM_POOL_CONFIG, &pi),
	  pi.blk_size, pi.blk_cnt);
	memset(&pi, 0, sizeof(pi));
	pi.type = (HD_COMMON_MEM_POOL_TYPE)ENC_INFO_TYPE;
	R("pool_config_enc_info", "%d size %u cnt %u", hd_common_mem_get(HD_COMMON_MEM_PARAM_POOL_CONFIG, &pi),
	  pi.blk_size, pi.blk_cnt);
	memset(&pi, 0, sizeof(pi));
	pi.type = (HD_COMMON_MEM_POOL_TYPE)OTHER_TYPE;
	R("pool_config_other", "%d size %u cnt %u", hd_common_mem_get(HD_COMMON_MEM_PARAM_POOL_CONFIG, &pi),
	  pi.blk_size, pi.blk_cnt);
	sz = 1;
	R("pool_size_common", "%d %u", hd_common_get_pool_size(HD_COMMON_MEM_COMMON_POOL, DDR_ID0, &sz), sz);
	sz = 1;
	R("pool_size_disp0_in", "%d %u", hd_common_get_pool_size(HD_COMMON_MEM_DISP0_IN_POOL, DDR_ID0, &sz), sz);

	/* DMA copies between two common blocks */
	for (i = 0; i < 2; i++) {
		b[i] = hd_common_mem_get_block(HD_COMMON_MEM_COMMON_POOL, 64 * KB, DDR_ID0);
		pa[i] = hd_common_mem_blk2pa(b[i]);
		va[i] = pa[i] ? map(pa[i], 64 * KB) : NULL;
	}
	R("blocks", "%d %d", b[0] != HD_COMMON_MEM_VB_INVALID_BLK && va[0] != NULL,
	  b[1] != HD_COMMON_MEM_VB_INVALID_BLK && va[1] != NULL);
	if (va[0] && va[1]) {
		for (i = 0; i < 16 * KB; i++)
			va[0][i] = i * 0x9e3779b9u;
		dma_check("dmacopy", pa[0], va[0], pa[1], va[1], 64 * KB);
		dma_check("dmacopy_96", pa[0], va[0], pa[1], va[1], 96);
		R("dmacopy_odd_len", "%d", hd_common_dmacopy(DDR_ID0, pa[0], DDR_ID0, pa[1], 100));
		R("dmacopy_not_hdal", "%d", hd_common_dmacopy(DDR_ID0, 0x1000, DDR_ID0, pa[1], 64));
		hd_common_mem_munmap(va[0], 64 * KB);
		hd_common_mem_munmap(va[1], 64 * KB);
	}
	for (i = 0; i < 2; i++)
		if (b[i] != HD_COMMON_MEM_VB_INVALID_BLK)
			hd_common_mem_release_block(b[i]);

	/* a pool's own layout and its blocks in use */
	R("layout_bad", "%d", hd_common_pool_layout(HD_COMMON_MEM_DISP0_IN_POOL, 2, bad, 0));
	R("layout_common", "%d", hd_common_pool_layout(HD_COMMON_MEM_COMMON_POOL, 2, la, 0));
	R("layout", "%d", hd_common_pool_layout(HD_COMMON_MEM_DISP0_IN_POOL, 2, la, 0));
	b[0] = hd_common_mem_get_block(HD_COMMON_MEM_DISP0_IN_POOL, 64 * KB, DDR_ID0);
	b[1] = hd_common_mem_get_block(HD_COMMON_MEM_DISP0_IN_POOL, 100 * KB, DDR_ID0);
	b[2] = hd_common_mem_get_block(HD_COMMON_MEM_DISP0_IN_POOL, 64 * KB, DDR_ID0);
	R("layout_blocks", "%d %d %d", b[0] != HD_COMMON_MEM_VB_INVALID_BLK,
	  b[1] != HD_COMMON_MEM_VB_INVALID_BLK, b[2] != HD_COMMON_MEM_VB_INVALID_BLK);
	memset(bi, 0, sizeof(bi));
	nr = 8;
	R("usedbuf", "%d nr %d", hd_common_get_pool_usedbuf_info(HD_COMMON_MEM_DISP0_IN_POOL, &nr, bi), nr);
	for (i = 0; i < 8 && (INT32)i < nr; i++)
		R("usedbuf_entry", "%u off %#lx size %#x", i,
		  (unsigned long)(bi[i].phy_addr - hd_common_mem_blk2pa(b[0])), bi[i].buf_size);
	nr = 1;
	R("usedbuf_null", "%d", hd_common_get_pool_usedbuf_info(HD_COMMON_MEM_DISP0_IN_POOL, &nr, NULL));
	nr = 5;
	R("usedbuf_common", "%d nr %d", hd_common_get_pool_usedbuf_info(HD_COMMON_MEM_COMMON_POOL, &nr, bi), nr);
	for (i = 0; i < 3; i++)
		if (b[i] != HD_COMMON_MEM_VB_INVALID_BLK)
			hd_common_mem_release_block(b[i]);
	R("layout_del", "%d", hd_common_pool_layout(HD_COMMON_MEM_DISP0_IN_POOL, 0, NULL, 1));
	b[0] = hd_common_mem_get_block(HD_COMMON_MEM_DISP0_IN_POOL, 100 * KB, DDR_ID0);
	R("layout_del_block", "%d", b[0] != HD_COMMON_MEM_VB_INVALID_BLK);
	if (b[0] != HD_COMMON_MEM_VB_INVALID_BLK)
		hd_common_mem_release_block(b[0]);

	/* trigger buffer checks */
	chk[0] = 0;
	chk[1] = chk[2] = 7;
	R("chk_trigger_get", "%d %u %u", hd_common_get_chk_trigger_buf(chk), chk[1], chk[2]);
	R("chk_trigger_set_bad", "%d", hd_common_set_chk_trigger_buf(16, 0, 0));
	R("chk_trigger_set", "%d", hd_common_set_chk_trigger_buf(0, chk[1], chk[2]));
}

static const char sig_first[] = "hdal-common: first process";
static const char sig_second[] = "hdal-common: second process";

static int first(void)
{
	HD_COMMON_MEM_VB_BLK cb;
	UINTPTR upa = 0, cpa;
	void *uva = NULL;
	UINT32 *cva, i, flag = 9, shared = 9;
	FILE *f;
	HD_RESULT r;

	if (opt.share)
		R("share_init", "%d", hd_common_share_init(1));
	r = hd_common_init(0);
	R("init", "%d", r);
	if (r != HD_OK)
		return 1;
	R("checkvpd", "%d %u", hd_common_get_checkvpd(&flag), flag);
	R("check_pid", "%d %u", hd_common_check_pid(0, &shared), shared);
	if (opt.init) {
		ext_pools();
		lay_pools();
	}
	pool_tests();

	/* for the second process: a user block with a signature, a common block with a pattern */
	r = hd_common_mem_alloc("hdal-common", &upa, &uva, 64 * KB, DDR_ID0);
	R("mem_alloc", "%d", r);
	cb = hd_common_mem_get_block(HD_COMMON_MEM_COMMON_POOL, 64 * KB, DDR_ID0);
	cpa = hd_common_mem_blk2pa(cb);
	cva = cpa ? map(cpa, 64 * KB) : NULL;
	if (r != HD_OK || !cva)
		return 1;
	memset(uva, 0, 64 * KB);
	strcpy(uva, sig_first);
	hd_common_mem_flush_cache(uva, 64 * KB);
	for (i = 0; i < 16 * KB; i++)
		cva[i] = i ^ 0xa5a5a5a5u;
	hd_common_mem_flush_cache(cva, 64 * KB);
	f = fopen(PA_FILE, "w");
	if (f) {
		fprintf(f, "%#lx %#lx\n", (unsigned long)upa, (unsigned long)cpa);
		fclose(f);
	}
	printf("=== first ready\n");
	fflush(stdout);
	for (i = 0; i < opt.wait_s * 10; i++) {
		hd_common_mem_cache_sync(uva, 64, HD_COMMON_MEM_DMA_FROM_DEVICE);
		if (!strcmp(uva, sig_second))
			break;
		usleep(100000);
	}
	hd_common_mem_cache_sync(uva, 64, HD_COMMON_MEM_DMA_FROM_DEVICE);
	R("second_marked", "%d", !strcmp(uva, sig_second));
	unlink(PA_FILE);
	hd_common_mem_munmap(cva, 64 * KB);
	hd_common_mem_release_block(cb);
	R("mem_free", "%d", hd_common_mem_free(upa, uva));
	R("mem_uninit", "%d", hd_common_mem_uninit());
	R("uninit", "%d", hd_common_uninit());
	return 0;
}

static int second(void)
{
	HD_COMMON_MEM_POOL_INFO pi;
	HD_COMMON_MEM_VB_BLK b;
	HD_COMMON_MEM_BUF_INFO bi[8];
	unsigned long upa = 0, cpa = 0;
	UINT32 flag = 9, shared = 9, *cva, *va;
	char *uva;
	INT32 nr;
	FILE *f;
	HD_RESULT r;

	if (!opt.noshare)
		R("share_init", "%d", hd_common_share_init(1));
	r = hd_common_init(0);
	R("init", "%d", r);
	if (r != HD_OK)
		return 1;
	R("checkvpd", "%d %u", hd_common_get_checkvpd(&flag), flag);
	R("check_pid", "%d %u", hd_common_check_pid(0, &shared), shared);
	memset(&pi, 0, sizeof(pi));
	pi.type = HD_COMMON_MEM_COMMON_POOL;
	R("pool_config_common", "%d size %u cnt %u", hd_common_mem_get(HD_COMMON_MEM_PARAM_POOL_CONFIG, &pi),
	  pi.blk_size, pi.blk_cnt);
	f = fopen(PA_FILE, "r");
	if (!f || fscanf(f, "%lx %lx", &upa, &cpa) != 2) {
		R("pa_file", "%d", -1);
		if (f)
			fclose(f);
		goto out;
	}
	fclose(f);
	uva = map(upa, 64 * KB);
	cva = map(cpa, 64 * KB);
	R("map_first", "%d %d", uva != NULL, cva != NULL);
	if (!uva || !cva)
		goto out;
	hd_common_mem_cache_sync(uva, 64, HD_COMMON_MEM_DMA_FROM_DEVICE);
	R("first_signature", "%d", !strcmp(uva, sig_first));
	/* the first's common block copied by DMA into one of ours */
	b = hd_common_mem_get_block(HD_COMMON_MEM_COMMON_POOL, 64 * KB, DDR_ID0);
	va = b != HD_COMMON_MEM_VB_INVALID_BLK ? map(hd_common_mem_blk2pa(b), 64 * KB) : NULL;
	R("block", "%d", va != NULL);
	if (va) {
		hd_common_mem_cache_sync(cva, 64 * KB, HD_COMMON_MEM_DMA_FROM_DEVICE);
		R("first_pattern", "%d", cva[100] == (100 ^ 0xa5a5a5a5u));
		dma_check("dmacopy_shared", cpa, cva, hd_common_mem_blk2pa(b), va, 64 * KB);
		hd_common_mem_munmap(va, 64 * KB);
		hd_common_mem_release_block(b);
	}
	nr = 8;
	R("usedbuf_user_blk", "%d nr %d", hd_common_get_pool_usedbuf_info(HD_COMMON_MEM_USER_BLK, &nr, bi), nr);
	strcpy(uva, sig_second);
	hd_common_mem_flush_cache(uva, 64 * KB);
	hd_common_mem_munmap(uva, 64 * KB);
	hd_common_mem_munmap(cva, 64 * KB);
out:
	R("uninit", "%d", hd_common_uninit());
	R("check_pid_after", "%d %u", hd_common_check_pid(0, &shared), shared);
	return 0;
}

int main(int argc, char **argv)
{
	int c;

	setvbuf(stdout, NULL, _IOLBF, 0);
	while ((c = getopt(argc, argv, "iscnqw:")) != -1) {
		switch (c) {
		case 'i': opt.init = 1; break;
		case 's': opt.share = 1; break;
		case 'c': opt.child = 1; break;
		case 'n': opt.noshare = 1; break;
		case 'q': opt.quiet = 1; break;
		case 'w': opt.wait_s = atoi(optarg); break;
		default:
			fprintf(stderr, "usage: %s [-i] [-s] [-w SECS] | -c [-n]\n", argv[0]);
			return 2;
		}
	}
	return opt.child ? second() : first();
}
