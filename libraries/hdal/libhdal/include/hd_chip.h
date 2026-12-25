/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * Open HDAL: which chip family the public headers describe.
 *
 * The HDAL API is the same on NA51103 (NT98331, NT98332, NT98631, NT98632)
 * and NA51068 (NT98321, NT98323), but a few counts differ between the two
 * vendors' headers, and with them the layouts they size and the ids they
 * place:
 *
 *                            NA51103   NA51068
 *   HD_VIDEOOUT_MAX_IN           128        32   HD_VIDEOOUT_SYSCAPS
 *   HD_VIDEOENC_MAX_IN / _OUT    128        64   HD_VIDEOENC_SYSCAPS
 *   HD_VIDEOCAP_VI_MAX            32        16   HD_VIDEOCAP_HOST
 *   HD_STAMP_EX ports             32        64   HD_MASK_*, HD_MASK_EX_* ids
 *   HD_MASK ports                 16         8   HD_MASK_EX_* ids
 *   HD_VIDEOENC_OUT / _OUT2   H.26x, then JPEG  a union of the two
 *
 * HD_CHIP selects them: HD_CHIP_NA51103 unless the application defines it
 * otherwise. The library is built for one chip (CHIPARCH) and passes its
 * HD_CHIP; `make install` writes that chip below, so applications built
 * against installed headers get the values of the library they link.
 */
#ifndef _HD_CHIP_H_
#define _HD_CHIP_H_

#define HD_CHIP_NA51103	51103
#define HD_CHIP_NA51068	51068

#ifndef HD_CHIP
#define HD_CHIP HD_CHIP_NA51103
#endif

#if HD_CHIP != HD_CHIP_NA51103 && HD_CHIP != HD_CHIP_NA51068
#error "HD_CHIP: HD_CHIP_NA51103 or HD_CHIP_NA51068"
#endif

#endif
