// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests of open_kflow_ai's bookkeeping and of the AI ABI: the ioctl
 * numbers and structure sizes the AHB80N04R-MH-V3 App's libvendor_ai
 * encodes, the version strings it parses, and the answers to its
 * network set-up and job calls (no engine: a pushed network comes back
 * failed).
 */
#include "host.h"
#include "../kflow_ai/kflow_ai_state.c"

static void test_abi(void)
{
	/* the numbers in the App's code (movw/movt pairs around ioctl()) */
	CHECK_EQ(AI_IOC_GET_VER, 0xc0044d23);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_VERS, 0xc0106601);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_GET_VER, 0xc0046602);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_GET_NUM, 0xc0086603);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_MEM_INFO, 0xc0206604);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_NET_INIT, 0xc008660b);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_REMAP_ADDR, 0xc044660f);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_PARS_MODEL, 0xc0446611);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_INPUT_INIT, 0xc08c6613);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_PROC_UPDATE_INFO, 0xc018661a);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_PROC_UPDATE_BATCH_INFO, 0xc050661c);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_CORE_INIT, 0xc004661f);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_NEW_JOBLIST, 0xc0146621);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_SET_JOB, 0xc0246629);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_PUSH_JOB, 0xc024662c);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_PULL_JOB, 0xc024662d);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_SET_JOB3, 0xc0246631);
	CHECK_EQ(KFLOW_AI_IOC_CMD_OUT_WAI, 0xc0d06640);
	CHECK_EQ(KFLOW_AI_IOC_SET_VERSION, 0xc0186642);
	CHECK_EQ(KFLOW_AI_IOC_GET_DEBUG_INFO, 0xc0146643);
	CHECK_EQ(KFLOW_AI_IOC_CMD_PERF_UT_END, 0xc1046645);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_SET_FC_LL_CMD, 0xc004665b);
	CHECK_EQ(sizeof(VENDOR_AIS_FLOW_MAP_MEM_INFO), 68);
	CHECK_EQ(sizeof(VENDOR_AIS_FLOW_JOB_INFO), 36);
	CHECK_EQ(sizeof(VENDOR_AIS_FLOW_UPDATE_NET_INFO), 80);
}

/* libvendor_ai's check: "MM.mm" as hex, kdrv major 1 minor > 1, kflow major 2 minor > 4 */
static void test_versions(void)
{
	unsigned long maj, min;
	char *e;

	maj = strtoul(KDRV_AI_IMPL_VERSION, &e, 16);
	min = strtoul(e + 1, NULL, 16);
	CHECK(maj == 1 && min > 1);
	maj = strtoul(KFLOW_AI_IMPL_VERSION, &e, 16);
	min = strtoul(e + 1, NULL, 16);
	CHECK(maj == 2 && min > 4);
	CHECK(sizeof(KDRV_AI_IMPL_VERSION) <= 32 && sizeof(KFLOW_AI_IMPL_VERSION) <= 32);
}

static void test_flow(void)
{
	static struct kai_state s;
	VENDOR_AIS_FLOW_VERS v = { 0, 0x12345678, 0x00010203, 99 };
	VENDOR_AIS_FLOW_ID id = { 0, 0 };
	VENDOR_AIS_FLOW_MAP_MEM_INFO m;
	VENDOR_AIS_FLOW_CORE_INFO c = { 0x010301 };
	VENDOR_AIS_FLOW_JOBLIST_INFO l = { 2, 40, 30, 29, 0 };
	VENDOR_AIS_FLOW_JOB_INFO j;
	unsigned int i;

	kai_reset(&s);
	kai_net_init(&s);
	kai_vers(&s, &v);
	CHECK_EQ(v.rv, 0);
	kai_get_num(&s, &id);
	CHECK_EQ(id.ai_support_net_max, 16);
	CHECK(!kai_net(&s, 16));

	memset(&m, 0, sizeof(m));
	m.net_id = 2;
	m.parm.user_parm.pa = 0x8000000;
	m.parm.user_parm.va = 0x70000000;
	m.parm.user_parm.size = 0x1000;
	CHECK_EQ(kai_map(&s, &m), 0);
	CHECK_EQ(m.parm.kerl_parm.pa, 0x8000000);
	CHECK_EQ(m.parm.kerl_parm.size, 0x1000);
	m.net_id = 16;
	CHECK_EQ(kai_map(&s, &m), -1);

	/* the engines granted: CNN 2, NUE 1, NUE2 1 at most */
	kai_core_init(&s, &c);
	CHECK_EQ(c.info, 0x010201);

	CHECK_EQ(kai_new_joblist(&s, &l), 0);
	memset(&j, 0, sizeof(j));
	j.proc_id = 2;
	for (i = 0; i < 30; i++) {
		j.job_id = i;
		CHECK_EQ(kai_set_job(&s, &j), 0);
	}
	j.job_id = 40;
	CHECK_EQ(kai_set_job(&s, &j), -1);
	j.job_id = 3;
	CHECK_EQ(kai_bind_job(&s, &j), 0);
	kai_sum_job(&s, &j);
	CHECK_EQ(j.info, 30);
	CHECK_EQ(j.info2, 1);

	/* nothing pushed: PULL waits */
	j.job_id = KFLOW_AI_JOB_PULL;
	CHECK_EQ(kai_pull_job(&s, &j), 1);
	CHECK_EQ(kai_pull_ready(&s, 2), 0);

	/* begin, jobs 5..9, end: one network to pull, failed */
	j.job_id = KFLOW_AI_JOB_BEGIN;
	CHECK_EQ(kai_push_job(&s, &j), 0);
	for (i = 5; i < 10; i++) {
		j.job_id = i;
		CHECK_EQ(kai_push_job(&s, &j), 0);	/* no waiter to wake inside begin / end */
		CHECK_EQ(j.wait_ms, 0);
	}
	CHECK_EQ(kai_pull_ready(&s, 2), 0);	/* not ended yet */
	j.job_id = KFLOW_AI_JOB_END;
	CHECK_EQ(kai_push_job(&s, &j), 1);
	CHECK_EQ(kai_pull_ready(&s, 2), 1);
	j.job_id = KFLOW_AI_JOB_PULL;
	CHECK_EQ(kai_pull_job(&s, &j), 0);
	CHECK_EQ(j.rv, -3);
	CHECK_EQ(j.info, KFLOW_AI_PULL_FAIL);
	CHECK_EQ(j.job_id, 5);
	CHECK_EQ(j.wait_ms, 0);
	j.job_id = KFLOW_AI_JOB_PULL;
	CHECK_EQ(kai_pull_job(&s, &j), 1);
	CHECK_EQ(s.net[2].procs, 1);
	CHECK_EQ(s.net[2].fails, 1);

	/*
	 * libvendor_ai's run: the head jobs pushed one by one, no begin /
	 * end, then one pull. One run, pulled once, failed.
	 */
	j.job_id = 7;
	CHECK_EQ(kai_push_job(&s, &j), 1);
	j.job_id = 12;
	CHECK_EQ(kai_push_job(&s, &j), 1);
	CHECK_EQ(s.net[2].pending, 1);
	j.job_id = KFLOW_AI_JOB_PULL;
	CHECK_EQ(kai_pull_job(&s, &j), 0);
	CHECK_EQ(j.info, KFLOW_AI_PULL_FAIL);
	CHECK_EQ(j.job_id, 7);
	j.job_id = KFLOW_AI_JOB_PULL;
	CHECK_EQ(kai_pull_job(&s, &j), 1);	/* the next run is not pushed yet */
	CHECK_EQ(s.net[2].procs, 2);
	CHECK_EQ(s.net[2].fails, 2);

	/* a job outside the list is refused in its wait_ms, as the vendor */
	j.job_id = 50;
	kai_push_job(&s, &j);
	CHECK_EQ(j.wait_ms, -1);
	kai_lock_job(&s, &j);
	CHECK_EQ(j.wait_ms, -1);
	j.job_id = 1;
	kai_lock_job(&s, &j);
	CHECK_EQ(j.wait_ms, 0);
	CHECK_EQ(j.rv, 0);

	CHECK_EQ(kai_del_joblist(&s, &l), 0);
	j.job_id = 1;
	CHECK_EQ(kai_set_job(&s, &j), -1);
	CHECK_EQ(kai_unmap(&s, 2), 0);
	CHECK_EQ(s.net[2].mapped, 0);
}

/*
 * NET_RESET and NET_UNINIT are for all networks (the vendor's id is not
 * read): every job list and pushed run goes, jobs are refused until
 * NET_INIT and a new job list, and the App's run works again after.
 */
static void test_net_reset(void)
{
	static struct kai_state s;
	VENDOR_AIS_FLOW_JOBLIST_INFO l0 = { 0, 75, 75, 1, 0 }, l2 = { 2, 50, 50, 5, 0 };
	VENDOR_AIS_FLOW_JOB_INFO j;
	kai_u32 t2;
	int pass;

	kai_reset(&s);
	memset(&j, 0, sizeof(j));
	/* before NET_INIT: a job list may be made, its jobs are refused */
	CHECK_EQ(kai_new_joblist(&s, &l0), 0);
	j.proc_id = 0;
	j.job_id = 1;
	CHECK_EQ(kai_set_job(&s, &j), -1);
	CHECK_EQ(kai_push_job(&s, &j), 0);
	CHECK_EQ(j.wait_ms, -1);
	CHECK_EQ(s.net[0].pending, 0);

	for (pass = 0; pass < 2; pass++) {
		/* the App: NET_RESET (nothing yet), NET_INIT, job lists, runs */
		kai_net_uninit(&s);
		kai_net_init(&s);
		CHECK_EQ(kai_new_joblist(&s, &l0), 0);
		CHECK_EQ(kai_new_joblist(&s, &l2), 0);
		j.proc_id = 0;
		j.job_id = 1;
		CHECK_EQ(kai_set_job(&s, &j), 0);
		/* two head jobs pushed, one pull: one failed run */
		j.job_id = 0;
		CHECK_EQ(kai_push_job(&s, &j), 1);
		j.job_id = 40;
		CHECK_EQ(kai_push_job(&s, &j), 1);
		j.job_id = KFLOW_AI_JOB_PULL;
		CHECK_EQ(kai_pull_job(&s, &j), 0);
		CHECK_EQ(j.info, KFLOW_AI_PULL_FAIL);
		CHECK_EQ(j.job_id, 0);
		j.job_id = KFLOW_AI_JOB_PULL;
		CHECK_EQ(kai_pull_job(&s, &j), 1);
		CHECK_EQ(s.net[0].procs, 1);

		/* a run pushed and not pulled on net 2, then the reset / uninit */
		j.proc_id = 2;
		j.job_id = 3;
		CHECK_EQ(kai_push_job(&s, &j), 1);
		CHECK_EQ(kai_pull_ready(&s, 2), 1);
		t2 = kai_cpu_token(&s, 2);
		kai_net_uninit(&s);
		CHECK(kai_cpu_stopped(&s, 2, t2));	/* its CPU / DSP waiters leave */
		CHECK_EQ(kai_pull_ready(&s, 2), 0);	/* the run is gone: PULL waits */
		j.job_id = KFLOW_AI_JOB_PULL;
		CHECK_EQ(kai_pull_job(&s, &j), 1);
		CHECK_EQ(s.net[0].has_list, 0);
		CHECK_EQ(s.net[2].has_list, 0);
		CHECK_EQ(s.net[2].pending, 0);
		/* nothing is taken until NET_INIT and a new job list */
		j.job_id = 3;
		CHECK_EQ(kai_set_job(&s, &j), -1);
		CHECK_EQ(kai_push_job(&s, &j), 0);
		CHECK_EQ(j.wait_ms, -1);
		kai_net_init(&s);
		j.job_id = 3;
		CHECK_EQ(kai_push_job(&s, &j), 0);	/* no job list yet */
		CHECK_EQ(j.wait_ms, -1);
		CHECK_EQ(s.net[2].pending, 0);
	}
}

/* a proc_id outside the networks: nothing recorded, no waiter woken */
static void test_bad_proc(void)
{
	static struct kai_state s;
	VENDOR_AIS_FLOW_JOB_INFO j;
	kai_u32 id;

	kai_reset(&s);
	kai_net_init(&s);
	memset(&j, 0, sizeof(j));
	for (id = KFLOW_AI_NET_MAX; id < KFLOW_AI_NET_MAX + 2; id++) {
		j.proc_id = id;
		j.job_id = 3;
		CHECK_EQ(kai_push_job(&s, &j), 0);
		j.job_id = KFLOW_AI_JOB_END;
		CHECK_EQ(kai_push_job(&s, &j), 0);
		CHECK_EQ(kai_set_job(&s, &j), -1);
		CHECK_EQ(kai_bind_job(&s, &j), -1);
	}
	j.proc_id = 0xffffffff;
	j.job_id = 0;
	CHECK_EQ(kai_push_job(&s, &j), 0);
}

/* the library's CPU / DSP threads sleep until the network or the core closes */
static void test_cpu_wait(void)
{
	static struct kai_state s;
	VENDOR_AIS_FLOW_JOBLIST_INFO l = { 3, 8, 8, 0, 0 };
	kai_u32 t3, t4;

	kai_reset(&s);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_WAI_CPU, 0xc0086634);
	CHECK_EQ(VENDOR_AIS_FLOW_IOC_WAI_DSP, 0xc0086636);
	kai_new_joblist(&s, &l);
	t3 = kai_cpu_token(&s, 3);
	t4 = kai_cpu_token(&s, 4);
	CHECK(!kai_cpu_stopped(&s, 3, t3));
	CHECK(!kai_cpu_stopped(&s, 4, t4));
	/* closing net 3's job list stops net 3's waiters only */
	kai_del_joblist(&s, &l);
	CHECK(kai_cpu_stopped(&s, 3, t3));
	CHECK(!kai_cpu_stopped(&s, 4, t4));
	/* the core going down stops all */
	t3 = kai_cpu_token(&s, 3);
	kai_core_uninit(&s);
	CHECK(kai_cpu_stopped(&s, 3, t3));
	CHECK(kai_cpu_stopped(&s, 4, t4));
	/* an id outside the nets never waits */
	CHECK(kai_cpu_stopped(&s, KFLOW_AI_NET_MAX, 0));
	t4 = kai_cpu_token(&s, 4);
	kai_cpu_stop(&s, KFLOW_AI_NET_MAX);
	CHECK(kai_cpu_stopped(&s, 4, t4));
}

int main(void)
{
	test_abi();
	test_versions();
	test_flow();
	test_net_reset();
	test_bad_proc();
	test_cpu_wait();
	TEST_DONE();
}
