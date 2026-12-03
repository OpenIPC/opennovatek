// SPDX-License-Identifier: GPL-2.0
/*
 * Host test of open_vpe321_drv's logic: columns, job checks, register
 * image and link list.
 *
 * Without arguments it runs fixed checks. With a reference file
 *   vpe321_test REF
 * it regenerates the jobs of each recorded run (tests/vpe321_gen.h, the
 * generator the vpe321_probe module feeds the vendor's vpe321_drv.ko
 * with in qemu-bench) and compares, job list by job list: the columns
 * kdrv_vpe321_get() returned, each job's status, and every command of the
 * link list the vendor driver fired (the "next" addresses and the random
 * TMNR dither seeds aside). The reference format (tools/vpe321_mkref.py):
 *   R n=.. seed=.. kind=.. jobs=..   a run of the probe
 *   G <case> ret=.. col=.. [..]      kdrv_vpe321_get() per job
 *   S <case> st=a,b,..               job statuses after the callback
 *   L <hi> <lo>                      the list, in order
 */
#include "host.h"
#include <stdarg.h>
#include <stddef.h>

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#include "../vpe321_drv/vpe321_logic.c"
#include "../vpe321_drv/vpe321_regs.c"

static char gbuf[4096];
static int glen;
static void gprint(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	glen += vsnprintf(gbuf + glen, sizeof(gbuf) - glen, fmt, ap);
	va_end(ap);
}
#define GEN_ZALLOC(n) calloc(1, n)
#define GEN_FREE(p) free(p)
#define GEN_PRINT(...) gprint(__VA_ARGS__)
static int kind = 1;
#include "vpe321_gen.h"

static void dump_job(const struct vpe321_config_s *c)
{
	const struct glb_img_info_s *g = &c->glb_img_info;
	int r, d;

	fprintf(stderr, "  func %#x src t%u rot%u %ux%u in %ux%u@%u,%u col %u\n", c->func_mode,
		g->src_type, g->rotation, g->src_width, g->src_height, g->src_in_w, g->src_in_h,
		g->src_in_x, g->src_in_y, c->col_info.col_num);
	for (r = 0; r < 4; r++) {
		const struct out_img_info_s *o = &c->out_img_info[r];
		const struct res_dim_info_s *m = &o->res_dim_info;

		if (!o->out_dup_num)
			continue;
		fprintf(stderr, "  res%d dup%u types", r, o->out_dup_num);
		for (d = 0; d < o->out_dup_num; d++)
			fprintf(stderr, " %u", o->out_dup_info[d].des_type);
		fprintf(stderr, " des %ux%u out %ux%u@%u,%u rlt %ux%u@%u,%u hole %ux%u@%u,%u crop %ux%u@%u,%u\n",
			m->des_width, m->des_height, m->des_out_w, m->des_out_h, m->des_out_x, m->des_out_y,
			m->des_rlt_w, m->des_rlt_h, m->des_rlt_x, m->des_rlt_y, m->hole_w, m->hole_h,
			m->hole_x, m->hole_y, m->sca_crop_w, m->sca_crop_h, m->sca_crop_x, m->sca_crop_y);
	}
}

static void logf_(const char *fmt, ...)
{
	va_list ap;

	if (!getenv("VPE321_LOG"))
		return;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
}

static int get(u32 h, u32 p, struct col_info_get_s *q)
{
	(void)h; (void)p;
	return vpe321_column_cal(q);
}

#define MAXJ 8
#define MAXW (MAXJ * VPE321_LL_CMDS * 2)

/* the vendor's handling of one job list: statuses and the fired list */
static int run_list(struct vpe321_config_s *c, int jobs, u32 *w, const u32 *seeds_from)
{
	static struct vpe321_cfg cfg;
	struct vpe321_ll ll = { w, 0, MAXW };
	int i, built = 0, ret = 0;

	memset(&cfg, 0, sizeof(cfg));
	for (i = 0; i < jobs; i++) {
		u32 seed[3] = { 0, 0, 0 };
		int k;

		c[i].job_status = STATUS_NONE;
		if (vpe321_job_check(&c[i])) {
			c[i].job_status = STATUS_PARAM_FAIL;
			continue;
		}
		/* the dither seeds are random: take the recorded ones (this job's segment) */
		for (k = 0; seeds_from && seeds_from[k] && (seeds_from[k] >> 28) != 2; k += 2) {
			if (seeds_from[k] == 0x8f000228) seed[0] = seeds_from[k + 1];
			if (seeds_from[k] == 0x8f00022c) seed[1] = seeds_from[k + 1];
			if (seeds_from[k] == 0x8f00023c) seed[2] = seeds_from[k + 1];
		}
		if (vpe321_job_build(&cfg, &c[i], &ll, seed)) {
			ret = -1;
			break;
		}
		while (seeds_from && seeds_from[0] && (seeds_from[0] >> 28) != 2)
			seeds_from += 2;
		if (seeds_from && seeds_from[0])
			seeds_from += 2;
		ll.w[ll.n++] = 0;		/* next: address left out */
		ll.w[ll.n++] = 0x20000000;
		c[i].job_status = STATUS_READY;
		built++;
	}
	if (!built)
		ret = -1;
	if (ret)
		ll.n = 0;			/* nothing fired */
	else {
		ll.w[ll.n - 2] = 1;		/* the last next ends the list */
		ll.w[ll.n - 1] = 0;
	}
	/* vendor: job_done marks every READY job DONE, fired or not */
	for (i = 0; i < jobs; i++)
		if (c[i].job_status == STATUS_READY)
			c[i].job_status = STATUS_DONE;
	return ll.n;
}

struct refcase {
	int i;
	char g[MAXJ][512];
	int ng;
	char s[128];
	u32 *ll;
	int nll;
};

static int compare_file(const char *path)
{
	FILE *f = fopen(path, "r");
	char line[1024];
	struct refcase rc = { 0 };
	struct vpe321_config_s *c = calloc(MAXJ, sizeof(*c));
	u32 *w = calloc(MAXW, 4);
	int seed = 1, jobs = 1, cases = 0, bad = 0, gbad = 0, sbad = 0, lbad = 0, have = 0;
	int run_i = 0;
	long cmds = 0;

	if (!f) {
		perror(path);
		return 1;
	}
	rc.ll = calloc(MAXW + 2, 4);
	for (;;) {
		char *l = fgets(line, sizeof(line), f);

		if ((!l || l[0] == 'R' || (l[0] == 'G' && have == 2)) && have) {
			/* finish the previous case */
			int j, nw, k, ok = 1;

			for (; run_i <= rc.i; run_i++) {
				for (j = 0; j < jobs; j++) {
					gen(&c[j]);
					glen = 0;
					columns(&c[j], get);
					if (run_i == rc.i && (j >= rc.ng || strcmp(gbuf, rc.g[j]))) {
						if (gbad++ < 30)
							fprintf(stderr, "case %d job %d columns:\n  open:   %s  vendor: %s\n",
								rc.i, j, gbuf, j < rc.ng ? rc.g[j] : "-");
						ok = 0;
					}
				}
			}
			rc.ll[rc.nll] = 0;
			nw = run_list(c, jobs, w, rc.ll);
			{
				char st[128] = "st=";

				for (j = 0; j < jobs; j++)
					sprintf(st + strlen(st), "%d,", c[j].job_status);
				if (strncmp(st, rc.s, strlen(st))) {
					if (sbad++ < 1000)
						fprintf(stderr, "case %d status: open %s vendor %s\n",
							rc.i, st, rc.s);
					for (j = 0; j < jobs && getenv("VPE321_DUMP"); j++)
						dump_job(&c[j]);
					ok = 0;
				}
			}
			if (nw != rc.nll) {
				if (lbad++ < 1000)
					fprintf(stderr, "case %d list: open %d words, vendor %d\n",
						rc.i, nw, rc.nll);
				ok = 0;
			} else {
				for (k = 0; k < nw; k += 2) {
					u32 ehi = rc.ll[k], elo = rc.ll[k + 1];

					if ((ehi >> 28) == 2) {	/* next */
						if (w[k + 1] != 0x20000000) goto diff;
						continue;
					}
					if (w[k + 1] == ehi && w[k] == elo)
						continue;
diff:
					if (lbad++ < 1000)
						fprintf(stderr, "case %d cmd %d: open %08x %08x vendor %08x %08x\n",
							rc.i, k / 2, w[k + 1], w[k], ehi, elo);
					for (j = 0; j < jobs && getenv("VPE321_DUMP"); j++)
						dump_job(&c[j]);
					ok = 0;
					break;
				}
			}
			cmds += nw / 2;
			cases++;
			bad += !ok;
			have = 0;
			memset(&rc, 0, offsetof(struct refcase, ll));
			rc.nll = 0;
		}
		if (!l)
			break;
		if (l[0] == 'R') {
			char *p = strstr(l, "seed=");

			seed = p ? atoi(p + 5) : 1;
			p = strstr(l, "kind=");
			kind = p ? atoi(p + 5) : 1;
			p = strstr(l, "jobs=");
			jobs = p ? atoi(p + 5) : 1;
			rs = seed ? seed : 1;
			run_i = 0;
			continue;
		}
		if (l[0] == 'G') {
			int i = atoi(l + 2);
			char *p = strchr(l + 2, ' ');

			if (!have) {
				rc.i = i;
				have = 1;
			}
			if (rc.ng < MAXJ)
				snprintf(rc.g[rc.ng++], 512, "G %s", p + 1);
		} else if (l[0] == 'S') {
			char *p = strchr(l + 2, ' ');

			snprintf(rc.s, sizeof(rc.s), "%s", p + 1);
			have = 2;
		} else if (l[0] == 'L' && rc.nll < MAXW) {
			unsigned int hi, lo;

			if (sscanf(l + 2, "%x %x", &hi, &lo) == 2) {
				rc.ll[rc.nll++] = hi;
				rc.ll[rc.nll++] = lo;
			}
		}
	}
	fclose(f);
	printf("vpe321: %d job lists, %ld commands: %d differ (columns %d, status %d, list %d)\n",
	       cases, cmds, bad, gbad, sbad, lbad);
	return bad != 0;
}

#include "vpe321_ref.h"

static u32 fnv(u32 h, const void *p, size_t n)
{
	const u8 *b = p;

	while (n--)
		h = (h ^ *b++) * 0x01000193u;
	return h;
}

/* every recorded job list, regenerated and compared by its hashes */
static int run_refs(void)
{
	struct vpe321_config_s *c = calloc(MAXJ, sizeof(*c));
	u32 *w = calloc(MAXW, 4);
	unsigned int r, bad = 0, total = 0;
	long cmds = 0;

	for (r = 0; r < ARRAY_SIZE(ref_runs); r++) {
		const struct ref_run *rr = &ref_runs[r];
		const struct ref_case *rc = &ref_cases[rr->first];
		const struct ref_case *end = r + 1 < ARRAY_SIZE(ref_runs) ?
			&ref_cases[ref_runs[r + 1].first] : &ref_cases[ARRAY_SIZE(ref_cases)];
		int i, j, k, nw;

		rs = rr->seed;
		kind = rr->kind;
		for (i = 0; i < rr->n && rc < end; i++) {
			u32 g = 0x811c9dc5, st = 0x811c9dc5, l = 0x811c9dc5;
			char sb[64] = "st=";

			for (j = 0; j < rr->jobs; j++) {
				gen(&c[j]);
				glen = 0;
				columns(&c[j], get);
				g = fnv(g, gbuf + 2, strlen(gbuf + 2));
			}
			if (rc->i != i)
				continue;
			nw = run_list(c, rr->jobs, w, NULL);
			for (j = 0; j < rr->jobs; j++)
				sprintf(sb + strlen(sb), "%d,", c[j].job_status);
			st = fnv(st, sb, strlen(sb));
			for (k = 0; k < nw; k += 2) {
				u32 hi = w[k + 1], lo = w[k];

				if (hi == 0x8f000228 || hi == 0x8f00022c || hi == 0x8f00023c)
					lo = 0;
				l = fnv(fnv(l, &hi, 4), &lo, 4);
			}
			total++;
			cmds += nw / 2;
			if (g != rc->g || st != rc->s || l != rc->l || nw / 2 != rc->cmds) {
				if (bad++ < 10)
					fprintf(stderr, "run %u case %d differs:%s%s%s (%d/%d commands)\n",
						r, i, g != rc->g ? " columns" : "",
						st != rc->s ? " status" : "", l != rc->l ? " list" : "",
						nw / 2, rc->cmds);
			}
			rc++;
		}
	}
	printf("vpe321: %u vendor job lists (%ld commands) regenerated, %u differ\n",
	       total, cmds, bad);
	free(c);
	free(w);
	return bad != 0;
}

/* out_dup_num past out_dup_info[]: refused without reading past it (ASan) */
static void test_dup_num(void)
{
	struct vpe321_config_s *c = calloc(1, sizeof(*c));

	c->out_img_info[VPE321_MAX_IMG - 1].out_dup_num = 255;
	CHECK(vpe321_job_check(c) != 0);
	free(c);
}

int main(int argc, char **argv)
{
	vpe321_log = logf_;
	if (argc > 1)
		return compare_file(argv[1]);
	test_dup_num();
	return run_refs() || test_failures != 0;
}
