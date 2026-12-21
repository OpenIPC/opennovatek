/* SPDX-License-Identifier: GPL-2.0 */
/*
 * EDID (VESA E-EDID 1.3/1.4, CEA-861 extension) into the vendor's
 * struct edid_info list: one entry per mode the monitor takes (standard
 * timings, established timings, detailed timings, CEA short video
 * descriptors), duplicates dropped. Hardware independent; also built into
 * tests/nvt_hdmi20_test.c.
 */
#ifndef _NVT_HDMI20_EDID_H_
#define _NVT_HDMI20_EDID_H_

#ifndef HOST_TEST
#include <linux/kernel.h>
#include <linux/string.h>
#include <linux/types.h>
#endif
#include <videoout/lcd300.h>

struct hdmi_edid_caps {
	int hdmi;			/* an HDMI vendor block: HDMI mode, not DVI */
	int ycbcr444, ycbcr422;
	int underscan;
	int basic_audio;		/* CEA byte 3 bit 6: two-channel LPCM 32/44.1/48 kHz */
	unsigned int lpcm_rates;	/* 2+ channel LPCM descriptors: bit 0 32 kHz .. 6 192 kHz */
	int nsvd;
	unsigned char svd[32];		/* CEA short video descriptors (native bit as read) */
	unsigned int max_tmds_khz;	/* from the HDMI VSDB, 0 if not given */
};

struct cea_vic {
	unsigned char vic;
	unsigned short w, h;
	unsigned char hz, progressive, aspect;	/* aspect: 1 4:3, 2 16:9 */
};

/* the CEA-861 formats a DVR/NVR output deals with */
static const struct cea_vic cea_vics[] = {
	{ 1, 640, 480, 60, 1, 1 },	{ 2, 720, 480, 60, 1, 1 },
	{ 3, 720, 480, 60, 1, 2 },	{ 4, 1280, 720, 60, 1, 2 },
	{ 5, 1920, 1080, 60, 0, 2 },	{ 16, 1920, 1080, 60, 1, 2 },
	{ 17, 720, 576, 50, 1, 1 },	{ 18, 720, 576, 50, 1, 2 },
	{ 19, 1280, 720, 50, 1, 2 },	{ 20, 1920, 1080, 50, 0, 2 },
	{ 31, 1920, 1080, 50, 1, 2 },	{ 32, 1920, 1080, 24, 1, 2 },
	{ 33, 1920, 1080, 25, 1, 2 },	{ 34, 1920, 1080, 30, 1, 2 },
	{ 60, 1280, 720, 24, 1, 2 },	{ 61, 1280, 720, 25, 1, 2 },
	{ 62, 1280, 720, 30, 1, 2 },	{ 93, 3840, 2160, 24, 1, 2 },
	{ 94, 3840, 2160, 25, 1, 2 },	{ 95, 3840, 2160, 30, 1, 2 },
	{ 96, 3840, 2160, 50, 1, 2 },	{ 97, 3840, 2160, 60, 1, 2 },
};

static inline const struct cea_vic *cea_vic_find(unsigned int vic)
{
	unsigned int i;

	for (i = 0; i < sizeof(cea_vics) / sizeof(cea_vics[0]); i++)
		if (cea_vics[i].vic == vic)
			return &cea_vics[i];
	return NULL;
}

static inline int edid_block_ok(const unsigned char *b)
{
	unsigned char sum = 0;
	int i;

	for (i = 0; i < 128; i++)
		sum += b[i];
	return sum == 0;
}

/* ratio_w << 16 | ratio_h, the vendor's aspect_rate */
static inline unsigned int edid_aspect(unsigned int w, unsigned int h)
{
	if (w * 9 == h * 16)
		return 16 << 16 | 9;
	if (w * 10 == h * 16)
		return 16 << 16 | 10;
	if (w * 4 == h * 5)
		return 5 << 16 | 4;
	if (w * 3 == h * 4)
		return 4 << 16 | 3;
	return w << 16 | h;
}

static inline void edid_add(struct edid_info *e, unsigned int w, unsigned int h,
			    unsigned int hz, int progressive, unsigned int aspect)
{
	int i;

	if (!w || !h || !hz)
		return;
	for (i = 0; i < MAX_EDID_NU && e->is_valid[i]; i++)
		if (e->w[i] == w && e->h[i] == h && e->refresh_rate[i] == hz &&
		    e->is_progress[i] == !!progressive)
			return;
	if (i == MAX_EDID_NU)
		return;
	e->is_valid[i] = 1;
	e->w[i] = w;
	e->h[i] = h;
	e->refresh_rate[i] = hz;
	e->is_progress[i] = !!progressive;
	e->aspect_rate[i] = aspect ? aspect : edid_aspect(w, h);
}

static inline void edid_dtd(struct edid_info *e, const unsigned char *d)
{
	unsigned int pclk = d[0] | d[1] << 8;		/* 10 kHz */
	unsigned int ha = d[2] | (d[4] & 0xF0) << 4, hb = d[3] | (d[4] & 0x0F) << 8;
	unsigned int va = d[5] | (d[7] & 0xF0) << 4, vb = d[6] | (d[7] & 0x0F) << 8;
	int interlaced = !!(d[17] & 0x80);
	unsigned int total, hz;

	if (!pclk)
		return;					/* a display descriptor */
	total = (ha + hb) * (va + vb);
	if (!total)
		return;
	hz = (pclk * 10000u + total / 2) / total;
	if (interlaced) {
		va *= 2;
		hz *= 2;
	}
	edid_add(e, ha, va, hz, !interlaced, 0);
}

/*
 * Parse up to len bytes of EDID (base block + extensions) into e (cleared
 * first; the raw bytes are copied in) and caps. Returns the number of
 * modes, or -1 if the base block is not an EDID.
 */
static inline int hdmi_edid_parse(const unsigned char *edid, unsigned int len,
				  struct edid_info *e, struct hdmi_edid_caps *caps)
{
	static const unsigned char hdr[8] = { 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0 };
	/* the established timings E-EDID lists, those worth showing */
	static const struct { unsigned char byte, bit; unsigned short w, h; unsigned char hz; } est[] = {
		{ 0x23, 5, 640, 480, 60 }, { 0x23, 0, 800, 600, 60 },
		{ 0x24, 3, 1024, 768, 60 }, { 0x24, 0, 1280, 1024, 75 },
	};
	unsigned int b, i, n;

	memset(e, 0, sizeof(*e));
	memset(caps, 0, sizeof(*caps));
	if (len < 128 || memcmp(edid, hdr, 8))
		return -1;
	n = 1 + edid[126];
	if (n * 128 > len)
		n = len / 128;
	if (n * 128 > sizeof(e->u8Edid))
		n = sizeof(e->u8Edid) / 128;
	memcpy(e->u8Edid, edid, n * 128);
	e->u32Edidlength = n * 128;
	e->bEdidValid = edid_block_ok(edid);

	/* standard timings */
	for (i = 0; i < 8; i++) {
		unsigned int b0 = edid[0x26 + 2 * i], b1 = edid[0x27 + 2 * i], w, h;

		if (b0 <= 1 && (b1 == 1 || b1 == 0))
			continue;			/* unused */
		w = (b0 + 31) * 8;
		switch (b1 >> 6) {
		case 0: h = edid[0x12] == 1 && edid[0x13] < 3 ? w : w * 10 / 16; break;
		case 1: h = w * 3 / 4; break;
		case 2: h = w * 4 / 5; break;
		default: h = w * 9 / 16; break;
		}
		edid_add(e, w, h, (b1 & 0x3F) + 60, 1, 0);
	}
	for (i = 0; i < sizeof(est) / sizeof(est[0]); i++)
		if (edid[est[i].byte] & (1 << est[i].bit))
			edid_add(e, est[i].w, est[i].h, est[i].hz, 1, 0);
	for (i = 0; i < 4; i++)
		edid_dtd(e, edid + 0x36 + 18 * i);

	for (b = 1; b < n; b++) {
		const unsigned char *x = edid + 128 * b;
		unsigned int d = x[2], p;

		if (x[0] != 0x02 || !edid_block_ok(x))
			continue;			/* only CEA-861 extensions */
		caps->underscan = !!(x[3] & 0x80);
		caps->ycbcr444 = !!(x[3] & 0x20);
		caps->ycbcr422 = !!(x[3] & 0x10);
		caps->basic_audio |= !!(x[3] & 0x40);
		for (p = 4; p < d && p < 127; ) {
			unsigned int tag = x[p] >> 5, l = x[p] & 0x1F, k;

			if (p + 1 + l > 127)
				break;
			if (tag == 1) {			/* audio data block: 3-byte SADs */
				for (k = 1; k + 2 <= l; k += 3)
					/* LPCM, two channels or more ([2:0]: channels - 1) */
					if (((x[p + k] >> 3) & 0xF) == 1 && (x[p + k] & 7))
						caps->lpcm_rates |= x[p + k + 1] & 0x7F;
			} else if (tag == 2) {		/* video data block */
				for (k = 1; k <= l; k++) {
					unsigned int vic = x[p + k];
					const struct cea_vic *c;

					/* HDMI_IOC_GET_SVD: the bytes as the EDID has them (the vendor's) */
					if (caps->nsvd < 32)
						caps->svd[caps->nsvd++] = vic;
					if (vic >= 129 && vic <= 192)
						vic &= 0x7F;	/* native flag */
					c = cea_vic_find(vic);
					if (c)
						edid_add(e, c->w, c->h, c->hz, c->progressive,
							 c->aspect == 1 ? (4 << 16 | 3) : (16 << 16 | 9));
				}
			} else if (tag == 3 && l >= 3 && x[p + 1] == 0x03 && x[p + 2] == 0x0C &&
				   x[p + 3] == 0x00) {
				caps->hdmi = 1;		/* HDMI 1.x VSDB, IEEE OUI 00-0C-03 */
				if (l >= 7)
					caps->max_tmds_khz = x[p + 7] * 5000;
			}
			p += 1 + l;
		}
		for (p = d; d >= 4 && p + 18 <= 127; p += 18)
			edid_dtd(e, x + p);
	}
	for (i = 0; i < MAX_EDID_NU && e->is_valid[i]; i++)
		;
	return i;
}

/* the sink takes two-channel LPCM at hz (32000, 44100, 48000) */
static inline int hdmi_edid_audio(const struct hdmi_edid_caps *caps, unsigned int hz)
{
	unsigned int bit = hz == 32000 ? 1 : hz == 44100 ? 2 : hz == 48000 ? 4 : 0;

	return bit && (caps->basic_audio || (caps->lpcm_rates & bit));
}

#endif /* _NVT_HDMI20_EDID_H_ */
