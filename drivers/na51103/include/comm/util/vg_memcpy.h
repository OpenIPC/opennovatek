/* SPDX-License-Identifier: GPL-2.0 */
/* open_log: DMA copy/fill helpers on top of open_nvt_dmasys (HDAL SDK names). */
#ifndef _COMM_UTIL_VG_MEMCPY_H_
#define _COMM_UTIL_VG_MEMCPY_H_

/* size a multiple of 4; 0, or -1 */
int vg_memcpy(int dst_ddr_id, unsigned int dst_pa,
	      int src_ddr_id, unsigned int src_pa, int size);
/* DDR 0 only (ddr_id <= 0) */
void vg_memset(int ddr_id, unsigned int addr_pa, unsigned int pattern, int size);
/* chip of a ddr id (nvtmem_get_ddrinfo), or -1 */
int vg_ddr_to_chip(int ddr_id);

#endif
