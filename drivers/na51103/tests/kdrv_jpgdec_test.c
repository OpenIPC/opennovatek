// SPDX-License-Identifier: GPL-2.0
/*
 * open_kdrv_jpgdec on the host: jpeg_sw_decode() (the IJG library and
 * Novatek's glue, built from ../kdrv_jpgdec/ with the shims in
 * kdrv_jpgdec_host/) against PIL's decode of the same pictures
 * (kdrv_jpgdec_data.h, from gen_kdrv_jpgdec_data.py): a 56x40 4:2:0
 * baseline and progressive JPEG decode to a 64x48 YUV420 semi-planar
 * buffer -- Y, then Cb/Cr interleaved -- with black (Y 0, UV 128) padding,
 * uv_swap swaps the chroma, a short output buffer and broken data fail,
 * truncated data stays inside its buffers.
 * Built with AddressSanitizer by tests/Makefile.
 */
#include "host.h"
#include <kdrv_videojpeg/kdrv_videodec_jpeg.h>
#include "kdrv_jpgdec_data.h"

/* sw_dec_proc.c (the /proc switch) is not built here */
int g_stuff_zeros;
int host_kmalloc_fail;

_Static_assert(__builtin_offsetof(JpgSWDec, uv_swap) == 0x10, "uv_swap");
_Static_assert(sizeof(void *) != 4 || __builtin_offsetof(JpgSWDec, jpeg_hdr_addr) == 0x14,
	       "jpeg_hdr_addr");
_Static_assert(sizeof(void *) != 4 || __builtin_offsetof(JpgSWDec, error_type) == 0x24,
	       "error_type");

#define BG_W	64
#define BG_H	48
#define RAW	(BG_W * BG_H * 3 / 2)

static int maxdiff;

/* jpgdec_main.c's module parameter (not linked here): act on uv_swap */
int jpgdec_honor_uv_swap = 1;
int jpeg_sw_decode(JpgSWDec *dec_param);

static unsigned char *decode(const unsigned char *jpg, unsigned int len, int uv_swap,
			     unsigned int raw, JpgSWDec *d)
{
	unsigned char *in = malloc(len);	/* exact size: ASan sees overreads */
	unsigned char *out = malloc(RAW);

	memcpy(in, jpg, len);
	memset(out, 0xa5, RAW);
	memset(d, 0, sizeof(*d));
	d->jpeg_hdr_addr = in;
	d->bs_size = len;
	d->yuv_addr_va = out;
	d->raw_size = raw;
	d->uv_swap = uv_swap;
	jpeg_sw_decode(d);
	free(in);
	return out;
}

static void near(int got, int want, int tol, const char *what, int x, int y)
{
	int diff = abs(got - want);

	if (diff > maxdiff)
		maxdiff = diff;
	if (diff > tol) {
		fprintf(stderr, "%s (%d,%d): %d, PIL %d\n", what, x, y, got, want);
		test_failures++;
	}
}

static void check_picture(const char *name, const unsigned char *jpg, unsigned int len,
			  const unsigned char *ref_y, const unsigned char *ref_uv)
{
	JpgSWDec d;
	unsigned char *out, *sw;
	int x, y;

	maxdiff = 0;
	out = decode(jpg, len, 0, RAW, &d);
	CHECK_EQ(d.error_type, 0);
	CHECK_EQ(d.img_width, JD_W);
	CHECK_EQ(d.img_height, JD_H);
	CHECK_EQ(d.bg_width, BG_W);
	CHECK_EQ(d.bg_height, BG_H);

	for (y = 0; y < BG_H; y++)
		for (x = 0; x < BG_W; x++) {
			int v = out[y * BG_W + x];

			if (x < JD_W && y < JD_H)
				near(v, ref_y[y * JD_W + x], 2, "Y", x, y);
			else
				near(v, 0, 0, "Y padding", x, y);
		}
	for (y = 0; y < BG_H / 2; y++)
		for (x = 0; x < BG_W / 2; x++) {
			const unsigned char *c = out + BG_W * BG_H + y * BG_W + 2 * x;

			if (x < JD_W / 2 && y < JD_H / 2) {
				near(c[0], ref_uv[(y * JD_W / 2 + x) * 2], 3, "Cb", x, y);
				near(c[1], ref_uv[(y * JD_W / 2 + x) * 2 + 1], 3, "Cr", x, y);
			} else {
				near(c[0], 128, 0, "Cb padding", x, y);
				near(c[1], 128, 0, "Cr padding", x, y);
			}
		}
	printf("  %s: %ux%u in %ux%u, max difference from PIL %d\n", name, d.img_width,
	       d.img_height, d.bg_width, d.bg_height, maxdiff);

	/* uv_swap: the same picture, Cr first */
	sw = decode(jpg, len, 1, RAW, &d);
	CHECK_EQ(d.error_type, 0);
	CHECK(!memcmp(sw, out, BG_W * BG_H));
	for (x = 0; x < BG_W * BG_H / 2; x += 2) {
		CHECK_EQ(sw[BG_W * BG_H + x], out[BG_W * BG_H + x + 1]);
		CHECK_EQ(sw[BG_W * BG_H + x + 1], out[BG_W * BG_H + x]);
	}
	free(sw);
	free(out);

	/* an output buffer one byte short is refused, nothing written */
	out = decode(jpg, len, 0, RAW - 1, &d);
	CHECK_EQ(d.error_type, -1);
	CHECK_EQ(out[0], 0xa5);
	free(out);
}

int main(void)
{
	JpgSWDec d;
	unsigned char junk[64];
	unsigned char *out;

	check_picture("baseline", jd_base_jpg, sizeof(jd_base_jpg), jd_base_y, jd_base_uv);
	check_picture("progressive", jd_prog_jpg, sizeof(jd_prog_jpg), jd_prog_y, jd_prog_uv);

	/*
	 * cut short in the entropy-coded data: IJG warns and fills with zero
	 * bits (the decoder's "insufficient data" path); under ASan this
	 * checks it stays inside its buffers, whatever it reports
	 */
	out = decode(jd_base_jpg, sizeof(jd_base_jpg) / 2, 0, RAW, &d);
	free(out);
	out = decode(jd_prog_jpg, sizeof(jd_prog_jpg) / 2, 0, RAW, &d);
	free(out);
	/* headers only */
	out = decode(jd_base_jpg, 200, 0, RAW, &d);
	CHECK_EQ(d.error_type, -1);
	free(out);

	/*
	 * dimensions whose padded output size wraps 32 bits: 65344 x 43824 is
	 * 4295215104 bytes, 485888 in 32-bit int arithmetic, which a buffer
	 * of that size would have passed. Refused before anything is written
	 * (the real buffer here is RAW bytes: ASan would see the writes).
	 */
	{
		static unsigned char big[sizeof(jd_prog_jpg) > sizeof(jd_base_jpg) ?
					 sizeof(jd_prog_jpg) : sizeof(jd_base_jpg)];
		const unsigned char *src[2] = { jd_base_jpg, jd_prog_jpg };
		size_t len[2] = { sizeof(jd_base_jpg), sizeof(jd_prog_jpg) };
		size_t i;
		int k, sof;

		for (k = 0; k < 2; k++) {
			memcpy(big, src[k], len[k]);
			sof = 0;
			for (i = 2; i + 8 < len[k]; i++)
				if (big[i] == 0xff && (big[i + 1] == 0xc0 || big[i + 1] == 0xc2)) {
					big[i + 5] = 43824 >> 8;	/* height */
					big[i + 6] = 43824 & 0xff;
					big[i + 7] = 65344 >> 8;	/* width */
					big[i + 8] = 65344 & 0xff;
					sof = 1;
					break;
				}
			CHECK(sof);
			out = decode(big, len[k], 0, 485888, &d);
			CHECK_EQ(d.error_type, -1);
			free(out);
		}
	}

	/*
	 * jpgdecInit()'s own allocations (private, decompressor, error
	 * manager) failing one by one: refused, and jpgdecFree() frees only
	 * what was allocated (ASan: no wild free, no leak)
	 */
	{
		int n;

		for (n = 1; n <= 3; n++) {
			host_kmalloc_fail = n;
			out = decode(jd_base_jpg, sizeof(jd_base_jpg), 0, RAW, &d);
			CHECK_EQ(d.error_type, -1);
			CHECK_EQ(host_kmalloc_fail, 0);
			free(out);
		}
	}

	/* not a JPEG */
	memset(junk, 0x5a, sizeof(junk));
	out = decode(junk, sizeof(junk), 0, RAW, &d);
	CHECK_EQ(d.error_type, -1);
	free(out);

	TEST_DONE();
}
