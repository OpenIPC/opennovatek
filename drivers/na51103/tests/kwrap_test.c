// SPDX-License-Identifier: GPL-2.0
/* Host tests for kwrap: sscanf_s, flag wait conditions, id allocation, perf list. */
#include "host.h"
#include <stdarg.h>
#include "../kwrap/vos_logic.h"
#include "../kwrap/perf_list.c"
#include "../kwrap/sscanf_s.c"
#include <nvt_abi.h>
#include <kwrap/vos_ioctl.h>

/* /dev/nvt_vos layouts: the host is LP64, so these are the AArch64 numbers */
NVT_ABI_SIZE(VOS_FLAG_IOARG, 64, 80);
NVT_ABI_SIZE(VOS_TASK_IOARG_REG_N_RUN, 40, 56);
NVT_ABI_SIZE(VOS_TASK_IOARG_UINFO, 36, 48);
NVT_ABI_SIZE(VOS_PERF_IOARG, 28, 40);
NVT_ABI_VALUE(VOS_FLAG_IOCMD_CREATE, 0x40405600, 0x40505600);
NVT_ABI_VALUE(VOS_TASK_IOCMD_DESTROY, 0x40085615, 0x40105615);
NVT_ABI_VALUE(VOS_CPU_IOCMD_GET_PHY_ADDR, 0x40085629, 0x40105629);
NVT_ABI_VALUE(VOS_CPU_IOCMD_SYNC_CPU, 0x4010562A, 0x4018562A);
NVT_ABI_VALUE(VOS_SEM_IOCMD_INFO, 0x4008560E, 0x4008560E);

static void test_sscanf_basic(void)
{
	char s[8], c[4];
	int a = 0, b = 0, n = -1;
	long long ll = 0;
	signed char hh = 0;
	short h = 0;

	CHECK_EQ(sscanf_s("12 abc", "%d %s", &a, s, (unsigned int)sizeof(s)), 2);
	CHECK_EQ(a, 12);
	CHECK(!strcmp(s, "abc"));

	CHECK_EQ(sscanf_s("  -5,0x1F", "%d,%x", &a, &b), 2);
	CHECK_EQ(a, -5);
	CHECK_EQ(b, 31);

	CHECK_EQ(sscanf_s("0x10 010 10", "%i %i %i", &a, &b, &n), 3);
	CHECK_EQ(a, 16);
	CHECK_EQ(b, 8);
	CHECK_EQ(n, 10);

	CHECK_EQ(sscanf_s("777", "%o", &a), 1);
	CHECK_EQ(a, 511);

	CHECK_EQ(sscanf_s("12345", "%2d%d", &a, &b), 2);
	CHECK_EQ(a, 12);
	CHECK_EQ(b, 345);

	CHECK_EQ(sscanf_s("123456789012 300 70000", "%lld %hhd %hd", &ll, &hh, &h), 3);
	CHECK_EQ(ll, 123456789012LL);
	CHECK_EQ(hh, (signed char)300);
	CHECK_EQ(h, (short)70000);

	CHECK_EQ(sscanf_s("4294967295", "%u", &a), 1);
	CHECK_EQ((unsigned int)a, 0xFFFFFFFFu);

	CHECK_EQ(sscanf_s("xyz!", "%3c", c, (unsigned int)sizeof(c)), 1);
	CHECK(!memcmp(c, "xyz", 3));
}

static void test_sscanf_bounds(void)
{
	char s[4] = "", set[16];
	int a = 7, n = 0;

	/* string does not fit: nothing converted yet, so -1 */
	CHECK_EQ(sscanf_s("abcd", "%s", s, (unsigned int)sizeof(s)), -1);
	CHECK_EQ(sscanf_s("1 abcd", "%d %s", &a, s, (unsigned int)sizeof(s)), 1);
	CHECK_EQ(a, 1);
	CHECK_EQ(sscanf_s("abc", "%s", s, (unsigned int)sizeof(s)), 1);
	CHECK(!strcmp(s, "abc"));
	CHECK_EQ(sscanf_s("abcdef", "%3s", s, (unsigned int)sizeof(s)), 1);
	CHECK(!strcmp(s, "abc"));
	CHECK_EQ(sscanf_s("ab", "%3c", s, 2u), -1);

	/* %[ takes the buffer only, and is bounded by its width */
	CHECK_EQ(sscanf_s("hello123", "%15[a-z]%d", set, &a), 2);
	CHECK(!strcmp(set, "hello"));
	CHECK_EQ(a, 123);
	CHECK_EQ(sscanf_s("a b,c", "%15[^,],%s", set, s, (unsigned int)sizeof(s)), 2);
	CHECK(!strcmp(set, "a b"));
	CHECK(!strcmp(s, "c"));
	CHECK_EQ(sscanf_s("]x", "%15[]x]", set), 1);
	CHECK(!strcmp(set, "]x"));
	CHECK_EQ(sscanf_s("abcdef", "%3[a-z]", s), 1);
	CHECK(!strcmp(s, "abc"));
	/* no width: nothing stored, the scan stops */
	memset(set, 'z', sizeof(set));
	a = 7;
	CHECK_EQ(sscanf_s("1 aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "%d %[a]", &a, set), 1);
	CHECK_EQ(a, 1);
	CHECK_EQ(set[0], 'z');
	/* suppressed: no buffer, no width needed */
	CHECK_EQ(sscanf_s("abc 5", "%*[a-z] %d", &a), 1);
	CHECK_EQ(a, 5);

	/* matching and input end */
	CHECK_EQ(sscanf_s("", "%d", &a), -1);
	CHECK_EQ(sscanf_s("   ", "%d", &a), -1);
	CHECK_EQ(sscanf_s("b=5", "a=%d", &a), 0);
	CHECK_EQ(sscanf_s("a=5", "a=%d", &a), 1);
	CHECK_EQ(sscanf_s("x", "%d", &a), 0);
	CHECK_EQ(sscanf_s("1", "%d %d", &a, &n), 1);
	CHECK_EQ(sscanf_s("50%", "%d%%", &a), 1);
	CHECK_EQ(sscanf_s("1.5", "%f", &a), -1);

	/* suppression and %n */
	CHECK_EQ(sscanf_s("abc 12", "%*s %d%n", &a, &n), 1);
	CHECK_EQ(a, 12);
	CHECK_EQ(n, 6);

	/* "0x" without digits is 0 followed by 'x' */
	CHECK_EQ(sscanf_s("0xg", "%x%c", &a, s, 1u), 2);
	CHECK_EQ(a, 0);
	CHECK_EQ(s[0], 'x');
}

static void test_flag_logic(void)
{
	u32 cur;

	CHECK(vos_flag_met(0x3, 0x3, 0));
	CHECK(!vos_flag_met(0x1, 0x3, 0));
	CHECK(vos_flag_met(0x1, 0x3, VOS_TWF_ORW));
	CHECK(!vos_flag_met(0x4, 0x3, VOS_TWF_ORW));

	cur = 0x7;
	CHECK_EQ(vos_flag_take(&cur, 0x3, 0), 0x3);
	CHECK_EQ(cur, 0x7);
	CHECK_EQ(vos_flag_take(&cur, 0x3, VOS_TWF_CLR), 0x3);
	CHECK_EQ(cur, 0x4);
	/* OR + CLR: sees the matching bits, clears the whole wait pattern */
	cur = 0x5;
	CHECK_EQ(vos_flag_take(&cur, 0x3, VOS_TWF_ORW | VOS_TWF_CLR), 0x1);
	CHECK_EQ(cur, 0x4);
}

static bool busy_tbl[6];

static bool slot_free(int id, void *ctx)
{
	(void)ctx;
	return !busy_tbl[id];
}

static void test_id_alloc(void)
{
	int next = 1, id;

	memset(busy_tbl, 0, sizeof(busy_tbl));
	id = vos_id_alloc(6, &next, slot_free, NULL);
	CHECK_EQ(id, 1);
	busy_tbl[id] = true;
	CHECK_EQ(vos_id_alloc(6, &next, slot_free, NULL), 2);
	busy_tbl[2] = true;
	busy_tbl[1] = false;		/* freed, but not handed out again at once */
	CHECK_EQ(vos_id_alloc(6, &next, slot_free, NULL), 3);
	busy_tbl[3] = true;
	busy_tbl[4] = true;
	busy_tbl[5] = true;
	CHECK_EQ(vos_id_alloc(6, &next, slot_free, NULL), 1);	/* wraps */
	busy_tbl[1] = true;
	CHECK_EQ(vos_id_alloc(6, &next, slot_free, NULL), 0);	/* full */
	CHECK_EQ(vos_id_alloc(1, &next, slot_free, NULL), 0);
	CHECK(!vos_id_valid(0, 6));
	CHECK(vos_id_valid(5, 6));
	CHECK(!vos_id_valid(6, 6));
}

static char out_buf[8192];
static size_t out_len;

static void out_fn(void *ctx, const char *fmt, ...)
{
	va_list ap;

	(void)ctx;
	va_start(ap, fmt);
	out_len += vsnprintf(out_buf + out_len, sizeof(out_buf) - out_len, fmt, ap);
	va_end(ap);
}

static void test_perf_list(void)
{
	static struct perf_list pl;
	int i;

	perf_list_clear(&pl);
	perf_list_add(&pl, "func1", 53, 0, 1000);
	perf_list_add(&pl, "func2", 60, 7, 1014);
	perf_list_add(&pl, "func2", 62, 0, 24034);
	perf_list_add(&pl, "func1", 55, 0, 25248);
	CHECK_EQ(pl.count, 4);

	out_len = 0;
	perf_list_print(&pl, out_fn, NULL);
	CHECK(strstr(out_buf, "[01] func2() ln 60 ts 1014 df 14 cus 7"));
	CHECK(strstr(out_buf, "[03] func1() ln 55 ts 25248 df 1214 cus 0"));
	CHECK(strstr(out_buf, "Name      func1      func2"));
	CHECK(strstr(out_buf, "[02]          -      24034"));
	CHECK(strstr(out_buf, "Diff      24248      23020"));
	CHECK(!strstr(out_buf, "dropped"));

	for (i = 0; i < PERF_LIST_MAX + 3; i++)
		perf_list_add(&pl, "a_very_long_mark_name_that_is_cut_short", i, 0, i);
	CHECK_EQ(pl.count, PERF_LIST_MAX);
	CHECK_EQ(pl.lost, 7);
	CHECK_EQ(strlen(pl.rec[5].name), sizeof(pl.rec[5].name) - 1);
	out_len = 0;
	perf_list_print(&pl, out_fn, NULL);
	CHECK(strstr(out_buf, "7 mark(s) dropped"));

	perf_list_clear(&pl);
	CHECK_EQ(pl.count, 0);
	CHECK_EQ(pl.lost, 0);
}

int main(void)
{
	test_sscanf_basic();
	test_sscanf_bounds();
	test_flag_logic();
	test_id_alloc();
	test_perf_list();
	TEST_DONE();
}
