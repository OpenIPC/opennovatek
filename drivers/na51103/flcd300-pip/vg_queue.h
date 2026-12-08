/* SPDX-License-Identifier: GPL-2.0 */
/*
 * open_flcd300-pip: the frames of the em display entity lcd0vg, host-buildable
 * (tests/flcd300_vg_test.c). The caller holds its lock around every call;
 * jobs are opaque pointers.
 *
 * A job is queued (putjob), then at a frame end the newest queued one is
 * taken to be programmed onto plane 0 -- with the lock dropped, the plane
 * set-up sleeps -- then becomes pending (latched at the next frame end),
 * then shown (until the next one is latched in its place), then it is
 * finished. A stop hands back every job held. A stop while a frame end is
 * programming a job (in flight) cannot take that one: the frame end learns
 * of it when it is done (vg_q_programmed() returns 0), takes the plane off
 * itself and finishes the job, so no job outlives the stop on the screen.
 * Nor can that stop finish the shown and pending jobs, which plane 0 may
 * still scan until then: they are held for the frame end too.
 */
#ifndef _FLCD300_VG_QUEUE_H_
#define _FLCD300_VG_QUEUE_H_

#define VG_QUEUE	8

struct vg_queue {
	void *q[VG_QUEUE];
	unsigned int head, count;
	void *pending, *shown;
	void *inflight;			/* taken by a frame end, being programmed */
	int inflight_stopped;		/* a stop came meanwhile */
	void *held[2];			/* shown / pending at that stop: the frame end's */
	unsigned int put, nshown, dropped, failed, stopped;
};

/* a new job; returns the oldest one if the queue was full (finish it) */
static inline void *vg_q_put(struct vg_queue *v, void *job)
{
	void *old = NULL;

	v->put++;
	if (v->count == VG_QUEUE) {
		old = v->q[v->head];
		v->head = (v->head + 1) % VG_QUEUE;
		v->count--;
		v->dropped++;
	}
	v->q[(v->head + v->count) % VG_QUEUE] = job;
	v->count++;
	return old;
}

/*
 * stop: every job held goes to out[] (room for VG_QUEUE + 2), the count is
 * returned. *programming: a frame end has a job in flight; it takes the
 * plane off and finishes that job itself, the caller must not touch plane 0;
 * the shown and pending jobs (on the plane until then) are left to it too
 */
static inline int vg_q_stop(struct vg_queue *v, void **out, int *programming)
{
	int n = 0;

	if (v->inflight) {
		if (v->shown)
			v->held[v->held[0] ? 1 : 0] = v->shown;
		if (v->pending)
			v->held[v->held[0] ? 1 : 0] = v->pending;
	} else {
		if (v->shown)
			out[n++] = v->shown;
		if (v->pending)
			out[n++] = v->pending;
	}
	v->shown = v->pending = NULL;
	for (; v->count; v->count--) {
		out[n++] = v->q[v->head];
		v->head = (v->head + 1) % VG_QUEUE;
	}
	*programming = v->inflight != NULL;
	if (v->inflight)
		v->inflight_stopped = 1;
	v->stopped += n;
	return n;
}

/*
 * frame end: the pending job is latched (the one it replaces goes to
 * done[]), queued ones older than the newest go to done[] (not shown);
 * *next is the newest, now in flight (NULL: none). Returns the count in
 * done[] (room for VG_QUEUE + 1).
 */
static inline int vg_q_frame_end(struct vg_queue *v, void **done, void **next)
{
	int n = 0;

	*next = NULL;
	if (v->pending) {
		if (v->shown)
			done[n++] = v->shown;
		v->shown = v->pending;
		v->pending = NULL;
	}
	while (v->count > 1) {
		done[n++] = v->q[v->head];
		v->head = (v->head + 1) % VG_QUEUE;
		v->count--;
		v->dropped++;
	}
	if (v->count) {
		*next = v->q[v->head];
		v->head = (v->head + 1) % VG_QUEUE;
		v->count--;
		v->inflight = *next;
		v->inflight_stopped = 0;
	}
	return n;
}

/*
 * the in-flight job's plane set-up is done (ok: it is on the plane). 1: it
 * is pending now; 0: finish it -- it failed (ok 0), or a stop came
 * meanwhile. *stopped: a stop came meanwhile, so plane 0 must go off (the
 * stop left that to the frame end), whatever became of the job; then
 * held[] (room for 2) has the jobs that stop left, *nheld of them, to be
 * finished once the plane is off
 */
static inline int vg_q_programmed(struct vg_queue *v, int ok, int *stopped, void **held,
				  int *nheld)
{
	void *job = v->inflight;

	*nheld = 0;
	if (v->held[0])
		held[(*nheld)++] = v->held[0];
	if (v->held[1])
		held[(*nheld)++] = v->held[1];
	v->held[0] = v->held[1] = NULL;
	v->stopped += *nheld;
	*stopped = v->inflight_stopped;
	v->inflight = NULL;
	v->inflight_stopped = 0;
	if (!ok) {
		v->failed++;
		return 0;
	}
	if (*stopped) {
		v->stopped++;
		return 0;
	}
	v->pending = job;
	v->nshown++;
	return 1;
}

#endif
