// SPDX-License-Identifier: GPL-2.0
/*
 * gfx_probe: run a fixed matrix of AGE and SSCA jobs through
 * /dev/kflow_gfx, one job per ioctl, printing one line per job:
 *
 *   P <n> <engine> <description> ret=<r>
 *
 * Job n's destination is at 0x09800000 + n * 0x10000, so in a register
 * trace of the engines (qemu-bench's nvt-engine trace=on) every job can
 * be found by its destination address. Used to record what the vendor
 * modules program for each format, operation and option, and to compare
 * the open modules' lists with that record (docs/gfx2d.md).
 *
 *   gfx_probe [age|ssca|all]
 */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <kdrv_gfx2d/kdrv_ssca.h>
#include <kflow_gfx/gfx_ioctl.h>

#define SRC	0x09600000u
#define SRC2	0x09700000u
#define DST(n)	(0x09800000u + (uint32_t)(n) * 0x10000u)
#define W	64
#define H	32

static int fd, n;

struct ufmt {
	const char *name;
	uint32_t code;
	int planes;
	int bpp[3];
};

static const struct ufmt fmts[] = {
	{ "ARGB8888", GFX_AGE_UFMT_ARGB8888, 1, { 4 } },
	{ "ARGB1555", GFX_AGE_UFMT_ARGB1555, 1, { 2 } },
	{ "RGBA5551", GFX_AGE_UFMT_RGBA5551, 1, { 2 } },
	{ "BGR888", GFX_AGE_UFMT_BGR888, 1, { 3 } },
	{ "RGB888", GFX_AGE_UFMT_RGB888, 1, { 3 } },
	{ "R_G_B", GFX_AGE_UFMT_R_G_B, 3, { 1, 1, 1 } },
	{ "YUV444", GFX_AGE_UFMT_YUV444, 1, { 3 } },
	{ "YUV_A", GFX_AGE_UFMT_YUV_A, 2, { 3, 1 } },
	{ "NV12", GFX_AGE_UFMT_Y_UV_420, 2, { 1, 1 } },
	{ "NV21", GFX_AGE_UFMT_Y_VU_420, 2, { 1, 1 } },
	{ "Y8", GFX_AGE_UFMT_Y8, 1, { 1 } },
	{ "UYVY", GFX_AGE_UFMT_UYVY, 1, { 2 } },
};
#define NFMT ((int)(sizeof(fmts) / sizeof(fmts[0])))

static void pic(uint32_t base, const struct ufmt *f, uint32_t *addr, uint16_t *lofs,
		int w)
{
	int p;

	for (p = 0; p < f->planes; p++) {
		addr[p] = base + p * 0x8000;
		lofs[p] = w * f->bpp[p];
	}
}

static int run(unsigned long cmd, void *arg)
{
	return ioctl(fd, cmd, arg) < 0 ? -errno : 0;
}

struct age_job {
	struct gfx_age_src1 s1;
	struct gfx_age_src2 s2;
	struct gfx_age_blend bl;
	struct gfx_age_dst d;
};

static void age_init(struct age_job *j)
{
	memset(j, 0, sizeof(*j));
}

static void age_src1(struct age_job *j, const struct ufmt *f, uint32_t type)
{
	j->s1.en = 1;
	pic(SRC, f, j->s1.addr, j->s1.lofs, W);
	j->s1.width = W;
	j->s1.height = H;
	j->s1.fmt = f->code;
	j->s1.type = type;
}

static void age_src2(struct age_job *j, const struct ufmt *f, uint32_t type, int pat)
{
	j->s2.en = 1;
	j->s2.pat_en = pat;
	if (!pat)
		pic(SRC2, f, j->s2.addr, j->s2.lofs, W);
	j->s2.width = W;
	j->s2.height = H;
	j->s2.fmt = f->code;
	j->s2.type = type;
}

static void age_dst(struct age_job *j, const struct ufmt *f, uint32_t type, int w)
{
	pic(DST(n), f, j->d.addr, j->d.lofs, w);
	j->d.fmt = f->code;
	j->d.type = type;
}

static void age_go(unsigned long cmd, struct age_job *j, const char *desc)
{
	struct gfx_age_ioc a = { 1, (uint32_t)(uintptr_t)&j->s1, (uint32_t)(uintptr_t)&j->s2,
				 (uint32_t)(uintptr_t)&j->bl, (uint32_t)(uintptr_t)&j->d };

	printf("P %d age %s ret=%d\n", n, desc, run(cmd, &a));
	fflush(stdout);
	n++;
}

static void probe_age(void)
{
	struct age_job j;
	char d[128];
	int a, b, t, k;

	/* copy, every source format to every destination format, three types */
	for (t = 0; t < 3; t++)
		for (a = 0; a < NFMT; a++)
			for (b = 0; b < NFMT; b++) {
				age_init(&j);
				age_src1(&j, &fmts[a], t);
				age_dst(&j, &fmts[b], t, W);
				snprintf(d, sizeof(d), "copy %s->%s type %d", fmts[a].name,
					 fmts[b].name, t);
				age_go(IOCTL_GFX_AGE_COPY, &j, d);
			}
	/* source and destination types differ */
	for (t = 0; t < 3; t++)
		for (k = 0; k < 3; k++) {
			age_init(&j);
			age_src1(&j, &fmts[8], t);
			age_dst(&j, &fmts[0], k, W);
			snprintf(d, sizeof(d), "copy NV12 type %d -> ARGB8888 type %d", t, k);
			age_go(IOCTL_GFX_AGE_COPY, &j, d);
			age_init(&j);
			age_src1(&j, &fmts[0], t);
			age_dst(&j, &fmts[8], k, W);
			snprintf(d, sizeof(d), "copy ARGB8888 type %d -> NV12 type %d", t, k);
			age_go(IOCTL_GFX_AGE_COPY, &j, d);
		}
	/* rotations */
	for (a = 0; a < NFMT; a++)
		for (k = 0; k < 8; k++) {
			age_init(&j);
			age_src1(&j, &fmts[a], 0);
			j.s1.op = 1;
			j.s1.mode = k;
			age_dst(&j, &fmts[a], 0, (k & 1) ? H : W);
			snprintf(d, sizeof(d), "rotate %s mode %d", fmts[a].name, k);
			age_go(IOCTL_GFX_AGE_ROTATE, &j, d);
		}
	/* fills: colour 0x44332211 */
	for (b = 0; b < NFMT; b++)
		for (t = 0; t < 3; t++) {
			age_init(&j);
			age_src2(&j, &fmts[b], t, 1);
			j.s2.data[0] = 0x11;
			j.s2.data[1] = 0x22;
			j.s2.data[2] = 0x33;
			j.s2.data[3] = 0x44;
			age_dst(&j, &fmts[b], t, W);
			snprintf(d, sizeof(d), "fill %s type %d", fmts[b].name, t);
			age_go(IOCTL_GFX_AGE_DRAW_RECT, &j, d);
		}
	/* fill with an ARGB colour into a YUV destination and back */
	for (a = 0; a < NFMT; a++) {
		age_init(&j);
		age_src2(&j, &fmts[0], 1, 1);
		j.s2.data[0] = 0x11;
		j.s2.data[1] = 0x22;
		j.s2.data[2] = 0x33;
		j.s2.data[3] = 0x44;
		age_dst(&j, &fmts[a], 1, W);
		snprintf(d, sizeof(d), "fill ARGB8888 colour -> %s", fmts[a].name);
		age_go(IOCTL_GFX_AGE_DRAW_LINE, &j, d);
	}
	/* gradient */
	age_init(&j);
	age_src2(&j, &fmts[0], 0, 1);
	j.s2.mode = 1;
	for (k = 0; k < 0x40; k++)
		j.s2.data[k] = 0x10 + k;
	j.s2.ext[0] = 0x81;
	j.s2.ext[1] = 0x82;
	age_dst(&j, &fmts[0], 0, W);
	age_go(IOCTL_GFX_AGE_DRAW_RECT, &j, "gradient ARGB8888");
	/* source 2 a picture, no source 1 */
	for (b = 0; b < NFMT; b++) {
		age_init(&j);
		age_src2(&j, &fmts[b], 0, 0);
		age_dst(&j, &fmts[b], 0, W);
		snprintf(d, sizeof(d), "src2 picture %s", fmts[b].name);
		age_go(IOCTL_GFX_AGE_DRAW_RECT, &j, d);
	}
	/* blending: every type and mode, source 1 over a picture */
	for (t = 0; t < 14; t++)
		for (k = 0; k < 4; k++) {
			age_init(&j);
			age_src1(&j, &fmts[0], 0);
			age_src2(&j, &fmts[0], 0, 0);
			j.bl.en = 1;
			j.bl.type = t;
			j.bl.mode = k;
			j.bl.src1_alpha = 0x80;
			age_dst(&j, &fmts[0], 0, W);
			snprintf(d, sizeof(d), "blend type %d mode %d", t, k);
			age_go(IOCTL_GFX_AGE_COPY, &j, d);
		}
	/* blending: each byte of the block on its own */
	{
		static const int off[] = { 1, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 0x14, 0x18, 0x19,
					   0x1a, 0x1b, 0x1c, 0x1d, 0x24, 0x25, 0x26, 0x27, 0x28,
					   0x29, 0x2a };
		for (k = 0; k < (int)(sizeof(off) / sizeof(off[0])); k++)
			for (t = 0; t < 2; t++) {
				age_init(&j);
				age_src1(&j, &fmts[0], 0);
				age_src2(&j, &fmts[0], 0, 0);
				j.bl.en = 1;
				j.bl.type = 3;
				j.bl.mode = 1;
				((uint8_t *)&j.bl)[off[k]] = t ? 0x5a : 0x01;
				age_dst(&j, &fmts[0], 0, W);
				snprintf(d, sizeof(d), "blend byte 0x%02x = 0x%02x", off[k],
					 t ? 0x5a : 0x01);
				age_go(IOCTL_GFX_AGE_COPY, &j, d);
			}
	}
	/* blending with a source 2 pattern */
	age_init(&j);
	age_src1(&j, &fmts[1], 0);
	age_src2(&j, &fmts[1], 0, 1);
	j.s2.data[0] = 0x55;
	j.bl.en = 1;
	j.bl.type = 3;
	j.bl.mode = 0;
	age_dst(&j, &fmts[1], 0, W);
	age_go(IOCTL_GFX_AGE_COPY, &j, "blend ARGB1555 over pattern");
	/* source 1 alpha bytes, other src1 bytes */
	for (a = 0; a < NFMT; a++)
		for (t = 0; t < 2; t++) {
			age_init(&j);
			age_src1(&j, &fmts[a], 0);
			j.s1.alpha[t] = 0x77;
			age_dst(&j, &fmts[0], 0, W);
			snprintf(d, sizeof(d), "copy %s alpha[%d]=0x77", fmts[a].name, t);
			age_go(IOCTL_GFX_AGE_COPY, &j, d);
		}
	/* destination dither and key bytes */
	for (b = 0; b < NFMT; b++) {
		age_init(&j);
		age_src1(&j, &fmts[0], 0);
		j.d.dith_en = 1;
		age_dst(&j, &fmts[b], 0, W);
		snprintf(d, sizeof(d), "copy ARGB8888->%s dither", fmts[b].name);
		age_go(IOCTL_GFX_AGE_COPY, &j, d);
	}
	for (k = 0; k < 6; k++)
		for (b = 0; b < 3; b++) {
			static const int bf[] = { 10, 8, 5 };	/* Y8, NV12, BGR */

			age_init(&j);
			age_src1(&j, &fmts[bf[b]], 0);
			j.d.key[k] = k ? 0x5a : 1;
			age_dst(&j, &fmts[bf[b]], 0, W);
			snprintf(d, sizeof(d), "copy %s key[%d]=0x%02x", fmts[bf[b]].name, k,
				 j.d.key[k]);
			age_go(IOCTL_GFX_AGE_COPY, &j, d);
		}
	/* source 2 extra bytes */
	for (k = 0; k < 2; k++) {
		age_init(&j);
		age_src1(&j, &fmts[0], 0);
		age_src2(&j, &fmts[0], 0, 0);
		j.s2.ext[k] = 0x66;
		j.bl.en = 1;
		j.bl.type = 3;
		age_dst(&j, &fmts[0], 0, W);
		snprintf(d, sizeof(d), "blend src2 ext[%d]=0x66", k);
		age_go(IOCTL_GFX_AGE_COPY, &j, d);
	}
}

static struct ssca_img simg(uint32_t addr, int w, int h, int fmt, int type, int alpha)
{
	struct ssca_img m;
	static const int bpp[] = { 1, 2, 2, 2, 2, 1, 1, 4, 2 };

	memset(&m, 0, sizeof(m));
	m.addr[0] = addr;
	m.addr[1] = (fmt == 5 || fmt == 6) ? addr + 0x8000 * 64 : 0;
	m.width = w;
	m.height = h;
	m.lofs = w * bpp[fmt];
	m.fmt = fmt;
	m.data_type = type;
	m.alpha = alpha;
	return m;
}

static void ssca_go(struct ssca_img in, struct ssca_img out, const char *desc)
{
	struct gfx_ssca_ioc a = { 1, (uint32_t)(uintptr_t)&in, (uint32_t)(uintptr_t)&out };

	printf("P %d ssca %s ret=%d\n", n, desc, run(IOCTL_GFX_SCA, &a));
	fflush(stdout);
	n++;
}

static void probe_ssca(void)
{
	static const int sz[][4] = {
		{ 704, 576, 352, 288 }, { 640, 360, 1280, 720 }, { 1920, 1080, 960, 540 },
		{ 1920, 1080, 1280, 720 }, { 1920, 1080, 1920, 1080 }, { 3840, 64, 1920, 32 },
		{ 4096, 16, 256, 16 }, { 1280, 64, 2560, 128 }, { 1984, 16, 1000, 16 },
		{ 1985, 16, 1000, 16 }, { 2048, 16, 4096, 16 }, { 100, 100, 1600, 1600 },
	};
	char d[128];
	int i, a, b, t;

	for (i = 0; i < (int)(sizeof(sz) / sizeof(sz[0])); i++) {
		snprintf(d, sizeof(d), "%dx%d->%dx%d NV12", sz[i][0], sz[i][1], sz[i][2],
			 sz[i][3]);
		ssca_go(simg(SRC, sz[i][0], sz[i][1], 5, 1, 0),
			simg(DST(n), sz[i][2], sz[i][3], 5, 1, 0), d);
	}
	for (a = 0; a < 9; a++)
		for (b = 0; b < 9; b++)
			for (t = 0; t < 3; t++) {
				snprintf(d, sizeof(d), "fmt %d->%d type %d", a, b, t);
				ssca_go(simg(SRC, 128, 64, a, t, 0x40),
					simg(DST(n), 96, 48, b, t, 0x30), d);
			}
	ssca_go(simg(SRC, 128, 64, 5, 1, 0), simg(DST(n), 96, 48, 5, 2, 0), "type 1 -> 2");
	ssca_go(simg(SRC, 128, 64, 5, 2, 0), simg(DST(n), 96, 48, 5, 0, 0), "type 2 -> 0");
}

int main(int argc, char **argv)
{
	const char *what = argc > 1 ? argv[1] : "all";

	fd = open("/dev/" GFX_DEV_NAME, O_RDWR);
	if (fd < 0) {
		perror("/dev/" GFX_DEV_NAME);
		return 1;
	}
	if (!strcmp(what, "age") || !strcmp(what, "all"))
		probe_age();
	if (!strcmp(what, "ssca") || !strcmp(what, "all"))
		probe_ssca();
	printf("P done %d\n", n);
	close(fd);
	return 0;
}
