// SPDX-License-Identifier: GPL-2.0
/* Host tests for open_kflow_gfx: ioctl ABI and the user -> job conversions. */
#include <stddef.h>
#include "host.h"
#include "../kflow_gfx/gfx_logic.h"
#include <nvt_abi.h>

/* the user ABI, AArch32 / AArch64 (the host checks the latter) */
NVT_ABI_SIZE(struct gfx_ssca_ioc, 12, 24);
NVT_ABI_SIZE(struct gfx_age_ioc, 20, 40);
NVT_ABI_SIZE(struct gfx_ssca_img, 0x1c, 0x28);
NVT_ABI_SIZE(struct gfx_age_src1, 0x34, 0x48);
NVT_ABI_SIZE(struct gfx_age_src2, 0x6c, 0x80);
NVT_ABI_SIZE(struct gfx_age_dst, 0x28, 0x38);
NVT_ABI_VALUE(IOCTL_GFX_SCA, 0xC00C4701, 0xC0184701);
NVT_ABI_VALUE(IOCTL_GFX_AGE_DRAW_RECT, 0xC0144703, 0xC0284703);

/* the AArch32 layouts a 32-bit caller of the AArch64 kernel uses (compat) */
static_assert(sizeof(struct gfx_ssca_ioc32) == 12, "ssca_ioc32");
static_assert(sizeof(struct gfx_age_ioc32) == 20, "age_ioc32");
static_assert(sizeof(struct gfx_ssca_img32) == 0x1c, "ssca_img32");
static_assert(sizeof(struct gfx_age_src1_32) == 0x34, "src1_32");
static_assert(offsetof(struct gfx_age_src1_32, alpha) == 0x30, "src1_32 alpha");
static_assert(sizeof(struct gfx_age_src2_32) == 0x6c, "src2_32");
static_assert(offsetof(struct gfx_age_src2_32, data) == 0x28, "src2_32 data");
static_assert(sizeof(struct gfx_age_dst32) == 0x28, "dst32");
static_assert(offsetof(struct gfx_age_dst32, type) == 0x1c, "dst32 type");
static_assert(IOCTL_GFX_SCA32 == 0xC00C4701u, "SCA32");
static_assert(IOCTL_GFX_AGE_ROTATE32 == 0xC0144705u, "ROTATE32");

static void test_abi(void)
{
	CHECK_EQ(IOCTL_GFX_SCA, NVT_ABI(0xC00C4701u, 0xC0184701u));
	CHECK_EQ(IOCTL_GFX_AGE_COPY, NVT_ABI(0xC0144702u, 0xC0284702u));
	CHECK_EQ(IOCTL_GFX_AGE_DRAW_RECT, NVT_ABI(0xC0144703u, 0xC0284703u));
	CHECK_EQ(IOCTL_GFX_AGE_DRAW_LINE, NVT_ABI(0xC0144704u, 0xC0284704u));
	CHECK_EQ(IOCTL_GFX_AGE_ROTATE, NVT_ABI(0xC0144705u, 0xC0284705u));
	CHECK_EQ(IOCTL_GFX_GET_SYSCAPS, 0xC01C4706u);
	CHECK_EQ(sizeof(struct gfx_age_src1), NVT_ABI(0x34, 0x48));
	CHECK_EQ(offsetof(struct gfx_age_src1, alpha), NVT_ABI(0x30, 0x40));
	CHECK_EQ(sizeof(struct gfx_age_src2), NVT_ABI(0x6c, 0x80));
	CHECK_EQ(offsetof(struct gfx_age_src2, ext), NVT_ABI(0x68, 0x78));
	CHECK_EQ(sizeof(struct gfx_age_blend), 0x2c);
	CHECK_EQ(offsetof(struct gfx_age_blend, mode), 0x10);
	CHECK_EQ(offsetof(struct gfx_age_blend, type), 0x20);
	CHECK_EQ(sizeof(struct gfx_age_dst), NVT_ABI(0x28, 0x38));
	CHECK_EQ(offsetof(struct gfx_age_dst, type), NVT_ABI(0x1c, 0x28));
	CHECK_EQ(offsetof(struct gfx_age_dst, dith_en), NVT_ABI(0x20, 0x2c));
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
	struct gfx_ssca_img in, out;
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
	out.data_type = 0;
	/* the engines' addresses are 32 bits: refused past 4 GiB in AArch64 */
	in.addr[1] = (uintptr_t)0x123456789ull;
	CHECK_EQ(gfx_ssca_cfg(&c, &in, &out), sizeof(uintptr_t) > 4 ? GFX_ERR_ADDR : 0);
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

/* a 32-bit caller's entries become the native ones field by field */
static void test_from32(void)
{
	struct gfx_ssca_img32 i32;
	struct gfx_ssca_img i;
	struct gfx_age_src2_32 s32;
	struct gfx_age_src2 s;
	struct gfx_age_dst32 d32;
	struct gfx_age_dst d;

	memset(&i32, 0, sizeof(i32));
	i32.addr[0] = 0x9700000;
	i32.addr[1] = 0x9800000;
	i32.width = 704;
	i32.lofs = 1408;
	i32.fmt = SSCA_FMT_420SP_UV;
	i32.alpha = 0x80;
	gfx_ssca_img_from32(&i, &i32);
	CHECK_EQ(i.addr[1], 0x9800000);
	CHECK_EQ(i.width, 704);
	CHECK_EQ(i.lofs, 1408);
	CHECK_EQ(i.fmt, SSCA_FMT_420SP_UV);
	CHECK_EQ(i.alpha, 0x80);
	memset(&s32, 0, sizeof(s32));
	s32.en = 1;
	s32.addr[2] = 0x300;
	s32.lofs[2] = 64;
	s32.mode = 1;
	s32.data[63] = 0x5a;
	s32.ext[1] = 7;
	gfx_age_src2_from32(&s, &s32);
	CHECK_EQ(s.addr[2], 0x300);
	CHECK_EQ(s.lofs[2], 64);
	CHECK_EQ(s.mode, 1);
	CHECK_EQ(s.data[63], 0x5a);
	CHECK_EQ(s.ext[1], 7);
	memset(&d32, 0, sizeof(d32));
	d32.addr[0] = 0x400;
	d32.type = 2;
	d32.key[5] = 9;
	gfx_age_dst_from32(&d, &d32);
	CHECK_EQ(d.addr[0], 0x400);
	CHECK_EQ(d.type, 2);
	CHECK_EQ(d.key[5], 9);
}

int main(void)
{
	test_abi();
	test_fmt();
	test_ssca();
	test_age();
	test_from32();
	TEST_DONE();
}
