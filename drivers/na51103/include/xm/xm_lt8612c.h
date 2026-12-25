/* SPDX-License-Identifier: GPL-2.0 */
/*
 * User-space interface of /dev/xmlt8612c (open_XmLT8612C.ko), the same as
 * the vendor XmLT8612C.ko's: one command, a plain number (no _IOC
 * encoding) and no argument, issued once by Sofia ("init /dev/xmlt8612c
 * ioctl 0x1").
 *
 * XM_LT8612C_INIT checks the HDMI input of the LT8619C receiver, programs
 * its BT.1120 output for the detected timing, then releases the NVP6201
 * encoder from reset and initialises it. It returns 0 also when no HDMI
 * source is connected (the output is then left unconfigured).
 */
#ifndef XM_LT8612C_H
#define XM_LT8612C_H

#define XM_LT8612C_DEVICE	"/dev/xmlt8612c"

#define XM_LT8612C_INIT		1

#endif
