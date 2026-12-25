/* SPDX-License-Identifier: GPL-2.0 */
/* open_kdrv_osg internals shared by osg_main.c and osg_kdrv.c */
#ifndef KDRV_OSG_INT_H
#define KDRV_OSG_INT_H

#include <linux/printk.h>
#include <kdrv_videoosg/osg_drv_ctl.h>

#define OSG_MAX_ENG		2	/* engines ("device-id") this driver can hold */

extern int osg_debug_level;
extern u16 osg_max_eng_num;	/* engines per chip */

#define osg_err(fmt, ...) do { \
	if (osg_debug_level >= 1) \
		pr_err("kdrv_osg: %s: " fmt, __func__, ##__VA_ARGS__); \
} while (0)
#define osg_info(fmt, ...) do { \
	if (osg_debug_level >= 3) \
		pr_info("kdrv_osg: %s: " fmt, __func__, ##__VA_ARGS__); \
} while (0)
#define osg_dbg(fmt, ...) do { \
	if (osg_debug_level >= 5) \
		pr_info("kdrv_osg: %s: " fmt, __func__, ##__VA_ARGS__); \
} while (0)

/* number of probed engines */
int osg_engine_count(void);
bool osg_engine_present(u32 chip, u32 eng);

int osg_kdrv_init(void);
void osg_kdrv_exit(void);

#endif /* KDRV_OSG_INT_H */
