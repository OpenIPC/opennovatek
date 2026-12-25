/* SPDX-License-Identifier: GPL-2.0 */
/*
 * /dev/kflow_osg on NA51068 (vendor kflow_videoosg/kflow_osg.ko 0.0.009,
 * 0.0.007 on AHB88N04R-LM): NA51103's commands (osg_ioctl.h: windows,
 * masks, tables, HW spec, same numbers and sizes) except driver init,
 * which is the SDK's IOCTL_OSG_INIT_DRIVER (command 1, 32 bytes) and no
 * uninit command. The structure is restated from the NT9832x SDK's GPL
 * k_flow/include/kflow_videoosg/osg_ioctl.h (Novatek); the exported
 * osg_module_init() takes it too. Plain C: kernel, tools and host tests.
 */
#ifndef _NA51068_KFLOW_VIDEOOSG_OSG_IOCTL68_H_
#define _NA51068_KFLOW_VIDEOOSG_OSG_IOCTL68_H_

#include <kflow_videoosg/osg_ioctl.h>

struct init_drv_parameter_t {
	unsigned int idn;
	unsigned int mem;
	unsigned int max_pattern_width;
	unsigned int max_pattern_height;
	unsigned int max_minor;
	unsigned int target_img_fmt;
	unsigned int max_win;
};

struct osg_init_drv_parameter_t {
	int parameter_size;		/* must be 32 */
	struct init_drv_parameter_t osg_driver_parameter;
};

#define IOCTL_OSG_INIT_DRIVER	_VOS_IOWR(OSG_IOC_MAGIC, 1, struct osg_init_drv_parameter_t)	/* 0xc0204b01 */

/* the commands the NA51068 module knows (anything else: -EFAULT) */
static inline int osg68_cmd_known(unsigned int cmd)
{
	switch (cmd) {
	case IOCTL_OSG_INIT_DRIVER:
	case IOCTL_OSG_SET_MULTI_WINDOW:
	case IOCTL_OSG_SET_MULTI_MASK:
	case IOCTL_OSG_SET_GRAPH_PALETTE_TABLE:
	case IOCTL_OSG_SET_GRAPH_COLORKEY_TABLE:
	case IOCTL_OSG_SET_MASK_PALETTE_TABLE:
	case IOCTL_OSG_GET_MULTI_WINDOW:
	case IOCTL_OSG_GET_MULTI_MASK:
	case IOCTL_OSG_GET_GRAPH_PALETTE_TABLE:
	case IOCTL_OSG_GET_GRAPH_COLORKEY_TABLE:
	case IOCTL_OSG_GET_MASK_PALETTE_TABLE:
	case IOCTL_OSG_GET_HW_SPEC_INFO:
	case IOCTL_OSG_GET_HW_SPEC_ROT:
		return 1;
	}
	return 0;
}

/* the module parameters an init structure sets */
struct osg68_params {
	unsigned int idn, mem, max_pattern_width, max_pattern_height;
	unsigned int max_minor, target_img_fmt, max_win;
};

/*
 * osg_module_init(p) on NA51068: NULL keeps the parameters; otherwise
 * parameter_size must be 32 and every field replaces its parameter (as
 * the vendor: zeros too). Returns 0, or -1 for a wrong size.
 */
static inline int osg68_init_apply(const struct osg_init_drv_parameter_t *p,
				   struct osg68_params *o)
{
	if (!p)
		return 0;
	if (p->parameter_size != (int)sizeof(*p))
		return -1;
	o->idn = p->osg_driver_parameter.idn;
	o->mem = p->osg_driver_parameter.mem;
	o->max_pattern_width = p->osg_driver_parameter.max_pattern_width;
	o->max_pattern_height = p->osg_driver_parameter.max_pattern_height;
	o->max_minor = p->osg_driver_parameter.max_minor;
	o->target_img_fmt = p->osg_driver_parameter.target_img_fmt;
	o->max_win = p->osg_driver_parameter.max_win;
	return 0;
}

#ifdef __KERNEL__
int osg_module_init(void *param);	/* struct osg_init_drv_parameter_t * or NULL */
int osg_module_set(unsigned int cmd, unsigned long arg);
#endif

#endif
