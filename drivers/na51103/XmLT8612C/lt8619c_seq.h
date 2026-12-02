/* SPDX-License-Identifier: GPL-2.0 */
/*
 * LT8619C HDMI receiver and NVP6201 encoder register data for
 * open_XmLT8612C, host-testable. The sequences are the vendor's (hardware
 * data); see docs/board-peripherals.md for what is known about them.
 *
 * Both chips select a register page by writing the page number to 0xff.
 */
#ifndef LT8619C_SEQ_H
#define LT8619C_SEQ_H

#ifndef HOST_TEST
#include <linux/types.h>
#endif

enum lt_op {
	LT_WR,		/* reg = val */
	LT_RMW,		/* reg = (reg & mask) | val */
	LT_MS,		/* sleep val milliseconds */
};

struct lt_step {
	u8 op;
	u8 reg;
	u8 val;
	u8 mask;
};

#define LT8619C_PAGE		0xff
#define LT8619C_CHIP_ID0	0x16	/* page 0x60 reg 0x00 */
#define LT8619C_CHIP_ID1	0x04	/* page 0x60 reg 0x01 */

/* EDID presented on the HDMI input: 256 bytes, block 0 preferring 1080p30. */
#define LT8619C_EDID_LEN	256
extern const u8 lt8619c_edid[LT8619C_EDID_LEN];

/* RX/BT.1120 output set-up after reset (vendor LT8619C_RXInit). */
extern const struct lt_step lt8619c_rx_init[];
extern const unsigned int lt8619c_rx_init_len;

/* I2S 2-channel audio output. */
extern const struct lt_step lt8619c_audio_i2s[];
extern const unsigned int lt8619c_audio_i2s_len;

/* Run when the TMDS clock first shows up: PLL and RX resets. */
extern const struct lt_step lt8619c_clk_detected[];
extern const unsigned int lt8619c_clk_detected_len;

/* Receiver EQ tables found in the vendor module but never used by it. */
extern const struct lt_step lt8619c_eq_unused[];
extern const unsigned int lt8619c_eq_unused_len;

/* Input timing as measured by the receiver (page 0x60 0x10..0x24). */
struct lt8619c_timing {
	u16 h_active, v_active;
	u16 h_total, v_total;
	u16 h_sync, v_sync;
	u16 h_bp, v_bp;
	u8 h_pol, v_pol;	/* 1 = positive */
};

/* HDMI AVI fields as the receiver reports them (page 0x80, masked). */
#define LT_CS_RGB		0x00	/* 0x71 & 0x60 */
#define LT_CS_YCBCR422		0x20
#define LT_CS_YCBCR444		0x40
#define LT_COLORIMETRY_601	0x40	/* 0x72 & 0xc0 */
#define LT_COLORIMETRY_709	0x80
#define LT_QUANT_LIMITED	0x04	/* 0x73 & 0x0c */
#define LT_QUANT_FULL		0x08

/*
 * Colour-space converter for the BT.1120 output: values of page 0x60
 * registers 0x52 and 0x53 for the input colour space. Returns 0 if they
 * are to be written, -1 if the vendor left them alone (colour space 0x60).
 */
int lt8619c_csc(u8 colorspace, u8 quant, u8 colorimetry, u8 *r52, u8 *r53);

/*
 * BT.1120 output timing registers (page 0x60 0x60..0x6c) for a measured
 * input. Field-based inputs (DVI 1920x540/1440x240/1440x288, HDMI VICs
 * 5-7, 10, 11, 20-22, 25, 26) are flagged interlaced and get frame values.
 * r60_old: current value of register 0x60. Fills out[] with LT_WR steps,
 * at most LT8619C_BT_REGS_MAX, and returns how many.
 */
#define LT8619C_BT_REGS_MAX	13
unsigned int lt8619c_bt_regs(const struct lt8619c_timing *t, int hdmi,
			     u8 vic, u8 r60_old, struct lt_step *out);

/*
 * NVP6201 start-up for output format fmt (0..3; the vendor only uses 0).
 * Fills out[] (at most NVP6201_SEQ_MAX) and returns the number of steps,
 * 0 for an unknown format.
 */
#define NVP6201_SEQ_MAX		128
#define NVP6201_ADDR		0x66	/* 8-bit, module parameter nvp_I2CADR */
unsigned int nvp6201_init_seq(unsigned int fmt, struct lt_step *out);

#endif /* LT8619C_SEQ_H */
