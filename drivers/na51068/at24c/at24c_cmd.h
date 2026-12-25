/* SPDX-License-Identifier: GPL-2.0 */
/* open_at24c: argument checks of the old-type commands, host-testable. */
#ifndef AT24C_CMD_H
#define AT24C_CMD_H

/* a command's length: 1..max (the buffer it travels in, or the device) */
static inline int at24c_len_ok(unsigned int len, unsigned int max)
{
	return len && len <= max;
}

#endif
