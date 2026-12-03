// SPDX-License-Identifier: GPL-2.0
/*
 * open_kdrv_jpg (NA51068): decoding in software.  The IJG library port
 * (NA51103's kdrv_jpgdec sources, compiled into this module) writes NV12
 * with a 64-aligned stride; the vendor's decode output has a 16-aligned
 * one (jpeg_trigger: ALIGN16 width and height, CbCr after the luma), so
 * the picture is decoded into a scratch buffer and copied over.
 */
#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/vmalloc.h>
#include <kdrv_videojpeg/kdrv_videodec_jpeg.h>
#include "jpg68_dec.h"

int jpeg_sw_decode(JpgSWDec *dec_param);

/* what the library's other glue (open_kdrv_jpgdec) would define */
int jpgdec_honor_uv_swap;	/* 0: CbCr, as the vendor's output */
int g_stuff_zeros;

int jpg68_sw_decode(const u8 *in, u32 size, u8 *out, u32 room, struct jpg68_dec_out *o)
{
	JpgSWDec sd;
	u32 tw, th, w, h, r;
	u8 *tmp;
	int ret = -EINVAL;

	memset(o, 0, sizeof(*o));
	memset(&sd, 0, sizeof(sd));
	/* the scratch buffer's size: the library wants 64-aligned rows */
	{
		const u8 *b = in;
		u32 pos = 2, sw = 0, sh = 0;

		while (pos + 9 < size && b[pos] == 0xff) {
			u32 m = b[pos + 1], len = ((u32)b[pos + 2] << 8) | b[pos + 3];

			if (m >= 0xc0 && m <= 0xcf && m != 0xc4 && m != 0xc8 && m != 0xcc) {
				sh = ((u32)b[pos + 5] << 8) | b[pos + 6];
				sw = ((u32)b[pos + 7] << 8) | b[pos + 8];
				break;
			}
			if (m == 0xd8 || len < 2)
				return -EINVAL;
			pos += 2 + len;
		}
		if (!sw || !sh || sw > 8192 || sh > 8192)
			return -EINVAL;
		tw = ALIGN(sw, 64);
		th = ALIGN(sh, 16);
	}
	tmp = vmalloc(tw * th * 3 / 2);
	if (!tmp)
		return -ENOMEM;
	sd.jpeg_hdr_addr = (unsigned char *)in;
	sd.bs_size = size;
	sd.yuv_addr_va = tmp;
	sd.raw_size = tw * th * 3 / 2;
	if (jpeg_sw_decode(&sd) || sd.error_type)
		goto out;
	w = ALIGN(sd.img_width, 16);
	h = ALIGN(sd.img_height, 16);
	if (!sd.img_width || !sd.img_height || sd.bg_width != tw || sd.bg_height != th ||
	    w * h * 3 / 2 > room) {
		ret = -ENOSPC;
		goto out;
	}
	for (r = 0; r < h; r++)
		memcpy(out + r * w, tmp + r * tw, w);
	for (r = 0; r < h / 2; r++)
		memcpy(out + w * h + r * w, tmp + tw * th + r * tw, w);
	o->width = sd.img_width;
	o->height = sd.img_height;
	o->stride = w;
	o->rows = h;
	o->header_len = jpg68_scan_offset(in, size);
	ret = 0;
out:
	vfree(tmp);
	return ret;
}
