/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * The test programs' part of a board's module_init: the HDAL memory of
 * each DDR (device tree "hdal-memory"), from the nvtmem driver, to place
 * the pools in. NVTMEM_GET_DTS_HDAL_BASE answers {ddr_id[8], base[8],
 * size[8]} (pointer / long sized) on NA51103, {base[8], size[8]} (32-bit)
 * on NA51068 (hd_chip.h; a program built against the NA51068 SDK's
 * headers defines HDAL_TOOL_NA51068).
 */
#ifndef HDAL_TOOL_BASE_H
#define HDAL_TOOL_BASE_H

#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>

#if defined(HDAL_TOOL_NA51068) || (defined(HD_CHIP) && HD_CHIP == HD_CHIP_NA51068)
#define HDAL_TOOL_CHIP_NA51068	1
#endif

struct nvtmem_hdal_base {
	uintptr_t ddr_id[8];
	uintptr_t base[8];
	unsigned long size[8];
};

#ifdef HDAL_TOOL_CHIP_NA51068
struct nvtmem_hdal_base68 {
	uint32_t base[8];
	uint32_t size[8];
};
#define NVTMEM_GET_DTS_HDAL_BASE	_IOR('M', 8, struct nvtmem_hdal_base68)
#else
#define NVTMEM_GET_DTS_HDAL_BASE	_IOR('M', 8, struct nvtmem_hdal_base)
#endif

/* NVTMEM_GET_DTS_HDAL_BASE on fd, the answer in NA51103's layout */
static inline int hdal_base_ioctl(int fd, struct nvtmem_hdal_base *hb)
{
#ifdef HDAL_TOOL_CHIP_NA51068
	struct nvtmem_hdal_base68 b;
	unsigned int i;

	memset(&b, 0, sizeof(b));
	if (ioctl(fd, NVTMEM_GET_DTS_HDAL_BASE, &b) < 0)
		return -1;
	memset(hb, 0, sizeof(*hb));
	for (i = 0; i < 8; i++) {
		hb->ddr_id[i] = i;
		hb->base[i] = b.base[i];
		hb->size[i] = b.size[i];
	}
	return 0;
#else
	return ioctl(fd, NVTMEM_GET_DTS_HDAL_BASE, hb);
#endif
}

#endif
