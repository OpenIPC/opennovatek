/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_gm2d: the parts without kernel dependencies (also built by
 * tests/gm2d_test.c): the hardware information the ioctls and exports
 * return, the mmap() checks, START_BLOCK's buffer switch, the /proc
 * parsers. Behaviour from the vendor's gm2d.ko 1.03.22 (docs/gm2d.md).
 */
#ifndef _GM2D_LOGIC_H
#define _GM2D_LOGIC_H

#include <kdrv_gfx2d/gm2d68.h>

#ifndef EINVAL
#define EINVAL 22
#endif

/* kdrv_gfx2d_get_hw_info(): the GM2D's part (kdrv_gfx2d_lmt.h) */
static inline void gm2d68_gm2d_hw_info(struct gm2d_hw_info *h)
{
	h->image_width_align = 2;
	h->image_line_offset = 4;
	h->image_addr_align = 4;
	h->image_rotate_90 = 1;
	h->image_rotate_180 = 1;
	h->image_rotate_270 = 1;
	h->image_rotate_flip_x = 1;
	h->image_rotate_flip_y = 1;
	h->image_src_argb1555_support = 1;
	h->image_src_argb8888_support = 1;
	h->image_src_yuv422_support = 1;
	h->image_dst_argb1555_support = 1;
	h->image_dst_argb8888_support = 1;
}

/* kdrv_ssca_get_hw_info(): the SSCA's part */
static inline void gm2d68_ssca_hw_info(struct gm2d_hw_info *h)
{
	h->ssca_input_min_width = 4;
	h->ssca_input_min_height = 4;
	h->ssca_input_max_width = 4096;
	h->ssca_input_max_height = 4096;
	h->ssca_output_min_width = 4;
	h->ssca_output_min_height = 4;
	h->ssca_output_max_width = 4096;
	h->ssca_output_max_height = 4096;
	h->ssca_image_width_yuv422_align = 2;
	h->ssca_image_width_yuv420_align = 2;
	h->ssca_image_height_yuv420_align = 2;
	h->ssca_image_line_offset_yuv422 = 2;
	h->ssca_image_line_offset_yuv420 = 1;
	h->ssca_image_line_offset_y8 = 1;
	h->ssca_image_line_offset_argb8888 = 4;
	h->ssca_image_line_offset_argb1555 = 2;
	h->ssca_image_addr_align = 1;
	h->ssca_image_src_yuv422_support = 1;
	h->ssca_image_src_yuv420_support = 1;
	h->ssca_image_src_y8_support = 1;
	h->ssca_image_src_argb8888_support = 1;
	h->ssca_image_src_argb1555_support = 1;
	h->ssca_image_dst_yuv422_support = 1;
	h->ssca_image_dst_yuv420_support = 1;
	h->ssca_image_dst_y8_support = 1;
	h->ssca_image_dst_argb8888_support = 1;
	h->ssca_image_dst_argb1555_support = 1;
}

/*
 * mmap(): the offset selects the chip (offset / GM2D_MAP_SIZE), only chip
 * 0 is present (the vendor's "EP" chips are PCIe companions); the length
 * must be GM2D_MAP_SIZE. 0 or -EINVAL.
 */
static inline int gm2d68_mmap_check(unsigned long pgoff, unsigned long len,
				    unsigned int nchips)
{
	unsigned long chip = (pgoff << 12) / GM2D_MAP_SIZE;

	if (chip >= GM2D_MAX_CHIP || chip >= nchips)
		return -EINVAL;
	if (len != GM2D_MAP_SIZE)
		return -EINVAL;
	return 0;
}

/*
 * START_BLOCK: take the buffer the user has prepared (sw_buffer, sw_ready
 * words), switch the user to the other one and return the list to run:
 * *addr (phys of the shared area + the buffer's offset), *words.
 * 0, -EINVAL for an empty buffer (nothing changes), -1 for an odd count
 * (the buffers are switched, as the vendor does).
 */
static inline int gm2d68_start_prepare(struct gm2d_shared *sh, unsigned int phys,
				       unsigned int *addr, unsigned int *words)
{
	unsigned int n = sh->sw_ready, b = sh->sw_buffer & 1;

	if (!n)
		return -EINVAL;
	if (n > GM2D_CWORDS)
		return -EINVAL;
	sh->sw_ready = 0;
	sh->sw_buffer = 1 - b;
	if (n & 1)
		return -1;
	sh->hw_running = 1;
	sh->num_starts++;
	*addr = phys + b * GM2D_CWORDS * 4;
	*words = n;
	return 0;
}

/* the interrupt: the list has ended */
static inline void gm2d68_list_done(struct gm2d_shared *sh)
{
	sh->hw_running = 0;
	sh->num_interrupts++;
}

/* GM2D_CHECK_IDLE: 0 when the status shows nothing busy, else -1 */
static inline int gm2d68_idle(unsigned int status)
{
	return (status & GM2D_STS_BUSY_ALL) ? -1 : 0;
}

/* lock ioctls' argument: 0 (cmd lock), 1 (fire lock), -1 unknown */
static inline int gm2d68_lock_index(unsigned long arg)
{
	if (arg == GM2D_LOCK_LL_CMD)
		return 0;
	if (arg == GM2D_LOCK_FIRE_CMD)
		return 1;
	return -1;
}

/* a decimal number at the start of a /proc write; -1 if there is none */
static inline long gm2d68_parse_uint(const char *s, unsigned long len)
{
	unsigned long i = 0, v = 0;

	while (i < len && (s[i] == ' ' || s[i] == '\t'))
		i++;
	if (i >= len || s[i] < '0' || s[i] > '9')
		return -1;
	for (; i < len && s[i] >= '0' && s[i] <= '9'; i++) {
		v = v * 10 + (unsigned long)(s[i] - '0');
		if (v > 0x7FFFFFFF)
			v = 0x7FFFFFFF;
	}
	return (long)v;
}

/* /proc/gm2d/dm_buf_flag: the debug level, at most 7 */
static inline unsigned int gm2d68_debug_level(long v)
{
	return v > 7 ? 7 : (unsigned int)v;
}

/* /proc/ssca/gating_en: 0 or 1 (anything above is 1) */
static inline unsigned int gm2d68_gating(long v)
{
	return v > 1 ? 1 : (unsigned int)v;
}

#endif
