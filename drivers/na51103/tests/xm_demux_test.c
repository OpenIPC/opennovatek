// SPDX-License-Identifier: GPL-2.0
/*
 * Host tests for open_XmDemux: name parsing, control masks, programming
 * a simulated TOP/PAD block, state queries, wildcard enumeration and the
 * request records.
 */
#include "host.h"
#include <errno.h>
#include <stddef.h>

/* --- the few kernel list helpers xm_demux_core.c uses ---------------- */
struct list_head {
	struct list_head *next, *prev;
};
#define LIST_HEAD_INIT(name) { &(name), &(name) }
#define container_of(ptr, type, member) \
	((type *)((char *)(ptr) - offsetof(type, member)))
#define list_entry(ptr, type, member) container_of(ptr, type, member)
#define list_for_each_entry(pos, head, member) \
	for (pos = list_entry((head)->next, __typeof__(*pos), member); \
	     &pos->member != (head); \
	     pos = list_entry(pos->member.next, __typeof__(*pos), member))
static void list_add_tail(struct list_head *n, struct list_head *head)
{
	n->prev = head->prev;
	n->next = head;
	head->prev->next = n;
	head->prev = n;
}

#include "../XmCommon/xm_common_str.c"
#include "../XmDemux/xm_demux_core.c"

/* --- simulated hardware ------------------------------------------------ */
static u32 sim_top[0x100 / 4];		/* TOP 0x00..0xff */
static int sim_pull[0x200];		/* by PAD_PIN id */
static u32 sim_drive[0x600];		/* by PAD_DS id */
static u32 sim_mux[XM_DEMUX_MUX_FUNCS];
static int sim_pull_writes;

static int sim_gpio_select(void *ctx, const struct xm_demux_pin *pin)
{
	(void)ctx;
	sim_top[pin->top_reg / 4] |= 1u << pin->top_bit;
	return 0;
}

static int sim_gpio_selected(void *ctx, const struct xm_demux_pin *pin, u32 *sel)
{
	(void)ctx;
	*sel = (sim_top[pin->top_reg / 4] >> pin->top_bit) & 1;
	return 0;
}

static int sim_mux_set(void *ctx, int func, u32 config)
{
	(void)ctx;
	sim_mux[func] = config;
	return 0;
}

static int sim_mux_get(void *ctx, int func, u32 *config)
{
	(void)ctx;
	*config = sim_mux[func];
	return 0;
}

static int sim_pull_set(void *ctx, unsigned int pad, int pull)
{
	(void)ctx;
	sim_pull[pad] = pull;
	sim_pull_writes++;
	return 0;
}

static int sim_pull_get(void *ctx, unsigned int pad, int *pull)
{
	(void)ctx;
	*pull = sim_pull[pad];
	return 0;
}

static int sim_drive_set(void *ctx, unsigned int ds, int level)
{
	(void)ctx;
	sim_drive[ds] = level;
	return 0;
}

static int sim_drive_get(void *ctx, unsigned int ds, u32 *level)
{
	(void)ctx;
	*level = sim_drive[ds];
	return 0;
}

static const struct xm_demux_hw sim_hw = {
	.gpio_select	= sim_gpio_select,
	.gpio_selected	= sim_gpio_selected,
	.mux_set	= sim_mux_set,
	.mux_get	= sim_mux_get,
	.pull_set	= sim_pull_set,
	.pull_get	= sim_pull_get,
	.drive_set	= sim_drive_set,
	.drive_get	= sim_drive_get,
};

/* --- tests --------------------------------------------------------------- */

static void check_pin(const char *name, unsigned int pad, unsigned int ds,
		      unsigned int top_reg, unsigned int top_bit, int gpio)
{
	struct xm_demux_pin pin;

	CHECK_EQ(xm_demux_parse_gpio(name, &pin), 0);
	CHECK_EQ(pin.pad, pad);
	CHECK_EQ(pin.ds, ds);
	CHECK_EQ(pin.top_reg, top_reg);
	CHECK_EQ(pin.top_bit, top_bit);
	CHECK_EQ(pin.linux_gpio, gpio);
}

static void test_parse(void)
{
	struct xm_demux_pin pin;

	/* PAD ids as in the vendor's tables and plat/pad.h */
	check_pin("GPIO0_0", 0x000, 0x280, 0xa0, 0, 0x00);
	check_pin("GPIO0_7", 0x00e, 0x29c, 0xa0, 7, 0x07);
	check_pin("GPIO1_4", 0x028, 0x2d0, 0xa4, 4, 0x24);
	check_pin("GPIO2_31", 0x07e, 0x37c, 0xa8, 31, 0x5f);
	check_pin("GPIO3_15", 0x11e, 0x4bc, 0xb0, 15, 0x6f);
	check_pin("GPIO4_9", 0x0d2, 0x424, 0xb4, 9, 0x89);
	check_pin("GPIO5_31", 0x17e, 0x57c, 0xc0, 31, 0xbf);
	check_pin("GPIO5_32", 0x180, 0x580, 0xc4, 0, 0xc0);
	check_pin("GPIO5_35", 0x186, 0x58c, 0xc4, 3, 0xc3);
	check_pin("gpio3_0", 0x100, 0x480, 0xb0, 0, 0x60);

	CHECK_EQ(xm_demux_parse_gpio("GPIO0_8", &pin), -EINVAL);
	CHECK_EQ(xm_demux_parse_gpio("GPIO1_5", &pin), -EINVAL);
	CHECK_EQ(xm_demux_parse_gpio("GPIO6_0", &pin), -EINVAL);
	CHECK_EQ(xm_demux_parse_gpio("GPIOx", &pin), -EINVAL);
	CHECK_EQ(xm_demux_parse_gpio("UART", &pin), -EINVAL);

	CHECK_EQ(xm_demux_mux_index("UART"), 0);
	CHECK_EQ(xm_demux_mux_index("i2c"), 1);
	CHECK_EQ(xm_demux_mux_index("VCAPINT"), 12);
	CHECK_EQ(xm_demux_mux_index("UART2"), -EINVAL);
}

static void test_decode(void)
{
	struct xm_demux_pad_cfg c;

	xm_demux_decode_ctrl(0, &c);
	CHECK_EQ(c.drive, -1);
	CHECK_EQ(c.pull[0], -1);
	CHECK_EQ(c.pull[1], -1);

	xm_demux_decode_ctrl(XM_DEMUX_CTRL_DRIVE(0), &c);
	CHECK_EQ(c.drive, 0);
	xm_demux_decode_ctrl(0x300, &c);
	CHECK_EQ(c.drive, 2);
	xm_demux_decode_ctrl(0x800, &c);
	CHECK_EQ(c.drive, 7);
	xm_demux_decode_ctrl(0x900, &c);	/* 9..15: no drive change */
	CHECK_EQ(c.drive, -1);

	xm_demux_decode_ctrl(XM_DEMUX_CTRL_UP, &c);
	CHECK_EQ(c.pull[0], XM_PAD_PULLUP);
	CHECK_EQ(c.pull[1], -1);
	xm_demux_decode_ctrl(XM_DEMUX_CTRL_UP | XM_DEMUX_CTRL_UPDIS, &c);
	CHECK_EQ(c.pull[0], XM_PAD_KEEPER);
	xm_demux_decode_ctrl(XM_DEMUX_CTRL_DOWN, &c);
	CHECK_EQ(c.pull[0], -1);
	CHECK_EQ(c.pull[1], XM_PAD_PULLDOWN);

	/* XmPse's I2C pins: up | downdis | fast -> pull-up, then keeper */
	xm_demux_decode_ctrl(0x19000, &c);
	CHECK_EQ(c.drive, -1);
	CHECK_EQ(c.pull[0], XM_PAD_PULLUP);
	CHECK_EQ(c.pull[1], XM_PAD_KEEPER);
}

static void test_apply_query(void)
{
	struct xm_demux_func_info info;

	sim_top[0xb0 / 4] = 0x1;	/* E0 already GPIO */
	CHECK_EQ(xm_demux_apply(&sim_hw, "GPIO3_15", XM_DEMUX_CTRL_DRIVE(2) | XM_DEMUX_CTRL_UP), 0);
	CHECK_EQ(sim_top[0xb0 / 4], 0x8001);
	CHECK_EQ(sim_drive[0x4bc], 2);
	CHECK_EQ(sim_pull[0x11e], XM_PAD_PULLUP);

	xm_demux_query(&sim_hw, "GPIO3_15", &info);
	CHECK_EQ(info.id, -1);
	CHECK_EQ(info.state, XM_DEMUX_STATE_GPIO | (2 << 4) | XM_DEMUX_STATE_PULLUP);
	CHECK(!strcmp(info.desc, "GPIO3_15"));
	CHECK_EQ(info.reserved, 0);

	/* no control bits: only the GPIO-select bit changes */
	sim_pull_writes = 0;
	CHECK_EQ(xm_demux_apply(&sim_hw, "GPIO0_1", 0), 0);
	CHECK_EQ(sim_pull_writes, 0);
	CHECK_EQ(sim_top[0xa0 / 4], 0x2);

	/* a pin in function mode */
	sim_pull[0x004] = XM_PAD_PULLDOWN;
	sim_drive[0x288] = 1;
	xm_demux_query(&sim_hw, "GPIO0_2", &info);
	CHECK(!strcmp(info.desc, "NOT_GPIO"));
	CHECK_EQ(info.state, (1 << 4) | XM_DEMUX_STATE_PULLDOWN);

	/* both pull steps are written, the last one wins */
	sim_pull_writes = 0;
	CHECK_EQ(xm_demux_apply(&sim_hw, "GPIO5_35", 0x19000), 0);
	CHECK_EQ(sim_pull_writes, 2);
	CHECK_EQ(sim_pull[0x186], XM_PAD_KEEPER);
	CHECK_EQ(sim_top[0xc4 / 4], 0x8);

	/* function groups */
	CHECK_EQ(xm_demux_apply(&sim_hw, "UART:0x1|0x10", 0), 0);
	CHECK_EQ(sim_mux[0], 0x11);
	CHECK_EQ(xm_demux_apply(&sim_hw, "pwm:3", 0), 0);
	CHECK_EQ(sim_mux[11], 3);
	xm_demux_query(&sim_hw, "PWM", &info);
	CHECK_EQ(info.state, 3);
	CHECK(!strcmp(info.desc, "'Refer to top.h'"));

	CHECK_EQ(xm_demux_apply(&sim_hw, "FOO:1", 0), -EINVAL);
	CHECK_EQ(xm_demux_apply(&sim_hw, "UART", 0), -EINVAL);
	CHECK_EQ(xm_demux_apply(&sim_hw, "GPIO9_1", 0), -EINVAL);
	CHECK_EQ(xm_demux_apply(&sim_hw, "GPIO1", 0), -EINVAL);

	/* unknown names: id -1, name echoed, state 0 */
	xm_demux_query(&sim_hw, "BOGUS", &info);
	CHECK_EQ(info.state, 0);
	CHECK(!strcmp(info.desc, "BOGUS"));
}

static char names[XM_DEMUX_MAX_NAMES][XM_DEMUX_NAME_LEN];

static void test_enumerate(void)
{
	int n;

	CHECK_EQ(XM_DEMUX_MAX_NAMES, 120);
	n = xm_demux_enumerate("*", names, XM_DEMUX_MAX_NAMES);
	CHECK_EQ(n, 120);
	CHECK(!strcmp(names[0], "UART"));
	CHECK(!strcmp(names[12], "VCAPINT"));
	CHECK(!strcmp(names[13], "GPIO0_0"));
	CHECK(!strcmp(names[119], "GPIO5_35"));

	n = xm_demux_enumerate("GPIO3_*", names, XM_DEMUX_MAX_NAMES);
	CHECK_EQ(n, 16);
	CHECK(!strcmp(names[0], "GPIO3_0"));
	CHECK(!strcmp(names[15], "GPIO3_15"));

	/* two-digit pins: P 10..31, E 10..15, S 10..35 */
	CHECK_EQ(xm_demux_enumerate("GPIO?_1?", names, XM_DEMUX_MAX_NAMES), 10 + 6 + 10);
	CHECK_EQ(xm_demux_enumerate("GPIO?_??", names, XM_DEMUX_MAX_NAMES), 22 + 6 + 26);
	CHECK_EQ(xm_demux_enumerate("VCAP*", names, XM_DEMUX_MAX_NAMES), 2);
	CHECK_EQ(xm_demux_enumerate("*", names, 5), 5);
	CHECK(!strcmp(names[4], "EXTCLK"));
	CHECK_EQ(xm_demux_enumerate("NOPE*", names, XM_DEMUX_MAX_NAMES), 0);

	CHECK(xm_demux_is_pattern("GPIO*"));
	CHECK(xm_demux_is_pattern("GPIO?_1"));
	CHECK(!xm_demux_is_pattern("GPIO3_1"));
}

static void test_records(void)
{
	struct list_head head = LIST_HEAD_INIT(head);
	struct xm_demux_node a, b, c;

	memset(&a, 0, sizeof(a));
	memset(&b, 0, sizeof(b));
	memset(&c, 0, sizeof(c));
	strcpy(a.req.func_name, "GPIO3_15");
	strcpy(a.req.owner, "Sofia");
	strcpy(b.req.func_name, "GPIO3_15");
	strcpy(b.req.owner, "XmGpio_Demux");
	strcpy(c.req.func_name, "UART:0x1");
	strcpy(c.req.owner, "");

	CHECK(xm_demux_find(&head, "GPIO3_15", "Sofia") == NULL);
	CHECK(xm_demux_find_name(&head, "GPIO3_15") == NULL);
	list_add_tail(&a.list, &head);
	list_add_tail(&b.list, &head);
	list_add_tail(&c.list, &head);

	CHECK(xm_demux_find(&head, "GPIO3_15", "Sofia") == &a);
	CHECK(xm_demux_find(&head, "gpio3_15", "SOFIA") == &a);
	CHECK(xm_demux_find(&head, "GPIO3_15", "xmgpio_demux") == &b);
	CHECK(xm_demux_find(&head, "GPIO3_15", "Other") == NULL);
	CHECK(xm_demux_find(&head, "UART:0x1", "") == &c);
	CHECK(xm_demux_find_name(&head, "GPIO3_15") == &a);
	CHECK(xm_demux_find_name(&head, "GPIO3_14") == NULL);
}

int main(void)
{
	test_parse();
	test_decode();
	test_apply_query();
	test_enumerate();
	test_records();
	TEST_DONE();
}
