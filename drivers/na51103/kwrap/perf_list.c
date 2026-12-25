// SPDX-License-Identifier: GPL-2.0
/*
 * Bookkeeping for vos_perf_list_*(): a fixed array of marks and the two
 * dump layouts. No locking and no clock here; vos_perf.c adds both. Also
 * built on the host by tests/kwrap_test.c.
 */
#ifndef HOST_TEST
#include <linux/kernel.h>
#include <linux/string.h>
#endif
#include "perf_list.h"

void perf_list_clear(struct perf_list *pl)
{
	pl->count = 0;
	pl->lost = 0;
}

void perf_list_add(struct perf_list *pl, const char *name, u32 line, u32 cus, u32 tick)
{
	struct perf_rec *r;
	size_t i;

	if (pl->count >= PERF_LIST_MAX) {
		pl->lost++;
		return;
	}
	r = &pl->rec[pl->count++];
	for (i = 0; name && name[i] && i < sizeof(r->name) - 1; i++)
		r->name[i] = name[i];
	r->name[i] = '\0';
	r->line = line;
	r->cus = cus;
	r->tick = tick;
}

/* index of the first record named like rec[idx] */
static unsigned int first_with_name(const struct perf_list *pl, unsigned int idx)
{
	unsigned int i;

	for (i = 0; i < idx; i++)
		if (!strcmp(pl->rec[i].name, pl->rec[idx].name))
			return i;
	return idx;
}

void perf_list_print(const struct perf_list *pl, perf_out_fn out, void *ctx)
{
	unsigned int col[PERF_LIST_MAX];	/* record index of each column's first mark */
	unsigned int ncol = 0, i, c;
	char line[PERF_LIST_MAX * 11 + 16];
	int n;

	out(ctx, "===== vos_perf_list_dump_by_idx =====\n");
	for (i = 0; i < pl->count; i++) {
		const struct perf_rec *r = &pl->rec[i];
		u32 diff = i ? r->tick - pl->rec[i - 1].tick : 0;

		out(ctx, "[%02u] %s() ln %u ts %u df %u cus %u\n",
		    i, r->name, r->line, r->tick, diff, r->cus);
		if (first_with_name(pl, i) == i)
			col[ncol++] = i;
	}

	out(ctx, "===== vos_perf_list_dump_by_name =====\n");
	n = snprintf(line, sizeof(line), "Name");
	for (c = 0; c < ncol; c++)
		n += snprintf(line + n, sizeof(line) - n, " %10.10s", pl->rec[col[c]].name);
	out(ctx, "%s\n", line);

	for (i = 0; i < pl->count; i++) {
		unsigned int owner = first_with_name(pl, i);

		n = snprintf(line, sizeof(line), "[%02u]", i);
		for (c = 0; c < ncol; c++) {
			if (col[c] == owner)
				n += snprintf(line + n, sizeof(line) - n, " %10u", pl->rec[i].tick);
			else
				n += snprintf(line + n, sizeof(line) - n, " %10s", "-");
		}
		out(ctx, "%s\n", line);
	}

	out(ctx, "-----------------------------------------------\n");
	n = snprintf(line, sizeof(line), "Diff");
	for (c = 0; c < ncol; c++) {
		u32 first = pl->rec[col[c]].tick, last = first;

		for (i = col[c]; i < pl->count; i++)
			if (first_with_name(pl, i) == col[c])
				last = pl->rec[i].tick;
		n += snprintf(line + n, sizeof(line) - n, " %10u", last - first);
	}
	out(ctx, "%s\n", line);
	if (pl->lost)
		out(ctx, "%u mark(s) dropped, list holds %u\n", pl->lost, PERF_LIST_MAX);
}
