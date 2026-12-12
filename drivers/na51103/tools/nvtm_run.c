// SPDX-License-Identifier: GPL-2.0
/*
 * nvtm_run: run an OpenIPC/nvtnpu-models network (.nvtm, its FORMAT.md)
 * on the CNN through open_kdrv_ai's user link-list commands
 * (/dev/nvt_ai_module0: SET_MAP_ADDR, SET_MODE, SET_LL, TRIGGER), and
 * write what it computed:
 *
 *   nvtm_run MODEL PHYS [INPUT [RUNS [OUTDIR]]]
 *
 * The arena goes to free HDAL memory at PHYS (through /dev/mem, O_SYNC:
 * uncached, so nothing is left in a cache for the engine to miss): built
 * in ordinary memory -- zeroed, the model's blobs copied in, its
 * relocations applied against PHYS, the input -- then stored with aligned
 * 64-bit writes. AArch64 maps such memory as Device memory, where the C
 * library's memset / memcpy (DC ZVA, unaligned accesses) raise SIGBUS; the
 * outputs are read back the same way. INPUT
 * is the input tensor's bytes, raw, planar C x H x W (zeros without it).
 * Each run prints the engine's wall time; OUTDIR gets each output tensor
 * as <name>.bin, the elements as the engine wrote them (int16, little
 * endian), for a comparison with nvtnpu-models' simulator (nvtc/sim.py).
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <kflow_ai/kflow_ai_net_abi.h>

struct tensor {
	char name[33];
	uint32_t off;
	unsigned c, h, w, bytes, flags;
};

static uint32_t r32(const uint8_t *p)
{
	uint32_t v;

	memcpy(&v, p, 4);
	return v;
}

/* to and from the Device mapping: aligned 64-bit accesses only (n a multiple of 8) */
static void dev_put(volatile uint64_t *d, const uint64_t *s, size_t n)
{
	for (size_t i = 0; i < n / 8; i++)
		d[i] = s[i];
}

static void dev_get(uint64_t *d, const volatile uint64_t *s, size_t n)
{
	for (size_t i = 0; i < n / 8; i++)
		d[i] = s[i];
}

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static uint8_t *load(const char *path, size_t *len)
{
	struct stat st;
	uint8_t *b;
	int fd = open(path, O_RDONLY);

	if (fd < 0 || fstat(fd, &st) < 0)
		return NULL;
	b = malloc(st.st_size ? st.st_size : 1);
	if (b && read(fd, b, st.st_size) != st.st_size) {
		free(b);
		b = NULL;
	}
	close(fd);
	*len = st.st_size;
	return b;
}

int main(int argc, char **argv)
{
	size_t len, in_len = 0, map_len, copy_len;
	uint8_t *m, *in = NULL, *mem, *img;
	uint32_t arena, prog_off, prog_size, nt, nb, nr, i;
	unsigned long phys;
	struct tensor t[64];
	int runs, fd, mfd, ret = 1, inp = -1;
	char *end;
	const char *outdir;
	size_t o;

	if (argc < 3) {
		fprintf(stderr, "usage: %s MODEL PHYS [INPUT [RUNS [OUTDIR]]]\n", argv[0]);
		return 2;
	}
	errno = 0;
	phys = strtoul(argv[2], &end, 0);
	if (errno || end == argv[2] || *end) {
		fprintf(stderr, "%s: not an address\n", argv[2]);
		return 2;
	}
	runs = 1;
	if (argc > 4) {
		long r = strtol(argv[4], &end, 0);

		if (end == argv[4] || *end || r < 1 || r > 1000000) {
			fprintf(stderr, "%s: RUNS is 1 .. 1000000\n", argv[4]);
			return 2;
		}
		runs = r;
	}
	outdir = argc > 5 ? argv[5] : NULL;
	m = load(argv[1], &len);
	if (!m || len < 32 || memcmp(m, "NVTM", 4) || r32(m + 4) != 1) {
		fprintf(stderr, "%s: not an NVTM v1 file\n", argv[1]);
		return 1;
	}
	arena = r32(m + 8), prog_off = r32(m + 12), prog_size = r32(m + 16);
	nt = r32(m + 20), nb = r32(m + 24), nr = r32(m + 28);
	/* the relocations are 32-bit: the whole arena below 4 GiB */
	if (nt > 64 || (uint64_t)prog_off + prog_size > arena || (phys & 0xfff) ||
	    (uint64_t)phys + arena > 0x100000000ull) {
		fprintf(stderr, "%s: %u tensors, program %u+%u in %u, PHYS 0x%lx: refused\n",
			argv[1], nt, prog_off, prog_size, arena, phys);
		return 1;
	}
	o = 32;
	for (i = 0; i < nt; i++, o += 48) {
		if (o + 48 > len)
			return 1;
		memcpy(t[i].name, m + o, 32);
		t[i].name[32] = 0;
		t[i].off = r32(m + o + 32);
		t[i].c = m[o + 36] | m[o + 37] << 8;
		t[i].h = m[o + 38] | m[o + 39] << 8;
		t[i].w = m[o + 40] | m[o + 41] << 8;
		t[i].bytes = m[o + 42];
		t[i].flags = m[o + 43];
		if ((uint64_t)t[i].off + (uint64_t)t[i].c * t[i].h * t[i].w * t[i].bytes > arena)
			return 1;
		/* a name is a file name in OUTDIR: no directories, nothing hidden */
		if (!t[i].name[0] || t[i].name[0] == '.' || strchr(t[i].name, '/')) {
			fprintf(stderr, "%s: tensor %u: bad name\n", argv[1], i);
			return 1;
		}
		if (t[i].flags & 1)
			inp = i;
	}
	map_len = (arena + 0xfff) & ~0xfffu;
	copy_len = (arena + 7) & ~7u;		/* the arena only, not the rest of its page */
	mfd = open("/dev/mem", O_RDWR | O_SYNC);
	mem = mfd < 0 ? MAP_FAILED : mmap(NULL, map_len, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, phys);
	if (mem == MAP_FAILED) {
		perror("/dev/mem");
		return 1;
	}
	img = calloc(1, map_len);
	if (!img)
		return 1;
	for (i = 0; i < nb; i++) {
		uint32_t off, sz;

		if (o + 8 > len)
			return 1;
		off = r32(m + o), sz = r32(m + o + 4);
		o += 8;
		if (o + sz > len || (uint64_t)off + sz > arena)
			return 1;
		memcpy(img + off, m + o, sz);
		o += (sz + 3) & ~3u;
	}
	for (i = 0; i < nr; i++, o += 4) {
		uint32_t e, off;

		if (o + 4 > len)
			return 1;
		e = r32(m + o), off = e & 0x7fffffff;
		if (off + 8 > arena)
			return 1;
		if (e & 0x80000000) {		/* a jump: its address at bit 8 of the 64-bit command */
			uint64_t v;

			memcpy(&v, img + off, 8);
			v += (uint64_t)phys << 8;
			memcpy(img + off, &v, 8);
		} else {			/* an update: the low word is the address */
			uint32_t v;

			memcpy(&v, img + off, 4);
			v += (uint32_t)phys;
			memcpy(img + off, &v, 4);
		}
	}
	if (inp >= 0 && argc > 3) {
		size_t need = (size_t)t[inp].c * t[inp].h * t[inp].w * t[inp].bytes;

		in = load(argv[3], &in_len);
		if (!in || in_len != need) {
			fprintf(stderr, "%s: %zu bytes, the input %s wants %zu\n", argv[3], in_len,
				t[inp].name, need);
			return 1;
		}
		memcpy(img + t[inp].off, in, need);
	}
	dev_put((volatile uint64_t *)mem, (const uint64_t *)img, copy_len);

	fd = open("/dev/nvt_ai_module0", O_RDWR);
	if (fd < 0) {
		perror("/dev/nvt_ai_module0");
		return 1;
	}
	{
		/* the program's address in the head goes through this mapping: identity */
		AI_DRV_MAP_MEMINFO map = { (uint32_t)phys, 0, (uint32_t)phys, (uint32_t)phys, 0 };
		AI_DRV_MODEINFO mode = { AI_TRIG_MODE_LL, 0, 0 };
		AI_DRV_LL_HEAD head = { 1, (uint32_t)phys + prog_off, prog_size, 0 };
		uint32_t eng = 0;
#if UINTPTR_MAX > 0xffffffffu
		AI_DRV_LLINFO64 ll = { (uintptr_t)&head, 1, 0, 0, 0 };
#else
		AI_DRV_LLINFO ll = { (uintptr_t)&head, 1, 0, 0 };
#endif

		if (ioctl(fd, AI_IOC_SET_MAP_ADDR, &map) || ioctl(fd, AI_IOC_ENG_INIT, &eng) ||
		    ioctl(fd, AI_IOC_OPEN, &eng) || ioctl(fd, AI_IOC_SET_MODE, &mode) ||
		    ioctl(fd, AI_IOC_SET_LL, &ll)) {
			perror("set up");
			return 1;
		}
	}
	for (i = 0; i < (uint32_t)runs; i++) {
		AI_DRV_TRIGINFO trig = { 0, 2000, 0, 0, 0 };
		double t0 = now();

		if (ioctl(fd, AI_IOC_TRIGGER, &trig)) {
			fprintf(stderr, "run %u: %s\n", i, strerror(errno));
			goto out;
		}
		printf("run %u: %.2f ms\n", i, (now() - t0) * 1e3);
	}
	dev_get((uint64_t *)img, (const volatile uint64_t *)mem, copy_len);
	for (i = 0; i < nt; i++) {
		size_t n = (size_t)t[i].c * t[i].h * t[i].w * t[i].bytes, k;
		uint32_t sum = 0;

		if (t[i].flags & 1)
			continue;
		for (k = 0; k < n; k++)
			sum = sum * 31 + img[t[i].off + k];
		printf("%-12s %ux%ux%u x%u at 0x%x: sum 0x%08x\n", t[i].name, t[i].c, t[i].h, t[i].w,
		       t[i].bytes, t[i].off, sum);
		if (outdir) {
			char p[512];
			FILE *f;

			if (snprintf(p, sizeof(p), "%s/%s.bin", outdir, t[i].name) >= (int)sizeof(p)) {
				fprintf(stderr, "%s: path too long\n", outdir);
				goto out;
			}
			f = fopen(p, "wb");
			if (!f || fwrite(img + t[i].off, 1, n, f) != n) {
				perror(p);
				if (f)
					fclose(f);
				goto out;
			}
			if (fclose(f)) {
				perror(p);
				goto out;
			}
		}
	}
	ret = 0;
out:
	{
		uint32_t eng = 0;

		ioctl(fd, AI_IOC_CLOSE, &eng);
		ioctl(fd, AI_IOC_ENG_UNINIT, &eng);
	}
	close(fd);
	munmap(mem, map_len);
	close(mfd);
	free(img);
	free(in);
	free(m);
	return ret;
}
