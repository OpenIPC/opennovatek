// SPDX-License-Identifier: GPL-2.0
/*
 * nue2_run: one NUE2 list through open_kdrv_ai's user link-list commands
 * (/dev/nvt_ai_module0): an NV12 (or NV21) picture in, scaled, converted
 * to R, G, B planes, optionally less a mean per plane, out:
 *
 *   nue2_run PHYS IW IH OW OH IN OUT [-m R,G,B] [-s] [-21] [REG=VAL ...]
 *
 * IN is the picture (IW x IH luma, then the chroma plane), OUT gets the
 * three OW x OH planes, R, G, B, one after another (int8 with -s, else
 * uint8). -m subtracts a mean from each plane, -s makes the output signed
 * (clamped to -128..127), -21 reads NV21. REG=VAL commands are appended to
 * the list after the ones made here (later writes win), for experiments.
 *
 * The list is built at PHYS (memory nothing else uses, 4 KiB aligned)
 * through /dev/mem: aligned 64-bit accesses only, as AArch64 maps it as
 * Device memory. The scaling rate is worked out here as NUE2 wants it
 * (docs/ai.md "NUE2 on silicon"): the engine does not derive it from the
 * sizes, and an upscale needs its axis's scale-mode bit. Built for
 * NA51068 (CHIP_NA51068) it refuses sizes past 2047 and any upscale.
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
#include <kflow_ai/kflow_ai_net_abi.h>

#define ENG_NUE2	2
#ifdef CHIP_NA51068
/* NA51068's NUE2: 11-bit sizes, and no upscale bits (kdrv_ai/README.md) */
#define MAX_DIM		2047
#define CAN_UPSCALE	0
#else
#define MAX_DIM		4095
#define CAN_UPSCALE	1
#endif

static uint64_t upd(uint32_t reg, uint32_t val)
{
	return (uint64_t)8 << 60 | (uint64_t)0xF << 44 | (uint64_t)reg << 32 | val;
}

static uint32_t align(uint32_t v, uint32_t a)
{
	return (v + a - 1) & ~(a - 1);
}

/*
 * One axis's rate: the step (in - 1) / (out - 1) in 16.16. A downscale
 * (or the same size) has the step's integer part less one in the down
 * rate and its fraction in the factor; an upscale sets the scale-mode bit
 * and the step is the factor alone.
 */
static int rate(unsigned in, unsigned out, uint32_t *dn, uint32_t *sf, int *up)
{
	uint32_t step = out > 1 ? ((in - 1) << 16) / (out - 1) : 0x10000;

	*up = out > in;
	*dn = *up ? 0 : (step >> 16) - 1;
	*sf = step & 0xFFFF;
	return *dn > 0x7F ? -1 : 0;	/* the down rate has 7 bits: at most 1/128 */
}

static int num(const char *s, unsigned *v)
{
	char *e;

	errno = 0;
	*v = strtoul(s, &e, 0);
	return errno || e == s || *e;
}

int main(int argc, char **argv)
{
	unsigned iw, ih, ow, oh, mean[3] = { 0, 0, 0 };
	int sgn = 0, nv21 = 0, n = 0, i, fd, mfd, ret = 1;
	unsigned long phys;
	uint32_t o_y, o_uv, o_out, plane, total, hdn, hsf, vdn, vsf;
	int hup, vup;
	uint64_t *img, list[64];
	size_t in_len;
	volatile uint64_t *m;
	FILE *f;
	char *end;

	if (argc < 8 || num(argv[2], &iw) || num(argv[3], &ih) || num(argv[4], &ow) ||
	    num(argv[5], &oh)) {
		fprintf(stderr, "usage: %s PHYS IW IH OW OH IN OUT [-m R,G,B] [-s] [-21] [REG=VAL ...]\n",
			argv[0]);
		return 2;
	}
	errno = 0;
	phys = strtoul(argv[1], &end, 0);
	if (errno || end == argv[1] || *end || !phys) {
		fprintf(stderr, "%s: not an address\n", argv[1]);
		return 2;
	}
	if ((phys & 0xFFF) || phys > 0xFFFFFFFFul || iw < 2 || ih < 2 || (iw | ih) & 1 ||
	    ow < 1 || oh < 1 || iw > MAX_DIM || ih > MAX_DIM || ow > MAX_DIM || oh > MAX_DIM) {
		fprintf(stderr, "PHYS 0x%lx, %ux%u to %ux%u: refused\n", phys, iw, ih, ow, oh);
		return 2;
	}
	if (!CAN_UPSCALE && (ow > iw || oh > ih)) {
		fprintf(stderr, "%ux%u to %ux%u: this NUE2 only scales down\n", iw, ih, ow, oh);
		return 2;
	}
	in_len = (size_t)iw * ih * 3 / 2;
	o_y = 0x1000;
	o_uv = o_y + align(iw * ih, 0x1000);
	o_out = o_uv + align(iw * ih / 2, 0x1000);
	plane = align(ow * oh, 0x100);
	total = align(o_out + 3 * plane, 0x1000);
	if ((uint64_t)phys + total > 0x100000000ull) {	/* the engine's addresses are 32-bit */
		fprintf(stderr, "PHYS 0x%lx + 0x%x passes 4 GiB\n", phys, total);
		return 2;
	}
	img = calloc(1, total);
	if (!img)
		return 1;
	f = fopen(argv[6], "rb");
	if (!f || fread((uint8_t *)img + o_y, 1, iw * ih, f) != iw * ih ||
	    fread((uint8_t *)img + o_uv, 1, iw * ih / 2, f) != iw * ih / 2) {
		fprintf(stderr, "%s: not %zu bytes of %ux%u NV12\n", argv[6], in_len, iw, ih);
		return 1;
	}
	fclose(f);

	if (rate(iw, ow, &hdn, &hsf, &hup) || rate(ih, oh, &vdn, &vsf, &vup)) {
		fprintf(stderr, "%ux%u to %ux%u: more than NUE2's 1/128 a step\n", iw, ih, ow, oh);
		return 2;
	}
	list[n++] = upd(0x008, phys + o_y);		/* luma */
	list[n++] = upd(0x00C, phys + o_uv);		/* chroma */
	list[n++] = upd(0x010, 0);
	list[n++] = upd(0x018, phys + o_out);		/* outputs 0, 1, 2: R, G, B */
	list[n++] = upd(0x01C, phys + o_out + plane);
	list[n++] = upd(0x020, phys + o_out + 2 * plane);
	/* YUV to RGB, the mean, signed output, NV21, the upscale bits */
	for (i = 8; i < argc; i++) {
		if (!strcmp(argv[i], "-s"))
			sgn = 1;
		else if (!strcmp(argv[i], "-21"))
			nv21 = 1;
		else if (!strcmp(argv[i], "-m") && i + 1 < argc &&
			 sscanf(argv[i + 1], "%u,%u,%u", &mean[0], &mean[1], &mean[2]) == 3)
			i++;
		else if (!strchr(argv[i], '=')) {
			fprintf(stderr, "%s: unknown option\n", argv[i]);
			return 2;
		}
	}
	list[n++] = upd(0x004, 1 | 2 | sgn << 14 | nv21 << 21 | hup << 24 | vup << 25);
	list[n++] = upd(0x024, iw);			/* line offsets */
	list[n++] = upd(0x028, iw);
	list[n++] = upd(0x030, ow);
	list[n++] = upd(0x034, ow);
	list[n++] = upd(0x038, ow);
	list[n++] = upd(0x044, iw | ih << 16);
	list[n++] = upd(0x058, ow | oh << 16);
	list[n++] = upd(0x048, hdn | vdn << 8);
	list[n++] = upd(0x04C, hsf | vsf << 16);
	list[n++] = upd(0x050, 0);
	list[n++] = upd(0x054, 0);
	list[n++] = upd(0x05C, 0x00010001);
	list[n++] = upd(0x060, (mean[0] & 0xFF) | (mean[1] & 0xFF) << 8 | (mean[2] & 0xFF) << 16);
	for (i = 8; i < argc; i++) {
		char *e;
		uint32_t r;

		if (!strchr(argv[i], '=') || argv[i][0] == '-')
			continue;
		if (n >= 63) {
			fprintf(stderr, "too many REG=VAL\n");
			return 2;
		}
		r = strtoul(argv[i], &e, 0);
		if (*e != '=' || r > 0x170 || (r & 3)) {
			fprintf(stderr, "%s: not REG=VAL\n", argv[i]);
			return 2;
		}
		list[n++] = upd(r, strtoul(e + 1, NULL, 0));
	}
	list[n++] = 0;					/* the end */
	memcpy(img, list, n * 8);

	mfd = open("/dev/mem", O_RDWR | O_SYNC);
	m = mfd < 0 ? MAP_FAILED : mmap(NULL, total, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, phys);
	if (m == MAP_FAILED) {
		perror("/dev/mem");
		return 1;
	}
	for (i = 0; i < (int)(total / 8); i++)
		m[i] = img[i];
	fd = open("/dev/nvt_ai_module0", O_RDWR);
	if (fd < 0) {
		perror("/dev/nvt_ai_module0");
		return 1;
	}
	{
		uint32_t eng = ENG_NUE2;
		AI_DRV_MAP_MEMINFO map = { (uint32_t)phys, 0, (uint32_t)phys, (uint32_t)phys, 0 };
		AI_DRV_MODEINFO mode = { AI_TRIG_MODE_LL, ENG_NUE2, 0 };
		AI_DRV_LL_HEAD head = { 1, (uint32_t)phys, (uint32_t)n * 8, ENG_NUE2 };
#if UINTPTR_MAX > 0xffffffffu
		AI_DRV_LLINFO64 ll = { (uintptr_t)&head, 1, ENG_NUE2, 0, 0 };
#else
		AI_DRV_LLINFO ll = { (uintptr_t)&head, 1, ENG_NUE2, 0 };
#endif
		AI_DRV_TRIGINFO trig = { 0, 1000, 0, ENG_NUE2, 0 };

		if (ioctl(fd, AI_IOC_SET_MAP_ADDR, &map) || ioctl(fd, AI_IOC_OPEN, &eng) ||
		    ioctl(fd, AI_IOC_SET_MODE, &mode) || ioctl(fd, AI_IOC_SET_LL, &ll) ||
		    ioctl(fd, AI_IOC_TRIGGER, &trig)) {
			perror("NUE2");
			goto out;
		}
		ioctl(fd, AI_IOC_CLOSE, &eng);
	}
	for (i = o_out / 8; i < (int)(total / 8); i++)
		img[i] = m[i];
	f = fopen(argv[7], "wb");
	for (i = 0; f && i < 3; i++)
		if (fwrite((uint8_t *)img + o_out + i * plane, 1, ow * oh, f) != ow * oh)
			break;
	if (!f || i < 3 || fclose(f)) {
		perror(argv[7]);
		goto out;
	}
	ret = 0;
out:
	close(fd);
	munmap((void *)m, total);
	close(mfd);
	free(img);
	return ret;
}
