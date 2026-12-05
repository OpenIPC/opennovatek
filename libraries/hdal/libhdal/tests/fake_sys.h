/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef HDAL_FAKE_SYS_H
#define HDAL_FAKE_SYS_H

#include <stdio.h>
#include <stdlib.h>

#include "kapi.h"

struct fake_kernel {
	/*
	 * The vpd build the fake kernel is (AArch32: VPD_ABI_V2132 or _V2133; 0:
	 * from FAKE_VPD_BUILD=v2.132|v2.133, default v2.132). It takes only that
	 * build's structures and says its build as the vendor module does
	 * (/sys/module/vpd/version), unless a test sets the sysfs answers itself.
	 */
	int build;
	int xm;				/* v2.132: Xiongmai's vpd (FAKE_VPD_BUILD=v2.132-xm): its 752-byte encoder trigger */
	int sysfs_set;			/* the two below as the test set them (NULL: no such file) */
	const char *sys_vpd_version;	/* /sys/module/vpd/version */
	const char *sys_open_build;	/* /sys/module/open_vpd/parameters/vendor_build */
	unsigned char raw[6144];	/* the last trigger / VG / pull / release argument as it came */
	unsigned long raw_cmd;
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
	usr_trigger_decode_t trig_dec;
	usr_trigger_vpe_t trig_vpe;
	usr_trigger_lcd_t trig_lcd;
	vpd_vg_buffer_t vg_get, vg_rel;
	unsigned char update[1024];
	int nr_trig_dec, nr_trig_vpe, nr_trig_lcd, nr_update, nr_recv, nr_status, nr_vg_get, nr_vg_rel;
	int next_fd;
	usr_recv_dec_t recv_dec;	/* what the RECVs answer (queue/wait kept) */
	usr_recv_vpe_t recv_vpe;
	vpd_vg_buffer_t vg_reply;
	unsigned int status_left, status_done;
	int mem_state;			/* VPD_GET_MEM_INIT_STATE */
	/* the encoder */
	usr_trigger_enc_t trig_enc;
	usr_recv_enc_t recv_enc;
	vpd_pull_t pull, pull_in;
	vpd_dout_t release;
	vpd_poll_obj_t poll_objs[4];
	vpd_multi_dout_t *dout;		/* GET_COPY_MULTI_DOUT: entries as the test wants them answered */
	int nr_trig_enc, nr_pull, nr_release, nr_poll, nr_getcp, nr_keyframe, poll_ready;
	h26x_ref_buffer_t ref_bufs[8];	/* H26X_ENC_IOC_SET_BUFFER_INFO */
	int nr_ref;
	vpd_channel_fd_t keyframe;
	/* capture: channels 0..caps-1 in the platform information; the last /dev/vcap0 arguments */
	int caps;
	vcap_ioc_host_t vcap_host;
	vcap_ioc_vi_t vcap_vi;
	vcap_ioc_norm_t vcap_norm;	/* what GET_NORM answers and SET_NORM stores */
	vcap_ioc_param_t vcap_param;
	int nr_vcap, nr_env;
	usr_trigger_cap_t trig_cap;
	usr_recv_cap_t recv_cap;	/* what RECV_DATA_CAPTURE answers */
	int nr_trig_cap;
};

extern struct fake_kernel fk;
int fake_build(void);

static int test_failures __attribute__((unused));
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); test_failures++; } } while (0)
#define CHECK_EQ(a, b) do { long long _a = (long long)(a), _b = (long long)(b); \
	if (_a != _b) { printf("FAIL %s:%d: %s = %lld (%#llx), want %lld (%#llx)\n", __FILE__, __LINE__, #a, _a, _a, _b, _b); test_failures++; } } while (0)

#endif
