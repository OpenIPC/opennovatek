/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Deterministic em jobs for the kflow_vpe entity (NA51068), shared by
 * tests/kflow_vpe68_selftest and the host test tests/kflow_vpe68_test.c.
 * Needs struct st_job and st_root_cb (or a stand-in) before it.
 */
static u32 rs;
static u32 rnd(void)
{
	rs ^= rs << 13; rs ^= rs >> 17; rs ^= rs << 5;
	return rs;
}
static u32 rr(u32 lo, u32 hi) { return lo + rnd() % (hi - lo + 1); }
static u32 ra(u32 lo, u32 hi, u32 al) { return rr(lo / al, hi / al) * al; }

struct st_job {
	struct video_entity_job_t job;
	struct video_property_t in[24], out[4];
};

static const u32 src_fmts[] = { 0x20, 0x10, 0x10, 0x20, 0x11, 0x13, 0 };
static const u32 dst_fmts[] = { 0x20, 0x10, 0x10, 0x20, 0x11 };

static void gen(struct st_job *s, void *entity, unsigned int minor)
{
	u32 sf = src_fmts[rnd() % ARRAY_SIZE(src_fmts)], df = dst_fmts[rnd() % ARRAY_SIZE(dst_fmts)];
	u32 sbw = ra(64, 1920, 32), sbh = ra(64, 1088, 16);
	u32 sw = ra(64, sbw, 16), sh = ra(64, sbh, 8);
	u32 sx = ra(0, sbw - sw, 16), sy = ra(0, sbh - sh, 2);
	u32 dbw = ra(64, 1920, 32), dbh = ra(64, 1088, 16);
	u32 dw = ra(64, dbw, 32), dh = ra(32, dbh, 16);
	u32 dx = ra(0, dbw - dw, 32), dy = ra(0, dbh - dh, 16);
	int k = 0;

	memset(s, 0, sizeof(*s));
	s->job.fd = EM_FD(TYPE_VPE, 0, 0, minor);
	s->job.entity = entity;
	s->job.callback = st_root_cb;
	s->job.in_prop.max_p_num = ARRAY_SIZE(s->in);
	s->job.in_prop.p = s->in;
	s->job.out_prop.max_p_num = ARRAY_SIZE(s->out);
	s->job.out_prop.p = s->out;
#define P(i, v) do { s->in[k].id = (i); s->in[k].value = (v); k++; } while (0)
	P(ID_SRC_FMT, sf);
	P(ID_SRC_BG_DIM, sbw << 16 | sbh);
	P(ID_SRC_XY, sx << 16 | sy);
	P(ID_SRC_DIM, sw << 16 | sh);
	if (rnd() & 1)
		P(ID_SRC_TYPE, rnd() & 1);
	P(ID_DST_FMT, df);
	P(ID_DST_BG_DIM, dbw << 16 | dbh);
	P(ID_DST_XY, dx << 16 | dy);
	P(ID_DST_DIM, dw << 16 | dh);
	P(ID_VPE_FEATURE, (rnd() % 3) ? 0 : (rnd() & 0x7000) | (rnd() & 0x100));
	if (!(rnd() % 4)) {
		u32 hw = ra(32, dw, 32), hh = ra(16, dh, 8);

		P(ID_HOLE_XY, (dx + ra(0, dw - hw, 32)) << 16 | (dy + ra(0, dh - hh, 8)));
		P(ID_HOLE_DIM, hw << 16 | hh);
	}
	if (!(rnd() % 4))
		P(ID_FLIP_ROTATE, (rnd() & 1) ? rr(0, 3) << 4 : rr(0, 2));
	if (!(rnd() % 4))
		P(ID_YUV_RANGE, rr(0, 2));
#undef P
	s->job.in_buf.count = sf ? 1 : 0;
	s->job.in_buf.buf[0].btype = sf;
	s->job.in_buf.buf[0].addr_pa = sf ? SRC_PA : 0;
	s->job.in_buf.buf[0].size = sf ? sbw * sbh * 2 : 0;
	s->job.out_buf.count = 1;
	s->job.out_buf.buf[0].btype = df;
	s->job.out_buf.buf[0].addr_pa = DST_PA;
	s->job.out_buf.buf[0].size = dbw * dbh * 2;
}

