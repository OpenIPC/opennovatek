// SPDX-License-Identifier: GPL-2.0
/*
 * open_flcd200-pip: what the NA51103 LCD210 shows, and its interfaces to
 * user space and to the HDAL flow (vendor kflow_videoout/lcd210/
 * flcd200-pip.ko).
 *
 * - Three framebuffers, one a plane (/dev/fbN, in order: plane 0, 1, 2),
 *   with the vendor's LCD200_IOC_* ioctls. As the vendor's, registered at
 *   load only with suspend_state=0; else by SET_MP_INIT, and gone again
 *   with SET_MP_UNINIT (libhdal's HD_VIDEOOUT_PARAM_DEV_CONFIG refuses
 *   while /dev/fb3 exists).
 * - /dev/hdal_lcd200_0: the HDAL's module set-up (SET_MP_INIT: desk size,
 *   output, plane sizes and memory), its undo, and their read-back.
 * - The em entity "lcd200vg" (TYPE_DISPLAY2): a video job's frame goes to
 *   plane 0 at the next frame; a frame's job finishes when the next one
 *   replaces it (or the fd stops). Its frame clock for gs (register_clock):
 *   each frame end is reported with video_process_tick(), from a tasklet
 *   the frame-end interrupt schedules (gs puts the windows' jobs from it,
 *   which the hard interrupt must not), as the vendor's lcdvg_process_job.
 * - Hands the mode to the TV encoder / VGA DAC through open_lcd_codec.
 * - The lcd200_drv_* API of open_flcd200-common, through registered ops.
 * - /proc/flcd200/{output_type,input_res,pip_mode,blend,statistic}.
 *
 * With suspend_state=0 the display starts at load from desk_res and
 * output_type (lcd200_drv_indim_t / lcd200_drv_otype_t values); with 1
 * (the boards' setting) it waits for the HDAL's SET_MP_INIT.
 */
#include <linux/fs.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/kernel.h>
#include <linux/ktime.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <kwrap/mem.h>
#include <kflow_common/em.h>
#include <videoout/lcd_codec.h>
#include <videoout/lcd200_hw.h>
#include <videoout/vg_lcdinfo.h>
#include <nvt_abi.h>
#include <nvt_compat.h>

/* the user ABI in both widths, as the vendor's AArch32 (2.0.35) and AArch64 (2.0.39) copy it */
NVT_ABI_SIZE(lcd200_drv_mp_t, 0xa8, 0xb8);
NVT_ABI_OFFSET(lcd200_drv_mp_t, plane[0].buf_paddr, 0x20, 0x20);
NVT_ABI_OFFSET(lcd200_drv_mp_t, plane[0].buf_len, 0x24, 0x28);
NVT_ABI_OFFSET(lcd200_drv_mp_t, plane[1].buf_paddr, 0x4c, 0x50);
NVT_ABI_OFFSET(lcd200_drv_mp_t, reserved, 0x94, 0xa0);
NVT_ABI_SIZE(struct lcd200_wbaddr_ex, 0x40, 0x60);
NVT_ABI_SIZE(struct lcd200_fb_cursor, 72, 104);
NVT_ABI_VALUE(LCD200_IOC_SET_MP_INIT, 0x40a86823, 0x40b86823);
NVT_ABI_VALUE(LCD200_IOC_SET_WBADDR_EX, 0x40406833, 0x40606833);
NVT_ABI_VALUE(LCD200_IOC_SET_WB_XY_OFT, 0x401c6834, 0x401c6834);
NVT_ABI_VALUE(LCD200_IOC_GET_WB_XY_OFT_EN, 0x80046835, 0x80046835);
NVT_ABI_VALUE(LCD200_IOC_SET_BOOTLOGO_STATE, 0x40046832, 0x40046832);

/* ---- module parameters, as the vendor's ---- */

static int wb_guard_buf;
module_param(wb_guard_buf, int, 0644);
MODULE_PARM_DESC(wb_guard_buf, "dist for remote write idx of wb buffer");
static int gui_ddr = -1;
module_param(gui_ddr, int, 0444);
MODULE_PARM_DESC(gui_ddr, "gui ddr_id");

/* the AArch64 vendor's 2.0.39: accepted, kept, not applied */
static unsigned int cvbs_start_oft_en;
module_param(cvbs_start_oft_en, uint, 0644);
MODULE_PARM_DESC(cvbs_start_oft_en, "Enable start address offset (kept, not applied)");

static int bootlogo_state;
module_param(bootlogo_state, int, 0644);
MODULE_PARM_DESC(bootlogo_state, "bootlogo state, 0: no bootlogo, 1: has bootlogo (accepted)");
static int d1wb;
module_param(d1wb, int, 0444);
MODULE_PARM_DESC(d1wb, "mirror of LCD300");
static int vs_width;
module_param(vs_width, int, 0644);
MODULE_PARM_DESC(vs_width, "width in virtual screen");
static int vs_height;
module_param(vs_height, int, 0644);
MODULE_PARM_DESC(vs_height, "height in virtual screen");
static int fb1_pan_display;
module_param(fb1_pan_display, int, 0444);
MODULE_PARM_DESC(fb1_pan_display, "linux fb_pan_display for fb1 only");
static int fb0_fb1_share;
module_param(fb0_fb1_share, int, 0444);
MODULE_PARM_DESC(fb0_fb1_share, "fb0-fb1 share the same frame buffer");
static ushort desk_res;
module_param(desk_res, ushort, 0444);
MODULE_PARM_DESC(desk_res, "desk size at load (suspend_state=0): lcd200_drv_indim_t");
static ushort output_type;
module_param(output_type, ushort, 0444);
MODULE_PARM_DESC(output_type, "output at load (suspend_state=0): lcd200_drv_otype_t");
static ushort fb0_num = 1;
module_param(fb0_num, ushort, 0444);
MODULE_PARM_DESC(fb0_num, "Frame buffer0's number");
static ushort fb1_num = 1;
module_param(fb1_num, ushort, 0444);
MODULE_PARM_DESC(fb1_num, "Frame buffer1's number");
static ushort fb2_num = 1;
module_param(fb2_num, ushort, 0444);
MODULE_PARM_DESC(fb2_num, "Frame buffer2's number");
static int fb_max_wh[2] = { 720, 576 };
module_param_array(fb_max_wh, int, NULL, 0444);
MODULE_PARM_DESC(fb_max_wh, "max fb image width and height");
static int suspend_state;
module_param(suspend_state, int, 0644);
MODULE_PARM_DESC(suspend_state, "0 for go, 1 for hdal configured already.");

#define PIP_JOBQ	16		/* frames waiting for a vsync */

struct pip_plane {
	struct ffb200 *fb;
	VOS_MEM_HDL mem;		/* ours, or NULL */
	struct vos_mem_info_t info;
	void *remap;			/* the HDAL's buffer, mapped */
	int vim;
	unsigned int win_x, win_y, win_w, win_h;
};

/*
 * Locks, outer first: setup (SET_MP_INIT / UNINIT and the API's SET_INFMT:
 * the framebuffers stay while it is held), a framebuffer's fb_info lock
 * (ffb200_lock(), held by the fb core around /dev/fbN's ioctls), lock (the
 * configuration), jlock (the jobs, the vsync). Nothing that takes a
 * framebuffer's lock (ffb200_create/destroy/set_mem/set_vim) is called
 * with lock held.
 */
struct pip {
	struct mutex setup;		/* the framebuffers' set-up */
	struct mutex lock;		/* configuration */
	int indim, otype;		/* -1 until set */
	bool running;
	unsigned int pip_mode;
	int layer[3];
	unsigned int blend_h, blend_l;
	lcd200_drv_iq_t iq;
	bool iq_set;			/* set through the IQ calls: kept over a mode change */
	int alpha[3][2];
	lcd200_drv_mp_t mp;
	int mp_init_done;
	/*
	 * every plane has its framebuffer and memory: pip_apply() may program
	 * them. Under lock; off while SET_MP_INIT / UNINIT (setup held) remake
	 * them, one plane at a time, so that a mode change from another path
	 * (lock only) does not program a plane in between.
	 */
	bool fbs_ready;
	struct pip_plane plane[LCD200_PLANES];
	/* lcd_codec */
	codec_setup_t codec;
	videoout_dev_info_t vinfo;
	bool codec_on;
	/* video */
	struct video_entity_t entity;
	struct video_entity_ops_t ops;
	bool entity_on;
	spinlock_t jlock;
	struct video_entity_job_t *q[PIP_JOBQ];
	unsigned int qhead, qcount;
	struct video_entity_job_t *playing;
	u32 video_addr;			/* plane 0's frame, 0: the framebuffer's */
	u32 gui_addr[LCD200_PLANES];	/* panned framebuffer addresses to apply */
	bool gui_dirty[LCD200_PLANES];
	unsigned long frames, jobs_in, jobs_done, jobs_dropped;
	void *clk;			/* gs's reference clock (register_clock), under jlock */
	struct tasklet_struct tick_tl;	/* reports the frame ends to it */
	unsigned long ticks;
	struct proc_dir_entry *proc[5];
	/* LCD310's write-back on plane 0 (SET_WBADDR_EX) */
	struct lcd200_wbaddr_ex wb;
	u32 *wb_shm;			/* the ring's shared memory, while on */
	unsigned long wb_frames;
	struct lcd200_wb_xy_oft wb_xy_oft;	/* the last SET_WB_XY_OFT (not applied) */
};

static struct pip pip;

static const char *const plane_id[] = { "flcd", "flcd1", "flcd2" };

/* ---- jobs ---- */

static void job_finish(struct video_entity_job_t *job, int status)
{
	if (status == JOB_STATUS_FINISH)
		video_postprocess(job, NULL);
	job->status = status;
	if (job->callback)
		job->callback(job);
}

/* plane 0 shows a video frame, or (0) its framebuffer again */
static void pip_plane0(u32 addr)
{
	pip.video_addr = addr;
	if (addr || pip.plane[0].fb)
		lcd200_hw_set_plane_addr(0, addr ? addr : ffb200_scanout(pip.plane[0].fb));
}

/*
 * LCD310's write-back as plane 0 (the vendor's lcd_vg_get_new_wbidx(), the
 * d1wb mirror): with SET_WBADDR_EX the shared memory's first half is
 * LCD310's { magic, the buffer it writes next }, the second ours { magic,
 * the buffer we read }. Each frame, once both carry the magic, plane 0
 * shows buffer (write index - wb_guard_buf), 4:2:2, over any video frame.
 * Called with jlock held.
 */
#define WB_MAGIC	0x35738968u
#define WB_PIECES	5

static void pip_wb_vsync(void)
{
	u32 *shm = pip.wb_shm, *ours, r;

	if (!shm)
		return;
	ours = shm + pip.wb.share_mem_sz / 8;
	if (READ_ONCE(shm[0]) != WB_MAGIC || READ_ONCE(ours[0]) != WB_MAGIC)
		return;
	r = READ_ONCE(shm[1]) - wb_guard_buf;
	WRITE_ONCE(ours[1], r);
	pip.video_addr = pip.wb.wb_ba[r % pip.wb.num_of_piece];
	lcd200_hw_set_plane_addr(0, pip.video_addr);
	pip.wb_frames++;
}

static int pip_set_wbaddr_ex(const struct lcd200_wbaddr_ex *x)
{
	unsigned long flags;
	unsigned int i;
	u32 *shm = NULL, *old;

	if (x->enable) {
		/* the vendor needs a ring (2 and more); the shared memory as LCD310's */
		if (x->num_of_piece < 2 || x->num_of_piece > WB_PIECES || !x->share_mem_ba ||
		    (x->share_mem_ba & 0x3F) || !x->share_mem_sz || (x->share_mem_sz & 0x7F))
			return -EINVAL;
		for (i = 0; i < x->num_of_piece; i++)
			if (!x->wb_ba[i] || x->wb_ba[i] > U32_MAX)	/* the plane takes 32 bits */
				return -EINVAL;
		shm = memremap(x->share_mem_ba, x->share_mem_sz, MEMREMAP_WB);
		if (!shm)
			return -ENOMEM;
		/* our half: the magic, nothing read yet */
		memset(shm + x->share_mem_sz / 8, 0, x->share_mem_sz / 2);
		shm[x->share_mem_sz / 8 + 1] = 0xFFFFFFFFu;
		shm[x->share_mem_sz / 8] = WB_MAGIC;
	}
	mutex_lock(&pip.lock);
	if (x->enable)
		lcd200_hw_set_plane_fmt(0, LCD200_VIM_YUV422);
	spin_lock_irqsave(&pip.jlock, flags);
	old = pip.wb_shm;
	pip.wb_shm = shm;
	if (x->enable) {
		pip.wb = *x;
		pip.wb_frames = 0;
	} else {
		memset(&pip.wb, 0, sizeof(pip.wb));
		if (old)
			pip_plane0(pip.playing ? pip.playing->in_buf.buf[0].addr_pa : 0);
	}
	spin_unlock_irqrestore(&pip.jlock, flags);
	if (!x->enable && old)
		lcd200_hw_set_plane_fmt(0, pip.plane[0].vim);
	mutex_unlock(&pip.lock);
	if (old)
		memunmap(old);
	return 0;
}

/* for kernel users (the selftests): SET_WBADDR_EX */
int flcd200_set_wbaddr_ex(const struct lcd200_wbaddr_ex *wb)
{
	return wb ? pip_set_wbaddr_ex(wb) : -EINVAL;
}
EXPORT_SYMBOL(flcd200_set_wbaddr_ex);

/* every frame: the newest waiting frame goes up, what it replaces finishes */
static void pip_vsync(void *data)
{
	struct video_entity_job_t *done[PIP_JOBQ + 1];
	struct video_entity_job_t *next = NULL;
	unsigned int n = 0, i;
	unsigned long flags;

	spin_lock_irqsave(&pip.jlock, flags);
	pip.frames++;
	for (i = 0; i < LCD200_PLANES; i++) {
		if (pip.gui_dirty[i] && !(i == 0 && pip.video_addr)) {
			lcd200_hw_set_plane_addr(i, pip.gui_addr[i]);
			pip.gui_dirty[i] = false;
		}
	}
	while (pip.qcount) {
		struct video_entity_job_t *j = pip.q[pip.qhead];

		pip.qhead = (pip.qhead + 1) % PIP_JOBQ;
		pip.qcount--;
		if (next) {
			done[n++] = next;	/* replaced before it was shown */
			pip.jobs_dropped++;
		}
		next = j;
	}
	if (next) {
		video_preprocess(next, NULL);
		pip_plane0(next->in_buf.buf[0].addr_pa);
		if (pip.playing)
			done[n++] = pip.playing;
		pip.playing = next;
	}
	pip_wb_vsync();
	pip.jobs_done += n;
	/*
	 * one report for frame ends it has not seen; scheduled under jlock,
	 * so that once pip_register_clock(NULL) has taken it no frame end
	 * schedules again (pip_exit kills the tasklet after that)
	 */
	if (pip.clk)
		tasklet_schedule(&pip.tick_tl);
	spin_unlock_irqrestore(&pip.jlock, flags);

	for (i = 0; i < n; i++)
		job_finish(done[i], JOB_STATUS_FINISH);
}

/* the frame-end report to gs's clock, out of the hard interrupt */
static void pip_tick_fn(struct tasklet_struct *t)
{
	unsigned long flags;
	void *clk;

	spin_lock_irqsave(&pip.jlock, flags);
	clk = pip.clk;
	if (clk)
		pip.ticks++;
	spin_unlock_irqrestore(&pip.jlock, flags);
	if (clk)
		video_process_tick(clk, (unsigned int)ktime_to_ms(ktime_get()), NULL);
}

/* em_register_clock: gs's clock for this display (NULL: none any more) */
static int pip_register_clock(void *clk)
{
	unsigned long flags;

	spin_lock_irqsave(&pip.jlock, flags);
	pip.clk = clk;
	spin_unlock_irqrestore(&pip.jlock, flags);
	return 0;
}

/* em: called with its lock held, interrupts off */
static int pip_putjob(void *data)
{
	struct video_entity_job_t *job = data;
	unsigned long flags;
	int ret = 0;

	spin_lock_irqsave(&pip.jlock, flags);
	/* the plane address register is 32 bits, whatever width em gives */
	if (!job->in_buf.buf[0].addr_pa || (u64)job->in_buf.buf[0].addr_pa > U32_MAX ||
	    pip.qcount == PIP_JOBQ) {
		ret = -1;
	} else {
		pip.q[(pip.qhead + pip.qcount) % PIP_JOBQ] = job;
		pip.qcount++;
		pip.jobs_in++;
	}
	spin_unlock_irqrestore(&pip.jlock, flags);
	return ret;
}

/* the fd stops: plane 0 back to its framebuffer, every frame we hold finishes */
static int pip_stop(unsigned int fd)
{
	struct video_entity_job_t *done[PIP_JOBQ + 1];
	unsigned int n = 0, i;
	unsigned long flags;

	spin_lock_irqsave(&pip.jlock, flags);
	while (pip.qcount) {
		done[n++] = pip.q[pip.qhead];
		pip.qhead = (pip.qhead + 1) % PIP_JOBQ;
		pip.qcount--;
	}
	if (pip.playing) {
		done[n++] = pip.playing;
		pip.playing = NULL;
	}
	pip_plane0(0);
	pip.jobs_done += n;
	spin_unlock_irqrestore(&pip.jlock, flags);
	for (i = 0; i < n; i++)
		job_finish(done[i], JOB_STATUS_FINISH);
	return 0;
}

static int pip_entity_register(void)
{
	if (pip.entity_on || pip.mp.homology || d1wb)
		return 0;
	memset(&pip.entity, 0, sizeof(pip.entity));
	pip.entity.type = TYPE_DISPLAY2;
	strscpy(pip.entity.name, "lcd200vg", sizeof(pip.entity.name));
	pip.entity.chips = 1;
	pip.entity.engines = 1;
	pip.entity.minors = 1;
	pip.ops.putjob = pip_putjob;
	pip.ops.stop = pip_stop;
	pip.ops.register_clock = pip_register_clock;
	pip.entity.ops = &pip.ops;
	if (video_entity_register(&pip.entity) < 0) {
		pr_err("flcd200-pip: cannot register lcd200vg to em\n");
		return -EIO;
	}
	pip.entity_on = true;
	return 0;
}

static void pip_entity_deregister(void)
{
	if (!pip.entity_on)
		return;
	pip_stop(0);
	video_entity_deregister(&pip.entity);
	pip.entity_on = false;
}

/* ---- framebuffer memory ---- */

static void plane_free_mem(struct pip_plane *p)
{
	if (p->mem)
		vos_mem_release_contiguous(p->mem);
	if (p->remap)
		memunmap(p->remap);
	p->mem = NULL;
	p->remap = NULL;
}

/* memory for a plane: the HDAL's buffer, or ours of size bytes */
static int plane_get_mem(struct pip_plane *p, phys_addr_t paddr, size_t size,
			 phys_addr_t *pa, void **va)
{
	if (paddr) {
		void *v = memremap(paddr, size, MEMREMAP_WC);

		if (!v)
			return -ENOMEM;
		plane_free_mem(p);
		p->remap = v;
		*pa = paddr;
		*va = v;
		return 0;
	}
	plane_free_mem(p);
	vos_mem_init_info(&p->info, VOS_MEM_TYPE_NONCACHE, PAGE_ALIGN(size), NULL);
	p->mem = vos_mem_alloc_contiguous(&p->info);
	if (!p->mem)
		return -ENOMEM;
	memset((void *)p->info.vaddr, 0, size);
	*pa = p->info.paddr;
	*va = (void *)p->info.vaddr;
	return 0;
}

static unsigned int plane_buffers(int plane)
{
	unsigned int n = plane == 0 ? fb0_num : plane == 1 ? fb1_num : fb2_num;

	if (plane == 1 && !fb1_pan_display && n > 1)
		n = 1;
	return max(n, 1u);
}

/* ---- the display ---- */

static int pip_apply(void)
{
	const struct lcd200_timing *t = lcd200_timing_of(pip.otype);
	unsigned int w, h, i;
	int ret, codec;

	if (!pip.fbs_ready)
		return -EAGAIN;
	if (!t || lcd200_indim_size(pip.indim, &w, &h))
		return -EINVAL;
	if (w != t->xres || h != t->yres) {
		pr_err("flcd200-pip: desk %ux%u != output %ux%u: LCD210 has no scaler\n",
		       w, h, t->xres, t->yres);
		return -EINVAL;
	}
	for (i = 0; i < LCD200_PLANES; i++) {
		lcd200_hw_set_plane_fmt(i, pip.plane[i].vim);
		lcd200_hw_set_plane_addr(i, i == 0 && pip.video_addr ? pip.video_addr :
					 ffb200_scanout(pip.plane[i].fb));
		if (i)
			lcd200_hw_set_window(i, pip.plane[i].win_x, pip.plane[i].win_y,
					     pip.plane[i].win_w ?: w, pip.plane[i].win_h ?: h);
	}
	lcd200_hw_set_pip_mode(pip.pip_mode);
	lcd200_hw_set_priority(pip.layer[0], pip.layer[1], pip.layer[2]);
	lcd200_hw_set_blend(pip.blend_h, pip.blend_l);
	ret = lcd200_hw_set_mode(pip.otype);
	if (ret)
		return ret;
	/*
	 * the mode leaves colour management at the vendor's defaults
	 * (0x2000, 0x2000, 0x422008, 0x40000); only what the HDAL or a
	 * user set through the IQ calls goes back on top
	 */
	if (pip.iq_set)
		lcd200_hw_set_iq(&pip.iq);
	pip.running = true;
#ifdef LCD200_CVBS_DAC_AT_INIT
	lcd200_hw_cvbs_dac(1);		/* NA51068's pip_post_init() */
#endif

	/* the encoder behind it */
	codec = lcd200_otype_codec(pip.otype);
	if (pip.codec_on)
		codec_pip_remove_device(0, &pip.codec, LCDC_210);
	pip.codec_on = false;
	memset(&pip.vinfo, 0, sizeof(pip.vinfo));
	pip.vinfo.video_out_type = t->tv ? VOUT_TYPE_TV : VOUT_TYPE_VGA;
	pip.vinfo.video_out_res = pip.otype == LCD200_OTYPE_CVBS_PAL ? VOUT_RES_PAL :
				  pip.otype == LCD200_OTYPE_CVBS_NTSC ? VOUT_RES_NTSC :
				  pip.otype == LCD200_OTYPE_VGA_1024x768x60 ? VOUT_RES_1024x768 :
				  pip.otype == LCD200_OTYPE_VGA_1280x720x60 ? VOUT_RES_1280x720 :
				  pip.otype == LCD200_OTYPE_VGA_1280x1024x60 ? VOUT_RES_1280x1024 :
				  pip.otype == LCD200_OTYPE_VGA_1600x1200x60 ? VOUT_RES_1600x1200 :
				  VOUT_RES_1920x1080;
	pip.vinfo.video_out_source = VOUT_SOURCE_LCD210_0;
	pip.vinfo.video_out_mode = VOUT_MODE_RGB888;
	pip.vinfo.video_out_fps = t->fps == 25 ? VOUT_FPS_25 : t->fps == 30 ? VOUT_FPS_30 :
				  VOUT_FPS_60;
	pip.vinfo.pixclock = t->pixclk_khz * 1000UL;
	memset(&pip.codec, 0, sizeof(pip.codec));
	pip.codec.device.output_type = codec;
	pip.codec.device.tunnel_data = &pip.vinfo;
	if (codec >= 0 && codec_pip_new_device(0, &pip.codec, LCDC_210) == 0)
		pip.codec_on = true;
	return 0;
}

static void pip_shutdown(void)
{
	pip_stop(0);
	if (pip.codec_on)
		codec_pip_remove_device(0, &pip.codec, LCDC_210);
	pip.codec_on = false;
	lcd200_hw_enable(0);
#ifdef LCD200_CVBS_DAC_AT_INIT
	if (pip.running)
		lcd200_hw_cvbs_dac(0);	/* NA51068's pip_post_cleanup() */
#endif
	pip.running = false;
}

/*
 * A buffer of len bytes the HDAL gave for a w x h plane: the plane's format
 * is kept if one picture of it fits, else (a buffer sized for fewer bits a
 * pixel than the format has) the palette format of the most bits that
 * fits; the panning buffers are as many as fit (at least one).
 */
static void plane_fit(struct pip_plane *p, unsigned int w, unsigned int h, size_t len,
		      unsigned int *bufs)
{
	static const int pal[] = { LCD200_VIM_RGB8, LCD200_VIM_RGB4BPP, LCD200_VIM_RGB2BPP,
				   LCD200_VIM_RGB1BPP };
	unsigned int k;

	if ((size_t)w * h * lcd200_vim_bpp(p->vim) / 8 > len) {
		for (k = 0; k < ARRAY_SIZE(pal); k++)
			if ((size_t)w * h * lcd200_vim_bpp(pal[k]) / 8 <= len)
				break;
		if (k < ARRAY_SIZE(pal)) {
			pr_info("flcd200-pip: plane buffer 0x%zx bytes: %ux%u at %u bits a pixel\n",
				len, w, h, lcd200_vim_bpp(pal[k]));
			p->vim = pal[k];
		}
	}
	while (*bufs > 1 && (size_t)w * h * lcd200_vim_bpp(p->vim) / 8 * *bufs > len)
		(*bufs)--;
}

/* (re)size plane i's framebuffer: its fb_info lock and lock held */
static int pip_setup_plane(unsigned int i, const lcd200_drv_mp_t *mp)
{
	struct pip_plane *p = &pip.plane[i];
	unsigned int w = mp ? mp->plane[i].max_w : fb_max_wh[0];
	unsigned int h = mp ? mp->plane[i].max_h : fb_max_wh[1];
	unsigned int bufs = plane_buffers(i);
	size_t need;
	phys_addr_t pa;
	void *va;
	int ret;

	if (!w || !h) {
		w = fb_max_wh[0];
		h = fb_max_wh[1];
	}
	if (mp && mp->plane[i].buf_paddr && mp->plane[i].max_bpp > 0) {
		/*
		 * As the vendor's SET_MP_INIT: a buffer the HDAL gives
		 * must hold max_w x max_h (16-aligned) at max_bpp, in
		 * 4 KiB pages; the plane's format is then fitted to it
		 */
		need = ALIGN((size_t)ALIGN(w, 16) * ALIGN(h, 16) * mp->plane[i].max_bpp / 8,
			     4096);
		if (mp->plane[i].buf_len < need) {
			pr_err("flcd200-pip: plane %u: hdal buffer is too small (0x%x, 0x%zx)\n",
			       i, mp->plane[i].buf_len, need);
			return -EINVAL;
		}
		plane_fit(p, w, h, mp->plane[i].buf_len, &bufs);
	}
	need = (size_t)w * h * lcd200_vim_bpp(p->vim) / 8 * bufs;
	if (mp && mp->plane[i].buf_paddr > U32_MAX) {	/* the plane takes 32 bits */
		pr_err("flcd200-pip: plane %u buffer at 0x%lx\n", i, mp->plane[i].buf_paddr);
		return -EINVAL;
	}
	if (mp && mp->plane[i].buf_paddr && mp->plane[i].buf_len < need) {
		pr_err("flcd200-pip: plane %u buffer 0x%x bytes < 0x%zx\n", i,
		       mp->plane[i].buf_len, need);
		return -EINVAL;
	}
	if (i == 1 && fb0_fb1_share) {
		const struct ffb200_cfg *c0 = ffb200_cfg(pip.plane[0].fb);

		ret = ffb200_set_mem(p->fb, c0->paddr, c0->vaddr, c0->size, w, h, bufs,
				     p->vim);
	} else {
		ret = plane_get_mem(p, mp ? mp->plane[i].buf_paddr : 0,
				    mp && mp->plane[i].buf_paddr ? mp->plane[i].buf_len : need,
				    &pa, &va);
		if (!ret)
			ret = ffb200_set_mem(p->fb, pa, va,
					     mp && mp->plane[i].buf_paddr ?
					     mp->plane[i].buf_len : need, w, h, bufs, p->vim);
	}
	return ret;
}

/*
 * (re)size the framebuffers to max_w x max_h of their formats, in new
 * memory; setup held (or at load). Each plane under its fb_info lock, then
 * lock, as an fb ioctl takes them.
 */
static int pip_setup_planes(const lcd200_drv_mp_t *mp)
{
	unsigned int i;
	int ret = 0;

	for (i = 0; i < LCD200_PLANES && !ret; i++) {
		struct ffb200 *fb = pip.plane[i].fb;
		bool locked = ffb200_lock(fb);

		mutex_lock(&pip.lock);
		ret = pip_setup_plane(i, mp);
		mutex_unlock(&pip.lock);
		ffb200_unlock(fb, locked);
	}
	return ret;
}

static int pip_create_fbs(void);
static void pip_destroy_fbs(void);

static int pip_mp_init(int chip, lcd200_drv_mp_t *mp, int len)
{
	int ret;

	if (len < (int)sizeof(*mp))
		return -EINVAL;
	mutex_lock(&pip.setup);
	mutex_lock(&pip.lock);
	pip_shutdown();
	pip.fbs_ready = false;
	pip.indim = mp->indim;
	pip.otype = mp->otype;
	mutex_unlock(&pip.lock);
	/* the framebuffers' locks come before lock */
	ret = pip_create_fbs();
	if (!ret)
		ret = pip_setup_planes(mp);
	mutex_lock(&pip.lock);
	pip.fbs_ready = !ret;
	if (!ret)
		ret = pip_apply();
	if (!ret) {
		pip.mp = *mp;
		pip.mp_init_done = 1;
		if (mp->homology)
			pip_entity_deregister();
		else
			pip_entity_register();
	}
	mutex_unlock(&pip.lock);
	mutex_unlock(&pip.setup);
	return ret;
}

static int pip_mp_uninit(int chip)
{
	mutex_lock(&pip.setup);
	mutex_lock(&pip.lock);
	pip_shutdown();
	pip.fbs_ready = false;
	pip.mp_init_done = 0;
	mutex_unlock(&pip.lock);
	pip_destroy_fbs();
	mutex_unlock(&pip.setup);
	return 0;
}

/* ---- the lcd200_drv_* ops ---- */

static int op_set_deskres_otype(int chip, lcd200_drv_indim_t indim, lcd200_drv_otype_t otype)
{
	int old_i = pip.indim, old_o = pip.otype, ret;

	mutex_lock(&pip.lock);
	pip.indim = indim;
	pip.otype = otype;
	ret = pip_apply();
	if (ret) {
		pip.indim = old_i;
		pip.otype = old_o;
	}
	mutex_unlock(&pip.lock);
	return ret;
}

static int op_get_deskres_otype(int chip, lcd200_drv_indim_t *indim, lcd200_drv_otype_t *otype)
{
	*indim = pip.indim;
	*otype = pip.otype;
	return 0;
}

static int op_set_deskres(int chip, lcd200_drv_indim_t indim)
{
	return op_set_deskres_otype(chip, indim, pip.otype);
}

static int op_get_deskres(int chip, lcd200_drv_indim_t *indim)
{
	*indim = pip.indim;
	return 0;
}

static int op_set_otype(int chip, lcd200_drv_otype_t otype)
{
	return op_set_deskres_otype(chip, pip.indim, otype);
}

static int op_get_otype(int chip, lcd200_drv_otype_t *otype)
{
	*otype = pip.otype;
	return 0;
}

static int op_get_plane_paddr(int chip, int plane, phys_addr_t *paddr, u32 *vaddr)
{
	const struct ffb200_cfg *c;

	if (plane < 0 || plane >= LCD200_PLANES)
		return -EINVAL;
	if (!pip.plane[plane].fb)
		return -ENODEV;
	c = ffb200_cfg(pip.plane[plane].fb);
	*paddr = c->paddr;
	if (vaddr)
		*vaddr = (u32)(uintptr_t)c->vaddr;
	return 0;
}

static int op_set_plane_paddr(int chip, int plane, phys_addr_t paddr)
{
	if (plane < 0 || plane >= LCD200_PLANES)
		return -EINVAL;
	return lcd200_hw_set_plane_addr(plane, paddr);
}

/* the plane's framebuffer (if any) locked by this task */
static int pip_set_infmt(int plane, lcd200_drv_infmt_t infmt)
{
	int vim = lcd200_infmt_vim(infmt), ret;

	if (plane < 0 || plane >= LCD200_PLANES || vim < 0)
		return -EINVAL;
	mutex_lock(&pip.lock);
	ret = pip.plane[plane].fb ? ffb200_set_vim(pip.plane[plane].fb, vim) : 0;
	if (!ret) {
		pip.plane[plane].vim = vim;
		ret = lcd200_hw_set_plane_fmt(plane, vim);
	}
	mutex_unlock(&pip.lock);
	return ret;
}

/* lcd200_drv_set_infmt(): the framebuffer's lock first, as /dev/fbN's SET_INFMT has it */
static int op_set_infmt(int chip, int plane, lcd200_drv_infmt_t infmt)
{
	struct ffb200 *fb;
	bool locked = false;
	int ret;

	if (plane < 0 || plane >= LCD200_PLANES)
		return -EINVAL;
	mutex_lock(&pip.setup);
	fb = pip.plane[plane].fb;
	if (fb)
		locked = ffb200_lock(fb);
	ret = pip_set_infmt(plane, infmt);
	if (fb)
		ffb200_unlock(fb, locked);
	mutex_unlock(&pip.setup);
	return ret;
}

static int op_get_infmt(int chip, int plane, lcd200_drv_infmt_t *infmt)
{
	if (plane < 0 || plane >= LCD200_PLANES)
		return -EINVAL;
	*infmt = lcd200_vim_infmt(pip.plane[plane].vim);
	return 0;
}

static int op_set_ckey(int chip, lcd200_drv_ckey_t *ck)
{
	lcd200_hw_set_ckey(ck->enable, (ck->ckey_r & 0xff) << 16 | (ck->ckey_g & 0xff) << 8 |
			   (ck->ckey_b & 0xff));
	return 0;
}

static int op_set_chanstate(int chip, u32 mode)
{
	if (mode > 2)
		return -EINVAL;
	pip.pip_mode = mode;
	lcd200_hw_set_pip_mode(mode);
	return 0;
}

static int op_get_chanstate(int chip, u32 *mode)
{
	*mode = pip.pip_mode;
	return 0;
}

static int op_set_layermapping(int chip, int l0, int l1, int l2)
{
	if ((unsigned int)l0 > 2 || (unsigned int)l1 > 2 || (unsigned int)l2 > 2)
		return -EINVAL;
	pip.layer[0] = l0;
	pip.layer[1] = l1;
	pip.layer[2] = l2;
	lcd200_hw_set_priority(l0, l1, l2);
	return 0;
}

static int op_get_layermapping(int chip, int *l0, int *l1, int *l2)
{
	*l0 = pip.layer[0];
	*l1 = pip.layer[1];
	*l2 = pip.layer[2];
	return 0;
}

static int op_set_blend(int chip, u32 h, u32 l)
{
	if (h > 255 || l > 255)
		return -EINVAL;
	pip.blend_h = h;
	pip.blend_l = l;
	lcd200_hw_set_blend(h, l);
	return 0;
}

static int op_get_blend(int chip, u32 *h, u32 *l)
{
	*h = pip.blend_h;
	*l = pip.blend_l;
	return 0;
}

static int op_set_argb1555(int chip, int chan, int a0, int a1)
{
	if (chan < 0 || chan >= LCD200_PLANES)
		return -EINVAL;
	pip.alpha[chan][0] = a0;
	pip.alpha[chan][1] = a1;
	return 0;
}

static int op_get_argb1555(int chip, int chan, int *a0, int *a1)
{
	if (chan < 0 || chan >= LCD200_PLANES)
		return -EINVAL;
	*a0 = pip.alpha[chan][0];
	*a1 = pip.alpha[chan][1];
	return 0;
}

static int op_set_palette(int chip, int idx, int val)
{
	if (idx < 1 || idx > 255)
		return -EINVAL;
	lcd200_hw_set_palette(idx, val);
	return 0;
}

static int op_get_sysinfo(int chip, lcd200_drv_sysinfo_t *si)
{
	const struct lcd200_timing *t = lcd200_timing_of(pip.otype);
	unsigned int w = 0, h = 0;

	memset(si, 0, sizeof(*si));
	if (!lcd200_indim_size(pip.indim, &w, &h)) {
		si->idim_xres = w;
		si->idim_yres = h;
	}
	if (t) {
		si->odim_xres = t->xres;
		si->odim_yres = t->yres;
		si->fps = t->fps;
	}
	return 0;
}

static int op_set_srcfps(int chip, int fps)
{
	return 0;	/* the output keeps its own rate */
}

/* no EDID behind CVBS or this VGA DAC: what the controller can drive */
static int op_get_edid(int chip, lcd200_drv_edid_t *e)
{
	int i;

	memset(e, 0, sizeof(*e));
	for (i = 0; i <= LCD200_OTYPE_VGA_1920x1080x60; i++)
		e->otype[e->valid_num++] = i;
	return 0;
}

static int op_get_iq(int chip, lcd200_drv_iq_t *iq)
{
	*iq = pip.iq;
	return 0;
}

static int op_set_iq(int chip, lcd200_drv_iq_t *iq)
{
	if (iq->brightness < -127 || iq->brightness > 127 || iq->contrast.contrast < 1 ||
	    iq->contrast.contrast > 31 || iq->hue.cos_val < -32 || iq->hue.cos_val > 32 ||
	    iq->hue.sin_val < -32 || iq->hue.sin_val > 32 || iq->sharpness.k0 > 15 ||
	    iq->sharpness.k1 > 15 || iq->sharpness.threshold0 > 255 ||
	    iq->sharpness.threshold1 > 255)
		return -EINVAL;
	pip.iq = *iq;
	pip.iq_set = true;
	lcd200_hw_set_iq(iq);
	return 0;
}

static int op_set_dispdev(int chip, unsigned int bmap)
{
	/* the only paths are fixed: CVBS to the TV encoder, RGB to the VGA DAC */
	/* (the VGA DAC's source follows the output, through lcd_codec) */
	if (bmap & ~(CVBS_LCD200 | VGA_LCD200_RGB))
		return -EINVAL;
	return 0;
}

static lcd200_cmn_ops_t pip_ops = {
	.set_deskres_otype = op_set_deskres_otype,
	.get_deskres_otype = op_get_deskres_otype,
	.set_deskres = op_set_deskres,
	.get_deskres = op_get_deskres,
	.set_otype = op_set_otype,
	.get_otype = op_get_otype,
	.get_plane_paddr = op_get_plane_paddr,
	.set_plane_paddr = op_set_plane_paddr,
	.set_infmt = op_set_infmt,
	.get_infmt = op_get_infmt,
	.set_ckey = op_set_ckey,
	.set_chanstate = op_set_chanstate,
	.get_chanstate = op_get_chanstate,
	.set_layermapping = op_set_layermapping,
	.get_layermapping = op_get_layermapping,
	.set_blend = op_set_blend,
	.get_blend = op_get_blend,
	.set_argb1555 = op_set_argb1555,
	.get_argb1555 = op_get_argb1555,
	.set_palette = op_set_palette,
	.get_sysinfo = op_get_sysinfo,
	.set_srcfps = op_set_srcfps,
	.get_edid = op_get_edid,
	.get_iq = op_get_iq,
	.set_iq = op_set_iq,
	.set_mp_init = pip_mp_init,
	.set_mp_uninit = pip_mp_uninit,
	.set_dispdev = op_set_dispdev,
};

/* ---- framebuffer ioctls (LCD200_IOC_*) and panning ---- */

static int fb_plane(struct ffb200 *fb)
{
	return ffb200_cfg(fb)->plane;
}

#define COPY_IN(x)	do { if (copy_from_user(&(x), argp, sizeof(x))) return -EFAULT; } while (0)
#define COPY_OUT(x)	(copy_to_user(argp, &(x), sizeof(x)) ? -EFAULT : 0)

/*
 * LCD200_IOC_SET_IOCURSOR, as the vendor's dev_cursor(): wider or taller
 * than 32 -ENXIO; a new image, shape or colour map hides the cursor first;
 * FB_CUR_SETPOS places it (the image's top left); the colour map's
 * entries start..len (up to 3; the vendor also wrote entry 0, over the
 * place register) become colours 1..3 in YCbCr (BT.601, the vendor's
 * integer arithmetic on the components' low bytes); a 32-line 2-bit image
 * is loaded; enable shows it.
 */
static int pip_cursor_k(const struct lcd200_fb_cursor *cp)
{
	const struct lcd200_fb_cursor c = *cp;	/* its pointers are the caller's */
	int i;

	if (c.image.width > LCD200_CURSOR_SIZE || c.image.height > LCD200_CURSOR_SIZE)
		return -ENXIO;
	if (c.set & (0x01 | 0x10 | 0x08))	/* SETIMAGE, SETSHAPE, SETCMAP */
		lcd200_hw_cursor_enable(0);
	if (c.set & 0x08) {
		for (i = max(c.image.cmap.start, 1u); i <= min(c.image.cmap.len, 3u); i++) {
			u16 r, g, b;
			int y, cb, cr;

			if (get_user(r, (u16 __user *)c.image.cmap.red + i) ||
			    get_user(g, (u16 __user *)c.image.cmap.green + i) ||
			    get_user(b, (u16 __user *)c.image.cmap.blue + i))
				return -EFAULT;
			r &= 0xff;
			g &= 0xff;
			b &= 0xff;
			y = (257 * r + 504 * g + 98 * b) / 1000 + 16;
			cb = (-148 * r - 291 * g + 439 * b) / 1000 + 128;
			cr = (439 * r - 368 * g - 71 * b) / 1000 + 128;
			lcd200_hw_cursor_color(i, y << 16 | cb << 8 | cr);
		}
	}
	if ((c.set & 0x01) && c.image.depth == 2 && c.image.height == LCD200_CURSOR_SIZE) {
		unsigned char img[LCD200_CURSOR_SIZE * 8];
		unsigned int w[64];

		if (copy_from_user(img, (void __user *)c.image.data, sizeof(img)))
			return -EFAULT;
		lcd200_cursor_words(img, w);
		lcd200_hw_cursor_image(w);
	}
	if (c.set & 0x02)
		lcd200_hw_cursor_pos(c.image.dx, c.image.dy);
	lcd200_hw_cursor_enable(c.enable);
	return 0;
}

static int pip_cursor(void __user *argp)
{
	struct lcd200_fb_cursor c;

	if (copy_from_user(&c, argp, sizeof(c)))
		return -EFAULT;
	return pip_cursor_k(&c);
}

static int pip_fb_ioctl(struct ffb200 *fb, unsigned int cmd, unsigned long arg)
{
	void __user *argp = (void __user *)arg;
	int plane = fb_plane(fb);
	int ret;

	switch (cmd) {
	case LCD200_IOC_GET_EDID: {
		lcd200_drv_edid_t e;

		op_get_edid(0, &e);
		return COPY_OUT(e);
	}
	case LCD200_IOC_SET_EDID: {
		unsigned int otype;

		COPY_IN(otype);
		return op_set_otype(0, otype);
	}
	case LCD200_IOC_GET_FBPADDR: {
		/* the vendor's copies an unsigned long, whatever the number says */
		unsigned long pa = ffb200_cfg(fb)->paddr;

		return COPY_OUT(pa);
	}
	case LCD200_IOC_GET_INDIM_OTYPE: {
		struct lcd200_indim_otype io = { pip.indim, pip.otype };

		return COPY_OUT(io);
	}
	case LCD200_IOC_SET_INDIM_OTYPE: {
		struct lcd200_indim_otype io;

		COPY_IN(io);
		return op_set_deskres_otype(0, io.indim, io.otype);
	}
	case LCD200_IOC_SET_COLOR_KEY: {
		lcd200_drv_ckey_t ck;

		COPY_IN(ck);
		return op_set_ckey(0, &ck);
	}
	case LCD200_IOC_GET_INFMT: {
		unsigned int f = lcd200_vim_infmt(pip.plane[plane].vim);

		return COPY_OUT(f);
	}
	case LCD200_IOC_SET_INFMT: {
		unsigned int f;

		COPY_IN(f);
		return pip_set_infmt(plane, f);	/* the fb core holds this plane's lock */
	}
	case LCD200_IOC_GET_PLANE_STATE: {
		int m = pip.pip_mode;

		return COPY_OUT(m);
	}
	case LCD200_IOC_SET_PLANE_STATE: {
		int m;

		COPY_IN(m);
		return op_set_chanstate(0, m);
	}
	case LCD200_IOC_GET_LAYER_MAPPING: {
		struct lcd200_layer_mapping lm;

		op_get_layermapping(0, &lm.layerid[0], &lm.layerid[1], &lm.layerid[2]);
		return COPY_OUT(lm);
	}
	case LCD200_IOC_SET_LAYER_MAPPING: {
		struct lcd200_layer_mapping lm;

		COPY_IN(lm);
		return op_set_layermapping(0, lm.layerid[0], lm.layerid[1], lm.layerid[2]);
	}
	case LCD200_IOC_GET_BLENDING: {
		struct lcd200_blending b = { pip.blend_h, pip.blend_l };

		return COPY_OUT(b);
	}
	case LCD200_IOC_SET_BLENDING: {
		struct lcd200_blending b;

		COPY_IN(b);
		return op_set_blend(0, b.blend_h, b.blend_l);
	}
	case LCD200_IOC_SET_PALETTE: {
		lcd200_drv_palette_t p;

		COPY_IN(p);
		return op_set_palette(0, p.index, p.rgb565);
	}
	case LCD200_IOC_GET_INFO: {
		lcd200_drv_sysinfo_t si;

		op_get_sysinfo(0, &si);
		return COPY_OUT(si);
	}
	case LCD200_IOC_SET_DISPDEV: {
		int d;

		COPY_IN(d);
		return op_set_dispdev(0, d);
	}
	case LCD200_IOC_SET_CHIPSTATE: {
		int on;

		COPY_IN(on);
		lcd200_hw_enable(on && pip.running);
		lcd200_hw_cvbs_dac(on == 1);	/* the vendor's clock gate */
		return 0;
	}
	case LCD200_IOC_SET_IOCURSOR:
		return pip_cursor(argp);
	case LCD200_IOC_GET_IQ:
		return COPY_OUT(pip.iq);
	case LCD200_IOC_SET_IQ: {
		lcd200_drv_iq_t iq;

		COPY_IN(iq);
		return op_set_iq(0, &iq);
	}
	case LCD200_IOC_SET_WBADDR_EX: {
		struct lcd200_wbaddr_ex wb;

		COPY_IN(wb);
		/* plane 0 shows LCD310's write-back ring */
		ret = pip_set_wbaddr_ex(&wb);
		return ret;
	}
	case LCD200_IOC_SET_WB_XY_OFT: {
		struct lcd200_wb_xy_oft o;

		COPY_IN(o);
		mutex_lock(&pip.lock);
		pip.wb_xy_oft = o;
		mutex_unlock(&pip.lock);
		return 0;
	}
	case LCD200_IOC_GET_WB_XY_OFT_EN: {
		int en = READ_ONCE(cvbs_start_oft_en);	/* the vendor's: the parameter */

		return COPY_OUT(en);
	}
	case LCD200_IOC_SET_BOOTLOGO_STATE: {
		int st;

		COPY_IN(st);
		WRITE_ONCE(bootlogo_state, st);
		return 0;
	}
	}
	return -ENOTTY;
}

#if NVT_HAVE_COMPAT
/*
 * A 32-bit caller's framebuffer ioctls: GET_FBPADDR copies 4 bytes (as the
 * AArch32 vendor module), SET_IOCURSOR's struct fb_cursor is 72 bytes and
 * SET_WBADDR_EX's structure 64 (32-bit addresses), converted; the rest is
 * laid out alike.
 */
NVT_COMPAT_SIZE(struct lcd200_fb_cursor32, 72);
NVT_COMPAT_SIZE(struct lcd200_wbaddr_ex32, 64);

static int pip_fb_compat_ioctl(struct ffb200 *fb, unsigned int cmd, unsigned long arg)
{
	void __user *argp = compat_ptr(arg);
	int i;

	switch (cmd) {
	case LCD200_IOC_GET_FBPADDR: {
		phys_addr_t pa = ffb200_cfg(fb)->paddr;
		u32 pa32 = pa;

		if (pa > U32_MAX)
			return -EOVERFLOW;
		return COPY_OUT(pa32);
	}
	case LCD200_IOC_SET_IOCURSOR: {
		struct lcd200_fb_cursor32 c32;
		struct lcd200_fb_cursor c;

		COPY_IN(c32);
		memset(&c, 0, sizeof(c));
		c.set = c32.set;
		c.enable = c32.enable;
		c.rop = c32.rop;
		c.mask = (unsigned long)compat_ptr(c32.mask);
		c.hot_x = c32.hot_x;
		c.hot_y = c32.hot_y;
		c.image.dx = c32.image.dx;
		c.image.dy = c32.image.dy;
		c.image.width = c32.image.width;
		c.image.height = c32.image.height;
		c.image.fg_color = c32.image.fg_color;
		c.image.bg_color = c32.image.bg_color;
		c.image.depth = c32.image.depth;
		c.image.data = (unsigned long)compat_ptr(c32.image.data);
		c.image.cmap.start = c32.image.cmap.start;
		c.image.cmap.len = c32.image.cmap.len;
		c.image.cmap.red = (unsigned long)compat_ptr(c32.image.cmap.red);
		c.image.cmap.green = (unsigned long)compat_ptr(c32.image.cmap.green);
		c.image.cmap.blue = (unsigned long)compat_ptr(c32.image.cmap.blue);
		c.image.cmap.transp = (unsigned long)compat_ptr(c32.image.cmap.transp);
		return pip_cursor_k(&c);
	}
	case LCD200_IOC_SET_WBADDR_EX32: {
		struct lcd200_wbaddr_ex32 w32;
		struct lcd200_wbaddr_ex wb;

		COPY_IN(w32);
		memset(&wb, 0, sizeof(wb));
		wb.enable = w32.enable;
		wb.wb_lx = w32.wb_lx;
		wb.wb_ty = w32.wb_ty;
		wb.wb_rx = w32.wb_rx;
		wb.wb_by = w32.wb_by;
		wb.wb_width = w32.wb_width;
		wb.wb_height = w32.wb_height;
		for (i = 0; i < 5; i++)
			wb.wb_ba[i] = w32.wb_ba[i];
		wb.piece_buffer_sz = w32.piece_buffer_sz;
		wb.num_of_piece = w32.num_of_piece;
		wb.share_mem_ba = w32.share_mem_ba;
		wb.share_mem_sz = w32.share_mem_sz;
		return pip_set_wbaddr_ex(&wb);
	}
	}
	return pip_fb_ioctl(fb, cmd, (unsigned long)argp);
}
#endif

/* a pan: the new address goes up at the next frame */
static int pip_fb_pan(struct ffb200 *fb, u32 paddr)
{
	int plane = fb_plane(fb);
	unsigned long flags;

	spin_lock_irqsave(&pip.jlock, flags);
	pip.gui_addr[plane] = paddr;
	pip.gui_dirty[plane] = true;
	spin_unlock_irqrestore(&pip.jlock, flags);
	if (!lcd200_hw_is_enabled())
		lcd200_hw_set_plane_addr(plane, paddr);
	return 0;
}

/* ---- /dev/hdal_lcd200_0 ---- */

static long hdal_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	void __user *argp = (void __user *)arg;
	lcd200_drv_mp_t mp;
	int ret;

	switch (cmd) {
	case LCD200_IOC_SET_MP_INIT:
		COPY_IN(mp);
		ret = pip_mp_init(0, &mp, sizeof(mp));
		if (!ret)
			suspend_state = 1;
		return ret;
	case LCD200_IOC_SET_MP_UNINIT:
		pip_mp_uninit(0);
		suspend_state = 0;
		return 0;
	case LCD200_IOC_GET_MP_INIT_DONE:
		return COPY_OUT(pip.mp_init_done);
	case LCD200_IOC_GET_MP:
		/* the vendor copies the whole set-up out under an int-sized command */
		return copy_to_user(argp, &pip.mp, sizeof(pip.mp)) ? -EFAULT : 0;
	}
	return 0;	/* the vendor accepts anything else */
}

#if NVT_HAVE_COMPAT
/* a 32-bit caller: struct lcd200_mp is 168 bytes there, converted both ways */
NVT_COMPAT_SIZE(lcd200_drv_mp32_t, 0xa8);
NVT_COMPAT_OFFSET(lcd200_drv_mp32_t, plane[1].buf_paddr, 0x4c);

static long hdal_compat_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	void __user *argp = compat_ptr(arg);
	lcd200_drv_mp32_t c;
	lcd200_drv_mp_t mp;
	int i, j, ret;

	switch (cmd) {
	case LCD200_IOC_SET_MP_INIT32:
		COPY_IN(c);
		memset(&mp, 0, sizeof(mp));
		mp.indim = c.indim;
		mp.otype = c.otype;
		mp.fb0_fb1_buf_share = c.fb0_fb1_buf_share;
		mp.homology = c.homology;
		for (i = 0; i < 3; i++) {
			mp.plane[i].max_w = c.plane[i].max_w;
			mp.plane[i].max_h = c.plane[i].max_h;
			mp.plane[i].max_bpp = c.plane[i].max_bpp;
			mp.plane[i].gui_pan_display = c.plane[i].gui_pan_display;
			mp.plane[i].buf_paddr = c.plane[i].buf_paddr;
			mp.plane[i].buf_len = c.plane[i].buf_len;
			for (j = 0; j < 5; j++)
				mp.plane[i].reserved[j] = c.plane[i].reserved[j];
		}
		for (j = 0; j < 5; j++)
			mp.reserved[j] = c.reserved[j];
		ret = pip_mp_init(0, &mp, sizeof(mp));
		if (!ret)
			suspend_state = 1;
		return ret;
	case LCD200_IOC_GET_MP:
		/* int-sized command, the whole set-up out: the AArch32 layout */
		memset(&c, 0, sizeof(c));
		c.indim = pip.mp.indim;
		c.otype = pip.mp.otype;
		c.fb0_fb1_buf_share = pip.mp.fb0_fb1_buf_share;
		c.homology = pip.mp.homology;
		for (i = 0; i < 3; i++) {
			c.plane[i].max_w = pip.mp.plane[i].max_w;
			c.plane[i].max_h = pip.mp.plane[i].max_h;
			c.plane[i].max_bpp = pip.mp.plane[i].max_bpp;
			c.plane[i].gui_pan_display = pip.mp.plane[i].gui_pan_display;
			c.plane[i].buf_paddr = pip.mp.plane[i].buf_paddr;
			c.plane[i].buf_len = pip.mp.plane[i].buf_len;
			for (j = 0; j < 5; j++)
				c.plane[i].reserved[j] = pip.mp.plane[i].reserved[j];
		}
		for (j = 0; j < 5; j++)
			c.reserved[j] = pip.mp.reserved[j];
		return COPY_OUT(c);
	}
	/* UNINIT, INIT_DONE: ints */
	return hdal_ioctl(file, cmd, (unsigned long)argp);
}
#endif

static const struct file_operations hdal_fops = {
	.owner		= THIS_MODULE,
	.unlocked_ioctl	= hdal_ioctl,
	NVT_COMPAT_IOCTL(hdal_compat_ioctl)
};

static struct miscdevice hdal_misc = {
	.minor	= MISC_DYNAMIC_MINOR,
	.name	= "hdal_lcd200_0",
	.fops	= &hdal_fops,
};

/* ---- /proc/flcd200 ---- */

static const char *const otype_names[] = {
	"CVBS_NTSC", "CVBS_PAL", "VGA_1024x768", "VGA_1280x720", "VGA_1280x1024",
	"VGA_1600x1200", "VGA_1920x1080",
};

enum { P_OTYPE, P_INRES, P_PIPMODE, P_BLEND, P_STAT };

static int pip_proc_show(struct seq_file *m, void *v)
{
	unsigned int w = 0, h = 0, i;

	switch ((long)m->private) {
	case P_OTYPE:
		for (i = 0; i < ARRAY_SIZE(otype_names); i++)
			seq_printf(m, "%u: %s\n", i, otype_names[i]);
		seq_printf(m, "current: %d\n", pip.otype);
		break;
	case P_INRES:
		lcd200_indim_size(pip.indim, &w, &h);
		seq_printf(m, "desk_res %d: %ux%u\n", pip.indim, w, h);
		break;
	case P_PIPMODE:
		seq_printf(m, "PIP mode %u (0: plane 0, 1: + fb1, 2: + fb1 + fb2)\n",
			   pip.pip_mode);
		break;
	case P_BLEND:
		seq_printf(m, "blend high %u low %u\n", pip.blend_h, pip.blend_l);
		break;
	case P_STAT:
		seq_printf(m, "running %d mp_init_done %d frames %lu\n", pip.running,
			   pip.mp_init_done, pip.frames);
		seq_printf(m, "jobs in %lu done %lu dropped %lu waiting %u playing %d\n",
			   pip.jobs_in, pip.jobs_done, pip.jobs_dropped, pip.qcount,
			   pip.playing != NULL);
		seq_printf(m, "clock %s, frame ends reported %lu\n", pip.clk ? "on" : "off",
			   pip.ticks);
		if (pip.wb_shm)
			seq_printf(m, "write-back ring of %u (shared 0x%08lx): %lu frames\n",
				   pip.wb.num_of_piece, pip.wb.share_mem_ba, pip.wb_frames);
		break;
	}
	return 0;
}

static int pip_proc_open(struct inode *inode, struct file *file)
{
	return single_open(file, pip_proc_show, PDE_DATA(inode));
}

static ssize_t pip_proc_write(struct file *file, const char __user *buf, size_t n,
			      loff_t *ppos)
{
	long which = (long)PDE_DATA(file_inode(file));
	unsigned int a, b;
	char s[32];
	int k, ret = -EINVAL;

	if (n >= sizeof(s) || copy_from_user(s, buf, n))
		return -EINVAL;
	s[n] = 0;
	k = sscanf(s, "%u %u", &a, &b);
	if (k < 1)
		return -EINVAL;
	switch (which) {
	case P_OTYPE:
		ret = op_set_otype(0, a);
		break;
	case P_INRES:
		ret = op_set_deskres(0, a);
		break;
	case P_PIPMODE:
		ret = op_set_chanstate(0, a);
		break;
	case P_BLEND:
		ret = k == 2 ? op_set_blend(0, a, b) : -EINVAL;
		break;
	}
	return ret ? ret : n;
}

static const struct proc_ops pip_proc_ops = {
	.proc_open	= pip_proc_open,
	.proc_read	= seq_read,
	.proc_lseek	= seq_lseek,
	.proc_release	= single_release,
	.proc_write	= pip_proc_write,
};

static void pip_proc_init(void)
{
	static const char *const names[] = { "output_type", "input_res", "pip_mode", "blend",
					     "statistic" };
	struct proc_dir_entry *root = flcd200_proc_root();
	long i;

	if (!root)
		return;
	for (i = 0; i < ARRAY_SIZE(names); i++)
		pip.proc[i] = proc_create_data(names[i], i == P_STAT ? 0444 : 0644, root,
					       &pip_proc_ops, (void *)i);
}

static void pip_proc_remove(void)
{
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(pip.proc); i++)
		proc_remove(pip.proc[i]);
}

/* the line of /proc/flcd200_cmn/vg_info (open_vpd's lcd_info[]), once the mode is set */
static int pip_lcdinfo(int idx, struct vg_lcdinfo *i)
{
	const struct lcd200_timing *t;
	unsigned int w, h;
	int ret = -ENODEV;

	if (idx)
		return -ENODEV;
	mutex_lock(&pip.lock);
	t = pip.running ? lcd200_timing_of(pip.otype) : NULL;
	if (t && !lcd200_indim_size(pip.indim, &w, &h)) {
		i->lcd_id = 0;
		i->type = TYPE_DISPLAY2;
		i->fps = t->fps;
		i->fb0_w = pip.plane[0].win_w ? : w;
		i->fb0_h = pip.plane[0].win_h ? : h;
		i->desk_id = pip.indim;
		snprintf(i->desk_name, sizeof(i->desk_name), "%ux%u", w, h);
		i->desk_w = w;
		i->desk_h = h;
		i->out_id = pip.otype;
		snprintf(i->out_name, sizeof(i->out_name), "%ux%u@%u", t->xres, t->yres, t->fps);
		i->out_w = t->xres;
		i->out_h = t->yres;
		if (pip.plane[0].fb)
			i->fb_addr = ffb200_cfg(pip.plane[0].fb)->paddr;
		i->lcd_fmt = lcd200_vim_infmt(pip.plane[0].vim);
		ret = 0;
	}
	mutex_unlock(&pip.lock);
	return ret;
}

/* ---- load ---- */

/* setup held (or at load / unload); lock not held: unregistering takes the fb_info lock */
static void pip_destroy_fbs(void)
{
	unsigned int i;

	for (i = 0; i < LCD200_PLANES; i++) {
		struct ffb200 *fb;

		mutex_lock(&pip.lock);
		fb = pip.plane[i].fb;
		pip.plane[i].fb = NULL;
		mutex_unlock(&pip.lock);
		ffb200_destroy(fb);
		plane_free_mem(&pip.plane[i]);
	}
}

static const int def_vim[LCD200_PLANES] = {
	LCD200_VIM_YUV422, LCD200_VIM_ARGB1555, LCD200_VIM_ARGB1555,
};

/*
 * the framebuffers, in plane order, with a minimal placeholder memory;
 * setup held (or at load), lock not: registering takes the fb_info lock
 */
static int pip_create_fbs(void)
{
	unsigned int i;
	int ret;

	if (pip.plane[0].fb)
		return 0;
	for (i = 0; i < LCD200_PLANES; i++) {
		struct ffb200_cfg c = {
			.lcd_idx = 0, .plane = i, .xres = 16, .yres = 16, .buffers = 1,
			.vim = pip.plane[i].vim, .ioctl = pip_fb_ioctl, .pan = pip_fb_pan,
		};
		struct ffb200 *fb;
		phys_addr_t pa;
		void *va;

#if NVT_HAVE_COMPAT
		c.compat_ioctl = pip_fb_compat_ioctl;
#endif
		strscpy(c.id, plane_id[i], sizeof(c.id));
		c.size = PAGE_SIZE;
		ret = plane_get_mem(&pip.plane[i], 0, c.size, &pa, &va);
		if (ret)
			goto err;
		c.paddr = pa;
		c.vaddr = va;
		fb = ffb200_create(&c);
		if (IS_ERR(fb)) {
			ret = PTR_ERR(fb);
			goto err;
		}
		mutex_lock(&pip.lock);
		pip.plane[i].fb = fb;
		mutex_unlock(&pip.lock);
	}
	return 0;
err:
	pip_destroy_fbs();
	return ret;
}

static int __init pip_init(void)
{
	unsigned int i;
	int ret;

	ret = lcd200_hw_present();
	if (ret) {
		pr_err("flcd200-pip: no LCD210 (load open_flcd200-drv, check the tree)\n");
		return ret;
	}
	mutex_init(&pip.setup);
	mutex_init(&pip.lock);
	spin_lock_init(&pip.jlock);
	pip.indim = desk_res;
	pip.otype = output_type;
	/* 0x314 = 0xd8 as the vendor's at load: sub picture 1 over 2 over 0 */
	pip.layer[0] = 0;
	pip.layer[1] = 2;
	pip.layer[2] = 1;
	/* the vendor's 0x300 at load: sub picture 1 (low) opaque, 2 (high) not */
	pip.blend_h = 0;
	pip.blend_l = 255;
	/* the vendor's dev_reset() words, as its pip_get_iq() reads them back */
	pip.iq.contrast.contrast = 4;	/* 0x40c's 0x40000: slope 1 */
	pip.iq.hue.cos_val = 32;	/* 0x404's 0x2000 */
	pip.iq.sharpness.k0 = 2;	/* 0x408's 0x422008 */
	pip.iq.sharpness.k1 = 4;
	pip.iq.sharpness.threshold0 = 8;
	pip.iq.sharpness.threshold1 = 32;
	for (i = 0; i < LCD200_PLANES; i++)
		pip.plane[i].vim = def_vim[i];

	if (!suspend_state) {
		ret = pip_create_fbs();
		/* full-size buffers from fb_max_wh until the HDAL hands in its own */
		if (!ret)
			ret = pip_setup_planes(NULL);
		if (ret)
			goto err_fb;
	}

	ret = misc_register(&hdal_misc);
	if (ret)
		goto err_fb;
	lcd200_cmn_register_ops(0, &pip_ops);
	tasklet_setup(&pip.tick_tl, pip_tick_fn);
	lcd200_hw_set_vsync_cb(pip_vsync, &pip);
	ret = pip_entity_register();
	if (ret)
		goto err_misc;
	pip_proc_init();
	flcd200_register_lcdinfo(0, pip_lcdinfo);

	if (!suspend_state) {
		mutex_lock(&pip.lock);
		pip.fbs_ready = true;	/* made above */
		ret = pip_apply();
		mutex_unlock(&pip.lock);
		if (ret)
			pr_warn("flcd200-pip: desk_res %u / output_type %u not started (%d)\n",
				desk_res, output_type, ret);
	}
	if (pip.plane[0].fb)
		pr_info("flcd200-pip: fb%d..fb%d, running\n", ffb200_info(pip.plane[0].fb)->node,
			ffb200_info(pip.plane[LCD200_PLANES - 1].fb)->node);
	else
		pr_info("flcd200-pip: waiting for the HDAL set-up\n");
	return 0;

err_misc:
	lcd200_hw_set_vsync_cb(NULL, NULL);
	tasklet_kill(&pip.tick_tl);
	lcd200_cmn_deregister_ops(0);
	misc_deregister(&hdal_misc);
err_fb:
	pip_destroy_fbs();
	return ret;
}

static void __exit pip_exit(void)
{
	struct lcd200_wbaddr_ex off = { 0 };

	pip_set_wbaddr_ex(&off);
	flcd200_register_lcdinfo(0, NULL);
	pip_proc_remove();
	pip_entity_deregister();
	pip_register_clock(NULL);
	lcd200_hw_set_vsync_cb(NULL, NULL);
	tasklet_kill(&pip.tick_tl);
	lcd200_cmn_deregister_ops(0);
	misc_deregister(&hdal_misc);
	mutex_lock(&pip.lock);
	pip_shutdown();
	pip.fbs_ready = false;
	mutex_unlock(&pip.lock);
	pip_destroy_fbs();
}

module_init(pip_init);
module_exit(pip_exit);
MODULE_DESCRIPTION("NA51103 LCD210 planes, HDAL and videograph interface (open flcd200-pip)");
MODULE_LICENSE("GPL");
