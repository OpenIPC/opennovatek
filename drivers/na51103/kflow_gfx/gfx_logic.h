/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_kflow_gfx's hardware-independent part: turning the ioctls' user
 * structures into the engines' job configurations (what the vendor's
 * gfx_transfer_* functions do), and the job's result. Builds on the host
 * for tests/kflow_gfx_test.c.
 */
#ifndef KFLOW_GFX_LOGIC_H
#define KFLOW_GFX_LOGIC_H

#ifndef HOST_TEST
#include <linux/string.h>
#include <linux/types.h>
#endif
#include <kdrv_gfx2d/kdrv_ssca.h>
#include <kdrv_gfx2d/kdrv_age.h>
#include <kflow_gfx/gfx_ioctl.h>

/* the vendor's return values of the conversions */
#define GFX_ERR_FMT	(-3)
#define GFX_ERR_TYPE	(-4)
#define GFX_ERR_ADDR	(-5)	/* ours: past the engines' 32-bit addresses */

/* the engines take 32-bit addresses: refused, not truncated, past 4 GiB */
static inline int gfx_addr32(uint32_t *d, uintptr_t a)
{
	if ((uint64_t)a >> 32)		/* (no always-false compare in AArch32) */
		return GFX_ERR_ADDR;
	*d = (uint32_t)a;
	return 0;
}

static inline int gfx_addrs32(uint32_t *d, const uintptr_t *a, unsigned int n)
{
	unsigned int i;

	for (i = 0; i < n; i++)
		if (gfx_addr32(&d[i], a[i]))
			return GFX_ERR_ADDR;
	return 0;
}

/* user AGE format -> engine format; 0 for one kflow_gfx does not take */
static inline uint32_t gfx_age_fmt(uint32_t ufmt)
{
	static const uint32_t map[][2] = {
		{ GFX_AGE_UFMT_ARGB8888, AGE_FMT_ARGB8888 },
		{ GFX_AGE_UFMT_ARGB1555, AGE_FMT_ARGB1555 },
		{ GFX_AGE_UFMT_RGBA5551, AGE_FMT_RGBA5551 },
		{ GFX_AGE_UFMT_BGR888, AGE_FMT_BGR888 },
		{ GFX_AGE_UFMT_RGB888, AGE_FMT_RGB888 },
		{ GFX_AGE_UFMT_R_G_B, AGE_FMT_R_G_B },
		{ GFX_AGE_UFMT_YUV444, AGE_FMT_YUV444 },
		{ GFX_AGE_UFMT_YUV_A, AGE_FMT_YUV_A },
		{ GFX_AGE_UFMT_Y_UV_420, AGE_FMT_Y_UV_420 },
		{ GFX_AGE_UFMT_Y_VU_420, AGE_FMT_Y_VU_420 },
		{ GFX_AGE_UFMT_Y8, AGE_FMT_Y8 },
		{ GFX_AGE_UFMT_UYVY, AGE_FMT_UYVY },
	};
	unsigned int i;

	for (i = 0; i < sizeof(map) / sizeof(map[0]); i++)
		if (map[i][0] == ufmt)
			return map[i][1];
	return 0;
}

/* SSCA: the user's pictures are the configuration's; formats and types are checked */
static inline int gfx_ssca_img(struct ssca_img *d, const struct gfx_ssca_img *u)
{
	memset(d, 0, sizeof(*d));
	if (u->fmt >= SSCA_FMT_MAX)
		return GFX_ERR_FMT;
	if (u->data_type >= SSCA_TYPE_MAX)
		return GFX_ERR_TYPE;
	if (gfx_addrs32(d->addr, u->addr, 2))
		return GFX_ERR_ADDR;
	d->ddr_id = u->ddr_id;
	d->width = u->width;
	d->height = u->height;
	d->lofs = u->lofs;
	d->fmt = u->fmt;
	d->data_type = u->data_type;
	d->alpha = u->alpha;
	return 0;
}

static inline int gfx_ssca_cfg(struct ssca_job_cfg *c, const struct gfx_ssca_img *in,
			       const struct gfx_ssca_img *out)
{
	int r;

	memset(c, 0, sizeof(*c));
	r = gfx_ssca_img(&c->in, in);
	if (!r)
		r = gfx_ssca_img(&c->out, out);
	if (r)
		return r;
	c->op = SSCA_OP_SCALE;
	return 0;
}

/* AGE source 1 (not passed on: the third plane's address and line offset) */
static inline int gfx_age_src1(struct age_src1 *d, const struct gfx_age_src1 *u)
{
	memset(d, 0, sizeof(*d));
	if (!u->en)
		return 0;
	d->en = u->en;
	if (gfx_addrs32(d->addr, u->addr, 2))
		return GFX_ERR_ADDR;
	d->ddr_id = u->ddr_id;
	d->width = u->width;
	d->height = u->height;
	d->lofs[0] = u->lofs[0];
	d->lofs[1] = u->lofs[1];
	d->fmt = gfx_age_fmt(u->fmt);
	if (!d->fmt)
		return GFX_ERR_FMT;
	if (u->type > 2)
		return GFX_ERR_TYPE;
	d->type = u->type;
	d->op = u->op;
	d->mode = u->mode;
	d->alpha[0] = u->alpha[0];
	d->alpha[1] = u->alpha[1];
	return 0;
}

static inline int gfx_age_src2(struct age_src2 *d, const struct gfx_age_src2 *u)
{
	unsigned int k;

	memset(d, 0, sizeof(*d));
	if (!u->en)
		return 0;
	d->en = u->en;
	d->pat_en = u->pat_en;
	if (gfx_addrs32(d->addr, u->addr, 3))
		return GFX_ERR_ADDR;
	d->ddr_id = u->ddr_id;
	d->width = u->width;
	d->height = u->height;
	d->lofs[0] = u->lofs[0];
	d->lofs[1] = u->lofs[1];
	d->lofs[2] = u->lofs[2];
	d->fmt = gfx_age_fmt(u->fmt);
	if (!d->fmt && !u->pat_en)
		return GFX_ERR_FMT;
	if (u->type > 2)
		return GFX_ERR_TYPE;
	d->type = u->type;
	d->mode = u->mode;
	if (u->mode == 1) {
		/* gradient: three 16-byte steps, bytes 0..2, words 4 and 8, bytes 12..14 */
		for (k = 0; k < 3; k++) {
			memcpy(&d->data[16 * k], &u->data[16 * k], 3);
			memcpy(&d->data[16 * k + 4], &u->data[16 * k + 4], 8);
			memcpy(&d->data[16 * k + 12], &u->data[16 * k + 12], 3);
		}
	} else {
		memcpy(d->data, u->data, 4);	/* the colour */
	}
	d->ext[0] = u->ext[0];
	d->ext[1] = u->ext[1];
	return 0;
}

static inline int gfx_age_blend(struct age_blend *d, const struct gfx_age_blend *u)
{
	memset(d, 0, sizeof(*d));
	if (!u->en)
		return 0;
	d->en = u->en;
	d->src1_alpha[0] = u->src1_alpha;
	d->src1_alpha[1] = u->src1_alpha;
	memcpy(d->src1_key, u->src1_key, 4);
	memcpy(d->b08, u->b07, 2);
	memcpy(d->b0b, u->b09, 4);
	if (u->mode > 3)
		return GFX_ERR_FMT;
	d->mode = u->mode;
	d->b14 = u->b14;
	memcpy(d->b18, u->b18, 6);
	if (u->type > 13)
		return GFX_ERR_TYPE;
	d->type = u->type;
	memcpy(d->b24, u->b24, 7);
	return 0;
}

static inline int gfx_age_dst(struct age_dst *d, const struct gfx_age_dst *u)
{
	memset(d, 0, sizeof(*d));
	if (gfx_addrs32(d->addr, u->addr, 3))
		return GFX_ERR_ADDR;
	d->ddr_id = u->ddr_id;
	d->lofs[0] = u->lofs[0];
	d->lofs[1] = u->lofs[1];
	d->lofs[2] = u->lofs[2];
	d->dith_en = u->dith_en;
	memcpy(d->key, u->key, 6);
	d->fmt = gfx_age_fmt(u->fmt);
	if (!d->fmt)
		return GFX_ERR_FMT;
	if (u->type > 2)
		return GFX_ERR_TYPE;
	d->type = u->type;
	return 0;
}

/* ---- a 32-bit caller's entries (AArch32 layouts) to the native ones ---- */

static inline void gfx_ssca_img_from32(struct gfx_ssca_img *d, const struct gfx_ssca_img32 *s)
{
	memset(d, 0, sizeof(*d));
	d->addr[0] = s->addr[0];
	d->addr[1] = s->addr[1];
	d->ddr_id = s->ddr_id;
	d->rsv0 = s->rsv0;
	d->width = s->width;
	d->height = s->height;
	d->lofs = s->lofs;
	d->fmt = s->fmt;
	d->data_type = s->data_type;
	d->alpha = s->alpha;
	memcpy(d->rsv1, s->rsv1, sizeof(d->rsv1));
}

static inline void gfx_age_src1_from32(struct gfx_age_src1 *d, const struct gfx_age_src1_32 *s)
{
	unsigned int k;

	memset(d, 0, sizeof(*d));
	d->en = s->en;
	for (k = 0; k < 3; k++) {
		d->addr[k] = s->addr[k];
		d->lofs[k] = s->lofs[k];
	}
	d->ddr_id = s->ddr_id;
	d->width = s->width;
	d->height = s->height;
	d->fmt = s->fmt;
	d->type = s->type;
	d->op = s->op;
	d->mode = s->mode;
	d->rsv2 = s->rsv2;
	d->alpha[0] = s->alpha[0];
	d->alpha[1] = s->alpha[1];
}

static inline void gfx_age_src2_from32(struct gfx_age_src2 *d, const struct gfx_age_src2_32 *s)
{
	unsigned int k;

	memset(d, 0, sizeof(*d));
	d->en = s->en;
	d->pat_en = s->pat_en;
	for (k = 0; k < 3; k++) {
		d->addr[k] = s->addr[k];
		d->lofs[k] = s->lofs[k];
	}
	d->ddr_id = s->ddr_id;
	d->width = s->width;
	d->height = s->height;
	d->fmt = s->fmt;
	d->type = s->type;
	d->mode = s->mode;
	memcpy(d->data, s->data, sizeof(d->data));
	d->ext[0] = s->ext[0];
	d->ext[1] = s->ext[1];
}

static inline void gfx_age_dst_from32(struct gfx_age_dst *d, const struct gfx_age_dst32 *s)
{
	unsigned int k;

	memset(d, 0, sizeof(*d));
	for (k = 0; k < 3; k++) {
		d->addr[k] = s->addr[k];
		d->lofs[k] = s->lofs[k];
	}
	d->ddr_id = s->ddr_id;
	d->fmt = s->fmt;
	d->type = s->type;
	d->dith_en = s->dith_en;
	memcpy(d->key, s->key, sizeof(d->key));
}

/* which arrays an AGE ioctl reads (bit 0 src1, 1 src2, 2 blend, 3 dst) */
static inline unsigned int gfx_age_parts(unsigned int cmd)
{
	switch (cmd) {
	case IOCTL_GFX_AGE_COPY:
		return 0xf;
	case IOCTL_GFX_AGE_DRAW_RECT:
	case IOCTL_GFX_AGE_DRAW_LINE:
		return 0xa;
	case IOCTL_GFX_AGE_ROTATE:
		return 0x9;
	}
	return 0;
}

#endif /* KFLOW_GFX_LOGIC_H */
