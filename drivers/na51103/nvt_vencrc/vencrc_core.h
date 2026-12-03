/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_nvt_vencrc: the rate control itself, hardware- and kernel-
 * independent (it also builds on the host for tests/nvt_vencrc_test.c).
 */
#ifndef _VENCRC_CORE_H_
#define _VENCRC_CORE_H_

#include <nvt_vencrc/h26xenc_rc.h>

#define VENCRC_VER_MAJOR	1
#define VENCRC_VER_MINOR	0
#define VENCRC_VER_PATCH	0

#define RC_QP_MIN		0
#define RC_QP_MAX		51

/* tunables, /proc/vencrc/cmd; shared by every channel */
struct vencrc_tune {
	int qp_step_p;		/* largest QP change between pictures of one level */
	int qp_step_i;
	int i_ratio;		/* I picture size against P (x16) at ip_weight 0 */
	int kp_ratio;		/* key P picture size against P (x16) at kp_weight 0 */
	int min_target;		/* smallest target, in 1/16 of the average picture budget */
	int dbg_chn;		/* channel whose pictures are logged, -1 none */
};

extern struct vencrc_tune vencrc_tune;

struct vencrc_tune_desc {
	const char *name;
	int *val;
	int min, max;
	const char *comment;
};

extern const struct vencrc_tune_desc vencrc_tune_desc[];

int vencrc_init(H26XEncRC *rc, const H26XEncRCParam *p);
int vencrc_prepare(H26XEncRC *rc, H26XEncRCPreparePic *pic);
int vencrc_update(H26XEncRC *rc, H26XEncRCUpdatePic *upic);
int vencrc_get_log(H26XEncRC *rc, uintptr_t *log_addr);
void vencrc_info(const H26XEncRC *rc, H26XEncRCInitInfo *info);
const char *vencrc_mode_name(unsigned int mode);

/* exposed for the tests */
unsigned int vencrc_qstep(int qp);			/* Q8 */
int vencrc_qp_for_bits(long long complexity, long long bits);
int vencrc_set_tune(const char *name, int val);

#endif
