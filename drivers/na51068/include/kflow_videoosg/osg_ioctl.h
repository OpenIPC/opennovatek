/* SPDX-License-Identifier: GPL-2.0 */
/*
 * /dev/kflow_osg structures on NA51068: NA51103's header (the same
 * windows, masks, tables and HW spec commands, ported from the NT9832x
 * SDK's GPL osg_ioctl.h), with NA51068's behaviour switches for the
 * shared flow code. The init command differs: osg_ioctl68.h.
 */
#ifndef _NA51068_KFLOW_VIDEOOSG_OSG_IOCTL_H_
#define _NA51068_KFLOW_VIDEOOSG_OSG_IOCTL_H_

/* IOCTL_OSG_GET_HW_SPEC_INFO: an unknown buffer type is an error */
#define OSG_SPEC_KNOWN_TYPES	1
/* SET_MULTI_WINDOW / _MASK store the windows unchecked (as the vendor) */
#define OSG_WIN_CHECK_CONTENT	0
#include "../../../na51103/include/kflow_videoosg/osg_ioctl.h"

#endif
