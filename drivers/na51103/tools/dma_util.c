// SPDX-License-Identifier: GPL-2.0
/*
 * dma_util: exercise /dev/dma_util (open_nvt_dmasys), the HWCOPY engine
 * behind nvtmem_dma_memcpy/memset.
 *
 *	dma_util set <pa> <size> <pattern>	fill
 *	dma_util copy <dst_pa> <src_pa> <size>	copy
 *	dma_util test <pa> <size>		set two halves, copy one over the
 *						other, check through /dev/mem
 *
 * Addresses are physical (DDR 0), sizes multiples of 32. Pick memory no
 * one uses, e.g. a free part of the HDAL media area (/proc/nvtmem/...).
 * Exits non-zero on failure.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <comm/nvt_dmasys.h>

static int fd = -1;

static int dma_set(unsigned int pa, int size, unsigned int pattern)
{
	dma_util_t p = { .dst_addr = pa, .size = size, .pattern = pattern };

	if (ioctl(fd, DMA_UTIL_DO_DMA_MEMSET, &p) < 0) {
		fprintf(stderr, "memset 0x%x+%d: %s\n", pa, size, strerror(errno));
		return -1;
	}
	return 0;
}

static int dma_copy(unsigned int dst, unsigned int src, int size)
{
	dma_util_t p = { .dst_addr = dst, .src_addr = src, .size = size };

	if (ioctl(fd, DMA_UTIL_DO_DMA_MEMCPY, &p) < 0) {
		fprintf(stderr, "memcpy 0x%x <- 0x%x +%d: %s\n", dst, src, size, strerror(errno));
		return -1;
	}
	return 0;
}

/* count words of [pa, pa+size) that differ from want */
static long check(unsigned int pa, int size, uint32_t want)
{
	long page = sysconf(_SC_PAGESIZE), bad = 0;
	unsigned int base = pa & ~(page - 1), off = pa - base;
	int mfd = open("/dev/mem", O_RDONLY | O_SYNC);
	volatile uint32_t *m;
	int i;

	if (mfd < 0) {
		perror("/dev/mem");
		return -1;
	}
	m = mmap(NULL, size + off, PROT_READ, MAP_SHARED, mfd, base);
	close(mfd);
	if (m == MAP_FAILED) {
		perror("mmap /dev/mem");
		return -1;
	}
	for (i = 0; i < size / 4; i++)
		if (m[off / 4 + i] != want)
			bad++;
	munmap((void *)m, size + off);
	return bad;
}

static int self_test(unsigned int pa, int size)
{
	int half = size / 2 & ~31;
	long bad;

	if (half <= 0)
		return -1;
	if (dma_set(pa, half, 0x11111111) || dma_set(pa + half, half, 0x5aa5c33c))
		return -1;
	if (check(pa, half, 0x11111111) || check(pa + half, half, 0x5aa5c33c)) {
		fprintf(stderr, "FAIL: memset result\n");
		return -1;
	}
	if (dma_copy(pa, pa + half, half))
		return -1;
	bad = check(pa, half, 0x5aa5c33c);
	if (bad) {
		fprintf(stderr, "FAIL: memcpy result, %ld bad words\n", bad);
		return -1;
	}
	/* bad requests are refused */
	if (dma_set(pa, 33, 0) == 0) {
		fprintf(stderr, "FAIL: unaligned size accepted\n");
		return -1;
	}
	printf("OK: %d bytes set and copied at 0x%x\n", half, pa);
	return 0;
}

static unsigned long num(const char *s)
{
	return strtoul(s, NULL, 0);
}

int main(int argc, char **argv)
{
	int r = -1;

	if (argc < 3) {
		fprintf(stderr, "usage: %s set <pa> <size> <pattern> | copy <dst> <src> <size> | test <pa> <size>\n",
			argv[0]);
		return 2;
	}
	fd = open("/dev/dma_util", O_RDWR);
	if (fd < 0) {
		perror("/dev/dma_util");
		return 1;
	}
	if (!strcmp(argv[1], "set") && argc == 5)
		r = dma_set(num(argv[2]), num(argv[3]), num(argv[4]));
	else if (!strcmp(argv[1], "copy") && argc == 5)
		r = dma_copy(num(argv[2]), num(argv[3]), num(argv[4]));
	else if (!strcmp(argv[1], "test") && argc == 4)
		r = self_test(num(argv[2]), num(argv[3]));
	else
		fprintf(stderr, "bad arguments\n");
	close(fd);
	return r ? 1 : 0;
}
