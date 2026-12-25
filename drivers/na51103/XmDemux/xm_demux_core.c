// SPDX-License-Identifier: GPL-2.0
/*
 * open_XmDemux: hardware-independent part. Also built on the host by
 * tests/xm_demux_test.c, which provides list_head, the error codes and
 * the XmComm_* helpers before including this file.
 */
#ifndef HOST_TEST
#include <linux/errno.h>
#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/string.h>
#include <xm/xm_common.h>
#endif

#include "xm_demux_core.h"

const char *const xm_demux_mux_names[XM_DEMUX_MUX_FUNCS] = {
	"UART", "I2C", "SDIO", "SPI", "EXTCLK", "SSP", "LCD",
	"REMOTE", "VCAP", "ETH", "MISC", "PWM", "VCAPINT",
};

int xm_demux_parse_gpio(const char *name, struct xm_demux_pin *pin)
{
	const struct xm_gpio_group *grp;
	int group, num;

	if (XmComm_Gpio_getGroupAndNum(name, &group, &num))
		return -EINVAL;
	if (xm_gpio_to_linux(group, num) < 0)
		return -EINVAL;

	grp = &xm_gpio_groups[group];
	pin->group = group;
	pin->num = num;
	pin->pad = grp->pad_base + 2 * num;
	pin->ds = grp->ds_base + 4 * num;
	pin->top_reg = grp->top_sel + 4 * (num / 32);
	pin->top_bit = num % 32;
	pin->linux_gpio = grp->linux_base + num;
	return 0;
}

int xm_demux_mux_index(const char *name)
{
	int i;

	for (i = 0; i < XM_DEMUX_MUX_FUNCS; i++)
		if (!strcasecmp(name, xm_demux_mux_names[i]))
			return i;
	return -EINVAL;
}

/*
 * Bits 8..11: drive level + 1. Pulls as the vendor applied them: first
 * "up" (pull-up) overridden by "updis" (keeper), then "down" (pull-down)
 * overridden by "downdis" (keeper); each step that is set is written.
 */
void xm_demux_decode_ctrl(u32 ctrl, struct xm_demux_pad_cfg *cfg)
{
	u32 drive = (ctrl & XM_DEMUX_CTRL_DRIVE_MASK) >> XM_DEMUX_CTRL_DRIVE_SHIFT;

	cfg->drive = (drive >= 1 && drive <= 8) ? (int)drive - 1 : -1;

	cfg->pull[0] = -1;
	if (ctrl & XM_DEMUX_CTRL_UP)
		cfg->pull[0] = XM_PAD_PULLUP;
	if (ctrl & XM_DEMUX_CTRL_UPDIS)
		cfg->pull[0] = XM_PAD_KEEPER;

	cfg->pull[1] = -1;
	if (ctrl & XM_DEMUX_CTRL_DOWN)
		cfg->pull[1] = XM_PAD_PULLDOWN;
	if (ctrl & XM_DEMUX_CTRL_DOWNDIS)
		cfg->pull[1] = XM_PAD_KEEPER;
}

static int xm_demux_has_gpio_prefix(const char *name)
{
	return !strncasecmp(name, "GPIO", 4);
}

static int xm_demux_apply_gpio(const struct xm_demux_hw *hw,
			       const char *name, u32 ctrl)
{
	struct xm_demux_pad_cfg cfg;
	struct xm_demux_pin pin;
	int ret, i;

	ret = xm_demux_parse_gpio(name, &pin);
	if (ret)
		return ret;

	xm_demux_decode_ctrl(ctrl, &cfg);
	if (cfg.drive >= 0) {
		ret = hw->drive_set(hw->ctx, pin.ds, cfg.drive);
		if (ret)
			return ret;
	}
	for (i = 0; i < 2; i++) {
		if (cfg.pull[i] < 0)
			continue;
		ret = hw->pull_set(hw->ctx, pin.pad, cfg.pull[i]);
		if (ret)
			return ret;
	}
	return hw->gpio_select(hw->ctx, &pin);
}

static int xm_demux_apply_mux(const struct xm_demux_hw *hw, const char *name)
{
	char buf[XM_DEMUX_NAME_LEN];
	char *func, *cfg;
	int idx;

	strncpy(buf, name, sizeof(buf) - 1);
	buf[sizeof(buf) - 1] = '\0';
	if (XmComm_String_separate2Str(buf, ":", &func, &cfg))
		return -EINVAL;
	idx = xm_demux_mux_index(func);
	if (idx < 0)
		return idx;
	return hw->mux_set(hw->ctx, idx, XmComm_String_orU32(cfg, "|"));
}

int xm_demux_apply(const struct xm_demux_hw *hw, const char *func_name, u32 ctrl)
{
	if (xm_demux_has_gpio_prefix(func_name))
		return xm_demux_apply_gpio(hw, func_name, ctrl);
	return xm_demux_apply_mux(hw, func_name);
}

static void xm_demux_set_desc(struct xm_demux_func_info *info, const char *s)
{
	strncpy(info->desc, s, sizeof(info->desc) - 1);
	info->desc[sizeof(info->desc) - 1] = '\0';
}

void xm_demux_query(const struct xm_demux_hw *hw, const char *name,
		    struct xm_demux_func_info *info)
{
	struct xm_demux_pin pin;
	u32 sel, level, config;
	int pull, idx;

	memset(info, 0, sizeof(*info));
	info->id = -1;
	xm_demux_set_desc(info, name);

	if (!xm_demux_has_gpio_prefix(name)) {
		idx = xm_demux_mux_index(name);
		if (idx < 0 || hw->mux_get(hw->ctx, idx, &config))
			return;
		info->state = config;
		xm_demux_set_desc(info, "'Refer to top.h'");
		return;
	}

	if (xm_demux_parse_gpio(name, &pin) ||
	    hw->gpio_selected(hw->ctx, &pin, &sel))
		return;
	if (!sel)
		xm_demux_set_desc(info, "NOT_GPIO");
	info->state |= sel ? XM_DEMUX_STATE_GPIO : 0;

	if (!hw->pull_get(hw->ctx, pin.pad, &pull)) {
		if (pull == XM_PAD_PULLUP)
			info->state |= XM_DEMUX_STATE_PULLUP;
		else if (pull == XM_PAD_PULLDOWN)
			info->state |= XM_DEMUX_STATE_PULLDOWN;
	}
	if (!hw->drive_get(hw->ctx, pin.ds, &level))
		info->state |= (level << XM_DEMUX_STATE_DRIVE_SHIFT) &
			       XM_DEMUX_STATE_DRIVE_MASK;
}

int xm_demux_is_pattern(const char *name)
{
	return strchr(name, '*') || strchr(name, '?');
}

int xm_demux_enumerate(const char *pattern, char (*names)[XM_DEMUX_NAME_LEN],
		       int max)
{
	char name[XM_DEMUX_NAME_LEN];
	int n = 0, i, g, p;

	for (i = 0; i < XM_DEMUX_MUX_FUNCS && n < max; i++) {
		if (XmComm_String_isMatched(xm_demux_mux_names[i], pattern))
			strcpy(names[n++], xm_demux_mux_names[i]);
	}
	for (g = 0; g < XM_GPIO_GROUPS; g++) {
		for (p = 0; p < xm_gpio_groups[g].count && n < max; p++) {
			snprintf(name, sizeof(name), "GPIO%d_%d", g, p);
			if (XmComm_String_isMatched(name, pattern))
				strcpy(names[n++], name);
		}
	}
	return n;
}

struct xm_demux_node *xm_demux_find(struct list_head *head, const char *name,
				    const char *owner)
{
	struct xm_demux_node *node;

	list_for_each_entry(node, head, list)
		if (!strcasecmp(node->req.func_name, name) &&
		    !strcasecmp(node->req.owner, owner))
			return node;
	return NULL;
}

struct xm_demux_node *xm_demux_find_name(struct list_head *head,
					 const char *name)
{
	struct xm_demux_node *node;

	list_for_each_entry(node, head, list)
		if (!strcasecmp(node->req.func_name, name))
			return node;
	return NULL;
}
