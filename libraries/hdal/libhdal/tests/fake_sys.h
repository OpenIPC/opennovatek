/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef HDAL_FAKE_SYS_H
#define HDAL_FAKE_SYS_H

#include <stdio.h>
#include <stdlib.h>

#include "kapi.h"

struct fake_kernel {
	unsigned int version;		/* 0: the right one */
	int mp_done;			/* the frame buffers exist */
	unsigned char *graph;		/* the last VPD_SET_GRAPH description */
	int graph_len, nr_set_graph, nr_apply, apply_mask, nr_ioctls;
	vpd_multi_din_t din[64];
	int din_nr;
	vpd_mem_init_t mem;
	int mem_init;
	char last_pool[32];
};

extern struct fake_kernel fk;

static int test_failures __attribute__((unused));
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); test_failures++; } } while (0)
#define CHECK_EQ(a, b) do { long long _a = (long long)(a), _b = (long long)(b); \
	if (_a != _b) { printf("FAIL %s:%d: %s = %lld (%#llx), want %lld (%#llx)\n", __FILE__, __LINE__, #a, _a, _a, _b, _b); test_failures++; } } while (0)

#endif
