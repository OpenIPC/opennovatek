// SPDX-License-Identifier: GPL-2.0
/*
 * Bit writer, ported from the Novatek NS02501 HDAL SDK (GPL):
 * nvt_vdocdc/h26x/src/h26x_bitstream.c and h26x/src/h26x_common.c.
 */
#include "venc_bs.h"

void venc_bs_init(struct venc_bs *bs, u8 *buf, u32 cap)
{
	bs->buf = buf;
	bs->cap = cap;
	bs->bits = 0;
	bs->err = 0;
	memset(buf, 0, cap);
}

void venc_bs_put(struct venc_bs *bs, u32 val, u32 n)
{
	while (n--) {
		u32 byte = bs->bits >> 3;

		if (byte >= bs->cap) {
			bs->err = 1;
			return;
		}
		if ((val >> n) & 1)
			bs->buf[byte] |= 0x80 >> (bs->bits & 7);
		bs->bits++;
	}
}

void venc_bs_ue(struct venc_bs *bs, u32 val)
{
	u64 v = (u64)val + 1;
	u32 len = 0;

	while ((v >> len) > 1)
		len++;
	/* len zeros, then the len + 1 bits of v */
	venc_bs_put(bs, 0, len);
	if (len >= 32) {
		venc_bs_put(bs, 1, 1);
		venc_bs_put(bs, (u32)v, 32);
	} else {
		venc_bs_put(bs, (u32)v, len + 1);
	}
}

void venc_bs_se(struct venc_bs *bs, s32 val)
{
	venc_bs_ue(bs, val > 0 ? 2 * (u32)val - 1 : 2 * (u32)(-val));
}

void venc_bs_trailing(struct venc_bs *bs)
{
	venc_bs_put(bs, 1, 1);
	if (bs->bits & 7)
		venc_bs_put(bs, 0, 8 - (bs->bits & 7));
}

u32 venc_rbsp_to_ebsp(u8 *dst, const u8 *src, u32 len)
{
	u32 i, o = 0, zeros = 0;

	for (i = 0; i < len; i++) {
		if (zeros == 2 && src[i] <= 3) {
			dst[o++] = 3;
			zeros = 0;
		}
		dst[o++] = src[i];
		zeros = src[i] ? 0 : zeros + 1;
	}
	return o;
}
