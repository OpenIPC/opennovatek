/* SPDX-License-Identifier: GPL-2.0 */
/*
 * OSG engine driver interface on NA51068: NA51103's header
 * (../../../na51103/include/kdrv_videoosg/osg_drv_ctl.h) with the NA51068
 * SDK's layout, i.e. that of the GPL k_driver/include/kdrv_videoosg/
 * osg_drv_ctl.h of the NT9832x SDK v1.02.024 (Novatek): no DDR ids, so
 * struct osg_drv_job_cfg is 136 bytes (union at 0x10, sts at 0x7c, list
 * at 0x80) and the vendor's kflow_osg.ko / kdrv_osg.ko can be mixed with
 * the open ones. Addresses are 32 bits: the engine has no 0x340 / 0x344
 * (the vendor's kdrv_osg never writes them), hence OSG_HAS_ADDR_H 0;
 * the vendor ends every list with [3:0] = 0 (OSG_LL_END_TAG).
 */
#ifndef _NA51068_KDRV_VIDEOOSG_OSG_DRV_CTL_H_
#define _NA51068_KDRV_VIDEOOSG_OSG_DRV_CTL_H_

#define OSG_DRV_NO_DDR_ID	1
#define OSG_HAS_ADDR_H		0
#define OSG_LL_END_TAG(n)	0	/* the vendor's end command: always 0 */
#define OSG_DISABLE_AT_REMOVE	1	/* GLB EN cleared at unload, as the vendor */
/* a graphic on an MB target: always the rotation pass, rot_addr required */
#define OSG_MB_GRAPH_NEEDS_WORK	1
#include "../../../na51103/include/kdrv_videoosg/osg_drv_ctl.h"

#endif
