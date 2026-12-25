/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_es8310: /dev/ES8310dev interface and command decoding, host-testable
 * (tests/es8310_test.c).
 *
 * NA51068's es8310.ko numbers its ioctls with a size field of 4 although it
 * copies a 12-byte structure; NA51103's XmEs8310.ko encodes 12. Both
 * numberings are accepted.
 */
#ifndef ES8310_CMD_H
#define ES8310_CMD_H

#define ES8310_DEV_NAME		"ES8310dev"

struct es8310_reg {
	u32 dev_addr;		/* ignored: the codec found at load is used */
	u32 reg;		/* low byte used */
	u32 value;		/* write: low byte used; read: the byte read */
};

#define ES8310_IOC_READ		0xc0044800	/* _IOWR('H', 0, int) */
#define ES8310_IOC_WRITE	0x40044801	/* _IOW('H', 1, int) */
#define ES8310_IOC_INIT		0x00004802	/* _IO('H', 2) */
#define ES8310_IOC_READ_103	0xc00c4800	/* NA51103 XmEs8310 */
#define ES8310_IOC_WRITE_103	0x400c4801

enum es8310_cmd {
	ES8310_CMD_NONE,
	ES8310_CMD_READ,
	ES8310_CMD_WRITE,
	ES8310_CMD_INIT,
};

static inline enum es8310_cmd es8310_cmd(unsigned int cmd)
{
	switch (cmd) {
	case ES8310_IOC_READ:
	case ES8310_IOC_READ_103:
		return ES8310_CMD_READ;
	case ES8310_IOC_WRITE:
	case ES8310_IOC_WRITE_103:
		return ES8310_CMD_WRITE;
	case ES8310_IOC_INIT:
		return ES8310_CMD_INIT;
	default:
		return ES8310_CMD_NONE;
	}
}

/* TOP pinmux the vendor module sets on the NBD board */
#define ES8310_PINMUX_I2C	0x11010	/* I2C1_1, I2C2_1, HDMI DDC; I2C0 off */
#define ES8310_PINMUX_SSP	0x1000

#endif
