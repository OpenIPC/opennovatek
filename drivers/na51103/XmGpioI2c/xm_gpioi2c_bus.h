/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_XmGpioI2c internals: the bit-banging I2C master, independent of how
 * the lines are driven, so that tests/xm_gpioi2c_test.c can run it against
 * a simulated bus.
 */
#ifndef XM_GPIOI2C_BUS_H
#define XM_GPIOI2C_BUS_H

#include <xm/xm_i2c.h>

struct xm_i2c_bus_ops {
	/* release a line (1: input, pulled high) or drive it low (0) */
	void (*scl)(void *ctx, int high);
	void (*sda)(void *ctx, int high);
	/* sample SDA: 0 or 1 */
	int (*sda_get)(void *ctx);
	void (*delay_us)(void *ctx, unsigned int us);
	/* bracket one byte (8 bits + ACK), e.g. with interrupts off */
	unsigned long (*byte_begin)(void *ctx);
	void (*byte_end)(void *ctx, unsigned long flags);
	/* milliseconds clock and a scheduling point, for ACK polling */
	u64 (*now_ms)(void *ctx);
	void (*yield)(void *ctx);
};

struct xm_i2c_bus {
	const struct xm_i2c_bus_ops *ops;
	void *ctx;
	int fast;		/* fast timing (2/1 us) instead of 5/4 us */
};

void xm_i2c_bus_start(struct xm_i2c_bus *bus);
void xm_i2c_bus_stop(struct xm_i2c_bus *bus);
/* optional START, the byte MSB first, ACK slot, optional STOP; 1 = ACKed */
int xm_i2c_bus_write_byte(struct xm_i2c_bus *bus, int start, int stop, u8 byte);
/* 8 bits in, then ACK (nack == 0) or NACK, optional STOP */
u8 xm_i2c_bus_read_byte(struct xm_i2c_bus *bus, int nack, int stop);

/*
 * One struct xm_i2c_msg (see xm_i2c.h), data in msg->data (a kernel or
 * host pointer). Return the number of bytes the slave did not ACK.
 */
int xm_i2c_bus_write_msg(struct xm_i2c_bus *bus, const struct xm_i2c_msg *msg);
int xm_i2c_bus_read_msg(struct xm_i2c_bus *bus, const struct xm_i2c_msg *msg);

/* START + addr|W until ACKed or timeout_ms passes, then STOP: 0 or -ETIMEDOUT */
int xm_i2c_bus_poll_ack(struct xm_i2c_bus *bus, u8 addr, u32 timeout_ms);

#endif /* XM_GPIOI2C_BUS_H */
