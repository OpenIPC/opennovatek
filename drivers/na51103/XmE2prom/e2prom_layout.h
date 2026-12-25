/* SPDX-License-Identifier: GPL-2.0 */
/*
 * AT24C04/08/16 addressing arithmetic for open_XmE2prom, host-testable.
 *
 * These parts have one data-address byte; the byte address bits above 7
 * (A8..A10) travel in bits 3..1 of the bus address. A write may cover at
 * most one page and wraps inside it, so a longer write is split at page
 * boundaries.
 */
#ifndef E2PROM_LAYOUT_H
#define E2PROM_LAYOUT_H

#ifndef HOST_TEST
#include <linux/types.h>
#endif

#define E2_MAX_SIZE	2048	/* 24C16: 11 address bits */
#define E2_MAX_PAGE	256

/* 8-bit bus address for byte address addr on a device based at dev. */
static inline u8 e2_bus_addr(u16 dev, u32 addr)
{
	return (u8)((dev & 0xff) | (((addr & 0x7ff) >> 8) << 1));
}

/* The register byte sent for byte address addr. */
static inline u8 e2_word_addr(u32 addr)
{
	return addr & 0xff;
}

/* 0 if size/page describe a device this driver can address, else -EINVAL. */
int e2_geometry_check(u32 size, u32 page_size);

/* Bytes of the next page write at addr (len > 0): up to the page end. */
u32 e2_chunk_len(u32 addr, u32 len, u32 page_size);

/*
 * Length of a read of len bytes at addr cut at the end of a size-byte
 * device, or -EINVAL if addr is outside the device.
 */
int e2_read_len(u32 size, u32 addr, u32 len, u32 *out);

/* 0 if a write of len bytes at addr fits in the device, else -EINVAL. */
int e2_write_check(u32 size, u32 addr, u32 len);

#endif /* E2PROM_LAYOUT_H */
