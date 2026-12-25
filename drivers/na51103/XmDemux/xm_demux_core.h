/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_XmDemux internals: function-name parsing, control-mask decoding and
 * the request records. Hardware access goes through struct xm_demux_hw so
 * that xm_demux_core.c also runs on the host (tests/xm_demux_test.c).
 */
#ifndef XM_DEMUX_CORE_H
#define XM_DEMUX_CORE_H

#include <xm/xm_demux.h>
#include <xm/xm_pins.h>

/* Novatek pinmux function groups, in PIN_FUNC_* order (plat/top.h) */
#define XM_DEMUX_MUX_FUNCS	13
extern const char *const xm_demux_mux_names[XM_DEMUX_MUX_FUNCS];

/* GPIO pins of all groups (8 + 5 + 32 + 16 + 10 + 36) */
#define XM_DEMUX_GPIO_PINS	107
/* every name XM_DEMUX_GET_INFO can enumerate */
#define XM_DEMUX_MAX_NAMES	(XM_DEMUX_MUX_FUNCS + XM_DEMUX_GPIO_PINS)

/* PAD_PULL values of plat/pad.h */
#define XM_PAD_NONE		0
#define XM_PAD_PULLDOWN		1
#define XM_PAD_PULLUP		2
#define XM_PAD_KEEPER		3

struct xm_demux_pin {
	int group;		/* XM group index */
	int num;		/* pin in group */
	unsigned int pad;	/* PAD_PIN_* id (pull up/down) */
	unsigned int ds;	/* PAD_DS_* id (driving/sink) */
	unsigned int top_reg;	/* TOP GPIO-select register offset */
	unsigned int top_bit;	/* bit in it; 1 = GPIO mode */
	int linux_gpio;
};

/* Pad changes requested by a control mask; -1 = leave alone. */
struct xm_demux_pad_cfg {
	int drive;		/* PAD_DRIVINGSINK level 0..7 */
	int pull[2];		/* PAD_PULL values, applied in this order */
};

struct xm_demux_hw {
	int (*gpio_select)(void *ctx, const struct xm_demux_pin *pin);
	int (*gpio_selected)(void *ctx, const struct xm_demux_pin *pin, u32 *sel);
	int (*mux_set)(void *ctx, int func, u32 config);
	int (*mux_get)(void *ctx, int func, u32 *config);
	int (*pull_set)(void *ctx, unsigned int pad, int pull);
	int (*pull_get)(void *ctx, unsigned int pad, int *pull);
	int (*drive_set)(void *ctx, unsigned int ds, int level);
	int (*drive_get)(void *ctx, unsigned int ds, u32 *level);
	void *ctx;
};

/* "GPIO<g>_<n>" -> pin description. 0 or -EINVAL. */
int xm_demux_parse_gpio(const char *name, struct xm_demux_pin *pin);

/* Pinmux group name (case-insensitive) -> PIN_FUNC index, or -EINVAL. */
int xm_demux_mux_index(const char *name);

void xm_demux_decode_ctrl(u32 ctrl, struct xm_demux_pad_cfg *cfg);

/* Program the pinmux/pads for func_name; 0 or negative. */
int xm_demux_apply(const struct xm_demux_hw *hw, const char *func_name, u32 ctrl);

/* Fill info (all fields) with the current state of name. */
void xm_demux_query(const struct xm_demux_hw *hw, const char *name,
		    struct xm_demux_func_info *info);

/* true if name contains '*' or '?' */
int xm_demux_is_pattern(const char *name);

/*
 * Collect up to max function names matching pattern into names[]:
 * the pinmux groups first, then GPIO0_0 ... GPIO5_35. Returns the count.
 */
int xm_demux_enumerate(const char *pattern, char (*names)[XM_DEMUX_NAME_LEN],
		       int max);

/* A recorded request. */
struct xm_demux_node {
	struct list_head list;
	struct xm_demux_request req;	/* NUL-terminated copies */
	int fixed;
	int tgid;
	int pid;
	char comm[16];
};

/* Record for (name, owner), both compared case-insensitively, or NULL. */
struct xm_demux_node *xm_demux_find(struct list_head *head, const char *name,
				    const char *owner);
/* First record for name with any owner, or NULL. */
struct xm_demux_node *xm_demux_find_name(struct list_head *head,
					 const char *name);

#endif /* XM_DEMUX_CORE_H */
