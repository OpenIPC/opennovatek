// SPDX-License-Identifier: GPL-2.0
/*
 * open_flcd200-common: the shared part of the NA51103 LCD210 stack.
 *
 * - The lcd200_drv_* API (the vendor's exported names): each call goes to
 *   the ops open_flcd200-pip registers with lcd200_cmn_register_ops().
 * - Framebuffer devices (ffb200_*) over memory the pip hands in:
 *   fixed-format planes with y panning, mmap and the pip's ioctls.
 * - /proc/flcd200 (the other modules' files go there) and
 *   /proc/flcd200_cmn/gui_info, a summary of the framebuffers.
 */
#include <linux/fb.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/mm.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <nvt_compat.h>
#include <videoout/lcd200_hw.h>
#include <videoout/vg_lcdinfo.h>

static int debug200_print;
module_param(debug200_print, int, 0644);
MODULE_PARM_DESC(debug200_print, "print out the code trace of LCD driver");
static int debug_dmesg;
module_param(debug_dmesg, int, 0644);
MODULE_PARM_DESC(debug_dmesg, "1: print to dmesg");
static int ext_pinctrl_dts;
module_param(ext_pinctrl_dts, int, 0444);
MODULE_PARM_DESC(ext_pinctrl_dts, "LCD Pinmux Control=> 0:Determine by Driver, 1:Determine by Device Tree");
static int ext_pinmux;
module_param(ext_pinmux, int, 0444);
MODULE_PARM_DESC(ext_pinmux, "0 for default value, 1 for select vcap01. ");

/* ---- the API, forwarded to the pip ---- */

static DEFINE_MUTEX(ops_lock);
static lcd200_cmn_ops_t *cmn_ops[LCD200_MAX_CHIP];

int lcd200_cmn_register_ops(u32 chip_idx, lcd200_cmn_ops_t *ops)
{
	if (chip_idx >= LCD200_MAX_CHIP || !ops)
		return -EINVAL;
	mutex_lock(&ops_lock);
	cmn_ops[chip_idx] = ops;
	mutex_unlock(&ops_lock);
	return 0;
}
EXPORT_SYMBOL(lcd200_cmn_register_ops);

int lcd200_cmn_deregister_ops(u32 chip_idx)
{
	if (chip_idx >= LCD200_MAX_CHIP)
		return -EINVAL;
	mutex_lock(&ops_lock);
	cmn_ops[chip_idx] = NULL;
	mutex_unlock(&ops_lock);
	return 0;
}
EXPORT_SYMBOL(lcd200_cmn_deregister_ops);

/*
 * The ops stay registered while the pip module is loaded (it deregisters
 * in its exit, after which nobody can be inside it through us): calls
 * hold ops_lock so that deregistration waits for them.
 */
#define CMN_CALL(chip, op, ...) ({ \
	int __r = -ENODEV; \
	if ((unsigned int)(chip) < LCD200_MAX_CHIP) { \
		mutex_lock(&ops_lock); \
		if (cmn_ops[chip] && cmn_ops[chip]->op) \
			__r = cmn_ops[chip]->op(chip, ##__VA_ARGS__); \
		mutex_unlock(&ops_lock); \
	} \
	__r; })

#define CMN_EXPORT(ret_name, args, op, ...) \
int ret_name args { return CMN_CALL(chip_idx, op, ##__VA_ARGS__); } \
EXPORT_SYMBOL(ret_name)

CMN_EXPORT(lcd200_drv_set_deskres_otype,
	   (int chip_idx, lcd200_drv_indim_t in_dim, lcd200_drv_otype_t otype),
	   set_deskres_otype, in_dim, otype);
CMN_EXPORT(lcd200_drv_get_deskres_otype,
	   (int chip_idx, lcd200_drv_indim_t *in_dim, lcd200_drv_otype_t *otype),
	   get_deskres_otype, in_dim, otype);
CMN_EXPORT(lcd200_drv_set_deskres, (int chip_idx, lcd200_drv_indim_t in_dim), set_deskres, in_dim);
CMN_EXPORT(lcd200_drv_get_deskres, (int chip_idx, lcd200_drv_indim_t *in_dim), get_deskres, in_dim);
CMN_EXPORT(lcd200_drv_set_otype, (int chip_idx, lcd200_drv_otype_t otype), set_otype, otype);
CMN_EXPORT(lcd200_drv_get_otype, (int chip_idx, lcd200_drv_otype_t *otype), get_otype, otype);
CMN_EXPORT(lcd200_drv_get_plane_paddr, (int chip_idx, int plane, phys_addr_t *paddr, u32 *vaddr),
	   get_plane_paddr, plane, paddr, vaddr);
CMN_EXPORT(lcd200_drv_set_plane_paddr, (int chip_idx, int plane, phys_addr_t paddr),
	   set_plane_paddr, plane, paddr);
CMN_EXPORT(lcd200_drv_set_infmt, (int chip_idx, int plane, lcd200_drv_infmt_t infmt),
	   set_infmt, plane, infmt);
CMN_EXPORT(lcd200_drv_get_infmt, (int chip_idx, int plane, lcd200_drv_infmt_t *infmt),
	   get_infmt, plane, infmt);
CMN_EXPORT(lcd200_drv_set_ckey, (int chip_idx, lcd200_drv_ckey_t *ckey), set_ckey, ckey);
CMN_EXPORT(lcd200_drv_set_chanstate, (int chip_idx, unsigned int pip_mode), set_chanstate, pip_mode);
CMN_EXPORT(lcd200_drv_get_chanstate, (int chip_idx, unsigned int *pip_mode), get_chanstate, pip_mode);
CMN_EXPORT(lcd200_drv_set_layermapping, (int chip_idx, int layer0_id, int layer1_id, int layer2_id),
	   set_layermapping, layer0_id, layer1_id, layer2_id);
CMN_EXPORT(lcd200_drv_get_layermapping,
	   (int chip_idx, int *layer0_id, int *layer1_id, int *layer2_id),
	   get_layermapping, layer0_id, layer1_id, layer2_id);
CMN_EXPORT(lcd200_drv_set_blend, (int chip_idx, unsigned int blend_h, unsigned int blend_l),
	   set_blend, blend_h, blend_l);
CMN_EXPORT(lcd200_drv_get_blend, (int chip_idx, unsigned int *blend_h, unsigned int *blend_l),
	   get_blend, blend_h, blend_l);
CMN_EXPORT(lcd200_drv_set_argb1555, (int chip_idx, int chan, int alpha0_val, int alpha1_val),
	   set_argb1555, chan, alpha0_val, alpha1_val);
CMN_EXPORT(lcd200_drv_get_argb1555, (int chip_idx, int chan, int *alpha0_val, int *alpha1_val),
	   get_argb1555, chan, alpha0_val, alpha1_val);
CMN_EXPORT(lcd200_drv_get_sysinfo, (int chip_idx, lcd200_drv_sysinfo_t *sysinfo), get_sysinfo,
	   sysinfo);
CMN_EXPORT(lcd200_drv_set_srcfps, (int chip_idx, int fps), set_srcfps, fps);
CMN_EXPORT(lcd200_drv_get_edid, (int chip_idx, lcd200_drv_edid_t *edid), get_edid, edid);
CMN_EXPORT(lcd200_drv_get_iq, (int chip_idx, lcd200_drv_iq_t *iq), get_iq, iq);
CMN_EXPORT(lcd200_drv_set_iq, (int chip_idx, lcd200_drv_iq_t *iq), set_iq, iq);
CMN_EXPORT(lcd200_drv_set_mp_init, (int chip_idx, lcd200_drv_mp_t *mp, int mp_len), set_mp_init,
	   mp, mp_len);
CMN_EXPORT(lcd200_drv_set_mp_uninit, (int chip_idx), set_mp_uninit);
CMN_EXPORT(lcd200_drv_set_dispdev, (int chip_idx, unsigned int dispdev_bmap), set_dispdev,
	   dispdev_bmap);

int lcd200_drv_set_palette(int chip_idx, lcd200_drv_palette_t *palette)
{
	if (!palette)
		return -EINVAL;
	return CMN_CALL(chip_idx, set_palette, palette->index, palette->rgb565);
}
EXPORT_SYMBOL(lcd200_drv_set_palette);

/* ---- framebuffers ---- */

struct ffb200 {
	struct fb_info *info;
	struct ffb200_cfg cfg;
	u32 pseudo_palette[16];
	struct list_head node;
	bool registered;
	/*
	 * the task holding the fb_info lock: in this framebuffer's fb_ioctl
	 * (the fb core holds the lock around it, and the pip's SET_INFMT
	 * comes back to ffb200_set_vim()), or between ffb200_lock() and
	 * ffb200_unlock()
	 */
	struct task_struct *holder;
};

static LIST_HEAD(ffb_list);
static DEFINE_MUTEX(ffb_lock);

static void ffb_fill_var(struct ffb200 *fb)
{
	struct fb_var_screeninfo *var = &fb->info->var;
	unsigned int bpp = lcd200_vim_bpp(fb->cfg.vim);

	var->xres = var->xres_virtual = fb->cfg.xres;
	var->yres = fb->cfg.yres;
	var->yres_virtual = fb->cfg.yres * max(fb->cfg.buffers, 1u);
	var->xoffset = var->yoffset = 0;
	var->bits_per_pixel = bpp;
	var->grayscale = 0;
	var->nonstd = fb->cfg.vim;
	var->activate = FB_ACTIVATE_NOW;
	var->height = var->width = -1;
	memset(&var->red, 0, sizeof(var->red) * 4);
	switch (fb->cfg.vim) {
	case LCD200_VIM_ARGB8888:
		var->transp = (struct fb_bitfield){ 24, 8, 0 };
		fallthrough;
	case LCD200_VIM_RGB888:
		var->red = (struct fb_bitfield){ 16, 8, 0 };
		var->green = (struct fb_bitfield){ 8, 8, 0 };
		var->blue = (struct fb_bitfield){ 0, 8, 0 };
		break;
	case LCD200_VIM_RGB565:
		var->red = (struct fb_bitfield){ 11, 5, 0 };
		var->green = (struct fb_bitfield){ 5, 6, 0 };
		var->blue = (struct fb_bitfield){ 0, 5, 0 };
		break;
	case LCD200_VIM_ARGB1555:
		var->transp = (struct fb_bitfield){ 15, 1, 0 };
		var->red = (struct fb_bitfield){ 10, 5, 0 };
		var->green = (struct fb_bitfield){ 5, 5, 0 };
		var->blue = (struct fb_bitfield){ 0, 5, 0 };
		break;
	default:			/* palette or YUV */
		var->red = var->green = var->blue = (struct fb_bitfield){ 0, bpp, 0 };
		break;
	}
}

static void ffb_fill_fix(struct ffb200 *fb)
{
	struct fb_fix_screeninfo *fix = &fb->info->fix;
	unsigned int bpp = lcd200_vim_bpp(fb->cfg.vim);

	strscpy(fix->id, fb->cfg.id, sizeof(fix->id));
	fix->smem_start = fb->cfg.paddr;
	fix->smem_len = fb->cfg.size;
	fix->type = FB_TYPE_PACKED_PIXELS;
	fix->visual = bpp <= 8 ? FB_VISUAL_PSEUDOCOLOR : FB_VISUAL_TRUECOLOR;
	fix->line_length = fb->cfg.xres * bpp / 8;
	fix->xpanstep = 0;
	fix->ypanstep = fb->cfg.buffers > 1 ? 1 : 0;
	fix->ywrapstep = 0;
	fix->accel = FB_ACCEL_NONE;
	fb->info->screen_base = fb->cfg.vaddr;
	fb->info->screen_size = fb->cfg.size;
}

u32 ffb200_scanout(struct ffb200 *fb)
{
	return (u32)fb->cfg.paddr + fb->info->var.yoffset * fb->info->fix.line_length;
}
EXPORT_SYMBOL(ffb200_scanout);

#if IS_ENABLED(CONFIG_FB)
/* the geometry is the pip's (SET_MP_INIT, SET_INFMT): only panning moves */
static int ffb_check_var(struct fb_var_screeninfo *var, struct fb_info *info)
{
	struct ffb200 *fb = info->par;

	if (var->xres != fb->cfg.xres || var->yres != fb->cfg.yres ||
	    var->bits_per_pixel != lcd200_vim_bpp(fb->cfg.vim))
		return -EINVAL;
	var->xres_virtual = info->var.xres_virtual;
	var->yres_virtual = info->var.yres_virtual;
	if (var->yoffset + var->yres > var->yres_virtual)
		return -EINVAL;
	var->red = info->var.red;
	var->green = info->var.green;
	var->blue = info->var.blue;
	var->transp = info->var.transp;
	var->nonstd = info->var.nonstd;
	return 0;
}

static int ffb_set_par(struct fb_info *info)
{
	return 0;
}

static int ffb_pan_display(struct fb_var_screeninfo *var, struct fb_info *info)
{
	struct ffb200 *fb = info->par;
	u32 addr;

	if (var->xoffset || var->yoffset + info->var.yres > info->var.yres_virtual)
		return -EINVAL;
	addr = (u32)fb->cfg.paddr + var->yoffset * info->fix.line_length;
	if (fb->cfg.pan && fb->cfg.pan(fb, addr))
		return -EINVAL;
	return 0;
}

static int ffb_setcolreg(unsigned int regno, unsigned int red, unsigned int green,
			 unsigned int blue, unsigned int transp, struct fb_info *info)
{
	struct ffb200 *fb = info->par;
	u32 v;

	if (regno >= 256)
		return -EINVAL;
	if (info->fix.visual == FB_VISUAL_PSEUDOCOLOR) {
		/* to the palette RAM, as RGB565 */
		v = (red >> 11) << 11 | (green >> 10) << 5 | blue >> 11;
		lcd200_drv_set_palette(fb->cfg.lcd_idx,
					       &(lcd200_drv_palette_t){ regno, v });
		return 0;
	}
	if (regno >= 16)
		return 0;
	v = (red >> (16 - info->var.red.length)) << info->var.red.offset |
	    (green >> (16 - info->var.green.length)) << info->var.green.offset |
	    (blue >> (16 - info->var.blue.length)) << info->var.blue.offset;
	if (info->var.transp.length)
		v |= ((1u << info->var.transp.length) - 1) << info->var.transp.offset;
	fb->pseudo_palette[regno] = v;
	return 0;
}

static int ffb_ioctl(struct fb_info *info, unsigned int cmd, unsigned long arg)
{
	struct ffb200 *fb = info->par;

	int ret;

	if (!fb->cfg.ioctl)
		return -ENOTTY;
	WRITE_ONCE(fb->holder, current);
	ret = fb->cfg.ioctl(fb, cmd, arg);
	WRITE_ONCE(fb->holder, NULL);
	return ret;
}

#if NVT_HAVE_COMPAT
/* a 32-bit caller's: the fb core calls it without the fb lock, which the pip expects held */
static int ffb_compat_ioctl(struct fb_info *info, unsigned int cmd, unsigned long arg)
{
	struct ffb200 *fb = info->par;
	int ret;

	if (!fb->cfg.compat_ioctl)
		return -ENOIOCTLCMD;
	lock_fb_info(info);
	WRITE_ONCE(fb->holder, current);
	ret = fb->cfg.compat_ioctl(fb, cmd, arg);
	WRITE_ONCE(fb->holder, NULL);
	unlock_fb_info(info);
	return ret;
}
#endif

static int ffb_mmap(struct fb_info *info, struct vm_area_struct *vma)
{
	struct ffb200 *fb = info->par;

	if (!fb->cfg.size)
		return -ENOMEM;
	vma->vm_page_prot = pgprot_writecombine(vma->vm_page_prot);
	return vm_iomap_memory(vma, fb->cfg.paddr, PAGE_ALIGN(fb->cfg.size));
}

static int ffb_blank(int blank, struct fb_info *info)
{
	return 0;
}

#endif

#if IS_ENABLED(CONFIG_FB)
static void ffb_release(struct fb_info *info);

/* the last reference: unregistered and no file open any more */
static void ffb_destroy(struct fb_info *info)
{
	ffb_release(info);
}

/* not const: fb_info.fbops is a plain pointer before Linux 5.6 (NA51068) */
static struct fb_ops ffb_ops = {
	.owner		= THIS_MODULE,
	.fb_check_var	= ffb_check_var,
	.fb_set_par	= ffb_set_par,
	.fb_setcolreg	= ffb_setcolreg,
	.fb_pan_display	= ffb_pan_display,
	.fb_ioctl	= ffb_ioctl,
#if NVT_HAVE_COMPAT
	.fb_compat_ioctl = ffb_compat_ioctl,
#endif
	.fb_mmap	= ffb_mmap,
	.fb_blank	= ffb_blank,
	.fb_destroy	= ffb_destroy,
#if IS_ENABLED(CONFIG_FB_CFB_FILLRECT) && IS_ENABLED(CONFIG_FB_CFB_COPYAREA) && \
	IS_ENABLED(CONFIG_FB_CFB_IMAGEBLIT)
	/* only for an in-kernel console: these come with a driver that selects them */
	.fb_fillrect	= cfb_fillrect,
	.fb_copyarea	= cfb_copyarea,
	.fb_imageblit	= cfb_imageblit,
#endif
};

static struct fb_info *ffb_alloc(void)
{
	return framebuffer_alloc(sizeof(struct ffb200), NULL);
}

static void ffb_release(struct fb_info *info)
{
	fb_dealloc_cmap(&info->cmap);
	framebuffer_release(info);
}

static int ffb_register(struct ffb200 *fb)
{
	struct fb_info *info = fb->info;
	int ret;

	info->fbops = &ffb_ops;
	info->flags = FBINFO_DEFAULT | FBINFO_HWACCEL_YPAN;
	if (fb_alloc_cmap(&info->cmap, 256, 0))
		return -ENOMEM;
	ret = register_framebuffer(info);
	if (!ret)
		fb->registered = true;
	return ret;
}

/* true: fb_destroy() releases the fb_info, maybe later (a file still open) */
static bool ffb_unregister(struct ffb200 *fb)
{
	if (!fb->registered)
		return false;
	unregister_framebuffer(fb->info);
	return true;
}
#else
/*
 * A kernel without CONFIG_FB (the NS02501 SDK's NA51103 config has none):
 * the planes work as before, only without /dev/fbN (node -1).
 */
static struct fb_info *ffb_alloc(void)
{
	struct fb_info *info = kzalloc(sizeof(*info) + sizeof(struct ffb200), GFP_KERNEL);

	if (info) {
		info->par = info + 1;
		info->node = -1;
		mutex_init(&info->lock);
	}
	return info;
}

static void ffb_release(struct fb_info *info)
{
	kfree(info);
}

static int ffb_register(struct ffb200 *fb)
{
	return 0;
}

static bool ffb_unregister(struct ffb200 *fb)
{
	return false;
}
#endif

struct ffb200 *ffb200_create(const struct ffb200_cfg *cfg)
{
	struct fb_info *info;
	struct ffb200 *fb;
	int ret;

	if (!cfg || cfg->plane < 0 || cfg->plane >= LCD200_PLANES || !lcd200_vim_bpp(cfg->vim))
		return ERR_PTR(-EINVAL);
	info = ffb_alloc();
	if (!info)
		return ERR_PTR(-ENOMEM);
	fb = info->par;
	fb->info = info;
	fb->cfg = *cfg;
	info->pseudo_palette = fb->pseudo_palette;
	ffb_fill_fix(fb);
	ffb_fill_var(fb);
	ret = ffb_register(fb);
	if (ret) {
		ffb_release(info);
		return ERR_PTR(ret);
	}
	mutex_lock(&ffb_lock);
	list_add_tail(&fb->node, &ffb_list);
	mutex_unlock(&ffb_lock);
	return fb;
}
EXPORT_SYMBOL(ffb200_create);

void ffb200_destroy(struct ffb200 *fb)
{
	struct fb_info *info;

	if (IS_ERR_OR_NULL(fb))
		return;
	info = fb->info;
	mutex_lock(&ffb_lock);
	list_del(&fb->node);
	mutex_unlock(&ffb_lock);
	if (!ffb_unregister(fb))
		ffb_release(info);
}
EXPORT_SYMBOL(ffb200_destroy);

/*
 * The fb_info lock, unless this task holds it already (in ffb_ioctl, or
 * through ffb200_lock()). It is the outer one: the fb core takes it
 * before calling the pip, so the pip takes its own locks inside it.
 */
bool ffb200_lock(struct ffb200 *fb)
{
	if (READ_ONCE(fb->holder) == current)
		return false;
	lock_fb_info(fb->info);
	WRITE_ONCE(fb->holder, current);
	return true;
}
EXPORT_SYMBOL(ffb200_lock);

void ffb200_unlock(struct ffb200 *fb, bool locked)
{
	if (!locked)
		return;
	WRITE_ONCE(fb->holder, NULL);
	unlock_fb_info(fb->info);
}
EXPORT_SYMBOL(ffb200_unlock);

int ffb200_set_mem(struct ffb200 *fb, phys_addr_t paddr, void *vaddr, size_t size,
		   unsigned int xres, unsigned int yres, unsigned int buffers, int vim)
{
	unsigned int bpp = lcd200_vim_bpp(vim);
	bool locked;

	if (!bpp || !xres || !yres || (size_t)xres * yres * bpp / 8 * max(buffers, 1u) > size)
		return -EINVAL;
	locked = ffb200_lock(fb);
	fb->cfg.paddr = paddr;
	fb->cfg.vaddr = vaddr;
	fb->cfg.size = size;
	fb->cfg.xres = xres;
	fb->cfg.yres = yres;
	fb->cfg.buffers = max(buffers, 1u);
	fb->cfg.vim = vim;
	ffb_fill_fix(fb);
	ffb_fill_var(fb);
	ffb200_unlock(fb, locked);
	return 0;
}
EXPORT_SYMBOL(ffb200_set_mem);

int ffb200_set_vim(struct ffb200 *fb, int vim)
{
	unsigned int bpp = lcd200_vim_bpp(vim);
	bool locked;

	if (!bpp)
		return -EINVAL;
	if ((size_t)fb->cfg.xres * fb->cfg.yres * bpp / 8 > fb->cfg.size)
		return -ENOMEM;
	locked = ffb200_lock(fb);
	fb->cfg.vim = vim;
	/* fewer buffers if they no longer fit */
	while (fb->cfg.buffers > 1 &&
	       (size_t)fb->cfg.xres * fb->cfg.yres * bpp / 8 * fb->cfg.buffers > fb->cfg.size)
		fb->cfg.buffers--;
	ffb_fill_fix(fb);
	ffb_fill_var(fb);
	ffb200_unlock(fb, locked);
	return 0;
}
EXPORT_SYMBOL(ffb200_set_vim);

const struct ffb200_cfg *ffb200_cfg(struct ffb200 *fb)
{
	return &fb->cfg;
}
EXPORT_SYMBOL(ffb200_cfg);

struct fb_info *ffb200_info(struct ffb200 *fb)
{
	return fb->info;
}
EXPORT_SYMBOL(ffb200_info);

/* ---- /proc ---- */

static struct proc_dir_entry *proc_root, *proc_cmn;
static DEFINE_MUTEX(lcdinfo_lock);
static vg_lcdinfo_cb lcdinfo_cb[VG_LCDINFO_MAX];

int flcd200_register_lcdinfo(int idx, vg_lcdinfo_cb cb)
{
	if (idx < 0 || idx >= VG_LCDINFO_MAX)
		return -EINVAL;
	mutex_lock(&lcdinfo_lock);
	lcdinfo_cb[idx] = cb;
	mutex_unlock(&lcdinfo_lock);
	return 0;
}
EXPORT_SYMBOL(flcd200_register_lcdinfo);

/* the displays' summary open_vpd reads, as the vendor's */
static int vg_info_show(struct seq_file *m, void *v)
{
	struct vg_lcdinfo info;
	int i;

	seq_puts(m, VG_LCDINFO_HEADER);
	mutex_lock(&lcdinfo_lock);
	for (i = 0; i < VG_LCDINFO_MAX; i++) {
		memset(&info, 0, sizeof(info));
		if (lcdinfo_cb[i] && !lcdinfo_cb[i](i, &info))
			seq_printf(m, VG_LCDINFO_FMT, VG_LCDINFO_ARGS(&info));
	}
	mutex_unlock(&lcdinfo_lock);
	return 0;
}

static int vg_info_open(struct inode *inode, struct file *file)
{
	return single_open(file, vg_info_show, NULL);
}

/* read_iter: open_vpd reads it with kernel_read() */
static const struct proc_ops vg_info_ops = {
	.proc_open	= vg_info_open,
	.proc_read_iter	= seq_read_iter,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
};

struct proc_dir_entry *flcd200_proc_root(void)
{
	return proc_root;
}
EXPORT_SYMBOL(flcd200_proc_root);

static int gui_info_show(struct seq_file *m, void *v)
{
	struct ffb200 *fb;

	mutex_lock(&ffb_lock);
	list_for_each_entry(fb, &ffb_list, node) {
		seq_printf(m, "lcd idx: %d (fb%d)\n", fb->cfg.lcd_idx, fb->info->node);
		seq_printf(m, "  plane idx: %d\n", fb->cfg.plane);
		seq_printf(m, "  xres: %u\n  yres: %u\n", fb->cfg.xres, fb->cfg.yres);
		seq_printf(m, "  buff_len: %zu\n  format: %d\n", fb->cfg.size, fb->cfg.vim);
		seq_printf(m, "  phys_addr: 0x%lx\n", (unsigned long)fb->cfg.paddr);
		seq_printf(m, "  bits_per_pixel: %u\n", lcd200_vim_bpp(fb->cfg.vim));
	}
	mutex_unlock(&ffb_lock);
	return 0;
}

static int gui_info_open(struct inode *inode, struct file *file)
{
	return single_open(file, gui_info_show, NULL);
}

static const struct proc_ops gui_info_ops = {
	.proc_open	= gui_info_open,
	.proc_read	= seq_read,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
};

static int __init lcd200_cmn_init(void)
{
	proc_root = proc_mkdir("flcd200", NULL);
	proc_cmn = proc_mkdir("flcd200_cmn", NULL);
	if (proc_cmn) {
		proc_create("gui_info", 0444, proc_cmn, &gui_info_ops);
		proc_create("vg_info", 0444, proc_cmn, &vg_info_ops);
	}
	return 0;
}

static void __exit lcd200_cmn_exit(void)
{
	proc_remove(proc_cmn);
	proc_remove(proc_root);
}

module_init(lcd200_cmn_init);
module_exit(lcd200_cmn_exit);
MODULE_DESCRIPTION("NA51103 LCD210 common: API, framebuffers (open flcd200-common)");
MODULE_LICENSE("GPL");
MODULE_VERSION("1.0.12");
