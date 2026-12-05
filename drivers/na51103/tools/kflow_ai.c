// SPDX-License-Identifier: GPL-2.0
/*
 * kflow_ai: run a small network through /dev/kflow_ai_net as libvendor_ai
 * does -- versions, network init, memory map, model parse, a job list
 * with binds, the run's input, push, pull -- and check what the engines
 * computed. The network is built here in the free HDAL memory at PHYS
 * (default 0x09600000, through /dev/mem), in the App's model format: a
 * NUE2 preprocessing layer (YUV 4:2:0 32x16 to signed BGR 16x8 less a
 * mean), a CNN 3x3 convolution (3 to 4 channels, bias, ReLU, int8 out)
 * and a CNN 1x1 convolution (4 to 2, int16 out). The outputs are checked
 * against a reference of the CNN rules measured on NA51089 silicon and
 * NUE2's assumptions (qemu-bench hw/misc/nvt-ai.c); then a second run
 * with another input, a run of a broken model (it must fail, not hang),
 * and the tear-down. Exit status 0 when every check holds.
 *
 *   kflow_ai [PHYS]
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

static int fails;

#define EXPECT(cond, ...) do { \
	if (cond) { \
		printf("ok   "); \
	} else { \
		printf("FAIL "); \
		fails++; \
	} \
	printf(__VA_ARGS__); \
	printf(cond ? "\n" : " (errno %d)\n", errno); \
} while (0)

/* the layout in the test memory */
#define O_PARM		0x00000
#define O_KERL		0x01000
#define O_MODEL		0x02000
#define O_BUF		0x04000
#define O_IN		0x10000
#define PARM_SIZE	0x1000
#define BUF_SIZE	0x2000
#define MAP_SIZE	0x20000

#define IW 32
#define IH 16
#define OW 16
#define OH 8

static uint8_t *mem;
static uint32_t phys;

static void w32(uint32_t off, uint32_t v)
{
	memcpy(mem + off, &v, 4);
}

static void w64(uint32_t off, uint64_t v)
{
	memcpy(mem + off, &v, 8);
}

static uint64_t upd(uint32_t reg, uint32_t val)
{
	return (uint64_t)8 << 60 | (uint64_t)0xF << 44 | (uint64_t)reg << 32 | val;
}

#define TAG_MODEL	0x20000000u
#define TAG_BUF		0x40000000u
/* in the I/O buffer: NUE2's planes, conv 1's output, conv 2's */
#define B_PLANES	0x000		/* 3 x 0x80 (16x8), outputs 2, 1, 0 */
#define B_C1		0x400		/* 4 x 0x80 */
#define B_C2		0x800		/* 2 x 0x100 (int16) */
/* in the weights */
#define M_W1		0x000		/* 4*3*9 weights */
#define M_B1		0x100
#define M_W2		0x200		/* 2*4 */
#define M_B2		0x280

static const int8_t mean[3] = { 100, 110, 120 };

static int16_t w1[4 * 3 * 9], w2[2 * 4];
static int16_t b1[4] = { 30, -20, 5, 0 }, b2[2] = { -100, 200 };

static void pack12(uint32_t off, const int16_t *w, int n)
{
	uint8_t *p = mem + off;
	int i;

	memset(p, 0, (n * 12 + 63) / 64 * 8);
	for (i = 0; i < n; i++) {
		uint32_t bit = i * 12, v = w[i] & 0xFFF;

		p[bit / 8] |= v << (bit % 8);
		p[bit / 8 + 1] |= v >> (8 - bit % 8);
		if (bit % 8 > 4)
			p[bit / 8 + 2] |= v >> (16 - bit % 8);
	}
}

/*
 * The model: head, 3 mode-control entries, I/O tables, LL heads and
 * programs, in the parameter area; the weights in the model area.
 */
static void build(void)
{
	static const uint32_t mctrl_eng[3] = { 6, 1, 1 }, mctrl_mode[3] = { 11, 0, 0 };
	uint32_t prog[3] = { 0x400, 0x600, 0x800 }, n, i, at;
	uint64_t c;

	memset(mem + O_PARM, 0, PARM_SIZE);
	w32(O_PARM + 0, 0x01010007);
	w32(O_PARM + 8, 3);			/* mode_ctrl_num */
	w32(O_PARM + 16, 0x1000);		/* model_size */
	w32(O_PARM + 24, BUF_SIZE);		/* io_buff_size */
	for (i = 0; i < 3; i++) {
		uint32_t m = O_PARM + 44 + i * 92;

		w32(m + 0, 1);			/* LL */
		w32(m + 4, mctrl_eng[i]);
		w32(m + 8, mctrl_mode[i]);
		w32(m + 12, i);			/* layer */
		w32(m + 20, 0x300 + i * 16);	/* the LL head */
		w32(m + 28, 0x200);		/* imem table (shared, all zero) */
		w32(m + 32, 8);
		w32(m + 36, 0x280);
		w32(m + 40, 3);
		/* the head */
		w32(O_PARM + 0x300 + i * 16, i ? 1 : 9);
		w32(O_PARM + 0x300 + i * 16 + 4, prog[i]);
		w32(O_PARM + 0x300 + i * 16 + 12, i ? 0 : 2);
	}
	/* NUE2: SAI0..2 (input, 0 in the model), SAO0..2, then its set-up */
	at = O_PARM + prog[0];
	n = 0;
	w64(at + 8 * n++, upd(0x008, 0));
	w64(at + 8 * n++, upd(0x00C, 0));
	w64(at + 8 * n++, upd(0x010, 0));
	w64(at + 8 * n++, upd(0x018, TAG_BUF | (B_PLANES + 0x100)));
	w64(at + 8 * n++, upd(0x01C, TAG_BUF | (B_PLANES + 0x080)));
	w64(at + 8 * n++, upd(0x020, TAG_BUF | B_PLANES));
	w64(at + 8 * n++, upd(0x004, 1 | 2 | 1 << 14));
	w64(at + 8 * n++, upd(0x024, IW));
	w64(at + 8 * n++, upd(0x028, IW));
	w64(at + 8 * n++, upd(0x030, OW));
	w64(at + 8 * n++, upd(0x034, OW));
	w64(at + 8 * n++, upd(0x038, OW));
	w64(at + 8 * n++, upd(0x044, IW | IH << 16));
	w64(at + 8 * n++, upd(0x058, OW | OH << 16));
	w64(at + 8 * n++, upd(0x05C, 1 | 1 << 16));
	w64(at + 8 * n++, upd(0x060, (uint8_t)mean[0] | (uint8_t)mean[1] << 8 |
			      (uint8_t)mean[2] << 16));
	w64(at + 8 * n++, 0);
	w32(O_PARM + 0x300 + 8, n * 8);
	/* CNN 1: 3x3, 3 -> 4, bias (<< 2), ReLU, int8 out */
	at = O_PARM + prog[1];
	n = 0;
	w64(at + 8 * n++, upd(0x010, TAG_BUF | B_PLANES));
	w64(at + 8 * n++, upd(0x03C, 0));
	w64(at + 8 * n++, upd(0x044, TAG_BUF | B_C1));
	w64(at + 8 * n++, upd(0x048, 0));
	w64(at + 8 * n++, upd(0x030, TAG_MODEL | M_W1));
	w64(at + 8 * n++, upd(0x034, TAG_MODEL | M_B1));
	w64(at + 8 * n++, upd(0x038, TAG_MODEL | M_B1));
	w64(at + 8 * n++, upd(0x020, OW));
	w64(at + 8 * n++, upd(0x024, 0x80));
	w64(at + 8 * n++, upd(0x04C, OW));
	w64(at + 8 * n++, upd(0x050, 0x80));
	w64(at + 8 * n++, upd(0x05C, OW | OH << 12));
	w64(at + 8 * n++, upd(0x060, 3 | 1 << 12));
	w64(at + 8 * n++, upd(0x064, 1 << 4 | 1 << 6 | 1 << 8));
	w64(at + 8 * n++, upd(0x068, 3 | 4 << 8));
	w64(at + 8 * n++, upd(0x06C, 0xF | 2 << 8));
	w64(at + 8 * n++, upd(0x090, 0));
	w64(at + 8 * n++, upd(0x0AC, 1 << 12 | 2 << 4));
	w64(at + 8 * n++, upd(0x0B0, 1 << 12));
	w64(at + 8 * n++, upd(0x0B4, 3 << 12));
	w64(at + 8 * n++, upd(0x004, 1 << 9 | 1 << 12));
	w64(at + 8 * n++, upd(0x200, 0));
	w64(at + 8 * n++, 0);
	w32(O_PARM + 0x310 + 8, n * 8);
	/* CNN 2: 1x1, 4 -> 2, bias, int16 out */
	at = O_PARM + prog[2];
	n = 0;
	w64(at + 8 * n++, upd(0x010, TAG_BUF | B_C1));
	w64(at + 8 * n++, upd(0x03C, 0));
	w64(at + 8 * n++, upd(0x044, TAG_BUF | B_C2));
	w64(at + 8 * n++, upd(0x048, 0));
	w64(at + 8 * n++, upd(0x030, TAG_MODEL | M_W2));
	w64(at + 8 * n++, upd(0x034, TAG_MODEL | M_B2));
	w64(at + 8 * n++, upd(0x038, TAG_MODEL | M_B2));
	w64(at + 8 * n++, upd(0x020, OW));
	w64(at + 8 * n++, upd(0x024, 0x80));
	w64(at + 8 * n++, upd(0x04C, OW * 2));
	w64(at + 8 * n++, upd(0x050, 0x100));
	w64(at + 8 * n++, upd(0x05C, OW | OH << 12));
	w64(at + 8 * n++, upd(0x060, 4 | 1 << 12));
	w64(at + 8 * n++, upd(0x064, 1 << 6 | 1 << 8 | 1 << 9));
	w64(at + 8 * n++, upd(0x068, 4 | 2 << 8));
	w64(at + 8 * n++, upd(0x06C, 4 << 8));
	w64(at + 8 * n++, upd(0x0AC, 1 << 12));
	w64(at + 8 * n++, upd(0x0B0, 1 << 12));
	w64(at + 8 * n++, upd(0x0B4, 1 << 12));
	w64(at + 8 * n++, upd(0x004, 1 << 12));
	w64(at + 8 * n++, upd(0x200, 0));
	w64(at + 8 * n++, 0);
	w32(O_PARM + 0x320 + 8, n * 8);
	/* the weights */
	srand(1405);
	for (i = 0; i < 4 * 3 * 9; i++)
		w1[i] = rand() % 1201 - 600;
	for (i = 0; i < 8; i++)
		w2[i] = rand() % 2001 - 1000;
	pack12(O_MODEL + M_W1, w1, 4 * 3 * 9);
	pack12(O_MODEL + M_W2, w2, 8);
	memcpy(mem + O_MODEL + M_B1, b1, sizeof(b1));
	memcpy(mem + O_MODEL + M_B2, b2, sizeof(b2));
	(void)c;
}

/* ---- the reference ---- */

static int64_t shr(int64_t v, int s)
{
	if (!s)
		return v;
	return v >= 0 ? (v + (1ll << (s - 1))) >> s : -((-v + (1ll << (s - 1))) >> s);
}

static int64_t ss(int64_t v, uint32_t reg)
{
	return shr(v * (int64_t)(reg >> 12 & 0xFFFF), reg >> 4 & 0x1F);
}

static int clamp(int64_t v, int lo, int hi)
{
	return v < lo ? lo : v > hi ? hi : v;
}

static int8_t ref_planes[3][OH][OW];
static int8_t ref_c1[4][OH][OW];
static int16_t ref_c2[2][OH][OW];

static void reference(const uint8_t *y, const uint8_t *uv)
{
	static uint8_t rgb[IH][IW][3];
	int c, s, oy, ox, ky, kx, i, j;

	for (i = 0; i < IH; i++)
		for (j = 0; j < IW; j++) {
			int Y = y[i * IW + j], u = uv[i / 2 * IW + (j & ~1)] - 128;
			int v = uv[i / 2 * IW + (j | 1)] - 128;

			rgb[i][j][0] = clamp(Y + ((359 * v + 128) >> 8), 0, 255);
			rgb[i][j][1] = clamp(Y - ((88 * u + 183 * v + 128) >> 8), 0, 255);
			rgb[i][j][2] = clamp(Y + ((454 * u + 128) >> 8), 0, 255);
		}
	/* NUE2 output oc: colour 2 - oc (B, G, R), bilinear corner to corner, less mean[oc] */
	for (c = 0; c < 3; c++)
		for (oy = 0; oy < OH; oy++)
			for (ox = 0; ox < OW; ox++) {
				uint64_t fy = (uint64_t)oy * ((IH - 1) << 16) / (OH - 1);
				uint64_t fx = (uint64_t)ox * ((IW - 1) << 16) / (OW - 1);
				int y0 = fy >> 16, x0 = fx >> 16, y1 = y0 + 1 < IH ? y0 + 1 : IH - 1;
				int x1 = x0 + 1 < IW ? x0 + 1 : IW - 1, col = 2 - c;
				uint64_t ay = fy & 0xFFFF, ax = fx & 0xFFFF;
				uint64_t top = rgb[y0][x0][col] * (0x10000 - ax) + rgb[y0][x1][col] * ax;
				uint64_t bot = rgb[y1][x0][col] * (0x10000 - ax) + rgb[y1][x1][col] * ax;
				int64_t v = (int64_t)((top * (0x10000 - ay) + bot * ay + (1ull << 31)) >> 32);

				ref_planes[c][oy][ox] = clamp(v - mean[c], -128, 127);
			}
	/* conv 1 reads the planes from the buffer's start: outputs 2, 1, 0 */
	for (s = 0; s < 4; s++)
		for (oy = 0; oy < OH; oy++)
			for (ox = 0; ox < OW; ox++) {
				int64_t a = 0, v;

				for (c = 0; c < 3; c++)
					for (ky = 0; ky < 3; ky++)
						for (kx = 0; kx < 3; kx++) {
							int iy = oy + ky - 1, ix = ox + kx - 1;

							if (iy < 0 || iy >= OH || ix < 0 || ix >= OW)
								continue;
							a += w1[((s * 3 + c) * 3 + ky) * 3 + kx] *
							     ref_planes[2 - c][iy][ix];
						}
				v = ss(a, 1 << 12 | 2 << 4) + ((int64_t)b1[s] << 2);
				v = clamp(ss(v, 1 << 12), -32768, 32767);
				v = v < 0 ? 0 : v;		/* ReLU */
				ref_c1[s][oy][ox] = clamp(shr(ss(v, 3 << 12), 8), -128, 127);
			}
	for (s = 0; s < 2; s++)
		for (oy = 0; oy < OH; oy++)
			for (ox = 0; ox < OW; ox++) {
				int64_t a = 0, v;

				for (c = 0; c < 4; c++)
					a += w2[s * 4 + c] * ref_c1[c][oy][ox];
				v = a + ((int64_t)b2[s] << 4);
				ref_c2[s][oy][ox] = clamp(ss(clamp(v, -32768, 32767), 1 << 12),
							  -32768, 32767);
			}
}

static int compare(const char *what, const void *got, const void *want, size_t n)
{
	int ok = !memcmp(got, want, n);

	EXPECT(ok, "%s as the reference", what);
	return ok;
}

static void input(uint32_t seed)
{
	uint8_t *y = mem + O_IN, *uv = y + IW * IH;
	int i;

	srand(seed);
	for (i = 0; i < IW * IH; i++)
		y[i] = rand();
	for (i = 0; i < IW * IH / 2; i++)
		uv[i] = rand();
	reference(y, uv);
}

static int run(int fd, int expect_ok)
{
	VENDOR_AIS_FLOW_JOB_INFO job;
	uint8_t in[VENDOR_AIS_FLOW_PROC_INPUT_SIZE];
	uint32_t v;
	int ok = 1;

	memset(in, 0, sizeof(in));
	v = phys + O_PARM;
	memcpy(in, &v, 4);			/* net_addr: not read by open_kflow_ai */
	v = phys + O_IN;
	memcpy(in + 4, &v, 4);			/* imem[0]: Y */
	v = IW * IH;
	memcpy(in + 4 + 8, &v, 4);
	v = phys + O_IN + IW * IH;
	memcpy(in + 4 + 16, &v, 4);		/* imem[1]: UV */
	v = IW * IH / 2;
	memcpy(in + 4 + 24, &v, 4);
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_INPUT_INIT, in) == 0, "INPUT_INIT");
	memset(&job, 0, sizeof(job));
	job.job_id = 0;
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_PUSH_JOB, &job) == 0 && job.wait_ms == 0, "PUSH job 0");
	job.job_id = KFLOW_AI_JOB_PULL;
	if (expect_ok) {
		EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_PULL_JOB, &job) == 0 && job.rv == 0 &&
		       job.info == KFLOW_AI_PULL_EOL && job.job_id == 2,
		       "PULL: done, the last job 2 (rv %d info %d job %u)", job.rv, job.info, job.job_id);
		ok &= compare("NUE2's BGR planes", mem + O_BUF + B_PLANES, ref_planes[2], 0x80) &&
		      compare("", mem + O_BUF + B_PLANES + 0x80, ref_planes[1], 0x80) &&
		      compare("", mem + O_BUF + B_PLANES + 0x100, ref_planes[0], 0x80);
		ok &= compare("conv 3x3 + bias + ReLU (int8)", mem + O_BUF + B_C1, ref_c1, sizeof(ref_c1));
		ok &= compare("conv 1x1 + bias (int16)", mem + O_BUF + B_C2, ref_c2, sizeof(ref_c2));
	} else {
		EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_PULL_JOB, &job) == 0 && job.rv == -3 &&
		       job.info == KFLOW_AI_PULL_FAIL,
		       "PULL: the broken network failed (rv %d info %d)", job.rv, job.info);
	}
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_INPUT_UNINIT, in) == 0, "INPUT_UNINIT");
	return ok;
}

int main(int argc, char **argv)
{
	char ver[32];
	VENDOR_AIS_FLOW_ID id = { 0, 0 };
	VENDOR_AIS_FLOW_MAP_MEM_INFO map;
	VENDOR_AIS_FLOW_CORE_INFO core = { 0x010201 };
	VENDOR_AIS_FLOW_JOBLIST_INFO list = { 0, 3, 3, 2, 0 };
	VENDOR_AIS_FLOW_JOB_INFO job;
	unsigned int i;
	int fd, mfd;

	phys = argc > 1 ? strtoul(argv[1], NULL, 0) : 0x09600000;
	fd = open("/dev/nvt_ai_module0", O_RDWR);
	EXPECT(fd >= 0, "open /dev/nvt_ai_module0");
	if (fd >= 0) {
		memset(ver, 0, sizeof(ver));
		EXPECT(ioctl(fd, AI_IOC_GET_VER, ver) == 0 && !strcmp(ver, KDRV_AI_IMPL_VERSION),
		       "kdrv_ai version " KDRV_AI_IMPL_VERSION);
		close(fd);
	}
	mfd = open("/dev/mem", O_RDWR | O_SYNC);
	EXPECT(mfd >= 0, "open /dev/mem");
	if (mfd < 0)
		return 1;
	mem = mmap(NULL, MAP_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, phys);
	EXPECT(mem != MAP_FAILED, "map 0x%x", phys);
	if (mem == MAP_FAILED)
		return 1;
	build();

	fd = open("/dev/kflow_ai_net", O_RDWR);
	EXPECT(fd >= 0, "open /dev/kflow_ai_net");
	if (fd < 0)
		return 1;
	memset(ver, 0, sizeof(ver));
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_GET_VER, ver) == 0 &&
	       !strcmp(ver, KFLOW_AI_IMPL_VERSION), "kflow_ai version " KFLOW_AI_IMPL_VERSION);
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_NET_INIT, &id) == 0 &&
	       id.ai_support_net_max == KFLOW_AI_NET_MAX, "NET_INIT: 16 networks");
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_CORE_INIT, &core) == 0 && core.info == 0x010201,
	       "CORE_INIT: cnn 2 nue 1 nue2 1");

	memset(&map, 0, sizeof(map));
	map.parm.user_parm.pa = phys + O_PARM;
	map.parm.user_parm.va = (uint32_t)(uintptr_t)(mem + O_PARM);
	map.parm.user_parm.size = PARM_SIZE;
	map.parm.user_model.pa = phys + O_MODEL;
	map.parm.user_model.va = (uint32_t)(uintptr_t)(mem + O_MODEL);
	map.parm.user_model.size = 0x1000;
	map.parm.user_buff.pa = phys + O_BUF;
	map.parm.user_buff.va = (uint32_t)(uintptr_t)(mem + O_BUF);
	map.parm.user_buff.size = BUF_SIZE;
	map.parm.kerl_parm.pa = phys + O_KERL;
	map.parm.kerl_parm.va = (uint32_t)(uintptr_t)(mem + O_KERL);
	map.parm.kerl_parm.size = PARM_SIZE;
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_REMAP_ADDR, &map) == 0, "REMAP_ADDR");
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_PARS_MODEL, &map) == 0, "PARS_MODEL");
	EXPECT(!memcmp(mem + O_KERL + 44, mem + O_PARM + 44, 3 * 92), "the kernel's copy of the tables");
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_NEW_JOBLIST, &list) == 0, "NEW_JOBLIST");
	for (i = 0; i < 3; i++) {
		memset(&job, 0, sizeof(job));
		job.job_id = i;
		job.info = (uint32_t)(uintptr_t)(mem + O_PARM + 44 + i * 92);
		job.engine_id = i ? 0 : 2;
		EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_SET_JOB, &job) == 0, "SET_JOB %u", i);
	}
	for (i = 0; i < 2; i++) {
		memset(&job, 0, sizeof(job));
		job.job_id = i;
		job.info = i + 1;
		EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_BIND_JOB, &job) == 0, "BIND_JOB %u -> %u", i, i + 1);
	}
	memset(&job, 0, sizeof(job));
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_UNBIND_JOB, &job) == 0 && job.info == 1 && job.info2 == 1,
	       "sum: 1 source, 1 dest");

	input(1);
	run(fd, 1);
	input(2);
	run(fd, 1);

	/* a broken list in layer 1 (an unknown command): the run fails, the next one runs */
	w64(O_PARM + 0x600 + 8 * 7, 0xF000000000000000ull);
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_PARS_MODEL, &map) == 0, "PARS_MODEL (broken)");
	input(3);
	run(fd, 0);
	build();
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_PARS_MODEL, &map) == 0, "PARS_MODEL (fixed)");
	input(4);
	run(fd, 1);

	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_DEL_JOBLIST, &list) == 0, "DEL_JOBLIST");
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_CORE_UNINIT, &core) == 0, "CORE_UNINIT");
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_UNMAP_ADDR, &map) == 0, "UNMAP_ADDR");
	EXPECT(ioctl(fd, VENDOR_AIS_FLOW_IOC_NET_UNINIT, &id) == 0, "NET_UNINIT");
	close(fd);
	printf("%d failure(s)\n", fails);
	return fails ? 1 : 0;
}
