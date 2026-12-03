// SPDX-License-Identifier: GPL-2.0
/*
 * Exercise /dev/nvtmem0 (open_nvtmem):
 *   nvtmem info     NVTMEM_GET_DTS_HDAL_BASE and NVTMEM_GET_DDR_MAP_ALL
 *   nvtmem cma      map a fresh 64 KiB CMA buffer (offset 0), fill and check it,
 *                   and look its address up with NVTMEM_ADDR_V2P
 *   nvtmem hdal     map the first page of the HDAL area uncached, write and read it
 */
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <comm/nvtmem_if.h>

static int set_type(int fd, uint32_t t)
{
	if (ioctl(fd, NVTMEM_ALLOC_TYPE, &t)) {
		perror("ALLOC_TYPE");
		return -1;
	}
	return 0;
}

int main(int argc, char **argv)
{
	struct nvtmem_hdal_base hb;
	int fd = open("/dev/nvtmem0", O_RDWR | O_SYNC);
	const char *op = argc > 1 ? argv[1] : "info";

	if (fd < 0) {
		perror("/dev/nvtmem0");
		return 1;
	}
	if (ioctl(fd, NVTMEM_GET_DTS_HDAL_BASE, &hb)) {
		perror("GET_DTS_HDAL_BASE");
		return 1;
	}
	if (!strcmp(op, "info")) {
		struct nvtmem_ddr_all all;
		unsigned int i;

		printf("hdal base 0x%08x size 0x%08x\n", hb.base[0], hb.size[0]);
		if (ioctl(fd, NVTMEM_GET_DDR_MAP_ALL, &all)) {
			perror("GET_DDR_MAP_ALL");
			return 1;
		}
		for (i = 0; i < all.nr_banks && i < NVTMEM_MAX_DDR; i++)
			printf("ddr%d 0x%08x size 0x%08x\n", all.bank[i].ddrid,
			       all.bank[i].start, all.bank[i].size);
		return 0;
	}
	if (!strcmp(op, "cma")) {
		size_t len = 64 * 1024, i;
		uint32_t va;
		uint8_t *p;

		if (set_type(fd, NVTMEM_ALLOC_CACHEABLE))
			return 1;
		p = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
		if (p == MAP_FAILED) {
			perror("mmap");
			return 1;
		}
		for (i = 0; i < len; i++)
			p[i] = (uint8_t)(i * 7);
		for (i = 0; i < len; i++)
			if (p[i] != (uint8_t)(i * 7)) {
				fprintf(stderr, "mismatch at %zu\n", i);
				return 1;
			}
		va = (uint32_t)(uintptr_t)p;
		if (ioctl(fd, NVTMEM_ADDR_V2P, &va))
			printf("cma buffer ok (no V2P for this mapping)\n");
		else
			printf("cma buffer ok, pa 0x%08x\n", va);
		munmap(p, len);
		return 0;
	}
	if (!strcmp(op, "hdal")) {
		volatile uint32_t *p;

		if (!hb.size[0] || set_type(fd, NVTMEM_ALLOC_NONCACHABLE))
			return 1;
		p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd, hb.base[0]);
		if (p == MAP_FAILED) {
			perror("mmap");
			return 1;
		}
		p[0] = 0x6E76746D;
		p[1] = ~p[0];
		if (p[0] != 0x6E76746D || p[1] != ~0x6E76746Du) {
			fprintf(stderr, "hdal area readback failed\n");
			return 1;
		}
		printf("hdal area 0x%08x ok\n", hb.base[0]);
		munmap((void *)p, 4096);
		return 0;
	}
	fprintf(stderr, "usage: nvtmem info | cma | hdal\n");
	return 2;
}
