// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for gm2d68_copy_list (open_gs's keep-frame copy on the GM2D):
 * the lists it builds are run by a small interpreter of the registers they
 * write (copy blits only, as docs/gm2d.md and qemu-bench's gm-2d model
 * read them) over a simulated memory, and must copy exactly the blocks'
 * bytes and nothing else.
 */
#include "host.h"
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "../gm2d/gm2d_logic.h"

#define MEM	(1u << 23)	/* 8 MiB at physical 0 */
#define GS_SEGS	32	/* gs_core.h GS_COPY_SEGS */
static uint8_t mem[MEM], ref[MEM];

/* the engine: runs a list's copy blits; -1 on anything else */
static int run(const unsigned int *l, int words)
{
	unsigned int r[0x150 / 4];
	int i;

	memset(r, 0, sizeof(r));
	if (words < 2 || (words & 1))
		return -1;
	for (i = 0; i < words; i += 2) {
		unsigned int reg = l[i] & GM2D_LL_OFF_MASK, v = l[i + 1];

		if (reg == GM2D_LL_NOP)
			continue;
		if (reg >= 0x150 || (reg & 3))
			return -1;
		r[reg / 4] = v;
		if (reg == GM2D_BLIT_CMD) {
			unsigned int fmt = v & 15, bpp = fmt == GM2D_FMT_ARGB8888 ? 4 :
				fmt == GM2D_FMT_RGB565 ? 2 : 0;
			unsigned int w = r[GM2D_BLIT_SRCRESOL / 4] & 0xFFFF;
			unsigned int h = r[GM2D_BLIT_SRCRESOL / 4] >> 16, y;
			unsigned int tw = r[GM2D_TARGET_RESOLXY / 4] & 0xFFFF;
			unsigned int th = r[GM2D_TARGET_RESOLXY / 4] >> 16;

			if (!bpp || v >> 4 || (r[GM2D_TARGET_MODE / 4] & 15) != fmt ||
			    !(r[GM2D_TARGET_MODE / 4] >> 31) ||
			    r[GM2D_TARGET_BLEND / 4] != GM2D_BLEND_SRCCOPY ||
			    r[GM2D_BLIT_DSTADDR / 4] || r[GM2D_CLIPMIN / 4] ||
			    r[GM2D_CLIPMAX / 4] != r[GM2D_TARGET_RESOLXY / 4] || w > tw || h > th ||
			    (w & 1))
				return -1;
			for (y = 0; y < h; y++) {
				unsigned long s = r[GM2D_BLIT_SRCADDR / 4] +
						  (unsigned long)y * r[GM2D_BLIT_SRCSTRIDE / 4];
				unsigned long d = r[GM2D_TARGET_BAR / 4] +
						  (unsigned long)y * r[GM2D_TARGET_STRIDE / 4];

				if (s + w * bpp > MEM || d + w * bpp > MEM || (s & 3) || (d & 3))
					return -1;
				memmove(mem + d, mem + s, w * bpp);
			}
		}
	}
	return 0;
}

static void fill(void)
{
	unsigned int i, x = 12345;

	for (i = 0; i < MEM; i++) {
		x = x * 1103515245u + 12345u;
		mem[i] = (uint8_t)(x >> 16);
	}
	memcpy(ref, mem, MEM);
}

/* what the blocks should do, on ref */
static void expect_copy(const struct gm2d68_block *b, int n)
{
	int i;
	unsigned int y;

	for (i = 0; i < n; i++) {
		if (!b[i].height) {
			memmove(ref + b[i].dst, ref + b[i].src, b[i].width);
			continue;
		}
		for (y = 0; y < b[i].height; y++)
			memmove(ref + b[i].dst + y * b[i].lineoffset,
				ref + b[i].src + y * b[i].lineoffset, b[i].width);
	}
}

static unsigned int list[GM2D_CWORDS];

static void check_copy(const struct gm2d68_block *b, int n)
{
	int words;

	fill();
	words = gm2d68_copy_list(b, n, list, GM2D_CWORDS);
	CHECK(words > 0);
	CHECK(words <= GM2D_CWORDS);
	CHECK_EQ(list[words - 2], GM2D_LL_WAIT_GM2D | GM2D_LL_WAIT_SSCA | GM2D_LL_NOP);
	CHECK_EQ(run(list, words), 0);
	expect_copy(b, n);
	CHECK(!memcmp(mem, ref, MEM));
}

/* a 1920x1080 NV12 frame's windows, as kf_rects makes them */
static void test_rects(void)
{
	const unsigned int bw = 1920, bh = 1080, S = 0x10000, D = 0x400000;
	struct gm2d68_block b[GS_SEGS];
	int n = 0, i;

	/* three windows of a 4x4 split kept, one 8-byte-placed odd one */
	static const unsigned int box[][4] = {
		{ 0, 0, 480, 270 }, { 960, 270, 480, 270 }, { 1440, 810, 480, 270 },
		{ 8, 2, 64, 2 },
	};
	for (i = 0; i < 4; i++) {
		unsigned int x = box[i][0], y = box[i][1], w = box[i][2], h = box[i][3];

		b[n++] = (struct gm2d68_block){ D + y * bw + x, S + y * bw + x, w, h, bw };
		b[n++] = (struct gm2d68_block){ D + bw * bh + y / 2 * bw + x,
						S + bw * bh + y / 2 * bw + x, w, h / 2, bw };
	}
	check_copy(b, n);
}

/* frames copied whole: rows of 4096 bytes and a remainder */
static void test_whole(void)
{
	struct gm2d68_block b[2];

	b[0] = (struct gm2d68_block){ 0x400000, 0x10000, 1920 * 1080 * 3 / 2, 0, 0 };
	check_copy(b, 1);
	/* remainders: 8-byte (ARGB8888), 4-byte (RGB565), and none */
	b[0] = (struct gm2d68_block){ 0x200000, 0x10000, 4096 * 3 + 8 * 7, 0, 0 };
	check_copy(b, 1);
	b[0] = (struct gm2d68_block){ 0x200000, 0x10000, 4096 + 12, 0, 0 };
	check_copy(b, 1);
	b[0] = (struct gm2d68_block){ 0x200000, 0x10000, 4, 0, 0 };
	check_copy(b, 1);
	b[0] = (struct gm2d68_block){ 0x200000, 0x10000, 4096 * 2, 0, 0 };
	b[1] = (struct gm2d68_block){ 0x300000, 0x18000, 100, 0, 0 };
	check_copy(b, 2);
}

/* what the engine cannot do is refused, not done partly */
static void test_refused(void)
{
	struct gm2d68_block b[GS_SEGS + 40];
	int i;

	CHECK_EQ(gm2d68_copy_list(b, 0, list, GM2D_CWORDS), -1);
	b[0] = (struct gm2d68_block){ 0x2000, 0x1000, 12, 4, 64 };	/* 3 pixels */
	CHECK_EQ(gm2d68_copy_list(b, 1, list, GM2D_CWORDS), -1);
	b[0] = (struct gm2d68_block){ 0x2002, 0x1000, 16, 4, 64 };	/* address */
	CHECK_EQ(gm2d68_copy_list(b, 1, list, GM2D_CWORDS), -1);
	b[0] = (struct gm2d68_block){ 0x2000, 0x1000, 16, 4, 66 };	/* line offset */
	CHECK_EQ(gm2d68_copy_list(b, 1, list, GM2D_CWORDS), -1);
	b[0] = (struct gm2d68_block){ 0x2000, 0x1000, 128, 4, 64 };	/* wider than lines */
	CHECK_EQ(gm2d68_copy_list(b, 1, list, GM2D_CWORDS), -1);
	b[0] = (struct gm2d68_block){ 0x2000, 0x1000, 10, 0, 0 };	/* linear, 2 bytes */
	CHECK_EQ(gm2d68_copy_list(b, 1, list, GM2D_CWORDS), -1);
	b[0] = (struct gm2d68_block){ 0x2000, 0x1000, 0, 0, 0 };
	CHECK_EQ(gm2d68_copy_list(b, 1, list, GM2D_CWORDS), -1);
	b[0] = (struct gm2d68_block){ 0x2000, 0x1000, 8, 0x10000, 8 };	/* lines */
	CHECK_EQ(gm2d68_copy_list(b, 1, list, GM2D_CWORDS), -1);
	/* gs's most (GS_SEGS blocks, each with a remainder) fit one list */
	for (i = 0; i < GS_SEGS; i++)
		b[i] = (struct gm2d68_block){ 0x200000 + i * 0x8000, 0x10000 + i * 0x8000,
					      4096 + 4, 0, 0 };
	CHECK(gm2d68_copy_list(b, GS_SEGS, list, GM2D_CWORDS) > 0);
	/* more than a list holds is refused */
	for (i = 0; i < GS_SEGS + 40; i++)
		b[i] = (struct gm2d68_block){ 0x200000, 0x10000, 4096 + 4, 0, 0 };
	CHECK_EQ(gm2d68_copy_list(b, GS_SEGS + 40, list, GM2D_CWORDS), -1);
}

int main(void)
{
	test_rects();
	test_whole();
	test_refused();
	TEST_DONE();
}
