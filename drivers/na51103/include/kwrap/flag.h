/* SPDX-License-Identifier: GPL-2.0 */
/*
 * VOS event flags: 32-bit patterns identified by a small integer ID,
 * shared with user space through /dev/nvt_vos.
 *
 * vos_flag_wait*() wait until (pattern & waiptn) == waiptn (TWF_ANDW) or
 * (pattern & waiptn) != 0 (TWF_ORW); with TWF_CLR the waiptn bits are
 * cleared on success. *p_flgptn receives pattern & waiptn as it was when
 * the wait was satisfied.
 */
#ifndef _VOS_KER_FLAG_H_
#define _VOS_KER_FLAG_H_

#include <kwrap/nvt_type.h>
#include <kwrap/error_no.h>
#include <kwrap/consts.h>

/* E_OK, E_PAR (p_flgid NULL), E_ID (table full) */
ER vos_flag_create(ID *p_flgid, T_CFLG *pk_cflg, char *name);
ER vos_flag_destroy(ID flgid);
ER vos_flag_set(ID flgid, FLGPTN setptn);
ER vos_flag_clr(ID flgid, FLGPTN clrptn);
/* uninterruptible, no timeout */
ER vos_flag_wait(PFLGPTN p_flgptn, ID flgid, FLGPTN waiptn, UINT wfmode);
/* uninterruptible; timeout_tick in jiffies (vos_util_msec_to_tick), -1 forever,
 * 0 polls; E_TMOUT on timeout */
ER vos_flag_wait_timeout(PFLGPTN p_flgptn, ID flgid, FLGPTN waiptn, UINT wfmode, int timeout_tick);
/* E_RLWAI if a signal arrives first */
ER vos_flag_wait_interruptible(PFLGPTN p_flgptn, ID flgid, FLGPTN waiptn, UINT wfmode);
/* returns pattern & chkptn, 0 for a bad id */
FLGPTN vos_flag_chk(ID flgid, FLGPTN chkptn);
char *vos_flag_get_name(ID flgid);
void vos_flag_dump(int (*dump)(const char *fmt, ...));
/* table size and flags in use (exported by the AArch64 vendor build) */
int vos_flag_max_cnt(void);
int vos_flag_used_cnt(void);

#define vos_flag_iset	vos_flag_set
#define vos_flag_iclr	vos_flag_clr

/* uITRON names */
#define rel_flg		vos_flag_destroy
#define cre_flg		vos_flag_create
#define del_flg		vos_flag_destroy
#define set_flg		vos_flag_set
#define iset_flg	vos_flag_iset
#define clr_flg		vos_flag_clr
#define iclr_flg	vos_flag_iclr
#define wai_flg		vos_flag_wait
#define kchk_flg	vos_flag_chk
#define vos_flg_dump	vos_flag_dump

#define OS_CONFIG_FLAG(id)	vos_flag_create(&id, NULL, #id)

#endif /* _VOS_KER_FLAG_H_ */
