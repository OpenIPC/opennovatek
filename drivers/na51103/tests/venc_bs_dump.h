/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Test only: a coded picture to the kernel log, for venc_psnr.py to
 * decode on the host and compare with the picture coded.  A picture is
 *
 *   <who>: bs <stream> pic <n> <H.264|H.265> <source> <w>x<h> len <bytes>
 *   <who>: bs <stream> <n> @<offset> <up to 64 bytes in hex>
 *   ...
 *
 * where <stream> names the pictures one encoder channel coded, in coding
 * order, and <source> the picture they were all coded from (venc_psnr.py
 * knows each by name).
 */
#ifndef VENC_BS_DUMP_H
#define VENC_BS_DUMP_H

#include <linux/kernel.h>
#include <linux/printk.h>

static void __maybe_unused venc_bs_dump(const char *who, const char *stream, int h265,
					const char *src, u32 w, u32 h, int pic,
					const u8 *p, u32 len)
{
	u32 off;

	pr_info("%s: bs %s pic %d %s %s %ux%u len %u\n", who, stream, pic,
		h265 ? "H.265" : "H.264", src, w, h, len);
	for (off = 0; off < len; off += 64)
		pr_info("%s: bs %s %d @%05x %*phN\n", who, stream, pic, off,
			(int)min_t(u32, 64, len - off), p + off);
}

#endif
