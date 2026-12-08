/* SPDX-License-Identifier: GPL-2.0 */
/* open_kflow_audio (NA51068): the em entities (au68_vg.c) */
#ifndef _AU68_VG_H_
#define _AU68_VG_H_

struct au68_vg_stats {
	unsigned int grab, render, done, failed;
	unsigned int dropped;	/* of them failed: record jobs of a replaced graph version, unfilled */
};

int au68_vg_init(void);
void au68_vg_exit(void);
void au68_vg_stats(struct au68_vg_stats *s);

#endif
