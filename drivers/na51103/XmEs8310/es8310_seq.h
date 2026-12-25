/* SPDX-License-Identifier: GPL-2.0 */
/* ES8310 codec start-up sequence, host-testable. */
#ifndef ES8310_SEQ_H
#define ES8310_SEQ_H

#ifndef HOST_TEST
#include <linux/types.h>
#endif

/*
 * The codec answers at 7-bit address 0x10 or 0x11, depending on how the
 * board straps it; the two board types also get slightly different analog
 * settings.
 */
enum es8310_variant {
	ES8310_AT_10,		/* 8-bit 0x20, the vendor's "Small" */
	ES8310_AT_11,		/* 8-bit 0x22, the vendor's "Big" */
};

#define ES8310_ADDR(v)	((v) == ES8310_AT_10 ? 0x10 : 0x11)

enum es8310_when {
	ES8310_BOTH,
	ES8310_ONLY_10,
	ES8310_ONLY_11,
	ES8310_DELAY,		/* sleep .val milliseconds */
};

struct es8310_step {
	u8 reg;
	u8 val;
	u8 when;
};

extern const struct es8310_step es8310_init_seq[];
extern const unsigned int es8310_init_seq_len;

/* Whether a register write step applies to a variant (never for delays). */
static inline int es8310_step_applies(const struct es8310_step *s,
				      enum es8310_variant v)
{
	switch (s->when) {
	case ES8310_BOTH:
		return 1;
	case ES8310_ONLY_10:
		return v == ES8310_AT_10;
	case ES8310_ONLY_11:
		return v == ES8310_AT_11;
	default:
		return 0;
	}
}

#endif
