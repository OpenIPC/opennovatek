/* SPDX-License-Identifier: GPL-2.0 */
/*
 * User-space interface of /dev/XmDs18b20 (open_XmDs18b20.ko), the same as
 * the vendor XmDs18b20.ko's.
 */
#ifndef XM_DS18B20_H
#define XM_DS18B20_H

#define XM_DS18B20_DEVICE	"/dev/XmDs18b20"

/*
 * Read the temperature. The argument points to a 16-bit signed integer that
 * receives whole degrees Celsius, rounded toward zero. The command number
 * is a plain 1, not an _IOR() code.
 */
#define XM_DS18B20_GET_TEMP	1

#endif
