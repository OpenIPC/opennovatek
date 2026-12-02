// SPDX-License-Identifier: GPL-2.0
/* Mapping of RTMPQMemAddr() requests onto the preallocated buffers. */
#include "mtprealloc_slots.h"

#define TX_TYPES	5
#define TX_PER_TYPE	14
#define TX_SLOTS	(TX_TYPES * TX_PER_TYPE)	/* 70 */
#define TX_SIZE		0x3804
#define MGMT_TYPE	0x46				/* and 0x47 */
#define MGMT_SIZE	0xf04
#define RX_TYPE		0x48				/* to 0x4f */
#define RX_SIZE		0x6000
#define CMD_TYPE	0x50
#define CMD_SIZE	0x400

unsigned int mtprealloc_slot_size(int slot)
{
	if (slot < 0 || slot >= MTPREALLOC_NSLOTS)
		return 0;
	if (slot < TX_SLOTS)
		return TX_SIZE;
	if (slot < MGMT_TYPE + 2)
		return MGMT_SIZE;
	if (slot < CMD_TYPE)
		return RX_SIZE;
	return CMD_SIZE;
}

int mtprealloc_slot(int size, int index, int type)
{
	int slot;

	if (type >= 0 && type < TX_TYPES) {
		if (index < 0 || index >= TX_PER_TYPE)
			return -1;
		slot = type * TX_PER_TYPE + index;
	} else if (type >= MGMT_TYPE && type <= CMD_TYPE) {
		/* above the TX slots, the type is the slot number */
		slot = type;
	} else {
		return -1;
	}
	if (size < 0 || (unsigned int)size > mtprealloc_slot_size(slot))
		return -1;
	return slot;
}
