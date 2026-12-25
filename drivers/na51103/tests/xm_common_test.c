// SPDX-License-Identifier: GPL-2.0
/* Host tests for open_XmCommon's string helpers. */
#include "host.h"
#include "../XmCommon/xm_common_str.c"

static void test_is_matched(void)
{
	/* exact and simple wildcards */
	CHECK_EQ(XmComm_String_isMatched("GPIO3_15", "GPIO3_15"), 1);
	CHECK_EQ(XmComm_String_isMatched("GPIO3_15", "GPIO3_16"), 0);
	CHECK_EQ(XmComm_String_isMatched("GPIO3_15", "GPIO*"), 1);
	CHECK_EQ(XmComm_String_isMatched("GPIO3_15", "GPIO3_*"), 1);
	CHECK_EQ(XmComm_String_isMatched("GPIO3_15", "GPIO?_15"), 1);
	CHECK_EQ(XmComm_String_isMatched("GPIO3_15", "GPIO?_1"), 0);
	CHECK_EQ(XmComm_String_isMatched("GPIO3_15", "GPIO?_1?"), 1);
	CHECK_EQ(XmComm_String_isMatched("GPIO3_5", "GPIO?_1?"), 0);
	CHECK_EQ(XmComm_String_isMatched("UART", "*"), 1);
	CHECK_EQ(XmComm_String_isMatched("UART", "U*T"), 1);
	CHECK_EQ(XmComm_String_isMatched("UART", "U*X"), 0);
	CHECK_EQ(XmComm_String_isMatched("VCAPINT", "VCAP*"), 1);
	CHECK_EQ(XmComm_String_isMatched("VCAP", "VCAP*"), 1);
	CHECK_EQ(XmComm_String_isMatched("VCAP", "VCAP?*"), 0);

	/* backtracking ('*' is not committed to the first possible match) */
	CHECK_EQ(XmComm_String_isMatched("GPIO1_1", "*1"), 1);
	CHECK_EQ(XmComm_String_isMatched("abb", "*b"), 1);
	CHECK_EQ(XmComm_String_isMatched("aXbYc", "a*b*c"), 1);
	CHECK_EQ(XmComm_String_isMatched("aXbY", "a*b*c"), 0);
	CHECK_EQ(XmComm_String_isMatched("a", "**a**"), 1);

	/* end of string: only '*' may remain in the pattern */
	CHECK_EQ(XmComm_String_isMatched("GPIO", "GPIO1?"), 0);
	CHECK_EQ(XmComm_String_isMatched("GPIO", "GPIO*"), 1);
	CHECK_EQ(XmComm_String_isMatched("", ""), 1);
	CHECK_EQ(XmComm_String_isMatched("", "*"), 1);
	CHECK_EQ(XmComm_String_isMatched("", "?"), 0);
	CHECK_EQ(XmComm_String_isMatched("a", ""), 0);

	/* case-sensitive, NULL-safe */
	CHECK_EQ(XmComm_String_isMatched("gpio1_1", "GPIO*"), 0);
	CHECK_EQ(XmComm_String_isMatched(NULL, "*"), 0);
	CHECK_EQ(XmComm_String_isMatched("a", NULL), 0);
	CHECK_EQ(XmComm_String_isMatched(NULL, NULL), 0);
}

static void test_separate(void)
{
	char buf[32];
	char *a, *b;
	u32 x = 99, y = 99;

	CHECK_EQ(XmComm_String_separate2U32("3_15", "_", &x, &y), 0);
	CHECK_EQ(x, 3);
	CHECK_EQ(y, 15);
	CHECK_EQ(XmComm_String_separate2U32("12::34", "::", &x, &y), 0);
	CHECK_EQ(x, 12);
	CHECK_EQ(y, 34);
	CHECK_EQ(XmComm_String_separate2U32("12", "_", &x, &y), -1);
	CHECK_EQ(XmComm_String_separate2U32(NULL, "_", &x, &y), -1);
	CHECK_EQ(XmComm_String_separate2U32("1_2", NULL, &x, &y), -1);

	strcpy(buf, "UART:0x1|0x2");
	CHECK_EQ(XmComm_String_separate2Str(buf, ":", &a, &b), 0);
	CHECK(!strcmp(a, "UART"));
	CHECK(!strcmp(b, "0x1|0x2"));
	CHECK(a == buf);

	strcpy(buf, "NOSEP");
	CHECK_EQ(XmComm_String_separate2Str(buf, ":", &a, &b), -1);
	CHECK(!strcmp(buf, "NOSEP"));
}

static void test_or_u32(void)
{
	char buf[32];

	strcpy(buf, "0x1|0x10|4");
	CHECK_EQ(XmComm_String_orU32(buf, "|"), 0x15);
	strcpy(buf, "0X1f");
	CHECK_EQ(XmComm_String_orU32(buf, "|"), 0x1f);
	strcpy(buf, "0x1|");
	CHECK_EQ(XmComm_String_orU32(buf, "|"), 1);
	strcpy(buf, "");
	CHECK_EQ(XmComm_String_orU32(buf, "|"), 0);
	strcpy(buf, "10");
	CHECK_EQ(XmComm_String_orU32(buf, NULL), 10);
	strcpy(buf, "0x100");
	CHECK_EQ(XmComm_String_orU32(buf, NULL), 0x100);
	strcpy(buf, "1,,2");
	CHECK_EQ(XmComm_String_orU32(buf, ",,"), 3);
}

static void test_group_and_num(void)
{
	int g = -1, n = -1;

	CHECK_EQ(XmComm_Gpio_getGroupAndNum("GPIO3_15", &g, &n), 0);
	CHECK_EQ(g, 3);
	CHECK_EQ(n, 15);
	CHECK_EQ(XmComm_Gpio_getGroupAndNum("gpio5_35", &g, &n), 0);
	CHECK_EQ(g, 5);
	CHECK_EQ(n, 35);
	CHECK_EQ(XmComm_Gpio_getGroupAndNum("GPIO0_7xyz", &g, &n), 0);
	CHECK_EQ(g, 0);
	CHECK_EQ(n, 7);
	CHECK_EQ(XmComm_Gpio_getGroupAndNum("GPI3_1", &g, &n), -1);
	CHECK_EQ(XmComm_Gpio_getGroupAndNum("GPIO3", &g, &n), -1);
	CHECK_EQ(XmComm_Gpio_getGroupAndNum("UART:1", &g, &n), -1);
	CHECK_EQ(XmComm_Gpio_getGroupAndNum(NULL, &g, &n), -1);
}

int main(void)
{
	test_is_matched();
	test_separate();
	test_or_u32();
	test_group_and_num();
	TEST_DONE();
}
