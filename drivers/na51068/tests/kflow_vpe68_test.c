// SPDX-License-Identifier: GPL-2.0
/*
 * Host test of open_kflow_vpe's job translation (NA51068).
 *
 *   kflow_vpe68_test LOG
 * LOG is a run of tests/kflow_vpe68_selftest on the vendor's kflow_vpe.ko
 * over open_vpe321_drv dbg=2: "RUN <params>", "C <i> st=.." per chain and
 * "VJ <offset>:<value> .." for every job the vendor's flow handed the
 * driver. The same em jobs are regenerated here and built by
 * vpe68_build(); a job the vendor sent must come out word for word the
 * same, a job it refused must be refused. Runs with feat=1 replay the
 * fds' settings (gen_feat()) through vpe68_ctl(). V=1 lists the words
 * that differ, V=2 adds the fd's masks and pattern, V=3 every job's
 * properties and the vendor's words.
 */
#include "host.h"
#include <stddef.h>
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#include "../vpe321_drv/vpe321_logic.c"
#include "../vpe321_drv/vpe321_regs.c"
#include "../kflow_vpe/vpe68_flow.h"

static int st_root_cb(void *job) { (void)job; return 0; }
#define SRC_PA	0x07000000
#define DST_PA	0x07800000
#include "kflow_vpe68_gen.h"

static int get(u32 h, u32 p, struct col_info_get_s *q)
{
	(void)h; (void)p;
	return vpe321_column_cal(q);
}

static int verbose;

/* the settings /dev/kflow_vpe would hold: gen_feat() writes them here */
static struct vpe68_fd hfd[4];
static struct vpe68_ctx hx = { .chips = 1, .engines = 1, .minors = 4, .fd = hfd };

static void ctx_reset(void)
{
	int i;

	for (i = 0; i < 4; i++)
		vpe68_fd_init(&hfd[i]);
	vpe68_global_init(&hx.g);
}

static long host_ioc(unsigned int cmd, void *arg)
{
	return vpe68_ctl(&hx, cmd, arg);
}

/* the em jobs of a chain, with their fds' settings when feat */
static void gen_chain(struct st_job *s, int chain, int feat)
{
	int k;

	for (k = 0; k < chain; k++) {
		gen(&s[k], NULL, k);
		if (feat)
			gen_feat(&s[k], host_ioc);
	}
}

static int build(const struct st_job *sj, const struct vpe68_global *g,
		 struct vpe321_config_s *c, char *msg, int len)
{
	static struct col_info_get_s q;
	struct vpe68_job j;

	static struct vpe321_cfg cfg;
	static u32 w[VPE321_LL_CMDS * 2];
	struct vpe321_ll ll = { w, 0, VPE321_LL_CMDS * 2 };
	u32 seed[3] = { 0, 0, 0 };

	if (vpe68_parse(sj->in, ARRAY_SIZE(sj->in), &j, msg, len) ||
	    vpe68_build(&j, &sj->job.in_buf.buf[0], &sj->job.out_buf.buf[0],
			vpe68_ctx_fd(&hx, sj->job.fd), g, get, &q,
			c, msg, len))
		return 1;
	/* and vpe321_drv must take it: its checks run on the open side as well */
	memset(&cfg, 0, sizeof(cfg));
	if (vpe321_job_check(c) || vpe321_job_build(&cfg, c, &ll, seed)) {
		snprintf(msg, len, "vpe321_drv refuses it");
		return 2;
	}
	return 0;
}

/* our job for an em job, its words compared with the vendor's dump */
static int compare(const struct st_job *sj, const struct vpe68_global *g, const u32 *vend,
		   int i, int k)
{
	static struct vpe321_config_s c;
	char msg[128];
	const u32 *w = (const u32 *)&c;
	unsigned int o;
	int d = 0;

	if (verbose > 2) {	/* V=3: the job and all the vendor's words */
		unsigned int q;

		fprintf(stderr, "case %d job %d:\n  src %ux%u %ux%u@%u,%u dst %ux%u %ux%u@%u,%u\n",
			i, k, sj->sbw, sj->sbh, sj->sw, sj->sh, sj->sx, sj->sy, sj->dbw, sj->dbh,
			sj->dw, sj->dh, sj->dx, sj->dy);
		for (q = 0; q < (unsigned int)sj->np; q++)
			fprintf(stderr, "  prop %#x = %#x\n", sj->in[q].id, sj->in[q].value);
		for (q = 0; q < 0x73c / 4; q++)
			if (vend[q])
				fprintf(stderr, "  VW %#x: %08x\n", q * 4, vend[q]);
	}
	if (build(sj, g, &c, msg, sizeof(msg)) == 1) {
		fprintf(stderr, "case %d job %d: open refuses (%s), vendor runs it\n", i, k, msg);
		return 1;
	}
	if (verbose > 1) {
		const struct vpe68_fd *f = vpe68_ctx_fd(&hx, sj->job.fd);
		int m;

		fprintf(stderr, "case %d job %d: src %ux%u %ux%u@%u,%u dst %ux%u %ux%u@%u,%u tmnr %u pat %d\n",
			i, k, sj->sbw, sj->sbh, sj->sw, sj->sh, sj->sx, sj->sy, sj->dbw, sj->dbh,
			sj->dw, sj->dh, sj->dx, sj->dy, f->tmnr_en, (int)f->pat_sel.index);
		if (f->pat_sel.index < MAX_VPE_PATTERN_COUNT) {
			const pat_img_info_t *pi = &hx.g.pat_img[f->pat_sel.index];
			const pat_img_sel_info_t *ps = &f->pat_sel;

			fprintf(stderr, "  pat type %#x %ux%u sel %u,%u %ux%u%% bg %u crop %d %u,%u %ux%u\n",
				pi->type, pi->width, pi->height, ps->x, ps->y, ps->w, ps->h,
				ps->bg_color_sel, ps->crop_en == VPE_PATTERN_CROP_ENABLE, ps->crop_x,
				ps->crop_y, ps->crop_w, ps->crop_h);
		}
		for (m = 0; m < sj->np; m++)
			if (sj->in[m].id >= 0x100)
				fprintf(stderr, "  prop %#x = %#x\n", sj->in[m].id, sj->in[m].value);
		for (m = 0; m < 8; m++)
			if (f->mask_win[m].enable)
				fprintf(stderr, "  mask %d area %d (%d,%d) (%d,%d) (%d,%d) (%d,%d) mos %d a %d pal %d\n",
					m, f->mask_win[m].mask_area, f->mask_win[m].point[0].x,
					f->mask_win[m].point[0].y, f->mask_win[m].point[1].x,
					f->mask_win[m].point[1].y, f->mask_win[m].point[2].x,
					f->mask_win[m].point[2].y, f->mask_win[m].point[3].x,
					f->mask_win[m].point[3].y, f->mask_param[m].mosaic_en,
					f->mask_param[m].alpha, f->mask_param[m].pal_sel);
		for (o = 0; o < 0x73c / 4; o++)
			if (vend[o] && o * 4 >= 0x50c && o * 4 < 0x6dc)
				fprintf(stderr, "  V %#x: %08x\n", o * 4, vend[o]);
	}
	for (o = 0; o < 0x73c / 4 /* the words before config_list on the target */; o++)
		if (w[o] != vend[o]) {
			if (verbose)
				fprintf(stderr, "case %d job %d: word %#x open %#x vendor %#x\n",
					i, k, o * 4, w[o], vend[o]);
			d++;
		}
	if (d && !verbose)
		fprintf(stderr, "case %d job %d: %d words differ\n", i, k, d);
	return d != 0;
}

#include "kflow_vpe68_ref.h"

static u32 fnv_words(const u32 *w, unsigned int n)
{
	u32 h = 0x811c9dc5;
	unsigned int i, b;

	for (i = 0; i < n; i++)
		for (b = 0; b < 4; b++)
			h = (h ^ ((w[i] >> (8 * b)) & 0xff)) * 0x01000193u;
	return h;
}

/* every recorded chain, regenerated and compared by its hashes */
static int run_refs(const struct vpe68_global *g)
{
	static struct vpe321_config_s c;
	struct st_job s[4];
	char msg[128];
	unsigned int r, chains = 0, jobs = 0, bad = 0, turns = 0;

	ctx_reset();

	for (r = 0; r < ARRAY_SIZE(ref_fruns); r++) {
		const struct ref_frun *fr = &ref_fruns[r];
		const struct ref_fcase *fc = &ref_fcases[fr->first];
		int i, k, any;

		rs = fr->seed;
		if (fr->boot)
			ctx_reset();
		for (i = 0; i < fr->n; i++, fc++) {
			gen_chain(s, fr->chain, fr->feat);
			chains++;
			if (!fc->ok) {
				for (any = 0, k = 0; k < fr->chain; k++)
					any |= build(&s[k], g, &c, msg, sizeof(msg));
				if (!any && bad++ < 10)
					fprintf(stderr, "run %u case %d: open runs a chain the vendor fails\n",
						r, i);
				continue;
			}
			for (k = 0; k < fr->chain; k++) {
				int built;

				jobs++;
				built = build(&s[k], g, &c, msg, sizeof(msg)) != 1;
				if (built && fr->feat && c.func_mode & FUNC_TMNR_EN &&
				    fnv_words((const u32 *)&c, 0x73c / 4) != fc->h[k]) {
					/*
					 * the vendor's turn of the motion buffers follows its em
					 * buffer reservation, which fails on the selftest's jobs
					 * at times: the buffers the other way round are its turn
					 */
					struct tmnr_dma_t *d = &c.tmnr_glb_param.dma;
					u32 t = d->tmnr_motr_addr;

					d->tmnr_motr_addr = d->tmnr_motw_addr;
					d->tmnr_motw_addr = t;
					if (fnv_words((const u32 *)&c, 0x73c / 4) == fc->h[k])
						turns++;
				}
				if (!built ||
				    fnv_words((const u32 *)&c, 0x73c / 4 /* the words before config_list on the target */) !=
				    fc->h[k]) {
					if (bad++ < 10)
						fprintf(stderr, "run %u case %d job %d differs: %08x vs %08x (%s)\n", r, i, k,
							fnv_words((const u32 *)&c, 0x73c / 4 /* the words before config_list on the target */),
							fc->h[k], msg);
				}
			}
		}
	}
	printf("kflow_vpe68: %u vendor chains regenerated (%u jobs it ran), %u differ "
	       "(%u with TMNR's motion buffers the other way round)\n", chains, jobs, bad, turns);
	return bad != 0;
}

/*
 * A plain job: src_w x src_h 4:2:2 whole into a dst_w x dst_h 4:2:2 frame
 * at its origin, plus props (0-terminated id / value pairs)
 */
static void mkjob(struct st_job *s, unsigned int src_w, unsigned int src_h,
		  unsigned int dst_w, unsigned int dst_h, unsigned int win_w,
		  unsigned int win_h, const u32 *props)
{
	int k = 0;

	memset(s, 0, sizeof(*s));
	s->job.fd = EM_FD(TYPE_VPE, 0, 0, 0);
#define P(i, v) do { s->in[k].id = (i); s->in[k].value = (v); k++; } while (0)
	P(0x001, 0x20);
	P(0x004, src_w << 16 | src_h);
	P(0x002, 0);
	P(0x003, src_w << 16 | src_h);
	P(0x100, 0x20);
	P(0x103, dst_w << 16 | dst_h);
	P(0x101, 0);
	P(0x102, win_w << 16 | win_h);
	for (; props && props[0]; props += 2)
		P(props[0], props[1]);
#undef P
	s->np = k;
	s->job.in_buf.buf[0].addr_pa = SRC_PA;
	s->job.in_buf.buf[0].size = src_w * src_h * 2;
	s->job.out_buf.buf[0].btype = 0x20;
	s->job.out_buf.buf[0].addr_pa = DST_PA;
	s->job.out_buf.buf[0].size = dst_w * dst_h * 2;
}

/* refusals and settings the vendor recordings do not cover */
static void test_checks(void)
{
	static struct vpe321_config_s c;
	static struct st_job s;
	char msg[128];
	int fd = EM_FD(TYPE_VPE, 0, 0, 0);
	struct vpe68_fd *f;

	ctx_reset();
	f = vpe68_ctx_fd(&hx, fd);

	/* picture in picture: the hole in the window, the second window in the frame */
	{
		static const u32 ok[] = { 0x301, 64 << 16 | 32, 0x302, 64 << 16 | 32,
					  0x104, 64 << 16 | 32, 0x105, 64 << 16 | 32, 0 };
		static const u32 left[] = { 0x301, 0, 0x302, 64 << 16 | 32,
					    0x104, 0, 0x105, 64 << 16 | 32, 0x101, 64 << 16 | 32, 0 };
		static const u32 out[] = { 0x301, 64 << 16 | 32, 0x302, 64 << 16 | 32,
					   0x104, 320 << 16 | 32, 0x105, 64 << 16 | 32, 0 };
		static const u32 out2[] = { 0x301, 64 << 16 | 32, 0x302, 64 << 16 | 32,
					    0x104, 64 << 16 | 32, 0x105, 64 << 16 | 32,
					    0x005, 256 << 16, 0x006, 128 << 16 | 64, 0 };

		mkjob(&s, 320, 240, 320, 240, 320, 240, ok);
		CHECK_EQ(build(&s, &hx.g, &c, msg, sizeof(msg)), 0);
		mkjob(&s, 320, 240, 384, 272, 320, 240, left);
		CHECK_EQ(build(&s, &hx.g, &c, msg, sizeof(msg)), 1);
		CHECK(strstr(msg, "outside the window") != NULL);
		/* vpe321_drv's checks refuse what is outside the frames */
		mkjob(&s, 320, 240, 320, 240, 320, 240, out);
		CHECK(build(&s, &hx.g, &c, msg, sizeof(msg)) != 0);
		mkjob(&s, 320, 240, 320, 240, 320, 240, out2);
		CHECK(build(&s, &hx.g, &c, msg, sizeof(msg)) != 0);
	}

	/* a pattern image: its buffer holds it; not turned, so not checked turned */
	{
		static const u32 rot[] = { 0x403, 1, 0 };
		pat_img_info_t pi = { .index = 0, .type = 0x20, .buf_addr = FEAT_PAT,
				      .buf_size = 1024 * 64 * 2 - 1, .width = 1024, .height = 64 };
		pat_img_sel_info_t ps = { .fd = fd, .index = 0, .x = 0, .y = 0, .w = 100, .h = 100 };

		CHECK(vpe68_ioc_phys(VPE68_IOC_NR(VPE_IOC_SET_PATTERN_IMAGE), &pi));
		CHECK_EQ(host_ioc(VPE_IOC_SET_PATTERN_IMAGE, &pi), 0);
		CHECK_EQ(host_ioc(VPE_IOC_SET_PATTERN_SEL, &ps), 0);
		mkjob(&s, 320, 240, 1024, 64, 1024, 64, rot);
		CHECK_EQ(build(&s, &hx.g, &c, msg, sizeof(msg)), 1);
		CHECK(strstr(msg, "bytes") != NULL);
		pi.buf_size++;
		CHECK_EQ(host_ioc(VPE_IOC_SET_PATTERN_IMAGE, &pi), 0);
		CHECK_EQ(build(&s, &hx.g, &c, msg, sizeof(msg)), 0);
		CHECK_EQ(c.glb_img_info.rotation, ROTATION_ROT_BYPASS);
		pi.buf_addr = 0;
		CHECK(!vpe68_ioc_phys(VPE68_IOC_NR(VPE_IOC_SET_PATTERN_IMAGE), &pi));
		ps.index = VPE_PATTERN_SEL_DISABLE;
		CHECK_EQ(host_ioc(VPE_IOC_SET_PATTERN_SEL, &ps), 0);
	}

	/* TMNR: a source the engine did not take is no reference */
	{
		fd_tmnr_buf_info_t b = { .fd = fd, .pbuf_addr = { FEAT_MTN_R, FEAT_MTN_W },
					 .pbuf_size = 0x80000 };
		fd_en_info_t e = { fd, 1 };
		fd_sca_buf_info_t wb = { .fd = fd };

		CHECK(vpe68_ioc_phys(VPE68_IOC_NR(VPE_IOC_SET_TMNR_MTN_BUF), &b));
		CHECK(!vpe68_ioc_phys(VPE68_IOC_NR(VPE_IOC_SET_SCA_WK_BUF), &wb));
		wb.pbuf_addr = 0x07e00000;
		CHECK(vpe68_ioc_phys(VPE68_IOC_NR(VPE_IOC_SET_SCA_WK_BUF), &wb));
		CHECK_EQ(host_ioc(VPE_IOC_SET_TMNR_MTN_BUF, &b), 0);
		CHECK_EQ(host_ioc(VPE_IOC_SET_TMNR_ENABLE, &e), 0);
		mkjob(&s, 320, 240, 320, 240, 320, 240, NULL);
		CHECK_EQ(build(&s, &hx.g, &c, msg, sizeof(msg)), 0);
		CHECK(c.func_mode & FUNC_TMNR_EN);
		CHECK_EQ(f->ref_pa, SRC_PA);
		vpe68_unref(f, &c);
		CHECK_EQ(f->ref_pa, 0);
		e.enable = 0;
		CHECK_EQ(host_ioc(VPE_IOC_SET_TMNR_ENABLE, &e), 0);
	}

	/* mask alpha: 0..256 */
	{
		mask_param_t p = { .fd = fd, .mask_idx = 1, .alpha = 257 };

		CHECK_EQ(host_ioc(VPE_IOC_SET_MASK_PARAM_INFO, &p), -EINVAL);
		p.alpha = -1;
		CHECK_EQ(host_ioc(VPE_IOC_SET_MASK_PARAM_INFO, &p), -EINVAL);
		p.alpha = 256;
		CHECK_EQ(host_ioc(VPE_IOC_SET_MASK_PARAM_INFO, &p), 0);
		CHECK_EQ(f->mask_param[1].alpha, 256);
	}
	ctx_reset();
}

/*
 * MD level maps: every MD job of a chain its own (two of one fd with other
 * sizes, one of another fd), none written over by the jobs placed after
 * it, each within vpe68_md_lv_size().
 */
static void md_fd(struct vpe68_fd *f, unsigned int base, unsigned int lv)
{
	f->md_en = 1;
	f->md_win.width = 16;
	f->md_buf.evt_buf.p_addr = base;
	f->md_buf.evt_buf.size = 0x10000;
	f->md_buf.sta_buf.p_addr = base + 0x100000;
	f->md_buf.sta_buf.size = 0x100000;
	f->md_vplane.width = 100;
	f->md_vplane.height = 100;
	f->md_vplane.win[0].valid = 1;
	f->md_vplane.win[0].x = lv == 1 ? 0 : 40;
	f->md_vplane.win[0].y = lv == 1 ? 0 : 50;
	f->md_vplane.win[0].w = 50;
	f->md_vplane.win[0].h = 50;
	f->md_vplane.win[0].lv = lv;
}

static void test_md_maps(void)
{
	enum { MAXMAP = VPE68_MD_COLS * 32 * 255, GUARD = 64 };
	static unsigned char block[3][MAXMAP + GUARD], ref[3][MAXMAP];
	static struct vpe321_config_s c[3];
	static struct st_job s[3];
	static const unsigned int sz[3][2] = { { 320, 240 }, { 640, 480 }, { 704, 576 } };
	int fda = EM_FD(TYPE_VPE, 0, 0, 0), fdb = EM_FD(TYPE_VPE, 0, 0, 1);
	unsigned int len[3], i, k;
	char msg[128];

	ctx_reset();
	md_fd(vpe68_ctx_fd(&hx, fda), 0x08000000, 1);
	md_fd(vpe68_ctx_fd(&hx, fdb), 0x08400000, 2);
	for (i = 0; i < 3; i++) {
		mkjob(&s[i], sz[i][0], sz[i][1], sz[i][0], sz[i][1], sz[i][0], sz[i][1], NULL);
		s[i].job.fd = i < 2 ? fda : fdb;
		/* built, but vpe321_drv takes an MD job only with its map placed */
		CHECK_EQ(build(&s[i], &hx.g, &c[i], msg, sizeof(msg)), 2);
		CHECK(c[i].func_mode & FUNC_MD_EN);
		CHECK_EQ(c[i].md_param.md_win_y_num, sz[i][1] / 16);
		CHECK_EQ(c[i].md_param.md_dma.md_lv_addr, 0);	/* placed after the build */
		len[i] = vpe68_md_lv_size(&c[i]);
		CHECK_EQ(len[i] % 64, 0);
		CHECK(len[i] >= VPE68_MD_COLS * 32 * c[i].md_param.md_win_y_num && len[i] <= MAXMAP);
		vpe68_md_lv_map(vpe68_ctx_fd(&hx, s[i].job.fd), &c[i], ref[i]);
	}
	CHECK(memcmp(ref[0], ref[1], len[0]) != 0);	/* the sizes give other maps */
	memset(block, 0xa5, sizeof(block));
	for (i = 0; i < 3; i++)
		vpe68_md_place(vpe68_ctx_fd(&hx, s[i].job.fd), &c[i], block[i],
			       0x09000000 + i * 0x10000);
	for (i = 0; i < 3; i++) {
		CHECK_EQ(c[i].md_param.md_dma.md_lv_addr, 0x09000000 + i * 0x10000);
		CHECK_EQ(vpe321_job_check(&c[i]), 0);
		/* each job's map is still its own after the others were placed */
		CHECK(!memcmp(block[i], ref[i], VPE68_MD_COLS * 32 * c[i].md_param.md_win_y_num));
		for (k = VPE68_MD_COLS * 32 * c[i].md_param.md_win_y_num; k < len[i] + GUARD; k++)
			if (block[i][k] != 0xa5) {
				CHECK_EQ(block[i][k], 0xa5);
				break;
			}
	}
	ctx_reset();
}

int main(int argc, char **argv)
{
	static u32 vend[4][0x744 / 4];
	struct st_job s[4];
	char line[1024];
	FILE *f;
	int chain = 1, feat = 0, nv = 0, fill = 0, cases = 0, bad = 0, sent = 0, k;

	ctx_reset();
	verbose = getenv("V") ? atoi(getenv("V")) : 0;
	if (argc < 2) {
		test_checks();
		test_md_maps();
		return run_refs(&hx.g) || test_failures;
	}
	f = fopen(argv[1], "r");
	if (!f) {
		perror(argv[1]);
		return 1;
	}
	while (fgets(line, sizeof(line), f)) {
		char *p;
		unsigned int o, v;
		int n;

		if (!strncmp(line, "RUN ", 4)) {
			p = strstr(line, "seed=");
			rs = p ? atoi(p + 5) : 1;
			p = strstr(line, "chain=");
			chain = p ? atoi(p + 6) : 1;
			feat = strstr(line, "feat=1") != NULL;
			/* the settings stay from run to run: kflow_vpe stays loaded */
			nv = 0;
			continue;
		}
		if (!strncmp(line, "VJ", 2)) {
			if (!fill && nv < 4)
				memset(vend[nv], 0, sizeof(vend[nv]));
			fill = 1;
			for (p = line + 2; sscanf(p, " %x:%x%n", &o, &v, &n) == 2; p += n)
				if (nv < 4 && o / 4 < ARRAY_SIZE(vend[0]))
					vend[nv][o / 4] = v;
			if (strstr(line, " .")) {
				fill = 0;
				nv++;
			}
			continue;
		}
		if (!strncmp(line, "C ", 2)) {
			int i = atoi(line + 2), ok = !!strstr(line, "st=1,");

			gen_chain(s, chain, feat);
			cases++;
			sent += nv;
			if (ok) {
				for (k = 0; k < chain; k++)
					bad += compare(&s[k], &hx.g, vend[k], i, k);
			} else {
				/* the vendor fails a whole chain for one job: so must we */
				static struct vpe321_config_s c;
				char msg[128];
				int any = 0;

				for (k = 0; k < chain; k++) {
					int bk = build(&s[k], &hx.g, &c, msg, sizeof(msg));

					any |= bk;
					if (verbose > 2) {
						int q;

						fprintf(stderr, "refused case %d job %d: %d (%s)\n", i, k, bk, bk ? msg : "");
						for (q = 0; q < s[k].np; q++)
							fprintf(stderr, "  prop %#x = %#x\n", s[k].in[q].id, s[k].in[q].value);
					}
				}
				if (!any) {
					fprintf(stderr, "case %d: open runs the chain, vendor refuses\n", i);
					bad++;
				}
			}
			nv = 0;
		}
	}
	fclose(f);
	printf("kflow_vpe68: %d chains, %d jobs the vendor ran, %d jobs differ\n", cases, sent, bad);
	return bad != 0 || test_failures;
}
