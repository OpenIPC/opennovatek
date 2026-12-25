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
	u32 sbw, sbh, sx, sy, sw, sh, dbw, dbh, dx, dy, dw, dh;
	int np;			/* properties in in[] */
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
	s->np = k;
	s->sbw = sbw; s->sbh = sbh; s->sx = sx; s->sy = sy; s->sw = sw; s->sh = sh;
	s->dbw = dbw; s->dbh = dbh; s->dx = dx; s->dy = dy; s->dw = dw; s->dh = dh;
	s->job.in_buf.count = sf ? 1 : 0;
	s->job.in_buf.buf[0].btype = sf;
	s->job.in_buf.buf[0].addr_pa = sf ? SRC_PA : 0;
	s->job.in_buf.buf[0].size = sf ? sbw * sbh * 2 : 0;
	s->job.out_buf.count = 1;
	s->job.out_buf.buf[0].btype = df;
	s->job.out_buf.buf[0].addr_pa = DST_PA;
	s->job.out_buf.buf[0].size = dbw * dbh * 2;
}


/*
 * feat: the fd's settings before a job, through /dev/kflow_vpe's commands
 * (ioc: the caller's way to issue one on kernel memory): masks and their
 * mosaic block, TMNR (enable, motion buffers, parameters), a pattern
 * image, and picture in picture (a hole and a second destination).
 * Every setting is written each time, so a chain's settings do not
 * depend on the chains before.
 */
#define FEAT_MTN_R	0x07c00000
#define FEAT_MTN_W	0x07c80000
#define FEAT_PAT	0x07d00000

typedef long (*gen_ioc_fn)(unsigned int cmd, void *arg);

static void gen_feat(struct st_job *s, gen_ioc_fn ioc)
{
	int fd = s->job.fd, k;
	u32 dense = rnd() % 3;		/* 0: none, 1: some, 2: many */

	{
		mask_mosaic_block_t m = { fd, 8 << (rnd() % 3), 8 << (rnd() % 3) };

		ioc(VPE_IOC_SET_MASK_MOSAIC_SIZE, &m);
	}
	for (k = 0; k < 8; k++) {
		mask_win_t w;
		mask_param_t p;
		u32 x0 = ra(0, s->sbw - 32, 2), y0 = ra(0, s->sbh - 32, 2);
		u32 x1 = ra(x0 + 16, s->sbw, 2), y1 = ra(y0 + 16, s->sbh, 2);
		u32 slant = rnd() & 1 ? ra(0, (x1 - x0) / 2, 2) : 0;

		memset(&w, 0, sizeof(w));
		memset(&p, 0, sizeof(p));
		w.fd = fd;
		w.mask_idx = k;
		w.enable = dense && rnd() % (dense == 1 ? 4 : 2) == 0;
		w.mask_area = rr(0, 2);
		w.point[0].x = x0 + slant; w.point[0].y = y0;
		w.point[1].x = x1 - slant; w.point[1].y = y0;
		w.point[2].x = x1; w.point[2].y = y1;
		w.point[3].x = x0; w.point[3].y = y1;
		p.fd = fd;
		p.mask_idx = k;
		p.mosaic_en = rnd() & 1;
		p.alpha = rnd() & 1 ? 256 : rr(0, 256);
		p.pal_sel = rr(0, 7);
		ioc(VPE_IOC_SET_MASK_WIN_INFO, &w);
		ioc(VPE_IOC_SET_MASK_PARAM_INFO, &p);
	}
	{
		fd_en_info_t e = { fd, rnd() % 3 == 0 };
		fd_tmnr_buf_info_t b;
		fd_tmnr_param_t t;

		memset(&b, 0, sizeof(b));
		b.fd = fd;
		b.pbuf_addr[0] = FEAT_MTN_R;
		b.pbuf_addr[1] = FEAT_MTN_W;
		b.pbuf_size = 0x80000;
		b.one_full_buf = rnd() & 1;
		ioc(VPE_IOC_SET_TMNR_MTN_BUF, &b);
		memset(&t, 0, sizeof(t));
		t.fd = fd;
		ioc(VPE_IOC_GET_TMNR_INFO, &t);
		t.fd = fd;
		t.param.nr_str_y_3d = rr(0, 32);
		t.param.nr_str_c_3d = rr(0, 32);
		t.param.nr_str_y_2d = rr(0, 32);
		t.param.luma_dn_en = rnd() & 1;
		t.param.chroma_dn_en = rnd() & 1;
		ioc(VPE_IOC_SET_TMNR_INFO, &t);
		ioc(VPE_IOC_SET_TMNR_ENABLE, &e);
	}
	{
		pat_img_sel_info_t ps;

		memset(&ps, 0, sizeof(ps));
		ps.fd = fd;
		ps.index = VPE_PATTERN_SEL_DISABLE;
		if (rnd() % 4 == 0) {
			pat_img_info_t pi;

			memset(&pi, 0, sizeof(pi));
			pi.index = rr(0, MAX_VPE_PATTERN_COUNT - 1);
			pi.type = rnd() & 1 ? 0x10 : 0x20;
			pi.buf_addr = FEAT_PAT;
			pi.width = ra(64, 640, 16);
			pi.height = ra(64, 480, 8);
			pi.buf_size = pi.width * pi.height * 2;
			ioc(VPE_IOC_SET_PATTERN_IMAGE, &pi);
			ps.index = pi.index;
			ps.x = rr(0, 50);
			ps.y = rr(0, 50);
			ps.w = rr(10, 50);
			ps.h = rr(10, 50);
			if (rnd() & 1) {
				ps.x = 100 - ps.w;
			}
			ps.bg_color_sel = rr(0, 7);
			if (rnd() & 1) {
				ps.crop_en = VPE_PATTERN_CROP_ENABLE;
				ps.crop_x = ra(0, pi.width / 2, 2);
				ps.crop_y = ra(0, pi.height / 2, 2);
				ps.crop_w = ra(32, pi.width - ps.crop_x, 2);
				ps.crop_h = ra(32, pi.height - ps.crop_y, 2);
			}
		}
		ioc(VPE_IOC_SET_PATTERN_SEL, &ps);
	}
	/* picture in picture: a hole, and the second picture's place */
	if (rnd() % 4 == 0 && s->np + 6 <= (int)ARRAY_SIZE(s->in)) {
		u32 hw = ra(64, s->dw, 32), hh = ra(32, s->dh, 16);
		u32 hx = s->dx + ra(0, s->dw - hw, 32), hy = s->dy + ra(0, s->dh - hh, 16);
		struct video_property_t *p = &s->in[s->np];

		/* later properties override a hole the job had */
		p[0].id = 0x301; p[0].value = hx << 16 | hy;
		p[1].id = 0x302; p[1].value = hw << 16 | hh;
		p[2].id = 0x104; p[2].value = hx << 16 | hy;
		p[3].id = 0x105; p[3].value = hw << 16 | hh;
		s->np += 4;
		if (rnd() & 1) {	/* the second picture's part of the source */
			u32 w2 = ra(64, s->sbw, 16), h2 = ra(64, s->sbh, 8);

			p[4].id = 0x005;
			p[4].value = ra(0, s->sbw - w2, 16) << 16 | ra(0, s->sbh - h2, 2);
			p[5].id = 0x006;
			p[5].value = w2 << 16 | h2;
			s->np += 2;
		}
	}
}
