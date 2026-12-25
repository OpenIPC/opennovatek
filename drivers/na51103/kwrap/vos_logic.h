/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Hardware- and OS-independent pieces of kwrap: event-flag wait conditions,
 * round-robin object id allocation. Also built on the host by
 * tests/kwrap_test.c.
 */
#ifndef KWRAP_VOS_LOGIC_H
#define KWRAP_VOS_LOGIC_H

#ifndef HOST_TEST
#include <linux/types.h>
#endif

#define VOS_TWF_CLR	0x01u
#define VOS_TWF_ORW	0x02u

/* Is a wait for waiptn in mode wfmode satisfied by pattern cur? */
static inline bool vos_flag_met(u32 cur, u32 waiptn, u32 wfmode)
{
	if (wfmode & VOS_TWF_ORW)
		return (cur & waiptn) != 0;
	return (cur & waiptn) == waiptn;
}

/*
 * Complete a satisfied wait: returns the bits the waiter sees (cur & waiptn)
 * and, for TWF_CLR, clears all waiptn bits in *cur.
 */
static inline u32 vos_flag_take(u32 *cur, u32 waiptn, u32 wfmode)
{
	u32 seen = *cur & waiptn;

	if (wfmode & VOS_TWF_CLR)
		*cur &= ~waiptn;
	return seen;
}

/*
 * Object ids run from 1 to max - 1 (0 is never valid). Allocation starts at
 * *next and wraps, so a just-freed id is not handed out again at once.
 * is_free(id, ctx) tells whether a slot can be taken. Returns the id and
 * advances *next, or 0 when every slot is busy.
 */
static inline int vos_id_alloc(int max, int *next,
			       bool (*is_free)(int id, void *ctx), void *ctx)
{
	int tries, id;

	if (max < 2)
		return 0;
	if (*next < 1 || *next >= max)
		*next = 1;
	id = *next;
	for (tries = 0; tries < max - 1; tries++) {
		if (is_free(id, ctx)) {
			*next = id + 1 >= max ? 1 : id + 1;
			return id;
		}
		id = id + 1 >= max ? 1 : id + 1;
	}
	return 0;
}

static inline bool vos_id_valid(int id, int max)
{
	return id > 0 && id < max;
}

#endif /* KWRAP_VOS_LOGIC_H */
