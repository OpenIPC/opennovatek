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
 * same, a job it refused must be refused.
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
	    vpe68_build(&j, &sj->job.in_buf.buf[0], &sj->job.out_buf.buf[0], NULL, g, get, &q,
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

	if (build(sj, g, &c, msg, sizeof(msg)) == 1) {
		fprintf(stderr, "case %d job %d: open refuses (%s), vendor runs it\n", i, k, msg);
		return 1;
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
	unsigned int r, chains = 0, jobs = 0, bad = 0;

	for (r = 0; r < ARRAY_SIZE(ref_fruns); r++) {
		const struct ref_frun *fr = &ref_fruns[r];
		const struct ref_fcase *fc = &ref_fcases[fr->first];
		int i, k, any;

		rs = fr->seed;
		for (i = 0; i < fr->n; i++, fc++) {
			for (k = 0; k < fr->chain; k++)
				gen(&s[k], NULL, k);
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
				jobs++;
				if (build(&s[k], g, &c, msg, sizeof(msg)) == 1 ||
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
	printf("kflow_vpe68: %u vendor chains regenerated (%u jobs it ran), %u differ\n",
	       chains, jobs, bad);
	return bad != 0;
}

int main(int argc, char **argv)
{
	static struct vpe68_global g;
	static u32 vend[4][0x744 / 4];
	struct st_job s[4];
	char line[1024];
	FILE *f;
	int chain = 1, nv = 0, fill = 0, cases = 0, bad = 0, sent = 0, k;

	vpe68_global_init(&g);
	verbose = getenv("V") != NULL;
	if (argc < 2) {
		return run_refs(&g) || test_failures;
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

			for (k = 0; k < chain; k++)
				gen(&s[k], NULL, k);
			cases++;
			sent += nv;
			if (ok) {
				for (k = 0; k < chain; k++)
					bad += compare(&s[k], &g, vend[k], i, k);
			} else {
				/* the vendor fails a whole chain for one job: so must we */
				static struct vpe321_config_s c;
				char msg[128];
				int any = 0;

				for (k = 0; k < chain; k++)
					any |= build(&s[k], &g, &c, msg, sizeof(msg));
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
