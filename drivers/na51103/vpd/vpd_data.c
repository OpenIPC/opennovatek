// SPDX-License-Identifier: GPL-2.0
/*
 * open_vpd: bitstreams between user space and the datain/dataout entities.
 *
 *	VPD_POLL		which datain/dataout channels have a job waiting
 *	VPD_GET_COPY_MULTI_DOUT	copy bitstreams out of dataout jobs (and finish them)
 *	VPD_PUT_COPY_MULTI_DIN	copy bitstreams into datain jobs (and finish them)
 *	VPD_FREE_DATAOUT_JOB_BY_TIME	drop a dataout's older bitstreams
 *
 * A channel is the (graph id, line) of a datain/dataout entity, as user
 * space knows it from the graph it set; the em fd found is written back
 * in channel_fd.gs_ver_id, as the vendor does.
 *
 * The entries' bitstream and extra-data buffers are the caller's user
 * memory, also when a front converted the entries (vpd_arg_t): each is
 * checked to be user memory of its length before its job is looked at
 * (a bad one: -EFAULT, the job stays), and copied with copy_*_user().
 */
#include <linux/kernel.h>
#include <linux/sched.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/mm.h>
#include <linux/seq_file.h>
#include <linux/wait.h>
#include <kwrap/cpu.h>
#include <nvt_drv_sys.h>
#include "vpd_int.h"

#define VPD_MAX_MULTI	256
#define VPD_DEFAULT_WAIT_MS	8000	/* timeout_ms -1 */

static long wait_ms_of(int timeout_ms)
{
	return timeout_ms < 0 ? VPD_DEFAULT_WAIT_MS : timeout_ms;
}

/* ---- VPD_POLL ---- */

static int poll_scan(vpd_poll_obj_t *o, unsigned int n)
{
	unsigned int i;
	int ready = 0;

	for (i = 0; i < n; i++) {
		int bs, extra, key;
		unsigned int fd;

		memset(&o[i].revent, 0, sizeof(o[i].revent));
		fd = vpd_channel_fd(o[i].channel_fd.id, o[i].channel_fd.line_idx,
				    o[i].event == VPD_POLL_WRITE);
		o[i].channel_fd.gs_ver_id = fd;
		if (!fd || !dt_acquire(fd))
			continue;
		if (dt_next_win_size(fd, &bs, &extra, &key) == (unsigned int)-1)
			continue;
		o[i].revent.event = o[i].event;
		o[i].revent.bs_len = bs;
		o[i].revent.extra_len = extra;
		o[i].revent.keyframe = key;
		ready++;
	}
	return ready;
}

/* 0 when some channel is ready, -4 after timeout_ms without one */
static long do_poll(vpd_arg_t arg)
{
	vpd_poll_t p;
	vpd_poll_obj_t *o;
	size_t size;
	long ret;
	int ready;

	if (vpd_arg_in(&p, arg, sizeof(p)))
		return -1;
	if (!p.nr_poll || p.nr_poll > VPD_MAX_MULTI)
		return -1;
	size = p.nr_poll * sizeof(*o);
	o = kmalloc(size, GFP_KERNEL);
	if (!o)
		return -1;
	if (vpd_arg_in(o, vpd_arg_array(arg, p.poll_objs), size)) {
		kfree(o);
		return -1;
	}
	{
		unsigned long deadline = jiffies + msecs_to_jiffies(wait_ms_of(p.timeout_ms));
		unsigned int i, rd = 0, wr = 0;
		int q;

		/* the arrivals it waits for: dataouts' (READ), datains' (WRITE) or both */
		for (i = 0; i < p.nr_poll; i++) {
			if (o[i].event == VPD_POLL_WRITE)
				wr = 1;
			else
				rd = 1;
		}
		q = rd && wr ? VPD_DTQ_ANY : wr ? VPD_DTQ_IN : VPD_DTQ_OUT;
		for (;;) {
			unsigned int gen = vpd_dtq_gen(q);
			long left;

			mutex_lock(&vpd_lock);
			ready = poll_scan(o, p.nr_poll);
			mutex_unlock(&vpd_lock);
			left = (long)(deadline - jiffies);
			if (ready || !p.timeout_ms || left <= 0)
				break;
			/* woken when a job arrives */
			if (wait_event_interruptible_timeout(*vpd_dtq_wq(q), vpd_dtq_gen(q) != gen,
							     left) < 0)
				break;
		}
	}
	ret = vpd_arg_out(vpd_arg_array(arg, p.poll_objs), o, size) ? -1 : 0;
	kfree(o);
	if (!ret && !ready)
		ret = -4;
	return ret;
}

/* ---- VPD_GET_COPY_MULTI_DOUT ---- */

static int copy_part(unsigned long user, unsigned long kva, unsigned int len, unsigned long pa)
{
	if (!len)
		return 0;
	if (!kva)
		return -1;
	vos_cpu_dcache_sync(kva, len, VOS_DMA_FROM_DEVICE);
	return copy_to_user((void __user *)(unsigned long)user, (void *)(unsigned long)kva, len) ?
	       -1 : 0;
}

/*
 * One entry: its retval. fd was looked up under vpd_lock; the copies run
 * without it, so a copy that fails cannot leave the lock held (the dt
 * calls take dt_lock themselves).
 */
static int get_one(vpd_get_copy_dout_t *d, unsigned int fd)
{
	int bs, extra, key, ret = 0;

	d->channel_fd.gs_ver_id = fd;
	if (!fd) {
		d->bs.bs_len = d->bs.bs2_len = d->bs.extra_len = 0;
		return -1;
	}
	if (dt_next_win_size(fd, &bs, &extra, &key) == (unsigned int)-1)
		return -4;
	if (!bs && !extra) {
		/*
		 * an empty bitstream (an AAC recording's job that completed no
		 * frame, open_kflow_audio's encoder): taken, nothing copied, so
		 * that the dataout moves on (it was left waiting, and a poll
		 * reported it ready for ever)
		 */
		if (dt_get(fd, &d->bs))
			return -4;
		dt_put(fd, &d->bs, 1);
		d->bs.bs_len = d->bs.bs2_len = d->bs.extra_len = 0;
		d->bs.bs_va = d->bs.bs2_va = d->bs.extra_va = 0;
		return 0;
	}
	if (d->bs_buf_len && d->bs_buf_len < (unsigned int)bs)
		return -2;
	if (d->extra_buf_len && d->extra_buf_len < (unsigned int)extra)
		return -3;
	if (dt_get(fd, &d->bs))
		return -4;
	if (d->bs_buf_len) {
		if (copy_part(d->bs_buf, d->bs.bs_va, d->bs.bs_len, d->bs.bs_pa) ||
		    copy_part(d->bs_buf + d->bs.bs_len, d->bs.bs2_va, d->bs.bs2_len, d->bs.bs2_pa)) {
			vpd_err("dataout fd %#x: copy to user failed\n", fd);
			ret = -EFAULT;
		}
	} else {
		d->bs.bs_len = 0;
	}
	if (d->extra_buf_len && d->bs.extra_len) {
		if (copy_part(d->extra_buf, d->bs.extra_va, d->bs.extra_len, 0)) {
			vpd_err("dataout fd %#x: copy of extra data failed\n", fd);
			ret = -EFAULT;
		}
	} else {
		d->bs.extra_len = 0;
	}
	dt_put(fd, &d->bs, 1);
	/* no kernel addresses to user space */
	d->bs.bs_va = d->bs.bs2_va = d->bs.extra_va = 0;
	return ret;
}

/* the entry's buffers are the caller's user memory, of the lengths it gave */
static int dout_bufs_ok(const vpd_get_copy_dout_t *d)
{
	return (!d->bs_buf_len || vpd_user_ok(d->bs_buf, d->bs_buf_len)) &&
	       (!d->extra_buf_len || vpd_user_ok(d->extra_buf, d->extra_buf_len));
}

/*
 * The number of bitstreams copied. An entry whose buffer is not the
 * caller's user memory gets retval -EFAULT (its bitstream stays if the
 * check found it before the copy); when no entry was copied, the ioctl
 * returns -EFAULT then, else the count, so that the entries copied are
 * read back. Entries are vpd_multi_dout_t,
 * or with vendor_build v2.132 that build's 456-byte ones
 * (vpd_dout_from_v2132).
 */
static long do_getcp(vpd_arg_t arg)
{
	int v2132 = !NVT_ABI_64 && vpd_build == VPD_BUILD_V2132;	/* AArch64: vpd_compat.c */
	size_t stride = v2132 ? VPD_V2132_MULTI_DOUT : sizeof(vpd_multi_dout_t);
	size_t dofs = v2132 ? VPD_V2132_MULTI_DOUT - VPD_V2132_DOUT_SIZE : offsetof(vpd_multi_dout_t, dout);
	vpd_get_copy_multi_bs_t g;
	unsigned char *m;
	vpd_get_copy_dout_t *d;
	unsigned int *fds;
	size_t size;
	unsigned int i;
	long n = 0;
	int bad = 0;

	if (vpd_arg_in(&g, arg, sizeof(g)))
		return -1;
	if (!g.nr_bs || g.nr_bs > VPD_MAX_MULTI)
		return -1;
	size = g.nr_bs * stride;
	m = kvmalloc(size, GFP_KERNEL);
	d = kcalloc(g.nr_bs, sizeof(*d), GFP_KERNEL);
	fds = kcalloc(g.nr_bs, sizeof(*fds), GFP_KERNEL);
	if (!m || !d || !fds || vpd_arg_in(m, vpd_arg_array(arg, g.multi_bs), size)) {
		kvfree(m);
		kfree(d);
		kfree(fds);
		return -1;
	}
	for (i = 0; i < g.nr_bs; i++) {
		if (v2132)
			vpd_dout_from_v2132(&d[i], m + i * stride + dofs);
		else
			memcpy(&d[i], m + i * stride + dofs, sizeof(d[i]));
	}
	mutex_lock(&vpd_lock);
	for (i = 0; i < g.nr_bs; i++)
		if (d[i].channel_fd.id)
			fds[i] = vpd_channel_fd(d[i].channel_fd.id, d[i].channel_fd.line_idx, 0);
	mutex_unlock(&vpd_lock);
	for (i = 0; i < g.nr_bs; i++) {
		if (!d[i].channel_fd.id)
			continue;
		d[i].retval = dout_bufs_ok(&d[i]) ? get_one(&d[i], fds[i]) : -EFAULT;
		if (!d[i].retval)
			n++;
		else if (d[i].retval == -EFAULT)
			bad = 1;
		if (v2132)
			vpd_dout_to_v2132(m + i * stride + dofs, &d[i]);
		else
			memcpy(m + i * stride + dofs, &d[i], sizeof(d[i]));
	}
	kfree(fds);
	kfree(d);
	if (vpd_arg_out(vpd_arg_array(arg, g.multi_bs), m, size))
		n = -1;
	else if (bad && !n)
		n = -EFAULT;
	kvfree(m);
	return n;
}

/* ---- VPD_PUT_COPY_MULTI_DIN ---- */

/*
 * Counters for /proc/videograph/vpd/dataout (64-bit: they only grow):
 * calls, entries put by how long they waited for their datain job (from
 * the first look to taking the job, before the copy), calls that timed
 * out or were interrupted, and why the entries left over at a time-out
 * were not put.
 */
enum { PW_NOW, PW_10, PW_50, PW_120, PW_MORE, PW_N };
static atomic64_t put_calls, put_tmo, put_intr, put_wait[PW_N];
static atomic64_t left_nojob, left_nobuf;

#define CNT(c)	((unsigned long long)atomic64_read(&(c)))

void vpd_data_proc_show(struct seq_file *m)
{
	seq_printf(m, "datain puts: %llu calls, %llu timed out, %llu interrupted\n",
		   CNT(put_calls), CNT(put_tmo), CNT(put_intr));
	seq_printf(m, "  waited for the job 0 / <10 / <50 / <120 / more ms: %llu %llu %llu %llu %llu\n",
		   CNT(put_wait[PW_NOW]), CNT(put_wait[PW_10]), CNT(put_wait[PW_50]),
		   CNT(put_wait[PW_120]), CNT(put_wait[PW_MORE]));
	seq_printf(m, "  left at time-out: %llu without a datain job, %llu without a buffer\n",
		   CNT(left_nojob), CNT(left_nobuf));
}

static void count_wait(unsigned long waited)
{
	unsigned int ms = jiffies_to_msecs(waited);

	atomic64_inc(&put_wait[ms == 0 ? PW_NOW : ms < 10 ? PW_10 : ms < 50 ? PW_50 :
			       ms < 120 ? PW_120 : PW_MORE]);
}

/*
 * 1 when put, 0 not yet (*why: 1 no datain job, 2 its buffer not ready),
 * < 0 failed (counts as done). *taken: jiffies when the job was taken.
 */
static int put_one(vpd_put_copy_din_t *d, unsigned int fd, unsigned int fail_fd, int *why,
		   unsigned long *taken)
{
	vpd_din_buf_t *b = &d->din_buf;
	unsigned int first;
	int r;

	d->channel_fd.gs_ver_id = fd;
	if (!fd)
		return -1;
	*why = 1;
	if (!dt_acquire(fd))
		return 0;
	r = dt_get(fd, b);
	if (r) {
		*why = r == -2 ? 2 : 1;	/* the job failed its preparation, or another took it */
		return 0;
	}
	*taken = jiffies;
	if (d->bs_len > b->total) {
		vpd_err("datain fd %#x: %u bytes for a %u byte buffer\n", fd, d->bs_len, b->total);
		dt_put(fd, b, -1);
		return -2;
	}
	first = min(d->bs_len, b->size);
	if ((first && copy_from_user((void *)(unsigned long)b->va,
				     (void __user *)(unsigned long)d->bs_buf, first)) ||
	    (d->bs_len > first && copy_from_user((void *)(unsigned long)b->va2,
				(void __user *)(unsigned long)d->bs_buf + first, d->bs_len - first))) {
		dt_put(fd, b, -1);
		return -3;
	}
	if (first)
		vos_cpu_dcache_sync(b->va, first, VOS_DMA_TO_DEVICE);
	if (d->bs_len > first)
		vos_cpu_dcache_sync(b->va2, d->bs_len - first, VOS_DMA_TO_DEVICE);
	b->used_size = d->bs_len;
	/*
	 * Timestamp: the user's with time_align_by_user 2; otherwise now (the
	 * vendor aligns it to the graph's measured frame rate; not done).
	 */
	b->timestamp = d->time_align_by_user == 2 ? b->ap_timestamp : get_nvt_jiffies_u64() * 1000;
	dt_put(fd, b, 0);
	b->fail_job_count = em_get_entity_fail_count(fail_fd);
	b->va = b->va2 = 0;
	return 1;
}

/*
 * Puts every entry with a graph id and a length, waiting up to timeout_ms
 * for datain jobs; 0 when all were put, -4 on timeout, -EFAULT when an
 * entry's bitstream is not the caller's user memory (that entry is not
 * put, the others are; it is reported before a timeout of another, which
 * a retry would not mend). fail_job_count and
 * time_ofs of each entry are written back. The user's entries are those
 * of the vendor build in vendor_build (v2.132: 176 bytes, no second
 * fragment), converted to vpd_multi_din_t on the way in; the two words
 * go back at that build's offsets.
 */
static long do_putcp(vpd_arg_t arg)
{
	vpd_put_copy_multi_bs_t p;
	vpd_multi_din_t *m;
	unsigned char *raw;
	unsigned int *fds;
	unsigned char *done;
	unsigned long deadline, start;
	unsigned int esize = vpd_din_entry_size(), off_fail, off_tofs;
	unsigned int i, want = 0, got = 0;
	long ret = 0;
	int bad = 0;

	if (vpd_arg_in(&p, arg, sizeof(p)))
		return -1;
	if (!p.nr_bs || p.nr_bs > VPD_MAX_MULTI)
		return -1;
	m = kvmalloc_array(p.nr_bs, sizeof(*m), GFP_KERNEL);
	raw = kvmalloc_array(p.nr_bs, esize, GFP_KERNEL);
	done = kzalloc(p.nr_bs, GFP_KERNEL);
	fds = kcalloc(2 * p.nr_bs, sizeof(*fds), GFP_KERNEL);
	if (!m || !raw || !done || !fds ||
	    vpd_arg_in(raw, vpd_arg_array(arg, p.multi_bs), p.nr_bs * esize)) {
		kvfree(m);
		kvfree(raw);
		kfree(done);
		kfree(fds);
		return -1;
	}
	for (i = 0; i < p.nr_bs; i++)
		vpd_din_from_user(&m[i], raw + i * esize);
	kvfree(raw);
	vpd_din_out_offsets(&off_fail, &off_tofs);
	for (i = 0; i < p.nr_bs; i++) {
		if (m[i].din.channel_fd.id && m[i].din.bs_len &&
		    !vpd_user_ok(m[i].din.bs_buf, m[i].din.bs_len)) {
			done[i] = 1;	/* not the caller's: not put */
			bad = 1;
		} else if (m[i].din.channel_fd.id && m[i].din.bs_len) {
			want++;
		} else {
			done[i] = 1;
		}
		m[i].din.din_buf.fail_job_count = 0;
		m[i].din.din_buf.time_ofs = 0;
	}
	atomic64_inc(&put_calls);
	start = jiffies;
	deadline = start + msecs_to_jiffies(wait_ms_of(p.timeout_ms));
	for (;;) {
		unsigned int gen, wait_fd = 0;
		int nojob = 0, nobuf = 0, q;

		/* fds under vpd_lock, the copies (into the job's buffer) without it */
		mutex_lock(&vpd_lock);
		for (i = 0; i < p.nr_bs; i++)
			if (!done[i]) {
				vpd_put_copy_din_t *d = &m[i].din;

				fds[2 * i] = vpd_channel_fd(d->channel_fd.id, d->channel_fd.line_idx, 1);
				fds[2 * i + 1] = vpd_channel_fd(d->channel_fd.id,
								d->channel_fd.line_idx, 2);
			}
		mutex_unlock(&vpd_lock);
		/*
		 * the arrivals to wait for, read before trying: those of the one
		 * datain left (the usual single bitstream), else every datain's
		 */
		for (i = 0; i < p.nr_bs; i++)
			if (!done[i])
				wait_fd = wait_fd ? ~0u : fds[2 * i] ? fds[2 * i] : ~0u;
		q = wait_fd && wait_fd != ~0u ? vpd_dtq_fd(wait_fd) : VPD_DTQ_IN;
		gen = vpd_dtq_gen(q);
		for (i = 0; i < p.nr_bs; i++) {
			unsigned long taken = start;
			int r, why = 0;

			if (done[i])
				continue;
			r = put_one(&m[i].din, fds[2 * i], fds[2 * i + 1], &why, &taken);
			if (r) {
				done[i] = 1;
				got++;
				if (r == 1)
					count_wait(taken - start);
				if (r == -3)	/* the copy from the caller failed */
					bad = 1;
			} else if (why == 1) {
				nojob++;
			} else {
				nobuf++;
			}
		}
		if (got >= want)
			break;
		if (time_after(jiffies, deadline)) {
			atomic64_inc(&put_tmo);
			atomic64_add(nojob, &left_nojob);
			atomic64_add(nobuf, &left_nobuf);
			ret = -4;
			break;
		}
		if (wait_event_interruptible_timeout(*vpd_dtq_wq(q), vpd_dtq_gen(q) != gen,
						     msecs_to_jiffies(10)) < 0) {
			atomic64_inc(&put_intr);
			ret = -4;
			break;
		}
	}
	for (i = 0; i < p.nr_bs; i++) {
		vpd_arg_t u = vpd_arg_at(vpd_arg_array(arg, p.multi_bs), i * esize);

		if (vpd_arg_out(vpd_arg_at(u, off_fail), &m[i].din.din_buf.fail_job_count, 4) ||
		    vpd_arg_out(vpd_arg_at(u, off_tofs), &m[i].din.din_buf.time_ofs, 4)) {
			ret = -EFAULT;
			break;
		}
	}
	if (bad)
		ret = -EFAULT;
	kvfree(m);
	kfree(done);
	kfree(fds);
	return ret;
}

/* ---- VPD_FREE_DATAOUT_JOB_BY_TIME ---- */

static long do_free_by_time(vpd_arg_t arg)
{
	vpd_free_dout_by_time_t f;

	if (vpd_arg_in(&f, arg, sizeof(f)))
		return -1;
	if (EM_FD_TYPE(f.fd) != TYPE_DATAOUT)
		return -1;
	return vpd_dt_free_by_time(f.fd, f.timestamp);
}

long vpd_ioctl_data(unsigned int cmd, vpd_arg_t arg)
{
	switch (cmd) {
	case VPD_POLL:				return do_poll(arg);
	case VPD_GET_COPY_MULTI_DOUT:		return do_getcp(arg);
	case VPD_PUT_COPY_MULTI_DIN:		return do_putcp(arg);
	case VPD_FREE_DATAOUT_JOB_BY_TIME:	return do_free_by_time(arg);
	}
	return -ENOTTY;
}
