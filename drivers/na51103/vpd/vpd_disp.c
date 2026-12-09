// SPDX-License-Identifier: GPL-2.0
/*
 * open_vpd: display features.
 *
 * Clear window (VPD_CLEAR_WINDOW, as the vendor's usr_clearwin): a still
 * picture (user memory, YUV420 or YUV422) scaled into a rectangle of every
 * frame of the display's input pool (disp<lcd>_in), so that a window no
 * line feeds shows it. Mode 1 paints at once; mode 0 is queued and painted
 * after the next graph apply. VPD_GET_CLEAR_STATE says 2 while a request
 * is queued, 0 while one is being painted, 1 when none is; a request still
 * queued 1 s after the first look at the state is dropped (the vendor's
 * watchdog).
 *
 * As the vendor's (scaler jobs from its clear-window kthread; mode 0 frame
 * by frame as the display takes them), the painting is not done in the
 * caller's ioctl, and mostly not by the CPU: neither VPD_CLEAR_WINDOW nor
 * the apply waits for it. open_vpd's own kthread worker (nice 19) takes
 * the request and the pool's frames under vpd_lock and paints without it.
 * A one-colour picture (the Apps' black "no video") is filled into every
 * frame by the HWCOPY engine (open_kdrv_hwcopy, block set; NA51068 has no
 * HWCOPY, there the CPU does all of it); any other
 * picture is painted by the CPU, nearest sample, into the first frame
 * (CLRWIN_BAND rows at a time with a cond_resched() between: the kernels
 * are not preemptible) and its rectangle copied into the others by the
 * engine (block copy), or by the CPU where the engine cannot take it. The
 * stock NVR Apps are sensitive to CPU work here: painting all 18 1280x1024
 * frames pixel by pixel inside the apply held the NBD80N36RA-KL-V3 App's
 * apply ioctl for about 0.56 s, three times at start-up; on the single CPU
 * of the AArch32 NBD80N32RA-KL-V3 even 0.1-0.3 s of CPU painting or cache
 * maintenance from a nice-19 or SCHED_IDLE thread during the App's
 * start-up did the same (a scratch frame written instead, or the frames
 * written or cache-cleaned only, too; 100 ms of busy waiting did not):
 * either App then came up without its login dialog. A hybrid
 * pool, a pool not laid out or a display format it does not know is left
 * as is (the request still completes, as the vendor's).
 *
 * Draw lines (VPD_DRAW_LINE): kept per display and returned, not drawn
 * (logged once).
 */
#include <linux/delay.h>
#include <linux/kthread.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include <linux/wait.h>
#include <kwrap/cpu.h>
#ifndef CHIP_NA51068
#include <kwrap/error_no.h>
#include <comm/hwcopy.h>
#endif
#include "vpd_int.h"

#define VPD_LCD_LINES	6
#define VPD_MAX_LINES	1024
#define CLRWIN_QUEUE	16			/* mode-0 requests a display keeps */
#define CLRWIN_MAX_PIC	(8u << 20)		/* bytes of one picture */
#define CLRWIN_FRAGS	20
#define CLRWIN_BAND	16			/* rows painted or copied between two cond_resched() */

static struct {
	void *lines;
	unsigned int n;
} lcd_lines[VPD_LCD_LINES];
static int warned;

struct clrwin_req {
	vpd_clr_win_t c;
	unsigned char *pic;
	unsigned long queued;			/* jiffies of the first look at it */
	int seen;
};

struct clrwin_list {
	struct clrwin_req q[CLRWIN_QUEUE];
	unsigned int n;
};

/* per display: mode-0 requests waiting for an apply, requests handed to the painter (vpd_lock) */
static struct clrwin_list clrwin[VPD_LCD_LINES], clrwin_todo[VPD_LCD_LINES];
/* the painter is writing into frames it took (set and cleared under vpd_lock) */
static int clrwin_painting;
static DECLARE_WAIT_QUEUE_HEAD(clrwin_idle);

static void clrwin_work_fn(struct kthread_work *work);
static DEFINE_KTHREAD_WORK(clrwin_work, clrwin_work_fn);
static struct kthread_worker *clrwin_kw;	/* "vpd_clrwin", nice 19, made at the first request */

static void warn_once(const char *what)
{
	if (!warned) {
		warned = 1;
		pr_info("vpd: %s accepted; open_vpd does not draw them into display frames\n", what);
	}
}

static void clrwin_remove(struct clrwin_list *l, unsigned int i, int free_pic)
{
	if (free_pic)
		vfree(l->q[i].pic);
	l->n--;
	if (i < l->n)
		memmove(&l->q[i], &l->q[i + 1], (l->n - i) * sizeof(l->q[0]));
}

static void clrwin_drop(unsigned int lcd, unsigned int i)
{
	clrwin_remove(&clrwin[lcd], i, 1);
}

/*
 * The vendor's 1 s watchdog: the first look at a display's state with a
 * request waiting starts the clock; a request still waiting 1 s after is
 * dropped (vpd_lock held).
 */
static void clrwin_expire(unsigned int lcd)
{
	unsigned int i = 0;

	while (i < clrwin[lcd].n) {
		if (!clrwin[lcd].q[i].seen) {
			clrwin[lcd].q[i].seen = 1;
			clrwin[lcd].q[i].queued = jiffies;
			i++;
		} else if (time_after(jiffies, clrwin[lcd].q[i].queued + msecs_to_jiffies(1000))) {
			vpd_dbg("clear window lcd %u: dropped, no apply within 1 s\n", lcd);
			clrwin_drop(lcd, i);
		} else {
			i++;
		}
	}
}

struct clrwin_frames {
	unsigned int fmt, fw, fh, size;
	int n;
	unsigned char *va[CLRWIN_FRAGS];
	unsigned long pa[CLRWIN_FRAGS];
};

/* the display's frames to paint: its format and size, every frame of its input pool (vpd_lock held) */
static int clrwin_frames(unsigned int lcd, struct clrwin_frames *f)
{
	const vpd_lcd_sys_info_t *li = vpd_lcd_info(lcd);
	fragment_t frag[CLRWIN_FRAGS];
	void *pool = NULL;
	unsigned int ddr;
	int n = CLRWIN_FRAGS, i;

	f->n = 0;
	if (!li)
		return -1;
	f->fw = li->fb0_win.width;
	f->fh = li->fb0_win.height;
	f->fmt = li->lcd_fmt ? li->lcd_fmt : VPD_CLRWIN_YUV422;
	f->size = vpd_clrwin_size(f->fmt, f->fw, f->fh);
	if (!f->size) {
		vpd_dbg("clear window lcd %u: display format %#x not painted\n", lcd, f->fmt);
		return -1;
	}
	if (vpd_pool_hybrid_id(VPD_DISP0_IN_POOL + lcd))
		return -1;
	for (ddr = 0; ddr < VPD_MAX_DDR_NUM && !pool; ddr++)
		pool = vpd_pool_handle(VPD_DISP0_IN_POOL + lcd, ddr);
	if (!pool || gs_get_pool_fragment_entry(pool, frag, &n) < 0 || n <= 0)
		return -1;
	/* frames must not overlap: the pool's blocks hold the display's frame size */
	for (i = 1; i < n; i++)
		if (frag[i].start_pa - frag[i - 1].start_pa < f->size) {
			vpd_err("clear window lcd %u: pool blocks of %u bytes for %ux%u frames\n", lcd,
				frag[i].start_pa - frag[i - 1].start_pa, f->fw, f->fh);
			return -1;
		}
	for (i = 0; i < n; i++)
		if (frag[i].start_va) {
			f->va[f->n] = (unsigned char *)(unsigned long)frag[i].start_va;
			f->pa[f->n++] = frag[i].start_pa;
		}
	return 0;
}

#ifdef CHIP_NA51068
/* NA51068 has no HWCOPY block (its FTDMAC030 copies linearly): the CPU paints and copies */
static int clrwin_dma_open(void)
{
	return -1;
}

static void clrwin_dma_close(void)
{
}

static bool clrwin_dma_fits(unsigned long pa, unsigned int size, const struct vpd_clrwin_block *b, int n)
{
	return false;
}

static int clrwin_dma(unsigned long dst, unsigned long src, const struct vpd_clrwin_block *b, int n)
{
	return -1;
}
#else
static int clrwin_dma_open(void)
{
	return kdrv_hwcopy_open(0) ? -1 : 0;
}

static void clrwin_dma_close(void)
{
	kdrv_hwcopy_close(0);
}

/* can HWCOPY take these blocks of the frame at pa: 32-bit, 4-byte aligned, the 14-bit sizes */
static bool clrwin_dma_fits(unsigned long pa, unsigned int size, const struct vpd_clrwin_block *b, int n)
{
	int i;

	if ((u64)pa + size > 0x100000000ULL)
		return false;
	for (i = 0; i < n; i++)
		if (((pa + b[i].off) & 3) || (b[i].width & 3) || (b[i].lineoffset & 3) ||
		    b[i].width > 0x3FFF || b[i].height > 0x3FFF || b[i].lineoffset > 0x3FFF)
			return false;
	return true;
}

/* the blocks of the frame at dst filled with their patterns (src 0) or copied from the frame at src */
static int clrwin_dma(unsigned long dst, unsigned long src, const struct vpd_clrwin_block *b, int n)
{
	int i;

	for (i = 0; i < n; i++) {
		struct hwcopy_mem d = { .type = HWCOPY_MEM_DST, .addr = dst + b[i].off,
					.lineoffset = b[i].lineoffset, .width = b[i].width,
					.height = b[i].height };
		struct hwcopy_mem sm = { .type = HWCOPY_MEM_SRC, .addr = src + b[i].off,
					 .lineoffset = b[i].lineoffset, .width = b[i].width,
					 .height = b[i].height, .next = &d };
		struct hwcopy_data data = { .pattern = b[i].pattern };
		struct hwcopy_request req = { src ? HWCOPY_BLOCK_COPY : HWCOPY_BLOCK_SET, src ? &sm : &d, &data };

		if (kdrv_hwcopy_trigger(0, &req, NULL) != E_OK)
			return -1;
	}
	return 0;
}
#endif

/*
 * One request into every frame. A one-colour picture (the Apps' black "no
 * video") is filled by the HWCOPY engine, no CPU; any other picture is
 * painted by the CPU into the first frame and its rectangle copied into the
 * others by the engine. Without the engine (or blocks it cannot take) the
 * CPU paints and copies, in bands.
 */
static void clrwin_paint(const struct clrwin_req *r, const struct clrwin_frames *f)
{
	const vpd_clr_win_t *c = &r->c;
	int i, j, h = c->out_height & ~1, nb, dma, opened;
	struct vpd_clrwin_block blk[2];
	unsigned char yuv[3];
	bool fill;
	/* rows above the frame are not visited (clear_window() keeps the rest inside it) */
	int j0 = c->out_y < 0 ? -(c->out_y & ~1) : 0;

	fill = vpd_clrwin_uniform(r->pic, c->in_fmt, c->in_width, c->in_height, yuv);
	nb = vpd_clrwin_blocks(f->fmt, f->fw, f->fh, c->out_x, c->out_y, c->out_width, h, fill ? yuv : NULL, blk);
	if (nb <= 0)
		return;
	opened = !clrwin_dma_open();
	dma = opened;
	for (i = 0; dma && i < f->n; i++)
		if (!clrwin_dma_fits(f->pa[i], f->size, blk, nb))
			dma = 0;
	if (dma && fill) {
		for (i = 0; i < f->n; i++)
			if (clrwin_dma(f->pa[i], 0, blk, nb) < 0)
				break;
		if (i == f->n) {
			clrwin_dma_close();
			return;
		}
		vpd_dbg("clear window: HWCOPY fill failed, painting by the CPU\n");
	}
	for (i = 0; i < f->n; i++) {
		if (i && dma) {
			if (clrwin_dma(f->pa[i], f->pa[0], blk, nb) < 0) {
				vpd_dbg("clear window: HWCOPY copy failed, copying by the CPU\n");
				dma = 0;
			} else {
				continue;
			}
		}
		for (j = j0; j < h; j += CLRWIN_BAND) {
			int n = min(CLRWIN_BAND, h - j);

			if (!i)
				vpd_clrwin_paint_rows(f->va[0], f->fmt, f->fw, f->fh, r->pic, c->in_fmt,
						      c->in_width, c->in_height, c->out_x, c->out_y,
						      c->out_width, h, j, j + n);
			else
				vpd_clrwin_copy(f->va[i], f->va[0], f->fmt, f->fw, f->fh, c->out_x,
						(c->out_y & ~1) + j, c->out_width, n);
			cond_resched();
		}
		vos_cpu_dcache_sync((VOS_ADDR)f->va[i], f->size, VOS_DMA_TO_DEVICE);
		cond_resched();
	}
	if (opened)
		clrwin_dma_close();
}

/*
 * The painter: the requests handed to it, display by display in order. A
 * request stays listed while it is painted (the state says 0, busy) and
 * keeps its picture; the frames are taken under vpd_lock, painted without.
 */
static void clrwin_work_fn(struct kthread_work *work)
{
	struct clrwin_frames f;
	struct clrwin_req r;
	unsigned int lcd;
	int ok;

	for (;;) {
		mutex_lock(&vpd_lock);
		for (lcd = 0; lcd < VPD_LCD_LINES && !clrwin_todo[lcd].n; lcd++)
			;
		if (lcd == VPD_LCD_LINES) {
			mutex_unlock(&vpd_lock);
			return;
		}
		r = clrwin_todo[lcd].q[0];
		ok = !clrwin_frames(lcd, &f);
		clrwin_painting = ok;
		mutex_unlock(&vpd_lock);
		if (ok)
			clrwin_paint(&r, &f);
		mutex_lock(&vpd_lock);
		clrwin_painting = 0;
		clrwin_remove(&clrwin_todo[lcd], 0, 1);
		mutex_unlock(&vpd_lock);
		wake_up_all(&clrwin_idle);
	}
}

/*
 * vpd_lock held, process context: returns, vpd_lock held, once the
 * painter writes into no frame. The frames' addresses it took stay
 * valid only while their pool does: VPD_SET_MEM_UNINIT waits here before
 * the pools go. A request it takes next finds them gone (clrwin_frames()).
 */
void vpd_disp_wait_painter(void)
{
	while (clrwin_painting) {
		mutex_unlock(&vpd_lock);
		wait_event(clrwin_idle, !READ_ONCE(clrwin_painting));
		mutex_lock(&vpd_lock);
	}
}

/* hands a request to the painter (vpd_lock held); 0, or -EPERM when the painter's list is full */
static int clrwin_hand(unsigned int lcd, const struct clrwin_req *r)
{
	if (clrwin_todo[lcd].n == CLRWIN_QUEUE)
		return -EPERM;
	if (!clrwin_kw) {
		struct kthread_worker *kw = kthread_create_worker(0, "vpd_clrwin");

		if (IS_ERR(kw)) {
			vpd_err("clear window: no painter thread (%ld)\n", PTR_ERR(kw));
			return -EPERM;
		}
		set_user_nice(kw->task, MAX_NICE);
		clrwin_kw = kw;
	}
	clrwin_todo[lcd].q[clrwin_todo[lcd].n++] = *r;
	kthread_queue_work(clrwin_kw, &clrwin_work);
	return 0;
}

/* after a graph apply: the queued requests go to the painter (vpd_lock held) */
void vpd_disp_applied(void)
{
	unsigned int lcd;

	for (lcd = 0; lcd < VPD_LCD_LINES; lcd++)
		while (clrwin[lcd].n) {
			if (clrwin_hand(lcd, &clrwin[lcd].q[0]) < 0) {
				vpd_err("clear window lcd %u: painter busy, request dropped\n", lcd);
				clrwin_drop(lcd, 0);
				continue;
			}
			clrwin_remove(&clrwin[lcd], 0, 0);	/* the picture went with it */
		}
}

/* the picture comes from in_buf, the caller's user memory */
static long clear_window(vpd_arg_t arg)
{
	struct clrwin_req r;
	const vpd_lcd_sys_info_t *li;
	unsigned int size, lcd, waited;

	if (vpd_arg_in(&r.c, arg, sizeof(r.c)))
		return -EFAULT;
	if (r.c.in_fmt != VPD_CLRWIN_YUV420 && r.c.in_fmt != VPD_CLRWIN_YUV422) {
		vpd_err("clear window: format %#x not supported\n", r.c.in_fmt);
		return -EFAULT;
	}
	lcd = r.c.lcd_vch;
	if (lcd >= VPD_LCD_LINES)
		return -EFAULT;
	/* as the vendor: even sizes and places */
	r.c.in_width &= ~1;
	r.c.in_height &= ~1;
	r.c.out_x &= ~1;
	r.c.out_y &= ~1;
	r.c.out_width &= ~1;
	r.c.out_height &= ~1;
	li = vpd_lcd_info(lcd);
	/*
	 * In 64 bits: the rectangle ends inside the display and starts no
	 * further out than the display's size (a part may be left of or
	 * above it, as the vendor's), so the painter's work is bounded.
	 */
	if (!li || r.c.in_width <= 0 || r.c.in_height <= 0 || r.c.out_width < 0 ||
	    r.c.out_height < 0 ||
	    (s64)r.c.out_x + r.c.out_width > (s64)li->fb0_win.width ||
	    (s64)r.c.out_y + r.c.out_height > (s64)li->fb0_win.height ||
	    (s64)r.c.out_x < -(s64)li->fb0_win.width ||
	    (s64)r.c.out_y < -(s64)li->fb0_win.height) {
		vpd_err("clear window lcd %u: %dx%d at %d,%d not in the display\n", lcd, r.c.out_width,
			r.c.out_height, r.c.out_x, r.c.out_y);
		return -EPERM;
	}
	/* computed in 64 bits: a picture over 8 MiB, wrapped or not, is refused */
	size = vpd_clrwin_size(r.c.in_fmt, r.c.in_width, r.c.in_height);
	if (size > CLRWIN_MAX_PIC)
		return -EPERM;
	r.pic = vmalloc(size);
	if (!r.pic)
		return -EPERM;
	if (copy_from_user(r.pic, (void __user *)(unsigned long)r.c.in_buf, size)) {
		vfree(r.pic);
		return -EFAULT;
	}
	r.queued = 0;
	r.seen = 0;
	mutex_lock(&vpd_lock);
	if (r.c.mode == 1) {
		/* at once, once no request of this display waits for an apply (up to 1 s, 10 ms looks) */
		for (waited = 0; clrwin[lcd].n && waited < 1000; waited += 10) {
			clrwin_expire(lcd);
			if (!clrwin[lcd].n)
				break;
			mutex_unlock(&vpd_lock);
			msleep(10);
			mutex_lock(&vpd_lock);
		}
		if (clrwin[lcd].n) {
			mutex_unlock(&vpd_lock);
			vfree(r.pic);
			vpd_err("clear window lcd %u: waiting for clear_win\n", lcd);
			return -EPERM;
		}
		if (clrwin_hand(lcd, &r) < 0) {
			mutex_unlock(&vpd_lock);
			vfree(r.pic);
			return -EPERM;
		}
		mutex_unlock(&vpd_lock);
		return 0;
	}
	if (clrwin[lcd].n == CLRWIN_QUEUE) {
		mutex_unlock(&vpd_lock);
		vfree(r.pic);
		return -EPERM;
	}
	clrwin[lcd].q[clrwin[lcd].n++] = r;
	mutex_unlock(&vpd_lock);
	return 0;
}

static long get_clear_state(vpd_arg_t arg)
{
	vpd_get_clr_win_t g;

	if (vpd_arg_in(&g, arg, sizeof(g)))
		return -5;
	if ((unsigned int)g.lcd_vch > 2)
		return -EFAULT;
	mutex_lock(&vpd_lock);
	clrwin_expire(g.lcd_vch);
	/* 2: waiting for an apply, 0: being painted (as the vendor's while its jobs run), 1: ready */
	g.clrwin_stat = clrwin[g.lcd_vch].n ? 2 : clrwin_todo[g.lcd_vch].n ? 0 : 1;
	mutex_unlock(&vpd_lock);
	return vpd_arg_out(arg, &g, sizeof(g)) ? -5 : 0;
}

/* the lines come from (and go back to) d.lines, the caller's user memory */
static long draw_lines(vpd_arg_t arg)
{
	vpd_draw_lines_t d;
	void *p = NULL;

	if (vpd_arg_in(&d, arg, sizeof(d)))
		return -5;
	if (d.lcd_id >= VPD_LCD_LINES || d.line_nu > VPD_MAX_LINES)
		return -EFAULT;
	if (d.line_nu) {
		p = kmalloc(d.line_nu * VPD_LINE_PARAM_SIZE, GFP_KERNEL);
		if (!p)
			return -5;
		if (copy_from_user(p, (void __user *)(unsigned long)d.lines,
				   d.line_nu * VPD_LINE_PARAM_SIZE)) {
			kfree(p);
			return -5;
		}
		warn_once("draw lines");
	}
	mutex_lock(&vpd_lock);
	kfree(lcd_lines[d.lcd_id].lines);
	lcd_lines[d.lcd_id].lines = p;
	lcd_lines[d.lcd_id].n = d.line_nu;
	mutex_unlock(&vpd_lock);
	return 0;
}

/* the stored lines (as many as fit) and their count */
static long get_draw_lines(vpd_arg_t arg)
{
	vpd_draw_lines_t d;
	unsigned int n;
	long ret = 0;

	if (vpd_arg_in(&d, arg, sizeof(d)))
		return -5;
	if (d.lcd_id >= VPD_LCD_LINES)
		return -EFAULT;
	mutex_lock(&vpd_lock);
	n = lcd_lines[d.lcd_id].n;
	if (d.line_nu && n && copy_to_user((void __user *)(unsigned long)d.lines,
					   lcd_lines[d.lcd_id].lines,
					   min(n, d.line_nu) * VPD_LINE_PARAM_SIZE))
		ret = -5;
	mutex_unlock(&vpd_lock);
	if (!ret && vpd_arg_out(vpd_arg_at(arg, offsetof(vpd_draw_lines_t, line_nu)), &n,
				sizeof(d.line_nu)))
		ret = -5;
	return ret;
}

long vpd_ioctl_disp(unsigned int cmd, vpd_arg_t arg)
{
	switch (cmd) {
	case VPD_CLEAR_WINDOW:		return clear_window(arg);
	case VPD_GET_CLEAR_STATE:	return get_clear_state(arg);
	case VPD_DRAW_LINE:		return draw_lines(arg);
	case VPD_GET_DRAW_LINE:		return get_draw_lines(arg);
	}
	return -ENOTTY;
}

void vpd_disp_exit(void)
{
	int i;

	if (clrwin_kw)
		kthread_destroy_worker(clrwin_kw);	/* after the requests handed to it */
	clrwin_kw = NULL;
	for (i = 0; i < VPD_LCD_LINES; i++) {
		kfree(lcd_lines[i].lines);
		lcd_lines[i].lines = NULL;
		while (clrwin[i].n)
			clrwin_drop(i, 0);
		while (clrwin_todo[i].n)
			clrwin_remove(&clrwin_todo[i], 0, 1);
	}
}
