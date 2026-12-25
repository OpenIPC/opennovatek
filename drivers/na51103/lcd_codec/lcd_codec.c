// SPDX-License-Identifier: GPL-2.0
/*
 * open_lcd_codec: the registry that joins the NA51103 display controllers
 * (LCD310, LCD210) with the output encoders (HDMI TX, TV encoder / VGA
 * DAC). See include/videoout/lcd_codec.h.
 *
 * Codec ids are the vendor's output_type_t numbers: an encoder registers
 * one codec_driver_t per output type it drives (open_nvt_tve100: the
 * CVBS and VGA ones, open_nvt_hdmi20: the HDMI ones), a display registers
 * one codec_setup_t per output it feeds -- LCD310 drives HDMI and VGA at
 * once, so one display may hold several. Each entry of the list is one
 * codec id: the encoder's driver (once registered) and the display's setup
 * using it (once requested), in whichever order they come.
 */
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <videoout/lcd_codec.h>

struct codec_entry {
	unsigned int id;
	int has_drv;
	codec_driver_t drv;		/* a copy of the encoder's */
	codec_setup_t *dev;		/* the display's setup using it, or NULL */
	unsigned char lcd_idx, lcdc;
	struct list_head list;
};

static DEFINE_MUTEX(codec_lock);
static LIST_HEAD(codec_list);
static struct proc_dir_entry *codec_root, *codec_info;

static struct codec_entry *find_id(unsigned int id)
{
	struct codec_entry *e;

	list_for_each_entry(e, &codec_list, list)
		if (e->id == id)
			return e;
	return NULL;
}

static struct codec_entry *find_dev(codec_setup_t *setup)
{
	struct codec_entry *e;

	list_for_each_entry(e, &codec_list, list)
		if (e->dev == setup)
			return e;
	return NULL;
}

static struct codec_entry *new_entry(unsigned int id)
{
	struct codec_entry *e = kzalloc(sizeof(*e), GFP_KERNEL);

	if (e) {
		e->id = id;
		list_add_tail(&e->list, &codec_list);
	}
	return e;
}

/* an entry with neither driver nor display goes */
static void put_entry(struct codec_entry *e)
{
	if (!e->has_drv && !e->dev) {
		list_del(&e->list);
		kfree(e);
	}
}

/* a display met its encoder: let the encoder program itself */
static void codec_attach(struct codec_entry *e, bool first)
{
	if (first && e->drv.enc_proc_init && e->drv.enc_proc_init() < 0)
		pr_warn("lcd_codec: %s: proc init failed\n", e->drv.name);
	if (e->drv.setting)
		e->drv.setting(e->dev->device.tunnel_data);
}

static void codec_detach(struct codec_entry *e)
{
	if (e->has_drv && e->drv.enc_proc_remove)
		e->drv.enc_proc_remove();
	e->dev = NULL;
	put_entry(e);
}

int codec_driver_register(codec_driver_t *driver)
{
	struct codec_entry *e;

	if (!driver || !driver->name[0] || driver->codec_id == (unsigned int)-1)
		return -1;
	if (driver->probe && driver->probe(driver->private) < 0)
		return -1;

	mutex_lock(&codec_lock);
	e = find_id(driver->codec_id);
	if (e && e->has_drv) {
		mutex_unlock(&codec_lock);
		pr_err("lcd_codec: codec %u is already registered by %s\n", driver->codec_id,
		       e->drv.name);
		return -1;
	}
	if (!e)
		e = new_entry(driver->codec_id);
	if (!e) {
		mutex_unlock(&codec_lock);
		return -1;
	}
	e->drv = *driver;
	e->has_drv = 1;
	if (e->dev)
		codec_attach(e, true);
	mutex_unlock(&codec_lock);
	return 0;
}
EXPORT_SYMBOL(codec_driver_register);

int codec_driver_deregister(codec_driver_t *driver)
{
	struct codec_entry *e;

	if (!driver)
		return -1;
	mutex_lock(&codec_lock);
	e = find_id(driver->codec_id);
	if (!e || !e->has_drv) {
		mutex_unlock(&codec_lock);
		return -1;
	}
	if (e->dev && e->drv.enc_proc_remove)
		e->drv.enc_proc_remove();
	if (e->drv.remove)
		e->drv.remove(e->drv.private);
	/* a display still using it keeps its request for a new driver */
	e->has_drv = 0;
	memset(&e->drv, 0, sizeof(e->drv));
	put_entry(e);
	mutex_unlock(&codec_lock);
	return 0;
}
EXPORT_SYMBOL(codec_driver_deregister);

int codec_pip_new_device(unsigned char lcd_idx, codec_setup_t *setup, enum lcdc lcdc_idx)
{
	struct codec_entry *e, *old;
	unsigned int id;
	int ret = 0;

	if (lcd_idx >= CODEC_MAX_LCD || lcdc_idx >= LCDC_NONE || !setup)
		return -1;
	id = setup->device.output_type;

	mutex_lock(&codec_lock);
	old = find_dev(setup);
	if (old && old->id != id) {
		/* the display changed its output type: off the old codec */
		codec_detach(old);
		old = NULL;
	}
	e = old ? old : find_id(id);
	if (e && e->dev && e->dev != setup) {
		pr_err("lcd_codec: codec %u is in use by another display\n", id);
		ret = -1;
		goto out;
	}
	if (!e)
		e = new_entry(id);
	if (!e) {
		ret = -1;
		goto out;
	}
	e->dev = setup;
	e->lcd_idx = lcd_idx;
	e->lcdc = lcdc_idx;
	if (e->has_drv)
		codec_attach(e, !old);
out:
	mutex_unlock(&codec_lock);
	return ret;
}
EXPORT_SYMBOL(codec_pip_new_device);

int codec_pip_remove_device(unsigned char lcd_idx, codec_setup_t *setup, enum lcdc lcdc_idx)
{
	struct codec_entry *e;

	if (lcd_idx >= CODEC_MAX_LCD || lcdc_idx >= LCDC_NONE || !setup)
		return -1;
	mutex_lock(&codec_lock);
	e = find_dev(setup);
	if (e)
		codec_detach(e);
	mutex_unlock(&codec_lock);
	return e ? 0 : -1;
}
EXPORT_SYMBOL(codec_pip_remove_device);

int codec_get_output_type(int lcd_idx, enum lcdc lcdc_idx)
{
	struct codec_entry *e;
	int ret = -1;

	mutex_lock(&codec_lock);
	list_for_each_entry(e, &codec_list, list)
		if (e->dev && e->lcd_idx == lcd_idx && e->lcdc == lcdc_idx) {
			ret = e->id;
			break;
		}
	mutex_unlock(&codec_lock);
	return ret;
}
EXPORT_SYMBOL(codec_get_output_type);

struct proc_dir_entry *codec_get_rootproc(void)
{
	return codec_root;
}
EXPORT_SYMBOL(codec_get_rootproc);

static const char *const lcdc_name[] = { "lcd310", "lcd210" };

static int codec_reg_info_show(struct seq_file *m, void *v)
{
	struct codec_entry *e;

	mutex_lock(&codec_lock);
	seq_puts(m, "Codec registration information:\n");
	list_for_each_entry(e, &codec_list, list) {
		seq_printf(m, "  codec %3u  %-28s", e->id, e->has_drv ? e->drv.name : "(no driver yet)");
		if (e->dev)
			seq_printf(m, "  <- %s_%u\n", lcdc_name[e->lcdc], e->lcd_idx);
		else
			seq_puts(m, "  idle\n");
	}
	mutex_unlock(&codec_lock);
	return 0;
}

static int codec_reg_info_open(struct inode *inode, struct file *file)
{
	return single_open(file, codec_reg_info_show, NULL);
}

static const struct proc_ops codec_reg_info_ops = {
	.proc_open	= codec_reg_info_open,
	.proc_read	= seq_read,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
};

int codec_proc_init(void)
{
	if (codec_root)
		return 0;
	codec_root = proc_mkdir("flcd_codec", NULL);
	if (!codec_root)
		return -ENOMEM;
	codec_info = proc_create("codec_reg_info", 0444, codec_root, &codec_reg_info_ops);
	if (!codec_info) {
		pr_err("lcd_codec: cannot create codec_reg_info\n");
		proc_remove(codec_root);
		codec_root = NULL;
		return -ENOMEM;
	}
	return 0;
}
EXPORT_SYMBOL(codec_proc_init);

void codec_proc_remove(void)
{
	proc_remove(codec_root);	/* with what encoders added under it */
	codec_root = NULL;
	codec_info = NULL;
}
EXPORT_SYMBOL(codec_proc_remove);

int codec_middleware_init(void)
{
	return codec_proc_init();
}
EXPORT_SYMBOL(codec_middleware_init);

void codec_middle_exit(void)
{
	struct codec_entry *e, *n;

	codec_proc_remove();
	mutex_lock(&codec_lock);
	list_for_each_entry_safe(e, n, &codec_list, list) {
		list_del(&e->list);
		kfree(e);
	}
	mutex_unlock(&codec_lock);
}
EXPORT_SYMBOL(codec_middle_exit);

static int __init lcd_codec_init(void)
{
	return codec_middleware_init();
}

static void __exit lcd_codec_exit(void)
{
	codec_middle_exit();
}

module_init(lcd_codec_init);
module_exit(lcd_codec_exit);
MODULE_DESCRIPTION("NA51103 display output codec registry (open lcd_codec)");
MODULE_LICENSE("GPL");
MODULE_VERSION("1.00.02");
