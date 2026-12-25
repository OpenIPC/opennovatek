// SPDX-License-Identifier: GPL-2.0
/*
 * DS18B20 scratchpad: Dallas/Maxim CRC-8 check and temperature conversion.
 *
 * The temperature is a 16-bit two's complement count of 1/16 degC in
 * scratchpad bytes 0 (LSB) and 1 (MSB). At 9, 10 or 11 bits of resolution
 * (configuration byte bits 6:5) the lowest 3, 2 or 1 bits are undefined.
 */
#include "ds18b20_calc.h"

/* CRC-8, polynomial x^8 + x^5 + x^4 + 1, LSB first, initial value 0. */
u8 ds18b20_crc8(const u8 *buf, unsigned int len)
{
	u8 crc = 0;
	unsigned int i, bit;

	for (i = 0; i < len; i++) {
		crc ^= buf[i];
		for (bit = 0; bit < 8; bit++)
			crc = (crc & 1) ? (u8)((crc >> 1) ^ 0x8c) : (u8)(crc >> 1);
	}
	return crc;
}

/*
 * A scratchpad is usable if its CRC matches and it is not all zeros (a bus
 * held low reads as zeros, which has a matching CRC).
 */
int ds18b20_scratch_ok(const u8 s[DS18B20_SCRATCH_LEN])
{
	unsigned int i;
	u8 any = 0;

	for (i = 0; i < DS18B20_SCRATCH_LEN; i++)
		any |= s[i];
	if (!any)
		return 0;
	return ds18b20_crc8(s, DS18B20_SCRATCH_LEN - 1) == s[DS18B20_SCRATCH_LEN - 1];
}

/* Resolution in bits, 9..12. */
int ds18b20_resolution(u8 config)
{
	return 9 + ((config >> 5) & 3);
}

/* Maximum conversion time: 93.75 ms at 9 bits, doubling per extra bit. */
unsigned int ds18b20_conv_ms(u8 config)
{
	return 750u >> (12 - ds18b20_resolution(config));
}

s16 ds18b20_raw(const u8 s[DS18B20_SCRATCH_LEN])
{
	u16 v = (u16)(s[0] | (s[1] << 8));

	/* drop the bits that are undefined at the configured resolution */
	v &= (u16)~((1u << (12 - ds18b20_resolution(s[DS18B20_CONFIG]))) - 1);
	return (s16)v;
}

int ds18b20_millicelsius(const u8 s[DS18B20_SCRATCH_LEN])
{
	return ds18b20_raw(s) * 625 / 10;
}

/* Whole degrees, rounded toward zero (what the vendor ioctl returns). */
s16 ds18b20_celsius(const u8 s[DS18B20_SCRATCH_LEN])
{
	return (s16)(ds18b20_raw(s) / 16);
}
