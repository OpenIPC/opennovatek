// SPDX-License-Identifier: GPL-2.0
/*
 * open_flcd300-pip's lcd0vg frames (flcd300-pip/vg_queue.h): put, frame
 * ends, stops, and a stop while a frame end programs plane 0 with its lock
 * dropped -- deterministically, then as a stress run of three threads in
 * flcd300_vg.c's locking (a mutex for vg_lock, the plane set-up outside it).
 */
#include "host.h"
#include <pthread.h>
#include <sched.h>
#include "../flcd300-pip/vg_queue.h"

#define NJOBS	4096

static int finished[NJOBS + 1];		/* times each job was finished */
static int jobs[NJOBS + 1];

static void *J(int i)
{
	return &jobs[i];
}

static int id_of(void *j)
{
	return (int)((int *)j - jobs);
}

static void fin(void *j)
{
	finished[id_of(j)]++;
}

static void test_basic(void)
{
	struct vg_queue v;
	void *out[VG_QUEUE + 2], *done[VG_QUEUE + 1], *next, *old, *held[2];
	int n, prog, stopped, nh;

	memset(&v, 0, sizeof(v));
	CHECK(vg_q_put(&v, J(1)) == NULL);
	CHECK(vg_q_put(&v, J(2)) == NULL);
	/* the newest goes on the plane, the older one is dropped */
	n = vg_q_frame_end(&v, done, &next);
	CHECK_EQ(n, 1);
	CHECK(done[0] == J(1));
	CHECK(next == J(2) && v.inflight == J(2));
	CHECK_EQ(vg_q_programmed(&v, 1, &stopped, held, &nh), 1);
	CHECK_EQ(stopped, 0);
	CHECK(v.pending == J(2) && !v.inflight);
	/* latched at the next frame end; the one after replaces it */
	vg_q_put(&v, J(3));
	n = vg_q_frame_end(&v, done, &next);
	CHECK_EQ(n, 0);
	CHECK(v.shown == J(2) && next == J(3));
	CHECK_EQ(vg_q_programmed(&v, 1, &stopped, held, &nh), 1);
	n = vg_q_frame_end(&v, done, &next);
	CHECK_EQ(n, 1);
	CHECK(done[0] == J(2) && v.shown == J(3) && !next);
	/* a failed set-up: finished by the caller, nothing pending */
	vg_q_put(&v, J(4));
	vg_q_frame_end(&v, done, &next);
	CHECK_EQ(vg_q_programmed(&v, 0, &stopped, held, &nh), 0);
	CHECK(!v.pending && v.failed == 1);
	/* a full queue pushes its oldest out */
	for (n = 0; n < VG_QUEUE; n++)
		CHECK(vg_q_put(&v, J(10 + n)) == NULL);
	old = vg_q_put(&v, J(99));
	CHECK(old == J(10));
	/* a stop with no frame end in flight: everything back, plane off by the stop */
	n = vg_q_stop(&v, out, &prog);
	CHECK_EQ(n, 1 + VG_QUEUE);	/* shown 3, queued 11..17, 99 */
	CHECK_EQ(prog, 0);
	CHECK(!v.shown && !v.pending && !v.count);
}

/*
 * The race: the frame end has taken job 2 off the queue and is setting the
 * plane up (its lock dropped) when the graph stops. The stop cannot take
 * job 2; before, the frame end then made it pending -- shown on a stopped
 * graph's buffer, and held after em_stopjob() returned -- and set
 * vg_active, while the stop had already taken the plane off. Now the stop
 * leaves the plane to the frame end, which learns of the stop when its
 * set-up is done, finishes job 2 and takes the plane off.
 */
static void test_stop_in_flight(void)
{
	struct vg_queue v;
	void *out[VG_QUEUE + 2], *done[VG_QUEUE + 1], *next, *held[2];
	int n, prog, stopped, nh;

	memset(&v, 0, sizeof(v));
	vg_q_put(&v, J(1));
	vg_q_frame_end(&v, done, &next);
	vg_q_programmed(&v, 1, &stopped, held, &nh);	/* job 1 pending */
	vg_q_put(&v, J(2));
	n = vg_q_frame_end(&v, done, &next);	/* job 1 shown, job 2 in flight */
	CHECK_EQ(n, 0);
	CHECK(next == J(2));
	n = vg_q_stop(&v, out, &prog);		/* the stop, meanwhile */
	/*
	 * job 1 is still scanned until the frame end takes the plane off:
	 * the stop leaves it to the frame end too (it used to finish it here,
	 * giving the graph a buffer the screen still read)
	 */
	CHECK_EQ(n, 0);
	CHECK_EQ(prog, 1);			/* the plane is the frame end's */
	CHECK_EQ(vg_q_programmed(&v, 1, &stopped, held, &nh), 0);	/* job 2: finish it */
	CHECK_EQ(stopped, 1);			/* and the plane off */
	CHECK_EQ(nh, 1);			/* then job 1 */
	CHECK(held[0] == J(1));
	CHECK(!v.pending && !v.shown && !v.inflight && !v.count);
	/* a failed set-up during a stop still turns the plane off */
	vg_q_put(&v, J(3));
	vg_q_frame_end(&v, done, &next);
	vg_q_stop(&v, out, &prog);
	CHECK_EQ(prog, 1);
	CHECK_EQ(vg_q_programmed(&v, 0, &stopped, held, &nh), 0);
	CHECK_EQ(stopped, 1);
	CHECK_EQ(nh, 0);
	/* a later frame end is not affected */
	vg_q_put(&v, J(4));
	vg_q_frame_end(&v, done, &next);
	CHECK_EQ(vg_q_programmed(&v, 1, &stopped, held, &nh), 1);
	CHECK_EQ(stopped, 0);
}

/*
 * Stress: a "frame end" thread (the LCD's interrupt thread), a "putjob"
 * thread and a "stop" thread (em), with flcd300_vg.c's locking: vg_lock a
 * mutex here, the plane set-up outside it. The plane is modelled: on
 * (showing a job) or off. Every job must be finished exactly once; after a
 * stop no job of before the stop may be on the plane or held, once the
 * frame end in flight is done.
 */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t plock = PTHREAD_MUTEX_INITIALIZER;	/* the plane (p->lock / lcd lock) */
static struct vg_queue sv;
static void *plane;			/* the job plane 0 shows, NULL: off */
static int epoch;			/* stops so far */
static int job_epoch[NJOBS + 1];	/* the stop count when the job was put */
static int running = 1;
#define RUNNING()	__atomic_load_n(&running, __ATOMIC_ACQUIRE)
static int next_id = 1, bad_plane;

/*
 * every STRESS_STEP jobs the put thread waits for a stop to have come
 * since its last wait (and gives the frame end its turns meanwhile), so
 * the three interleave however the host schedules them (a loaded host
 * running the AArch32 build under qemu-user had all 4096 put before the
 * stop thread ran once)
 */
#define STRESS_STEP	128

static void *t_put(void *a)
{
	int seen = 0;

	(void)a;
	while (RUNNING()) {
		void *old;
		int id, e;

		pthread_mutex_lock(&lock);
		if (next_id > NJOBS) {
			pthread_mutex_unlock(&lock);
			break;
		}
		id = next_id++;
		job_epoch[id] = epoch;
		old = vg_q_put(&sv, J(id));
		pthread_mutex_unlock(&lock);
		if (old)
			fin(old);
		sched_yield();
		if (id % STRESS_STEP)
			continue;
		do {
			sched_yield();
			pthread_mutex_lock(&lock);
			e = epoch;
			pthread_mutex_unlock(&lock);
		} while (e == seen && RUNNING());
		seen = e;
	}
	return NULL;
}

static void *t_frame(void *a)
{
	(void)a;
	while (RUNNING()) {
		void *done[VG_QUEUE + 1], *job, *held[2];
		int n, i, pend, stopped, nh;

		pthread_mutex_lock(&lock);
		n = vg_q_frame_end(&sv, done, &job);
		pthread_mutex_unlock(&lock);
		for (i = 0; i < n; i++)
			fin(done[i]);
		if (!job) {
			sched_yield();
			continue;
		}
		pthread_mutex_lock(&plock);
		plane = job;			/* the set-up, lock dropped */
		sched_yield();
		pthread_mutex_lock(&lock);
		pend = vg_q_programmed(&sv, 1, &stopped, held, &nh);
		pthread_mutex_unlock(&lock);
		if (stopped)
			plane = NULL;
		pthread_mutex_unlock(&plock);
		for (i = 0; i < nh; i++)
			fin(held[i]);
		if (!pend)
			fin(job);
	}
	return NULL;
}

static void *t_stop(void *a)
{
	(void)a;
	while (RUNNING()) {
		void *out[VG_QUEUE + 2];
		int n, i, prog, e;

		pthread_mutex_lock(&lock);
		n = vg_q_stop(&sv, out, &prog);
		e = ++epoch;
		pthread_mutex_unlock(&lock);
		if (!prog) {
			pthread_mutex_lock(&plock);
			plane = NULL;
			pthread_mutex_unlock(&plock);
		}
		for (i = 0; i < n; i++)
			fin(out[i]);
		/*
		 * once the frame end in flight (if any) is done, nothing put
		 * before the stop may be on the plane or pending
		 */
		for (;;) {
			int busy;

			pthread_mutex_lock(&plock);	/* the frame end's order: plane, then vg_lock */
			pthread_mutex_lock(&lock);
			busy = sv.inflight != NULL;
			if (!busy && ((plane && job_epoch[id_of(plane)] < e) ||
				      (sv.pending && job_epoch[id_of(sv.pending)] < e)))
				bad_plane++;
			pthread_mutex_unlock(&lock);
			pthread_mutex_unlock(&plock);
			if (!busy)
				break;
			sched_yield();
		}
		sched_yield();
	}
	return NULL;
}

static void test_stress(void)
{
	pthread_t a, b, c;
	void *out[VG_QUEUE + 2], *done[VG_QUEUE + 1], *job, *held[2];
	int i, n, prog, once = 1, stopped, nh = 0;

	memset(&sv, 0, sizeof(sv));
	/*
	 * the stop thread first: t_put waits for its stops, so without it
	 * (or without the frame thread) the test ends at once, failed
	 */
	if (pthread_create(&c, NULL, t_stop, NULL)) {
		CHECK(!"stop thread");
		return;
	}
	if (pthread_create(&b, NULL, t_frame, NULL)) {
		CHECK(!"frame end thread");
		__atomic_store_n(&running, 0, __ATOMIC_RELEASE);
		pthread_join(c, NULL);
		return;
	}
	if (pthread_create(&a, NULL, t_put, NULL)) {
		CHECK(!"put thread");
		__atomic_store_n(&running, 0, __ATOMIC_RELEASE);
		pthread_join(b, NULL);
		pthread_join(c, NULL);
		return;
	}
	pthread_join(a, NULL);
	__atomic_store_n(&running, 0, __ATOMIC_RELEASE);
	pthread_join(b, NULL);
	pthread_join(c, NULL);
	/* drain: a last frame end and stop */
	n = vg_q_frame_end(&sv, done, &job);
	for (i = 0; i < n; i++)
		fin(done[i]);
	if (job && !vg_q_programmed(&sv, 1, &stopped, held, &nh))
		fin(job);
	for (i = 0; i < nh; i++)
		fin(held[i]);
	n = vg_q_stop(&sv, out, &prog);
	for (i = 0; i < n; i++)
		fin(out[i]);
	CHECK_EQ(prog, 0);
	for (i = 1; i <= NJOBS; i++)
		if (finished[i] != 1) {
			once = 0;
			fprintf(stderr, "job %d finished %d times\n", i, finished[i]);
			break;
		}
	CHECK(once);
	CHECK_EQ(bad_plane, 0);
	CHECK(epoch >= NJOBS / STRESS_STEP);
	printf("stress: %d jobs, %d stops, shown %u dropped %u flushed %u\n", NJOBS, epoch,
	       sv.nshown, sv.dropped, sv.stopped);
}

int main(void)
{
	test_basic();
	test_stop_in_flight();
	test_stress();
	TEST_DONE();
}
