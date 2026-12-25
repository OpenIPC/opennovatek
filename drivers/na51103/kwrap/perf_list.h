/* SPDX-License-Identifier: GPL-2.0 */
#ifndef KWRAP_PERF_LIST_H
#define KWRAP_PERF_LIST_H

#ifndef HOST_TEST
#include <linux/types.h>
#endif

#define PERF_LIST_MAX	32

struct perf_rec {
	char name[32];
	u32 line;
	u32 cus;
	u32 tick;
};

struct perf_list {
	struct perf_rec rec[PERF_LIST_MAX];
	u32 count;
	u32 lost;	/* marks that did not fit */
};

#ifndef __printf
#define __printf(a, b)	__attribute__((format(printf, a, b)))
#endif
typedef __printf(2, 3) void (*perf_out_fn)(void *ctx, const char *fmt, ...);

void perf_list_clear(struct perf_list *pl);
void perf_list_add(struct perf_list *pl, const char *name, u32 line, u32 cus, u32 tick);
void perf_list_print(const struct perf_list *pl, perf_out_fn out, void *ctx);

#endif
