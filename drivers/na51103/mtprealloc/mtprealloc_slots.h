/* SPDX-License-Identifier: GPL-2.0 */
/* Buffer slot layout of open_mtprealloc.ko, host-testable. */
#ifndef MTPREALLOC_SLOTS_H
#define MTPREALLOC_SLOTS_H

/*
 * Slots 0..69:  types 0..4 x index 0..13, 0x3804 bytes each
 * Slots 70, 71: types 0x46, 0x47, 0xf04 bytes
 * Slots 72..79: types 0x48..0x4f, 0x6000 bytes
 * Slot 80:      type 0x50, 0x400 bytes
 */
#define MTPREALLOC_NSLOTS	81

/* Size of a slot's buffer. */
unsigned int mtprealloc_slot_size(int slot);

/* Slot for a request, or -1 if the type/index is unknown or @size too big. */
int mtprealloc_slot(int size, int index, int type);

#endif
