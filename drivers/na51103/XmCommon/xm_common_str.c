// SPDX-License-Identifier: GPL-2.0
/*
 * open_XmCommon: string helpers. Hardware-independent; also built on the
 * host by tests/xm_common_test.c (which includes this file after host.h).
 */
#ifdef HOST_TEST
#include <strings.h>
#define simple_strtoul strtoul
#define EXPORT_SYMBOL_GPL(sym)
#else
#include <linux/export.h>
#include <linux/kernel.h>
#include <linux/string.h>
#endif

#include <xm/xm_common.h>

/* "0x"/"0X" prefix: hexadecimal, otherwise decimal */
static u32 xm_str_to_u32(const char *s)
{
	if (s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
		return simple_strtoul(s, NULL, 16);
	return simple_strtoul(s, NULL, 10);
}

int XmComm_String_separate2U32(const char *str, const char *sep,
			       u32 *first, u32 *second)
{
	const char *at;

	if (!str || !sep)
		return -1;
	at = strstr(str, sep);
	if (!at)
		return -1;
	*first = simple_strtoul(str, NULL, 10);
	*second = simple_strtoul(at + strlen(sep), NULL, 10);
	return 0;
}
EXPORT_SYMBOL_GPL(XmComm_String_separate2U32);

int XmComm_String_separate2Str(char *str, const char *sep,
			       char **first, char **second)
{
	char *at;

	if (!str || !sep)
		return -1;
	at = strstr(str, sep);
	if (!at)
		return -1;
	*at = '\0';
	*first = str;
	*second = at + strlen(sep);
	return 0;
}
EXPORT_SYMBOL_GPL(XmComm_String_separate2Str);

int XmComm_Gpio_getGroupAndNum(const char *name, int *group, int *num)
{
	u32 g, n;

	if (!name || strncasecmp(name, "GPIO", 4))
		return -1;
	if (XmComm_String_separate2U32(name + 4, "_", &g, &n))
		return -1;
	*group = g;
	*num = n;
	return 0;
}
EXPORT_SYMBOL_GPL(XmComm_Gpio_getGroupAndNum);

int XmComm_String_isMatched(const char *str, const char *pattern)
{
	const char *star = NULL;	/* pattern position after the last '*' */
	const char *retry = NULL;	/* str position that '*' absorbs up to */

	if (!str || !pattern)
		return 0;

	while (*str) {
		if (*pattern == '*') {
			star = ++pattern;
			retry = str;
		} else if (*pattern == '?' || *pattern == *str) {
			pattern++;
			str++;
		} else if (star) {
			/* let the last '*' swallow one more character */
			pattern = star;
			str = ++retry;
		} else {
			return 0;
		}
	}
	while (*pattern == '*')
		pattern++;
	return *pattern == '\0';
}
EXPORT_SYMBOL_GPL(XmComm_String_isMatched);

u32 XmComm_String_orU32(char *str, const char *sep)
{
	size_t seplen;
	u32 value = 0;

	if (!str)
		return 0;
	if (!sep || !*sep)
		return xm_str_to_u32(str);

	seplen = strlen(sep);
	while (*str) {
		char *at = strstr(str, sep);

		if (!at)
			return value | xm_str_to_u32(str);
		*at = '\0';
		value |= xm_str_to_u32(str);
		str = at + seplen;
	}
	return value;
}
EXPORT_SYMBOL_GPL(XmComm_String_orU32);
