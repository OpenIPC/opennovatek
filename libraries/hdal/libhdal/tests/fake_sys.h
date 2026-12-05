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
	/* user triggers and pulled buffers: the last argument of each, raw */
	unsigned char trig_dec[440], trig_vpe[352], trig_lcd[192], vg_get[248], vg_rel[248];
	unsigned char update[1024];
	int nr_trig_dec, nr_trig_vpe, nr_trig_lcd, nr_update, nr_recv, nr_status, nr_vg_get, nr_vg_rel;
	int next_fd;
	unsigned char recv_dec[88], recv_vpe[32];	/* what the RECVs answer (queue/wait kept) */
	unsigned char vg_reply[248];
	unsigned int status_left, status_done;
	int mem_state;			/* VPD_GET_MEM_INIT_STATE */
	/* the encoder */
	unsigned char trig_enc[744], recv_enc[152], pull[456], pull_in[456], release[232], poll_objs[56 * 4];
	unsigned char *dout;		/* GET_COPY_MULTI_DOUT: entries as the test wants them answered */
	int nr_trig_enc, nr_pull, nr_release, nr_poll, nr_getcp, nr_keyframe, poll_ready;
	unsigned int ref_bufs[8][5];	/* H26X_ENC_IOC_SET_BUFFER_INFO */
	int nr_ref;
	unsigned char keyframe[20];
};

extern struct fake_kernel fk;

static int test_failures __attribute__((unused));
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); test_failures++; } } while (0)
#define CHECK_EQ(a, b) do { long long _a = (long long)(a), _b = (long long)(b); \
	if (_a != _b) { printf("FAIL %s:%d: %s = %lld (%#llx), want %lld (%#llx)\n", __FILE__, __LINE__, #a, _a, _a, _b, _b); test_failures++; } } while (0)

#endif
