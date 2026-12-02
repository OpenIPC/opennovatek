// SPDX-License-Identifier: GPL-2.0
/* See log_logic.h. */
#ifndef HOST_TEST
#include <linux/kernel.h>
#include <linux/string.h>
#endif
#include <comm/log.h>
#include "log_logic.h"

void log_ring_init(struct log_ring *r, char *buf, u32 size)
{
	r->base = buf;
	r->size = size;
	log_ring_reset(r);
}

void log_ring_reset(struct log_ring *r)
{
	r->wr = 0;
	r->used = 0;
}

void log_ring_put(struct log_ring *r, const char *s, u32 len)
{
	if (!r->size)
		return;
	if (len > r->size) {
		/* only the tail fits */
		s += len - r->size;
		len = r->size;
	}
	while (len) {
		u32 n = r->size - r->wr;

		if (n > len)
			n = len;
		memcpy(r->base + r->wr, s, n);
		r->wr = (r->wr + n) % r->size;
		r->used = r->used + n > r->size ? r->size : r->used + n;
		s += n;
		len -= n;
	}
}

u32 log_ring_segments(const struct log_ring *r, struct log_seg seg[2])
{
	u32 start, len, i;

	seg[0].p = seg[1].p = r->base;
	seg[0].len = seg[1].len = 0;
	if (r->used < r->size) {
		seg[0].len = r->used;
		return r->used;
	}
	/* full: oldest byte is at wr; drop up to and including the first '\n' */
	start = r->wr;
	len = r->size;
	for (i = 0; i < r->size; i++) {
		char c = r->base[(r->wr + i) % r->size];

		if (c == '\n') {
			start = (r->wr + i + 1) % r->size;
			len = r->size - i - 1;
			break;
		}
	}
	seg[0].p = r->base + start;
	seg[0].len = len < r->size - start ? len : r->size - start;
	seg[1].p = r->base;
	seg[1].len = len - seg[0].len;
	return len;
}

int log_shm_ring_read(const void *hdr, u32 cap, char *out)
{
	const u32 *h = hdr;
	const char *data = (const char *)hdr + LOG_SHM_RING_HDR;
	u32 len = h[0], wrap = h[2];

	if (len > cap || (wrap && wrap >= len))
		return -1;
	if (!wrap) {
		memcpy(out, data, len);
		return len;
	}
	memcpy(out, data + wrap, len - wrap);
	memcpy(out + (len - wrap), data, wrap);
	return len;
}

/* keyword, bit, also clears FLOW_DISABLE */
static const struct {
	const char *name;
	u8 bit;
	u8 enables;
} flow_words[] = {
	{ "err", FLOW_ERR_BIT, 1 },
	{ "videocap", FLOW_CAP_BIT, 1 },
	{ "videoproc", FLOW_VPE_BIT, 1 },
	{ "videoenc", FLOW_ENC_BIT, 1 },
	{ "videodec", FLOW_DEC_BIT, 1 },
	{ "videoout", FLOW_VOUT_BIT, 1 },
	{ "audio", FLOW_AUDIO_BIT, 1 },
	{ "lv", FLOW_LV_BIT, 1 },
	{ "pb", FLOW_PB_BIT, 1 },
	{ "rec", FLOW_REC_BIT, 1 },
	{ "clearwin", FLOW_CLEARWIN_BIT, 1 },
	{ "nr", FLOW_NR_BIT, 1 },
	{ "md", FLOW_MD_BIT, 1 },
	{ "crop", FLOW_CROP_BIT, 1 },
	{ "trigger", FLOW_TRIGGER_BIT, 1 },
	{ "osg", FLOW_OSG_BIT, 1 },
	{ "gfx", FLOW_GFX_BIT, 1 },
	{ "vendor", FLOW_VENDOR_BIT, 1 },
	{ "common", FLOW_COMMON_BIT, 1 },
	{ "chkmem", FLOW_CHKMEM_BIT, 0 },
	{ "bs_parser", FLOW_BS_PARSER_BIT, 0 },
};

int log_flow_apply(u32 *flag, const char *word)
{
	unsigned int i;

	if (!strcmp(word, "dis")) {
		*flag = FLOW_DISABLE_FLAG;
		return 1;
	}
	if (!strcmp(word, "all")) {
		*flag = ~(u32)FLOW_DISABLE_FLAG;
		return 1;
	}
	for (i = 0; i < sizeof(flow_words) / sizeof(flow_words[0]); i++) {
		if (strcmp(word, flow_words[i].name))
			continue;
		*flag ^= 1u << flow_words[i].bit;
		if (flow_words[i].enables)
			*flag &= ~(u32)FLOW_DISABLE_FLAG;
		return 0;
	}
	return -1;
}

/* the vendor's listing order */
static const struct {
	const char *name;
	u8 bit;
} flow_names[] = {
	{ "dis", FLOW_DISABLE_BIT }, { "err", FLOW_ERR_BIT }, { "all", FLOW_ALL_BIT },
	{ "common", FLOW_COMMON_BIT }, { "videocap", FLOW_CAP_BIT },
	{ "videoproc", FLOW_VPE_BIT }, { "videoenc", FLOW_ENC_BIT },
	{ "videodec", FLOW_DEC_BIT }, { "videoout", FLOW_VOUT_BIT },
	{ "vendor", FLOW_VENDOR_BIT }, { "audio", FLOW_AUDIO_BIT },
	{ "clearwin", FLOW_CLEARWIN_BIT }, { "nr", FLOW_NR_BIT },
	{ "crop", FLOW_CROP_BIT }, { "osg", FLOW_OSG_BIT }, { "gfx", FLOW_GFX_BIT },
	{ "lv", FLOW_LV_BIT }, { "pb", FLOW_PB_BIT }, { "rec", FLOW_REC_BIT },
	{ "md", FLOW_MD_BIT }, { "trigger", FLOW_TRIGGER_BIT },
	{ "chkmem", FLOW_CHKMEM_BIT }, { "bs_parser", FLOW_BS_PARSER_BIT },
};

int log_flow_describe(u32 flag, char *buf, int size)
{
	unsigned int i;
	int n = 0;

	if (size > 0)
		buf[0] = '\0';
	for (i = 0; i < sizeof(flow_names) / sizeof(flow_names[0]); i++) {
		int l;

		if (!(flag & (1u << flow_names[i].bit)))
			continue;
		l = strlen(flow_names[i].name) + 2;
		if (n + l >= size)
			break;
		buf[n] = '"';
		memcpy(buf + n + 1, flow_names[i].name, l - 2);
		buf[n + l - 1] = '"';
		n += l;
		buf[n] = '\0';
	}
	return n;
}

void log_hms(long long sec, unsigned long *h, unsigned long *m, unsigned long *s)
{
	/* 32-bit seconds: enough until 2106, and no 64-bit division */
	unsigned long t = sec < 0 ? 0 : (unsigned long)sec;

	*h = (t / 3600) % 24;
	*m = (t / 60) % 60;
	*s = t % 60;
}

int log_pa_in_bank(unsigned long start, unsigned long size, unsigned int pa)
{
	return pa >= start && pa - start < size;
}
