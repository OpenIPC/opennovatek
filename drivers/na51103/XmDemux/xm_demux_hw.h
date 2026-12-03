/* SPDX-License-Identifier: GPL-2.0 */
#ifndef XM_DEMUX_HW_H
#define XM_DEMUX_HW_H

#include "xm_demux_core.h"

extern const struct xm_demux_hw xm_demux_hw_na51103;

int xm_demux_hw_init(void);
void xm_demux_hw_exit(void);

#endif /* XM_DEMUX_HW_H */
