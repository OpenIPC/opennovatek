// SPDX-License-Identifier: GPL-2.0
/*
 * Shared with NA51103 (windows, masks, tables, em jobs, the engine jobs),
 * with NA51068's driver init in front: IOCTL_OSG_INIT_DRIVER (command 1,
 * 32 bytes) instead of NA51103's init/uninit commands, the same structure
 * for the exported osg_module_init(), the vendor's module parameters
 * (ioctl_workbuf_graph/mask, mem, idn, max_total_cam_ch, debug_level) and
 * pattern defaults (720 x 480), -EFAULT for an unknown command, and the
 * rotation work buffer from dma_alloc_coherent(). Windows are drawn from
 * the highest index down (masks and mosaics, then graphics), as the vendor.
 * include/kflow_videoosg/osg_ioctl68.h has the ABI.
 */
#include <linux/fs.h>
#include <linux/dma-mapping.h>

/*
 * The rotation work buffer: dma_alloc_coherent(), as the vendor's module
 * (the boards' trees have no CMA area for vos_mem_alloc_contiguous()).
 */
#define OSG_ROT_ALLOC_ELSEWHERE
static void *osg68_rot_va;
static dma_addr_t osg68_rot_pa;
static size_t osg68_rot_size;

static u32 osg_rot_alloc(u32 size)
{
	osg68_rot_va = dma_alloc_coherent(NULL, size, &osg68_rot_pa, GFP_KERNEL);
	if (!osg68_rot_va)
		return 0;
	osg68_rot_size = size;
	return (u32)osg68_rot_pa;
}

static void osg_rot_free(void)
{
	if (osg68_rot_va)
		dma_free_coherent(NULL, osg68_rot_size, osg68_rot_va, osg68_rot_pa);
	osg68_rot_va = NULL;
}

static long osg68_ioctl(struct file *f, unsigned int cmd, unsigned long arg);
#define OSG_IOCTL_ENTRY		osg68_ioctl
#define OSG_INIT_SET_ELSEWHERE
#define OSG_DRAW_DESCENDING	1	/* the vendor's order: highest index first */
#define OSG_DEF_PATTERN_W	720
#define OSG_DEF_PATTERN_H	480
#define osg_module_init		osg_module_init103
#define osg_module_set		osg_module_set103
#include "../../na51103/kflow_osg/osg_main.c"
#undef osg_module_init
#undef osg_module_set
#include <kflow_videoosg/osg_ioctl68.h>

/* the vendor's parameters that the shared code has no use for */
static unsigned int ioctl_workbuf_graph = 3;
module_param(ioctl_workbuf_graph, uint, 0444);
MODULE_PARM_DESC(ioctl_workbuf_graph, "ioctl working buffer num (graph)");
static unsigned int ioctl_workbuf_mask = 3;
module_param(ioctl_workbuf_mask, uint, 0444);
MODULE_PARM_DESC(ioctl_workbuf_mask, "ioctl working buffer num (mask)");
static unsigned int mem;
module_param(mem, uint, 0444);
MODULE_PARM_DESC(mem, "total memory size for all channel");
static unsigned int idn;
module_param(idn, uint, 0444);
MODULE_PARM_DESC(idn, "index number");
static short max_total_cam_ch;
module_param(max_total_cam_ch, short, 0444);
MODULE_PARM_DESC(max_total_cam_ch, "maximum real allocated memory camera channel number");
module_param_named(debug_level, osg_dbg, int, 0644);
MODULE_PARM_DESC(debug_level, "Debug message level");

int osg_module_init(void *param)
{
	struct osg68_params o;
	int ret;

	mutex_lock(&osg_init_lock);
	ret = osg_inited ? 1 : 0;
	if (!ret) {
		o.idn = idn;
		o.mem = mem;
		o.max_pattern_width = max_pattern_width;
		o.max_pattern_height = max_pattern_height;
		o.max_minor = max_minor_num;
		o.target_img_fmt = target_img_fmt;
		o.max_win = max_win;
		ret = osg68_init_apply(param, &o) ? -1 : 0;
		if (ret)
			flow_err("parameter size %d, expected 32\n", *(int *)param);
		else if (param) {
			idn = o.idn;
			mem = o.mem;
			max_pattern_width = o.max_pattern_width;
			max_pattern_height = o.max_pattern_height;
			max_minor_num = (short)o.max_minor;
			target_img_fmt = o.target_img_fmt;
			max_win = (short)o.max_win;
		}
	}
	mutex_unlock(&osg_init_lock);
	if (ret)
		return ret > 0 ? 0 : ret;
	return osg_module_init103(NULL);
}
EXPORT_SYMBOL(osg_module_init);

int osg_module_set(unsigned int cmd, unsigned long arg)
{
	if (cmd == IOCTL_OSG_INIT_DRIVER)
		return osg_module_init((void *)arg);
	if (!osg68_cmd_known(cmd)) {
		flow_err("command 0x%08x\n", cmd);
		return -1;
	}
	return osg_module_set103(cmd, arg);
}
EXPORT_SYMBOL(osg_module_set);

static long osg68_ioctl(struct file *f, unsigned int cmd, unsigned long arg)
{
	struct osg_init_drv_parameter_t p;

	if (cmd == IOCTL_OSG_INIT_DRIVER) {
		if (copy_from_user(&p, (void __user *)arg, sizeof(p)))
			return -1;
		return osg_module_init(&p);
	}
	if (!osg68_cmd_known(cmd)) {
		flow_err("unknown ioctl 0x%08x\n", cmd);
		return -EFAULT;
	}
	return osg_ioctl(f, cmd, arg);
}

static_assert(sizeof(struct osg_init_drv_parameter_t) == 32);
static_assert(IOCTL_OSG_INIT_DRIVER == 0xc0204b01);
