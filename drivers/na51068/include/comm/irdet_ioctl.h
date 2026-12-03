/* SPDX-License-Identifier: GPL-2.0 */
/*
 * /dev/nvt_irdet0 user-space ABI of NA51068's IR receiver driver
 * (kdrv_irdet.ko, open_kdrv_irdet). Numbers and layouts follow the NT9832x
 * SDK's GPL headers comm/irdet.h and irdet_ioctl.h (Novatek, 2019). The
 * size field of every number is 4 (the SDK declares them with void * or a
 * pointer type on 32-bit ARM), whatever the driver copies; they are written
 * with uint32_t here so the numbers are the same on any host.
 */
#ifndef _NA51068_IRDET_IOCTL_H
#define _NA51068_IRDET_IOCTL_H

#ifdef __KERNEL__
#include <linux/ioctl.h>
#include <linux/types.h>
#else
#include <sys/ioctl.h>
#include <stdint.h>
#endif

#define IRDET_REG_LIST_NUM	10

struct irdet_reg_info {
	uint32_t addr;			/* offset in the register window, 0x00..0x1C */
	uint32_t value;
};

struct irdet_reg_info_list {
	uint32_t count;			/* 1..10 */
	struct irdet_reg_info list[IRDET_REG_LIST_NUM];
};					/* 84 bytes */

/* IRDET_CONFIG_ID */
enum {
	IRDET_CONFIG_ID_HIGH_TH,	/* pulse threshold, us */
	IRDET_CONFIG_ID_LOW_TH0,	/* header space threshold, us */
	IRDET_CONFIG_ID_LOW_TH1,	/* logic 0/1 space threshold, us */
	IRDET_CONFIG_ID_TIMEOUT_TH,	/* us */
	IRDET_CONFIG_ID_HEADER_DETECT,	/* 0: force detect header, 1: none */
	IRDET_CONFIG_ID_INPUT_INVERSE,
	IRDET_CONFIG_ID_BI_PHASE_SEL,
	IRDET_CONFIG_ID_DATA_ORDER,	/* 0: LSB first, 1: MSB first */
	IRDET_CONFIG_ID_CLK_SRC_SEL,	/* 0: 12 MHz only */
	IRDET_CONFIG_ID_CLK_DIV,	/* 118: 12 MHz / 120 */
	IRDET_CONFIG_ID_DATA_LENGTH,	/* 1..64 bits */
	IRDET_CONFIG_ID_INPUT_CH_SEL,	/* 0..10 */
	IRDET_CONFIG_ID_NUM,
};

struct irdet_config_info {
	uint32_t id;			/* IRDET_CONFIG_ID_* */
	uint32_t value;
};

struct irdet_pattern {
	uint32_t low;			/* bits 31..0 of the frame */
	uint32_t high;			/* bits 63..32 */
};

/* IRDET_INTERRUPT */
#define IRDET_INT		0x01	/* frame received */
#define IRDET_INT_REPEAT	0x02	/* repeat code */
#define IRDET_INT_TIMEOUT	0x04
#define IRDET_INT_ALL		0x07

/* IRDET_PROTOCOL */
enum {
	IRDET_PROTOCOL_NEC,
	IRDET_PROTOCOL_SHARP,
	IRDET_PROTOCOL_RCA,
	IRDET_PROTOCOL_JVC,
	IRDET_PROTOCOL_RC5,
	IRDET_PROTOCOL_NRC17,
	IRDET_PROTOCOL_NUM,
};

#define IRDET_INPUT_CH_NUM	11	/* channel 0..10; 11: not chosen yet */

#define IRDET_IOC_TYPE 'M'
#define IRDET_IOC_START			_IO(IRDET_IOC_TYPE, 1)		/* 0x00004d01, no-op */
#define IRDET_IOC_STOP			_IO(IRDET_IOC_TYPE, 2)		/* 0x00004d02, no-op */
#define IRDET_IOC_READ_REG		_IOWR(IRDET_IOC_TYPE, 3, uint32_t)	/* struct irdet_reg_info */
#define IRDET_IOC_WRITE_REG		_IOWR(IRDET_IOC_TYPE, 4, uint32_t)	/* struct irdet_reg_info */
#define IRDET_IOC_READ_REG_LIST		_IOWR(IRDET_IOC_TYPE, 5, uint32_t)	/* struct irdet_reg_info_list */
#define IRDET_IOC_WRITE_REG_LIST	_IOWR(IRDET_IOC_TYPE, 6, uint32_t)	/* struct irdet_reg_info_list */
#define IRDET_IOC_SET_ENABLE		_IOWR(IRDET_IOC_TYPE, 7, uint32_t)	/* uint32_t 0/1 */
#define IRDET_IOC_SET_CONFIG		_IOWR(IRDET_IOC_TYPE, 8, uint32_t)	/* struct irdet_config_info */
#define IRDET_IOC_SET_INTERRUPT_ENABLE	_IOWR(IRDET_IOC_TYPE, 9, uint32_t)	/* uint32_t IRDET_INT_* */
#define IRDET_IOC_SET_PROTOCOL		_IOWR(IRDET_IOC_TYPE, 10, uint32_t)	/* uint32_t IRDET_PROTOCOL_* */
#define IRDET_IOC_SET_INPUT_CH		_IOWR(IRDET_IOC_TYPE, 11, uint32_t)	/* uint32_t 0..10 */
#define IRDET_IOC_GET_DATA		_IOR(IRDET_IOC_TYPE, 12, uint32_t)	/* struct irdet_pattern, last frame */
#define IRDET_IOC_GET_DATA_WAIT		_IOR(IRDET_IOC_TYPE, 13, uint32_t)	/* next frame, with timeout */
#define IRDET_IOC_SET_DATA_WAIT		_IOWR(IRDET_IOC_TYPE, 14, uint32_t)	/* timeout in ms */
#define IRDET_IOC_GET_DATA_WAIT_BLOCK	_IOR(IRDET_IOC_TYPE, 15, uint32_t)	/* next frame, no timeout */
#define IRDET_IOC_SET_REPEAT_IS_DATA	_IOWR(IRDET_IOC_TYPE, 16, uint32_t)	/* repeat codes wake waiters */

#endif
