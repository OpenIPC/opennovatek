/* SPDX-License-Identifier: GPL-2.0 */
/* uITRON timeout and event-flag wait-mode constants. */
#ifndef _VOS_KER_CONSTS_H_
#define _VOS_KER_CONSTS_H_

#define TMO_POL		((TMO)0)	/* poll */
#define TMO_FEVR	((TMO)-1)	/* wait forever */

/* vos_flag_wait() wfmode bits */
#define TWF_ANDW	0x00	/* all bits of the pattern */
#define TWF_ORW		0x02	/* any bit of the pattern */
#define TWF_CLR		0x01	/* clear the waited bits on success */

#endif /* _VOS_KER_CONSTS_H_ */
