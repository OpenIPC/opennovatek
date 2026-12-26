/* SPDX-License-Identifier: GPL-2.0 */
/*
 * The warp unit's 65x65 table lives in the driver's own parameter block, which
 * the CPU fills for every frame and the DCE then reads by DMA. kdrv_dce flushes
 * its command list and not the table, so now and then the hardware reads a
 * cache line of whatever that memory held before: a strip about 30 lines tall
 * bent aside for one frame. The SDK's fast-boot copy of the same step
 * (iq_builtin.c) does flush it.
 *
 * Called in place of vos_cpu_get_phy_addr() where the table's address is taken.
 */
#include <linux/types.h>
#include <linux/linkage.h>

#define DCE_2DLUT_BYTES (65 * 65 * 4)
#define VOS_DMA_TO_DEVICE_NON_ALIGN 5 /* clean, any alignment */

void vos_cpu_dcache_sync(unsigned long vaddr, u32 len, int dir);
unsigned long vos_cpu_get_phy_addr(unsigned long vaddr);
unsigned long dce_2dlut_phy_addr(unsigned long vaddr);

unsigned long dce_2dlut_phy_addr(unsigned long vaddr)
{
	vos_cpu_dcache_sync(vaddr, DCE_2DLUT_BYTES, VOS_DMA_TO_DEVICE_NON_ALIGN);
	return vos_cpu_get_phy_addr(vaddr);
}
