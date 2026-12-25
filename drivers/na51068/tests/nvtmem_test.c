// SPDX-License-Identifier: GPL-2.0
/* Host tests for open_nvtmem: DDR map, read-outs, the mmap range decision. */
#include "host.h"
#include <comm/nvtmem_if.h>

/* the kernel-side types of linux/soc/nvt/nvtmem.h, 32-bit ARM */
#define MAX_DDR_NR NVTMEM_MAX_DDR
typedef struct {
	int nr_banks;
	struct membank_s {
		u32 start;
		unsigned int size;
		int ddrid;
		int chip;
	} bank[MAX_DDR_NR];
} nvtmem_ddrinfo_t;
#include "../nvtmem/nvtmem_map.h"

static void test_parse(void)
{
	/* NT98323 boards: <0 0 0 0x20000000> */
	static const u32 one[] = { 0, 0, 0, 0x20000000 };
	static const u32 two[] = { 0, 0, 0, 0x10000000, 1, 0, 0x40000000, 0x8000000, 7 };
	struct nvtmem_map m;
	nvtmem_ddrinfo_t info;
	struct nvtmem_ddr_all all;

	CHECK_EQ(nvtmem_map_parse(&m, one, 4), 1);
	nvtmem_map_ddrinfo(&m, &info);
	CHECK_EQ(info.nr_banks, 1);
	CHECK_EQ(info.bank[0].size, 0x20000000);
	CHECK_EQ(nvtmem_map_parse(&m, two, 9), 2);	/* a trailing partial group is ignored */
	nvtmem_map_ddr_all(&m, &all);
	CHECK_EQ(all.nr_banks, 2);
	CHECK_EQ(all.bank[1].start, 0x40000000);
	CHECK_EQ(all.bank[1].ddrid, 1);
	CHECK_EQ(nvtmem_map_parse(&m, NULL, 0), 1);	/* no property: an empty DDR 0 */
	nvtmem_map_ddrinfo(&m, &info);
	CHECK_EQ(info.nr_banks, 1);
	CHECK_EQ(info.bank[0].size, 0);
	CHECK_EQ(sizeof(nvtmem_ddrinfo_t), 132);
	CHECK_EQ(sizeof(struct nvtmem_ddr_all), 100);
	CHECK_EQ(sizeof(struct nvtmem_hdal_base), 64);
}

static void test_range(void)
{
	struct nvtmem_map m = { 0 };

	m.hdal_base[0] = 0x065C9000;	/* the boards' hdal-memory/media */
	m.hdal_size[0] = 0x19A37000;
	CHECK_EQ(nvtmem_map_in_hdal(&m, 0, 0x100000), 0);
	CHECK_EQ(nvtmem_map_in_hdal(&m, 0x065C9000, 0x19A37000), 1);
	CHECK_EQ(nvtmem_map_in_hdal(&m, 0x065C9000, 0x19A38000), -1);
	CHECK_EQ(nvtmem_map_in_hdal(&m, 0x20000000, 0x1000), -1);
	CHECK_EQ(nvtmem_map_in_hdal(&m, 0xFFFFF000, 0x2000), -1);
}

static void test_numbers(void)
{
	CHECK_EQ(NVTMEM_GET_DTS_HDAL_BASE, 0x80404D08);	/* the App's call */
	CHECK_EQ(NVTMEM_ALLOC_TYPE, 0x40044D04);
	CHECK_EQ(NVTMEM_MEMORY_SYNC, 0xC00C4D06);
	CHECK_EQ(NVTMEM_GET_DDR_MAP_ALL, 0xC0644D07);
}

int main(void)
{
	test_parse();
	test_range();
	test_numbers();
	TEST_DONE();
}
