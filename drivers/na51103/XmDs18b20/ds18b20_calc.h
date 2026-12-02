/* SPDX-License-Identifier: GPL-2.0 */
/* DS18B20 scratchpad checks and temperature conversion, host-testable. */
#ifndef DS18B20_CALC_H
#define DS18B20_CALC_H

#ifndef HOST_TEST
#include <linux/types.h>
#endif

/* ROM and function commands */
#define DS18B20_SKIP_ROM	0xcc
#define DS18B20_CONVERT_T	0x44
#define DS18B20_READ_SCRATCH	0xbe

#define DS18B20_SCRATCH_LEN	9
#define DS18B20_CONFIG		4	/* configuration byte in the scratchpad */

u8 ds18b20_crc8(const u8 *buf, unsigned int len);
int ds18b20_scratch_ok(const u8 s[DS18B20_SCRATCH_LEN]);
int ds18b20_resolution(u8 config);
unsigned int ds18b20_conv_ms(u8 config);
s16 ds18b20_raw(const u8 s[DS18B20_SCRATCH_LEN]);
int ds18b20_millicelsius(const u8 s[DS18B20_SCRATCH_LEN]);
s16 ds18b20_celsius(const u8 s[DS18B20_SCRATCH_LEN]);

#endif
