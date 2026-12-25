// SPDX-License-Identifier: GPL-2.0
/*
 * open_XmGpioI2c: I2C master sequencing over two open-drain lines.
 * Hardware-independent; tests/xm_gpioi2c_test.c includes it on the host.
 *
 * Timing (from the vendor driver), t1/t2 = 5/4 us standard, 2/1 us fast:
 *   bit:   SDA = b, wait t1, SCL high, wait t2, SCL low
 *   read:  wait t1, SCL high, wait t2, sample SDA, SCL low
 *   START: SDA high, SCL high, wait 5 (fast 1), SDA low, wait t2, SCL low
 *   STOP:  SDA low, wait t1, SCL high, wait t2, SDA high, wait 1
 */
#ifndef HOST_TEST
#include <linux/errno.h>
#include <linux/kernel.h>
#endif

#include "xm_gpioi2c_bus.h"

#define XM_I2C_WRITE_DELAY_MAX	20000	/* settle delays honoured below these */
#define XM_I2C_READ_DELAY_MAX	10000

static void xm_i2c_wait(struct xm_i2c_bus *bus, unsigned int std, unsigned int fast)
{
	bus->ops->delay_us(bus->ctx, bus->fast ? fast : std);
}

void xm_i2c_bus_start(struct xm_i2c_bus *bus)
{
	const struct xm_i2c_bus_ops *ops = bus->ops;

	ops->sda(bus->ctx, 1);
	ops->scl(bus->ctx, 1);
	xm_i2c_wait(bus, 5, 1);
	ops->sda(bus->ctx, 0);
	xm_i2c_wait(bus, 4, 1);
	ops->scl(bus->ctx, 0);
}

void xm_i2c_bus_stop(struct xm_i2c_bus *bus)
{
	const struct xm_i2c_bus_ops *ops = bus->ops;

	ops->sda(bus->ctx, 0);
	xm_i2c_wait(bus, 5, 2);
	ops->scl(bus->ctx, 1);
	xm_i2c_wait(bus, 4, 1);
	ops->sda(bus->ctx, 1);
	ops->delay_us(bus->ctx, 1);
}

static void xm_i2c_send_bit(struct xm_i2c_bus *bus, int bit)
{
	bus->ops->sda(bus->ctx, bit);
	xm_i2c_wait(bus, 5, 2);
	bus->ops->scl(bus->ctx, 1);
	xm_i2c_wait(bus, 4, 1);
	bus->ops->scl(bus->ctx, 0);
}

static int xm_i2c_recv_bit(struct xm_i2c_bus *bus)
{
	int bit;

	xm_i2c_wait(bus, 5, 2);
	bus->ops->scl(bus->ctx, 1);
	xm_i2c_wait(bus, 4, 1);
	bit = bus->ops->sda_get(bus->ctx) ? 1 : 0;
	bus->ops->scl(bus->ctx, 0);
	return bit;
}

int xm_i2c_bus_write_byte(struct xm_i2c_bus *bus, int start, int stop, u8 byte)
{
	unsigned long flags;
	int i, nack;

	if (start)
		xm_i2c_bus_start(bus);

	flags = bus->ops->byte_begin(bus->ctx);
	for (i = 7; i >= 0; i--)
		xm_i2c_send_bit(bus, (byte >> i) & 1);
	bus->ops->sda(bus->ctx, 1);	/* let the slave drive the ACK */
	nack = xm_i2c_recv_bit(bus);
	bus->ops->byte_end(bus->ctx, flags);

	if (stop)
		xm_i2c_bus_stop(bus);
	return !nack;
}

u8 xm_i2c_bus_read_byte(struct xm_i2c_bus *bus, int nack, int stop)
{
	unsigned long flags;
	u8 byte = 0;
	int i;

	bus->ops->sda(bus->ctx, 1);
	flags = bus->ops->byte_begin(bus->ctx);
	for (i = 0; i < 8; i++)
		byte = (byte << 1) | xm_i2c_recv_bit(bus);
	xm_i2c_send_bit(bus, nack ? 1 : 0);
	bus->ops->byte_end(bus->ctx, flags);

	if (stop)
		xm_i2c_bus_stop(bus);
	return byte;
}

/* START, address byte, register address; STOP right after if last */
static int xm_i2c_bus_address(struct xm_i2c_bus *bus,
			      const struct xm_i2c_msg *msg, int last)
{
	int nacks = 0;

	nacks += !xm_i2c_bus_write_byte(bus, 1, 0, msg->dev_addr & 0xff);
	if (msg->reg_addr_bytes == 2)
		nacks += !xm_i2c_bus_write_byte(bus, 0, 0,
						(msg->reg_addr >> 8) & 0xff);
	nacks += !xm_i2c_bus_write_byte(bus, 0, last, msg->reg_addr & 0xff);
	return nacks;
}

int xm_i2c_bus_write_msg(struct xm_i2c_bus *bus, const struct xm_i2c_msg *msg)
{
	int nacks;
	u32 i;

	nacks = xm_i2c_bus_address(bus, msg, msg->len == 0);
	for (i = 0; i < msg->len; i++)
		nacks += !xm_i2c_bus_write_byte(bus, 0, i + 1 == msg->len,
						msg->data[i]);
	if (msg->delay_us && msg->delay_us < XM_I2C_WRITE_DELAY_MAX)
		bus->ops->delay_us(bus->ctx, msg->delay_us);
	return nacks;
}

int xm_i2c_bus_read_msg(struct xm_i2c_bus *bus, const struct xm_i2c_msg *msg)
{
	int nacks;
	u32 i;

	nacks = xm_i2c_bus_address(bus, msg, msg->len == 0);
	if (msg->len) {
		nacks += !xm_i2c_bus_write_byte(bus, 1, 0,
						(msg->dev_addr & 0xff) | 1);
		for (i = 0; i < msg->len; i++) {
			int last = i + 1 == msg->len;

			msg->data[i] = xm_i2c_bus_read_byte(bus, last, last);
		}
	}
	if (msg->delay_us && msg->delay_us < XM_I2C_READ_DELAY_MAX)
		bus->ops->delay_us(bus->ctx, msg->delay_us);
	return nacks;
}

int xm_i2c_bus_poll_ack(struct xm_i2c_bus *bus, u8 addr, u32 timeout_ms)
{
	u64 deadline = bus->ops->now_ms(bus->ctx) + timeout_ms;
	int acked;

	for (;;) {
		acked = xm_i2c_bus_write_byte(bus, 1, 0, addr);
		if (acked || bus->ops->now_ms(bus->ctx) > deadline)
			break;
		bus->ops->yield(bus->ctx);
	}
	xm_i2c_bus_stop(bus);
	return acked ? 0 : -ETIMEDOUT;
}
