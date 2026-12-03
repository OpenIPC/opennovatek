/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Hardware- and kernel-independent parts of open_log (also built on the
 * host by tests/log_test.c): the printm ring buffer, the readers of the
 * rings in the /dev/log_vg mmap area and the /proc/hdal/flow keywords.
 */
#ifndef LOG_LOGIC_H
#define LOG_LOGIC_H

#ifndef HOST_TEST
#include <linux/types.h>
#endif

/* printm ring: oldest text first once it has wrapped */
struct log_ring {
	char *base;
	u32 size;
	u32 wr;		/* next write offset */
	u32 used;	/* valid bytes, <= size */
};

/* a readable piece of the ring */
struct log_seg {
	const char *p;
	u32 len;
};

void log_ring_init(struct log_ring *r, char *buf, u32 size);
void log_ring_reset(struct log_ring *r);
void log_ring_put(struct log_ring *r, const char *s, u32 len);
/*
 * The contents oldest first, as up to two segments; once the ring has
 * wrapped, the partial line at the start is skipped. Returns the total.
 */
u32 log_ring_segments(const struct log_ring *r, struct log_seg seg[2]);

/*
 * Copy the text of an mmap-area ring (header at hdr, data at hdr + 16,
 * at most cap bytes of data) to out (cap bytes), oldest first. Returns the
 * length, or -1 if the header is inconsistent.
 */
int log_shm_ring_read(const void *hdr, u32 cap, char *out);
#define LOG_SHM_RING_HDR	16

/*
 * Apply one /proc/hdal/flow keyword to the mask. Returns 1 if the keyword
 * also asks to clear the flow message ring ("dis", "all"), 0 if it was
 * applied, -1 if unknown.
 */
int log_flow_apply(u32 *flag, const char *word);
/* "\"err\"\"videocap\"..." for the bits set; returns the length */
int log_flow_describe(u32 flag, char *buf, int size);

/* the boot-time "H/M/S" triple of a wall clock second count */
void log_hms(long long sec, unsigned long *h, unsigned long *m, unsigned long *s);

/* pa within the bank [start, start + size), without overflowing at the top */
int log_pa_in_bank(unsigned long start, unsigned long size, unsigned int pa);

#endif /* LOG_LOGIC_H */
