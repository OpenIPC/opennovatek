/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Bit writer for the parameter sets and slice headers the driver writes.
 *
 * Ported from the Novatek NS02501 (NT98533) HDAL SDK, GPL:
 * kdrv_builtin/nvt_vdocdc/h26x/src/h26x_bitstream.c (put_bits,
 * write_uvlc_codeword, write_signed_uvlc_codeword, write_rbsp_trailing_bits)
 * and h26x/src/h26x_common.c (rbspToebsp), rewritten byte-oriented so
 * that it also builds on the host for the tests.
 */
#ifndef _VENC_BS_H_
#define _VENC_BS_H_

#ifdef __KERNEL__
#include <linux/types.h>
#include <linux/string.h>
#endif

struct venc_bs {
	u8 *buf;
	u32 cap;	/* bytes */
	u32 bits;	/* bits written */
	int err;	/* ran out of room */
};

void venc_bs_init(struct venc_bs *bs, u8 *buf, u32 cap);
void venc_bs_put(struct venc_bs *bs, u32 val, u32 n);	/* n <= 32 */
void venc_bs_ue(struct venc_bs *bs, u32 val);
void venc_bs_se(struct venc_bs *bs, s32 val);
/* rbsp_stop_one_bit and zero bits up to the byte */
void venc_bs_trailing(struct venc_bs *bs);
static inline u32 venc_bs_bytes(const struct venc_bs *bs)
{
	return (bs->bits + 7) / 8;
}

/*
 * Copy an RBSP to a NAL payload with emulation prevention: a 0x03 goes in
 * after two zero bytes ahead of a byte <= 3.  Returns the bytes written
 * (at most len * 3 / 2 + 1).
 */
u32 venc_rbsp_to_ebsp(u8 *dst, const u8 *src, u32 len);

#endif
