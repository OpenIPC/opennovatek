/* SPDX-License-Identifier: GPL-2.0 */
/* open_kdrv_jpg (NA51068): software decode into the vendor's output layout */
#ifndef KDRV_JPG68_DEC_H
#define KDRV_JPG68_DEC_H

struct jpg68_dec_out {
	u32 width, height;	/* the picture */
	u32 stride, rows;	/* the output: ALIGN16(width) x ALIGN16(height), NV12 */
	u32 header_len;		/* where the scan starts */
};

/*
 * Decodes the JPEG at in (size bytes) into out (room bytes): Y with
 * stride ALIGN16(width), CbCr (NV12) right after ALIGN16(height) rows.
 * Returns 0, or a negative errno.
 */
int jpg68_sw_decode(const u8 *in, u32 size, u8 *out, u32 room, struct jpg68_dec_out *o);

/*
 * kdrv_videodec_jpeg_set: VDODEC_SET_CB_FUNC takes a KDRV_CALLBACK_FUNC *,
 * or NULL to clear it (open_kflow_videodec does on unload; a later
 * trigger then decodes synchronously).  Other ids are refused, as the
 * vendor.  Needs <kdrv_videojpeg/kdrv_videodec_jpeg.h>.
 */
static inline int jpg68_dec_set(unsigned int parm_id, void *param, void **cb)
{
	if (parm_id != VDODEC_SET_CB_FUNC)
		return -1;
	*cb = param;
	return 0;
}

/* where the first scan's data starts (after SOS), 0 if not found */
static inline u32 jpg68_scan_offset(const u8 *b, u32 size)
{
	u32 pos = 2;

	if (size < 4 || b[0] != 0xff || b[1] != 0xd8)
		return 0;
	while (pos + 4 <= size) {
		u32 m, len;

		if (b[pos] != 0xff)
			return 0;
		m = b[pos + 1];
		if (m == 0xff) {
			pos++;
			continue;
		}
		len = ((u32)b[pos + 2] << 8) | b[pos + 3];
		if (len < 2 || pos + 2 + len > size)
			return 0;
		pos += 2 + len;
		if (m == 0xda)
			return pos;
	}
	return 0;
}

#endif
