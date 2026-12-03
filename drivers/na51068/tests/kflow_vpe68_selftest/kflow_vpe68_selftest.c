// SPDX-License-Identifier: GPL-2.0
/*
 * kflow_vpe68_selftest.ko: em jobs through the "kflow_vpe" entity's
 * putjob (open_kflow_vpe on NA51068, or the vendor's kflow_vpe.ko with
 * vendor=1: its em and kflow use the SDK's job layout), a deterministic
 * series of them (scaling, crops, windows, holes, flips, rotation, fills,
 * 4:2:0 and 4:2:2, background palette entries), one chain at a time.
 * Under qemu-bench with -global nvt-engine.trace=on -d unimp -D TRACE the
 * engine logs every list command, and each chain's index is written to
 * 0xFE2B0000 first: the open and the vendor flow are compared list for
 * list (tests/vpe321_mkref.py turns a run into a reference).
 *   insmod kflow_vpe68_selftest.ko n=100 seed=1 [vendor=1] [chain=2]
 * Prints "C <i> st=<status of each job>" per chain and a summary; the
 * module stays loaded (rmmod it).
 */
#include <linux/completion.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <kflow_common/em.h>

static int n = 50, seed = 1, vendor, chain = 1, marker = 1;
module_param(n, int, 0444);
module_param(seed, int, 0444);
module_param(vendor, int, 0444);
MODULE_PARM_DESC(vendor, "the vendor's em / kflow_vpe: jobs in the SDK layout");
module_param(chain, int, 0444);
MODULE_PARM_DESC(chain, "jobs per chain (1..4)");
module_param(marker, int, 0444);
MODULE_LICENSE("GPL");

#define SRC_PA	0x07000000
#define DST_PA	0x07800000

static DECLARE_COMPLETION(root_done);
static int st_root_cb(void *job)
{
	complete(&root_done);
	return 0;
}

#include "../kflow_vpe68_gen.h"

/*
 * The vendor's em and kflow use the SDK's job layout: struct
 * video_bufinfo_t without the word at 0x08 em.h has (as di_selftest).
 */
#define SDK_JOB_SIZE	(sizeof(struct video_entity_job_t) - 8)

static void to_sdk(u8 *d, const struct video_entity_job_t *j)
{
	const u8 *p = (const u8 *)j;
	size_t in = offsetof(struct video_entity_job_t, in_buf);
	size_t out = offsetof(struct video_entity_job_t, out_buf);

	memcpy(d, p, in + 8);
	memcpy(d + in + 8, p + in + 12, out - in - 12 + 8);
	memcpy(d + out - 4 + 8, p + out + 12, sizeof(*j) - out - 12);
}

static int __init kflow_vpe68_selftest_init(void)
{
	void __iomem *mk = marker ? ioremap(0xFE2B0000, 0x1000) : NULL;
	struct st_job *s = kcalloc(4, sizeof(*s), GFP_KERNEL);
	u8 *sdk[4] = { NULL };
	struct video_entity_t *e = NULL;
	void *container = NULL;
	int i, j, ok = 0, fail = 0, timeouts = 0;

	unsigned int fds[4] = { 0 };

	if (chain < 1 || chain > 4)
		chain = 1;
	for (j = 0; j < chain; j++)
		fds[j] = em_alloc_fd(TYPE_VPE, 0, 0, j);	/* what gs does */
	em_get_entity_info_by_fd(EM_FD(TYPE_VPE, 0, 0, 0), (void **)&e, &container);
	if (!e || !s) {
		pr_err("kflow_vpe68_selftest: no kflow_vpe entity\n");
		goto out;
	}
	for (j = 0; j < 4; j++) {
		sdk[j] = kzalloc(SDK_JOB_SIZE, GFP_KERNEL);
		if (!sdk[j])
			goto out;
	}
	rs = seed ? seed : 1;
	for (i = 0; i < n; i++) {
		void *root;

		for (j = 0; j < chain; j++) {
			gen(&s[j], e, j);
			s[j].job.container = container;
			s[j].job.next_job = j + 1 < chain ? &s[j + 1].job : NULL;
		}
		if (vendor) {
			for (j = 0; j < chain; j++) {
				to_sdk(sdk[j], &s[j].job);
				((struct video_entity_job_t *)sdk[j])->next_job =
					j + 1 < chain ? (void *)sdk[j + 1] : NULL;
			}
			root = sdk[0];
		} else {
			root = &s[0].job;
		}
		if (mk)
			writel(i, mk);
		reinit_completion(&root_done);
		if (e->ops->putjob(root)) {
			pr_info("C %d putjob refused\n", i);
			fail++;
			continue;
		}
		if (!wait_for_completion_timeout(&root_done, 2 * HZ)) {
			pr_info("C %d timeout\n", i);
			timeouts++;
			continue;
		}
		pr_info("C %d st=", i);
		for (j = 0; j < chain; j++) {
			int st = vendor ? ((struct video_entity_job_t *)sdk[j])->status : s[j].job.status;

			pr_cont("%d,", st);
			if (st == JOB_STATUS_FINISH)
				ok++;
			else
				fail++;
		}
		pr_cont("\n");
	}
	pr_info("kflow_vpe68_selftest: %d jobs finished, %d failed, %d chains timed out\n",
		ok, fail, timeouts);
out:
	for (j = 0; j < 4; j++) {
		kfree(sdk[j]);
		if (fds[j])
			em_free_fd(fds[j]);
	}
	kfree(s);
	if (mk)
		iounmap(mk);
	return 0;
}

static void __exit kflow_vpe68_selftest_exit(void)
{
}

module_init(kflow_vpe68_selftest_init);
module_exit(kflow_vpe68_selftest_exit);
