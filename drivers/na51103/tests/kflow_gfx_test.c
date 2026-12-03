// SPDX-License-Identifier: GPL-2.0
/* Host tests for open_kflow_gfx: ioctl ABI and the user -> job conversions. */
#include <stddef.h>
#include "host.h"
#include "../kflow_gfx/gfx_logic.h"

static void test_abi(void)
{
	CHECK_EQ(IOCTL_GFX_SCA, 0xC00C4701u);
	CHECK_EQ(IOCTL_GFX_AGE_COPY, 0xC0144702u);
	CHECK_EQ(IOCTL_GFX_AGE_DRAW_RECT, 0xC0144703u);
	CHECK_EQ(IOCTL_GFX_AGE_DRAW_LINE, 0xC0144704u);
	CHECK_EQ(IOCTL_GFX_AGE_ROTATE, 0xC0144705u);
	CHECK_EQ(IOCTL_GFX_GET_SYSCAPS, 0xC01C4706u);
	CHECK_EQ(sizeof(struct gfx_age_src1), 0x34);
	CHECK_EQ(offsetof(struct gfx_age_src1, alpha), 0x30);
	CHECK_EQ(sizeof(struct gfx_age_src2), 0x6c);
	CHECK_EQ(sizeof(struct gfx_age_blend), 0x2c);
	CHECK_EQ(offsetof(struct gfx_age_blend, mode), 0x10);
	CHECK_EQ(offsetof(struct gfx_age_blend, type), 0x20);
	CHECK_EQ(sizeof(struct gfx_age_dst), 0x28);
	CHECK_EQ(offsetof(struct gfx_age_dst, type), 0x1c);
	CHECK_EQ(gfx_age_parts(IOCTL_GFX_AGE_COPY), 0xf);
	CHECK_EQ(gfx_age_parts(IOCTL_GFX_AGE_DRAW_RECT), 0xa);
	CHECK_EQ(gfx_age_parts(IOCTL_GFX_AGE_ROTATE), 0x9);
	CHECK_EQ(gfx_age_parts(IOCTL_GFX_SCA), 0);
}

static void test_fmt(void)
{
	/* the vendor module's mapping */
	CHECK_EQ(gfx_age_fmt(0x03040003), 0x05040005);
	CHECK_EQ(gfx_age_fmt(0x05040005), 0x09040009);
	CHECK_EQ(gfx_age_fmt(0x07040007), 0x0b04000b);
	CHECK_EQ(gfx_age_fmt(0x09040009), 0x0d04000d);
	CHECK_EQ(gfx_age_fmt(0x09440009), 0x0d44000d);
	CHECK_EQ(gfx_age_fmt(0x0c44000c), 0x10440010);
	CHECK_EQ(gfx_age_fmt(0x10000010), 0x14000014);
	CHECK_EQ(gfx_age_fmt(0x10040010), 0x2c000024);
	CHECK_EQ(gfx_age_fmt(0x11000011), 0x15000015);
	CHECK_EQ(gfx_age_fmt(0x19100011), 0x1d100015);
	CHECK_EQ(gfx_age_fmt(0x21000019), 0x2500001d);
	CHECK_EQ(gfx_age_fmt(0x2400001c), 0x28000020);
	CHECK_EQ(gfx_age_fmt(0x2500001d), 0);
	CHECK_EQ(gfx_age_fmt(0), 0);
}

static void test_ssca(void)
{
	struct ssca_img in, out;
	struct ssca_job_cfg c;

	memset(&in, 0, sizeof(in));
	memset(&out, 0, sizeof(out));
	in.addr[0] = 0x1000;
	in.width = 64;
	in.fmt = SSCA_FMT_ARGB1555;
	in.data_type = SSCA_TYPE_BT709;
	out.fmt = SSCA_FMT_420SP_VU;
	CHECK_EQ(gfx_ssca_cfg(&c, &in, &out), 0);
	CHECK_EQ(c.op, SSCA_OP_SCALE);
	CHECK_EQ(c.in.addr[0], 0x1000);
	CHECK_EQ(c.in.width, 64);
	CHECK_EQ(c.out.fmt, SSCA_FMT_420SP_VU);
	in.fmt = 9;
	CHECK_EQ(gfx_ssca_cfg(&c, &in, &out), GFX_ERR_FMT);
	in.fmt = 0;
	out.data_type = 3;
	CHECK_EQ(gfx_ssca_cfg(&c, &in, &out), GFX_ERR_TYPE);
}

static void test_age(void)
{
	struct gfx_age_src1 u1;
	struct gfx_age_src2 u2;
	struct gfx_age_blend ub;
	struct gfx_age_dst ud;
	struct age_src1 d1;
	struct age_src2 d2;
	struct age_blend db;
	struct age_dst dd;
	int k;

	memset(&u1, 0, sizeof(u1));
	u1.en = 1;
	u1.addr[0] = 0x100;
	u1.addr[1] = 0x200;
	u1.addr[2] = 0x300;
	u1.width = 32;
	u1.height = 16;
	u1.lofs[0] = 128;
	u1.lofs[2] = 77;
	u1.fmt = GFX_AGE_UFMT_ARGB8888;
	u1.op = 1;
	u1.mode = 3;
	u1.alpha[0] = 9;
	CHECK_EQ(gfx_age_src1(&d1, &u1), 0);
	CHECK_EQ(d1.fmt, AGE_FMT_ARGB8888);
	CHECK_EQ(d1.addr[1], 0x200);
	CHECK_EQ(d1.addr[2], 0);		/* not passed on (vendor) */
	CHECK_EQ(d1.lofs[2], 0);
	CHECK_EQ(d1.mode, 3);
	CHECK_EQ(d1.alpha[0], 9);
	u1.fmt = 1;
	CHECK_EQ(gfx_age_src1(&d1, &u1), GFX_ERR_FMT);
	u1.en = 0;
	CHECK_EQ(gfx_age_src1(&d1, &u1), 0);
	CHECK_EQ(d1.en, 0);

	memset(&u2, 0, sizeof(u2));
	u2.en = 1;
	u2.pat_en = 1;
	u2.width = 10;
	u2.height = 2;
	for (k = 0; k < 0x40; k++)
		u2.data[k] = k + 1;
	CHECK_EQ(gfx_age_src2(&d2, &u2), 0);
	CHECK_EQ(d2.data[3], 4);
	CHECK_EQ(d2.data[4], 0);		/* colour mode: 4 bytes */
	u2.mode = 1;
	CHECK_EQ(gfx_age_src2(&d2, &u2), 0);
	CHECK_EQ(d2.data[2], 3);
	CHECK_EQ(d2.data[3], 0);		/* gradient steps: bytes 0..2, 4..11, 12..14 */
	CHECK_EQ(d2.data[11], 12);
	CHECK_EQ(d2.data[15], 0);
	CHECK_EQ(d2.data[32 + 14], 47);
	CHECK_EQ(d2.data[48], 0);
	u2.pat_en = 0;
	CHECK_EQ(gfx_age_src2(&d2, &u2), GFX_ERR_FMT);

	memset(&ub, 0, sizeof(ub));
	ub.en = 1;
	ub.src1_alpha = 0x80;
	ub.src1_key[0] = 1;
	ub.b07[1] = 2;
	ub.mode = 3;
	ub.type = 13;
	CHECK_EQ(gfx_age_blend(&db, &ub), 0);
	CHECK_EQ(db.src1_alpha[0], 0x80);
	CHECK_EQ(db.src1_alpha[1], 0x80);
	CHECK_EQ(db.src1_key[0], 1);
	CHECK_EQ(db.b08[1], 2);
	CHECK_EQ(db.type, 13);
	ub.type = 14;
	CHECK_EQ(gfx_age_blend(&db, &ub), GFX_ERR_TYPE);
	ub.type = 0;
	ub.mode = 4;
	CHECK(gfx_age_blend(&db, &ub) < 0);

	memset(&ud, 0, sizeof(ud));
	ud.addr[0] = 0x400;
	ud.fmt = GFX_AGE_UFMT_UYVY;
	ud.lofs[0] = 64;
	ud.key[5] = 6;
	CHECK_EQ(gfx_age_dst(&dd, &ud), 0);
	CHECK_EQ(dd.fmt, AGE_FMT_UYVY);
	CHECK_EQ(dd.key[5], 6);
	ud.type = 3;
	CHECK_EQ(gfx_age_dst(&dd, &ud), GFX_ERR_TYPE);
}

int main(void)
{
	test_abi();
	test_fmt();
	test_ssca();
	test_age();
	TEST_DONE();
}
