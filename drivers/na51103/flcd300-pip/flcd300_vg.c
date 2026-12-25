// SPDX-License-Identifier: GPL-2.0
/*
 * open_flcd300-pip: the em display entity "lcd0vg" (TYPE_DISPLAY0, one
 * chip, engine, minor, as the vendor's): the HDAL's graph puts a job per
 * video frame; the frame goes on plane 0.
 *
 * A job holds its frame until the screen no longer shows it, so the
 * graph does not reuse the buffer while it is scanned out. At each frame
 * end (the LCD's interrupt thread):
 *  - the job shown until now finishes (the one programmed one frame
 *    earlier has been latched in its place);
 *  - the newest queued job is programmed; older queued ones finish
 *    without being shown (frame drop).
 * Stopping finishes everything and takes plane 0 off; a job a frame end
 * is putting on plane 0 at that moment (its lock dropped) is finished by
 * that frame end, which then takes the plane off (vg_queue.h). A job of a
 * format plane 0 cannot show fails (JOB_STATUS_FAIL).
 *
 * The display's frame clock: gs registers its reference clock with the
 * entity (em_register_clock -> register_clock), and each frame end reports
 * the time with video_process_tick(), as the vendor's lcdvg_process_job,
 * after the frames the screen let go are handed back and the next one is
 * on plane 0. gs ticks the display's windows at the graph's fps of it, so
 * a display frame is drawn when the screen has just let one go. Without
 * this clock gs simulates one at the fps, at any phase of the frames.
 */
#include <linux/bottom_half.h>
#include <linux/kernel.h>
#include <linux/ktime.h>
#include <linux/module.h>
#include <linux/seq_file.h>
#include <linux/spinlock.h>
#include <kflow_common/em.h>
#include "flcd300_pip.h"
#include "vg_queue.h"

/* the input properties the graph sets on a display job */
#define VG_ID_DST_XY	0x600
#define VG_ID_DST_DIM	0x601

static struct video_entity_ops_t vg_ops;
static struct video_entity_t vg_entity = {
	.type = TYPE_DISPLAY0,
	.name = "lcd0vg",
	.chips = 1,
	.engines = 1,
	.minors = 1,
	.ops = &vg_ops,
};

static DEFINE_SPINLOCK(vg_lock);
static struct vg_queue vgq;	/* the frames, under vg_lock (vg_queue.h) */
static int vg_registered;
static void *vg_clk;		/* gs's reference clock, told of every frame end */
static unsigned int vg_ticks;

static void vg_finish(struct video_entity_job_t *job, int status)
{
	job->status = status;
	if (job->callback)
		job->callback(job);
}

static int vg_putjob(void *data)
{
	struct video_entity_job_t *old;
	unsigned long flags;

	spin_lock_irqsave(&vg_lock, flags);
	old = vg_q_put(&vgq, data);
	spin_unlock_irqrestore(&vg_lock, flags);
	if (old)
		vg_finish(old, JOB_STATUS_FINISH);
	return 0;
}

/* plane 0 off: the frames go back to the graph */
static void vg_plane_off(void)
{
	struct l3_plane off = { 0 };

	if (pip0.vg_active && pip0.lcd)
		lcd310_set_plane(pip0.lcd, 0, &off);
	pip0.vg_active = 0;	/* plane 0 back to its fb settings at the next change */
}

/*
 * em's stop (its lock held, interrupts off): every frame held finishes,
 * off the screen first. A frame end programming a job right now (in
 * flight, its lock dropped) is left to take the plane off and finish that
 * job itself when it is done: turning the plane off here could come
 * before its plane set-up, which would then show a frame of a stopped
 * graph and keep it after the stop. The frames shown and pending, still
 * on the plane until then, are finished by that frame end too.
 */
static int vg_stop(unsigned int fd)
{
	void *jobs[VG_QUEUE + 2];
	unsigned long flags;
	int n, i, programming;

	spin_lock_irqsave(&vg_lock, flags);
	n = vg_q_stop(&vgq, jobs, &programming);
	spin_unlock_irqrestore(&vg_lock, flags);
	if (!programming)
		vg_plane_off();
	for (i = 0; i < n; i++)
		vg_finish(jobs[i], JOB_STATUS_FINISH);
	return 0;
}

/* em_register_clock: gs's clock for this display (NULL: none any more) */
static int vg_register_clock(void *clk)
{
	unsigned long flags;

	spin_lock_irqsave(&vg_lock, flags);
	vg_clk = clk;
	spin_unlock_irqrestore(&vg_lock, flags);
	return 0;
}

/* a frame end to the display's clock (gs only takes the time) */
static void vg_tick(void)
{
	unsigned long flags;
	void *clk;

	spin_lock_irqsave(&vg_lock, flags);
	clk = vg_clk;
	if (clk)
		vg_ticks++;
	spin_unlock_irqrestore(&vg_lock, flags);
	if (clk)
		video_process_tick(clk, (unsigned int)ktime_to_ms(ktime_get()), NULL);
}

/* plane 0 from a job's properties and buffer; 0 or -EINVAL */
static int vg_plane(struct pip *p, struct video_entity_job_t *job, struct l3_plane *hw)
{
	struct video_property_t *pr = job->in_prop.p;
	unsigned int dw, dh, i, fmt = 0;

	memset(hw, 0, sizeof(*hw));
	if (p->otype < 0 || !l3_indim_size(p->indim, &dw, &dh))
		return -EINVAL;
	hw->dst_w = dw;
	hw->dst_h = dh;
	for (i = 0; pr && i < job->in_prop.max_p_num && pr[i].id; i++) {
		unsigned int v = pr[i].value;

		switch (pr[i].id) {
		case ID_SRC_FMT:	fmt = v; break;
		case ID_SRC_BG_DIM:	hw->bg_w = v >> 16; hw->bg_h = v & 0xFFFF; break;
		case ID_SRC_DIM:	hw->w = v >> 16; hw->h = v & 0xFFFF; break;
		case ID_SRC_XY:		hw->x = v >> 16; hw->y = v & 0xFFFF; break;
		case VG_ID_DST_XY:	hw->dst_x = v >> 16; hw->dst_y = v & 0xFFFF; break;
		case VG_ID_DST_DIM:
		case ID_DST_DIM:	hw->dst_w = v >> 16; hw->dst_h = v & 0xFFFF; break;
		}
	}
	switch (fmt) {
	case 0x10:		/* VPD_BUFTYPE_YUV420_SP */
		hw->fmt = L3_FMT_YUV420;
		hw->bpp = 12;
		break;
	case 0x20:		/* VPD_BUFTYPE_YUV422 */
		hw->fmt = L3_FMT_YUV422;
		hw->bpp = 16;
		break;
	default:		/* compressed (SCE) and the rest */
		return -EINVAL;
	}
	if (!hw->bg_w || !hw->bg_h) {
		hw->bg_w = hw->w;
		hw->bg_h = hw->h;
	}
	if (!hw->w || !hw->h) {
		hw->w = hw->bg_w;
		hw->h = hw->bg_h;
	}
	/* the plane address register is 32 bits, whatever width em gives */
	if (job->in_buf.count < 1 || !job->in_buf.buf[0].addr_pa ||
	    (u64)job->in_buf.buf[0].addr_pa > U32_MAX)
		return -EINVAL;
	hw->pa = job->in_buf.buf[0].addr_pa;
	if (hw->dst_x + hw->dst_w > dw)
		hw->dst_w = dw - min(hw->dst_x, dw);
	if (hw->dst_y + hw->dst_h > dh)
		hw->dst_h = dh - min(hw->dst_y, dh);
	hw->enable = p->plane[0].state && hw->dst_w && hw->dst_h;
	hw->alpha1 = 255;
	hw->global_alpha = p->blend[0];
	return 0;
}

/* frame end: the frames the screen let go, the next one onto plane 0 */
static void vg_frame_end(struct pip *p)
{
	void *job, *done[VG_QUEUE + 1], *held[2];
	struct l3_plane hw;
	unsigned long flags;
	int ndone, i, ret, pending, stopped, nheld;

	spin_lock_irqsave(&vg_lock, flags);
	ndone = vg_q_frame_end(&vgq, done, &job);
	spin_unlock_irqrestore(&vg_lock, flags);

	local_bh_disable();
	for (i = 0; i < ndone; i++)
		vg_finish(done[i], JOB_STATUS_FINISH);
	local_bh_enable();
	if (!job)
		return;

	video_preprocess(job, NULL);
	mutex_lock(&p->lock);
	ret = vg_plane(p, job, &hw);
	if (!ret && p->lcd)
		ret = lcd310_set_plane(p->lcd, 0, &hw);
	if (!ret)
		p->vg_active = 1;
	/* before the job is pending: from then on a stop may finish (free) it */
	video_postprocess(job, NULL);
	spin_lock_irqsave(&vg_lock, flags);
	pending = vg_q_programmed(&vgq, !ret, &stopped, held, &nheld);
	spin_unlock_irqrestore(&vg_lock, flags);
	if (stopped)
		vg_plane_off();		/* the stop left it to us (vg_stop) */
	mutex_unlock(&p->lock);
	/* the frames that stop left: off the screen now */
	local_bh_disable();
	for (i = 0; i < nheld; i++)
		vg_finish(held[i], JOB_STATUS_FINISH);
	if (!pending)
		vg_finish(job, ret ? JOB_STATUS_FAIL : JOB_STATUS_FINISH);
	local_bh_enable();
}

/*
 * frame end, from the LCD's interrupt thread; the clock is told last, once
 * the next frame is on plane 0 and the ones let go are on their way back.
 * The completions and the tick run with bottom halves off (not around the
 * plane update, which takes a mutex): em completes the display's jobs in
 * a tasklet and gs puts the next jobs from the tick, and a tasklet raised
 * in process context wakes ksoftirqd; this way it runs here, when bottom
 * halves are on again, as in the vendor's tasklet-driven display.
 */
void pip_vg_vsync(void *data)
{
	struct pip *p = data;

	pip_wb_vsync(p);		/* the write-back ring's next buffer */
	if (!vg_registered)
		return;
	vg_frame_end(p);
	local_bh_disable();
	vg_tick();
	local_bh_enable();
}

void pip_vg_proc(struct seq_file *m)
{
	seq_printf(m, "lcd0vg: put %u shown %u dropped %u failed %u flushed %u queued %u clock %s ticks %u\n",
		   vgq.put, vgq.nshown, vgq.dropped, vgq.failed, vgq.stopped, vgq.count,
		   vg_clk ? "on" : "off", vg_ticks);
}

int pip_vg_init(struct pip *p)
{
	int ret;

	vg_ops.putjob = vg_putjob;
	vg_ops.stop = vg_stop;
	vg_ops.register_clock = vg_register_clock;
	/* frame ends: the write-back ring, and the entity's frames */
	if (p->lcd)
		lcd310_set_vsync_cb(p->lcd, pip_vg_vsync, p);
	ret = video_entity_register(&vg_entity);
	if (ret) {
		/* without open_em the display still works, without video */
		pr_warn("flcd300-pip: em entity not registered (%d)\n", ret);
		return 0;
	}
	vg_registered = 1;
	return 0;
}

void pip_vg_exit(struct pip *p)
{
	if (p->lcd)
		lcd310_set_vsync_cb(p->lcd, NULL, NULL);
	if (!vg_registered)
		return;
	vg_stop(0);
	video_entity_deregister(&vg_entity);
	vg_register_clock(NULL);
	vg_registered = 0;
}
