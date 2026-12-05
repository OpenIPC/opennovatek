// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Open HDAL: unit devices, their ports, bindings and the start/stop logic.
 *
 * As in Novatek's HDAL, binding sends nothing to the kernel. A *line* is a
 * bound chain from a videodec output through a videoproc device to a
 * videoout input; it runs when every port on it is started. All lines that
 * end at the same videoout device form one *group*, which is one kernel
 * graph: whenever a start or stop changes a group's running lines (or a
 * running path is started again, which is how applications apply new
 * settings), the whole group's graph is rebuilt and applied; when its last
 * line stops, the graph is released.
 */
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "hdal_int.h"

static const struct unit_desc {
	HD_DAL base;
	unsigned int devs, ins, outs;
} units[HD_UNIT_COUNT] = {
	[HD_UNIT_VIDEODEC] = { HD_DAL_VIDEODEC_BASE, 1, HD_VIDEODEC_PORTS, HD_VIDEODEC_PORTS },
	[HD_UNIT_VIDEOPROC] = { HD_DAL_VIDEOPROC_BASE, HD_VIDEOPROC_DEVS, 1, HD_VP_MAX_OUT },
	[HD_UNIT_VIDEOOUT] = { HD_DAL_VIDEOOUT_BASE, HD_VIDEOOUT_DEVS, HD_VIDEOOUT_PORTS, 1 },
};

static pthread_mutex_t bind_mutex = PTHREAD_MUTEX_INITIALIZER;
static struct hd_port *ports_in[HD_UNIT_COUNT], *ports_out[HD_UNIT_COUNT];
static struct hd_port ctrl_open[HD_UNIT_COUNT][HD_VIDEOPROC_DEVS];
static int unit_inited[HD_UNIT_COUNT];

/* per videoout device: the group's graph and the lines it was built with */
static struct group {
	int graph_id;
	struct hd_line lines[HD_VIDEOOUT_PORTS];
	int nr;
} groups[HD_VIDEOOUT_DEVS];

void hd_bind_lock(void)
{
	pthread_mutex_lock(&bind_mutex);
}

void hd_bind_unlock(void)
{
	pthread_mutex_unlock(&bind_mutex);
}

int hd_unit_dev(enum hd_unit u, HD_DAL dal, unsigned int *dev)
{
	if (dal < units[u].base || dal - units[u].base >= units[u].devs)
		return -1;
	*dev = dal - units[u].base;
	return 0;
}

static int unit_of(HD_DAL dal, enum hd_unit *u)
{
	unsigned int d, i;

	for (i = 0; i < HD_UNIT_COUNT; i++) {
		if (hd_unit_dev(i, dal, &d) == 0) {
			*u = i;
			return 0;
		}
	}
	return -1;
}

/* path -> unit, device, 0-based in/out (in/out = ~0u for a control path) */
int hd_path_split(HD_PATH_ID path, enum hd_unit *u, unsigned int *dev, unsigned int *in, unsigned int *out)
{
	if (unit_of(HD_GET_DEV(path), u) < 0 || hd_unit_dev(*u, HD_GET_DEV(path), dev) < 0)
		return -1;
	if (HD_GET_CTRL(path) == HD_CTRL) {
		*in = *out = ~0u;
		return 0;
	}
	if (!HD_GET_IN(path) || !HD_GET_OUT(path) || HD_GET_IN(path) - 1 >= units[*u].ins ||
	    HD_GET_OUT(path) - 1 >= units[*u].outs)
		return -1;
	*in = HD_GET_IN(path) - 1;
	*out = HD_GET_OUT(path) - 1;
	return 0;
}

struct hd_port *hd_port_in(enum hd_unit u, unsigned int dev, unsigned int in)
{
	if (!ports_in[u] || dev >= units[u].devs || in >= units[u].ins)
		return NULL;
	return &ports_in[u][dev * units[u].ins + in];
}

struct hd_port *hd_port_out(enum hd_unit u, unsigned int dev, unsigned int out)
{
	if (!ports_out[u] || dev >= units[u].devs || out >= units[u].outs)
		return NULL;
	return &ports_out[u][dev * units[u].outs + out];
}

HD_RESULT hd_bind_init(enum hd_unit u)
{
	HD_RESULT r = HD_OK;

	hd_bind_lock();
	if (unit_inited[u]) {
		r = HD_ERR_INIT;
		goto out;
	}
	ports_in[u] = calloc(units[u].devs * units[u].ins, sizeof(struct hd_port));
	ports_out[u] = calloc(units[u].devs * units[u].outs, sizeof(struct hd_port));
	if (!ports_in[u] || !ports_out[u]) {
		free(ports_in[u]);
		free(ports_out[u]);
		ports_in[u] = ports_out[u] = NULL;
		r = HD_ERR_NOMEM;
		goto out;
	}
	unit_inited[u] = 1;
out:
	hd_bind_unlock();
	return r;
}

HD_RESULT hd_bind_uninit(enum hd_unit u)
{
	hd_bind_lock();
	if (!unit_inited[u]) {
		hd_bind_unlock();
		return HD_ERR_UNINIT;
	}
	free(ports_in[u]);
	free(ports_out[u]);
	ports_in[u] = ports_out[u] = NULL;
	memset(ctrl_open[u], 0, sizeof(ctrl_open[u]));
	unit_inited[u] = 0;
	hd_bind_unlock();
	return HD_OK;
}

HD_RESULT hd_bind_open(enum hd_unit u, HD_IN_ID in_id, HD_OUT_ID out_id, HD_PATH_ID *path)
{
	unsigned int dev, din, in, out;
	struct hd_port *pi, *po;
	HD_RESULT r = HD_OK;

	if (!path)
		return HD_ERR_NULL_PTR;
	if (!unit_inited[u])
		return HD_ERR_UNINIT;
	if (hd_unit_dev(u, HD_GET_DEV(out_id), &dev) < 0)
		return HD_ERR_DEV;
	hd_bind_lock();
	if (HD_GET_CTRL(out_id) == HD_CTRL) {
		*path = (HD_GET_DEV(out_id) << 16) | HD_CTRL;
		ctrl_open[u][dev].opened = 1;
		goto out;
	}
	if (hd_unit_dev(u, HD_GET_DEV(in_id), &din) < 0 || din != dev) {
		r = HD_ERR_DEV;
		goto out;
	}
	if (!HD_GET_IN(in_id) || !HD_GET_OUT(out_id)) {
		r = HD_ERR_IO;
		goto out;
	}
	in = HD_GET_IN(in_id) - 1;
	out = HD_GET_OUT(out_id) - 1;
	/* a videodec path pairs input n with output n */
	if (u == HD_UNIT_VIDEODEC && in != out) {
		r = HD_ERR_IO;
		goto out;
	}
	pi = hd_port_in(u, dev, in);
	po = hd_port_out(u, dev, out);
	if (!pi || !po) {
		r = HD_ERR_IO;
		goto out;
	}
	*path = (HD_GET_DEV(out_id) << 16) | ((in + 1) << 8) | (out + 1);
	/* videoproc: one input shared by up to 16 output paths */
	if (u == HD_UNIT_VIDEOOUT ? pi->opened : po->opened) {
		r = HD_ERR_ALREADY_OPEN;
		goto out;
	}
	pi->opened = 1;
	po->opened = 1;
out:
	hd_bind_unlock();
	return r;
}

HD_RESULT hd_bind_close(HD_PATH_ID path)
{
	enum hd_unit u;
	unsigned int dev, in, out;
	struct hd_port *pi, *po;

	if (hd_path_split(path, &u, &dev, &in, &out) < 0)
		return HD_ERR_PATH;
	hd_bind_lock();
	if (in == ~0u) {
		ctrl_open[u][dev].opened = 0;
		hd_bind_unlock();
		return HD_OK;
	}
	pi = hd_port_in(u, dev, in);
	po = hd_port_out(u, dev, out);
	/* a videoout path is its input; a videoproc path its output */
	if (!po || !pi || !(u == HD_UNIT_VIDEOOUT ? pi->opened : po->opened)) {
		hd_bind_unlock();
		return HD_ERR_NOT_OPEN;
	}
	if (u == HD_UNIT_VIDEOOUT ? pi->started : po->started) {
		hd_bind_unlock();
		return HD_ERR_STATE;
	}
	if (u == HD_UNIT_VIDEOOUT) {
		unsigned int i, any = 0;

		pi->opened = 0;
		for (i = 0; i < HD_VIDEOOUT_PORTS; i++)
			any |= hd_port_in(u, dev, i)->opened;
		po->opened = any;
	} else if (u == HD_UNIT_VIDEOPROC) {
		unsigned int o, any = 0;

		po->opened = 0;
		for (o = 0; o < HD_VP_MAX_OUT; o++)
			any |= hd_port_out(u, dev, o)->opened;
		pi->opened = any;
	} else {
		po->opened = pi->opened = 0;
	}
	hd_chip_graph_forget_dev(u, dev, out);
	hd_bind_unlock();
	return HD_OK;
}

static int dest_unit(HD_IN_ID dest, enum hd_unit *du, unsigned int *ddev, unsigned int *din)
{
	if (unit_of(HD_GET_DEV(dest), du) < 0 || hd_unit_dev(*du, HD_GET_DEV(dest), ddev) < 0 ||
	    !HD_GET_IN(dest))
		return -1;
	*din = HD_GET_IN(dest) - 1;
	return 0;
}

HD_RESULT hd_bind_bind(enum hd_unit u, HD_OUT_ID out_id, HD_IN_ID dest)
{
	unsigned int dev, out, ddev, din;
	enum hd_unit du;
	struct hd_port *po, *pi;
	HD_RESULT r = HD_OK;

	if (hd_unit_dev(u, HD_GET_DEV(out_id), &dev) < 0 || !HD_GET_OUT(out_id))
		return HD_ERR_DEV;
	out = HD_GET_OUT(out_id) - 1;
	if (dest_unit(dest, &du, &ddev, &din) < 0)
		return HD_ERR_DEV;
	/* the flows this library builds: videodec -> videoproc -> videoout */
	if (!((u == HD_UNIT_VIDEODEC && du == HD_UNIT_VIDEOPROC) ||
	      (u == HD_UNIT_VIDEOPROC && du == HD_UNIT_VIDEOOUT)))
		return HD_ERR_NOT_SUPPORT;
	hd_bind_lock();
	po = hd_port_out(u, dev, out);
	pi = hd_port_in(du, ddev, din);
	if (!po || !pi || !po->opened || !pi->opened) {
		r = HD_ERR_NG;
		goto out;
	}
	if (pi->started || pi->bound_from || po->bound_to) {
		r = HD_ERR_NG;
		goto out;
	}
	po->bound_to = dest;
	pi->bound_from = out_id;
out:
	hd_bind_unlock();
	return r;
}

HD_RESULT hd_bind_unbind(enum hd_unit u, HD_OUT_ID out_id)
{
	unsigned int dev, out, ddev, din;
	enum hd_unit du;
	struct hd_port *po, *pi;
	HD_RESULT r = HD_OK;

	if (hd_unit_dev(u, HD_GET_DEV(out_id), &dev) < 0 || !HD_GET_OUT(out_id))
		return HD_ERR_DEV;
	out = HD_GET_OUT(out_id) - 1;
	hd_bind_lock();
	po = hd_port_out(u, dev, out);
	if (!po || !po->bound_to) {
		r = HD_ERR_NOT_BIND;
		goto out;
	}
	if (dest_unit(po->bound_to, &du, &ddev, &din) < 0 || !(pi = hd_port_in(du, ddev, din))) {
		r = HD_ERR_NG;
		goto out;
	}
	if (po->started || pi->started) {
		r = HD_ERR_NG;
		goto out;
	}
	pi->bound_from = 0;
	po->bound_to = 0;
out:
	hd_bind_unlock();
	return r;
}

/* The line ending at videoout dev / input in, if it is complete and running. */
static int line_of(unsigned int odev, unsigned int oin, struct hd_line *l)
{
	struct hd_port *vo_in = hd_port_in(HD_UNIT_VIDEOOUT, odev, oin);
	struct hd_port *vo_out = hd_port_out(HD_UNIT_VIDEOOUT, odev, 0);
	unsigned int pdev, pin = 0, pout, ddev, dout;
	struct hd_port *p_out, *p_in, *d_out;

	if (!vo_in || !vo_in->opened || !vo_in->bound_from)
		return 0;
	if (hd_unit_dev(HD_UNIT_VIDEOPROC, HD_GET_DEV(vo_in->bound_from), &pdev) < 0)
		return 0;
	pout = HD_GET_OUT(vo_in->bound_from) - 1;
	p_out = hd_port_out(HD_UNIT_VIDEOPROC, pdev, pout);
	p_in = hd_port_in(HD_UNIT_VIDEOPROC, pdev, pin);
	if (!p_out || !p_in || !p_in->bound_from)
		return 0;
	if (hd_unit_dev(HD_UNIT_VIDEODEC, HD_GET_DEV(p_in->bound_from), &ddev) < 0)
		return 0;
	dout = HD_GET_OUT(p_in->bound_from) - 1;
	d_out = hd_port_out(HD_UNIT_VIDEODEC, ddev, dout);
	if (!d_out)
		return 0;
	l->nr = 3;
	l->idx = oin;
	l->m[0] = (struct hd_line_member){ HD_UNIT_VIDEODEC, ddev, dout, dout };
	l->m[1] = (struct hd_line_member){ HD_UNIT_VIDEOPROC, pdev, pin, pout };
	l->m[2] = (struct hd_line_member){ HD_UNIT_VIDEOOUT, odev, oin, 0 };
	/* running: every member's port started (the videoout input path) */
	return d_out->started && p_out->started && vo_in->started && vo_out != NULL;
}

/* rebuild group odev from the current states; apply when it changed or forced */
static HD_RESULT group_update(unsigned int odev, int force)
{
	struct group *g = &groups[odev];
	struct hd_line lines[HD_VIDEOOUT_PORTS];
	struct hd_group_desc d;
	HD_RESULT r;
	unsigned int i;
	int nr = 0;

	for (i = 0; i < HD_VIDEOOUT_PORTS; i++)
		if (line_of(odev, i, &lines[nr]))
			nr++;
	if (!force && nr == g->nr && !memcmp(lines, g->lines, nr * sizeof(lines[0])))
		return HD_OK;
	d.end_dev = odev;
	d.graph_id = g->graph_id;
	d.lines = lines;
	d.nr_lines = nr;
	if (nr)
		r = hd_chip_graph_apply(&d);
	else if (g->graph_id)
		r = hd_chip_graph_release(&d);
	else
		r = HD_OK;
	if (r != HD_OK)
		return HD_ERR_NG;
	g->graph_id = nr ? d.graph_id : 0;
	memcpy(g->lines, lines, nr * sizeof(lines[0]));
	g->nr = nr;
	return HD_OK;
}

/* the videoout device whose group a path's line ends in */
static int path_group(enum hd_unit u, unsigned int dev, unsigned int out, unsigned int in, int *odev)
{
	struct hd_port *p = NULL;
	unsigned int d2;
	enum hd_unit du;
	unsigned int dd, di;

	if (u == HD_UNIT_VIDEOOUT) {
		*odev = dev;
		return 0;
	}
	if (u == HD_UNIT_VIDEODEC) {
		p = hd_port_out(u, dev, out);
		if (!p || !p->bound_to || dest_unit(p->bound_to, &du, &dd, &di) < 0)
			return -1;
		u = du;
		dev = dd;
		out = ~0u;
	}
	if (u == HD_UNIT_VIDEOPROC) {
		unsigned int o;

		/* any bound output of the device (out ~0u: all of them) */
		for (o = 0; o < HD_VP_MAX_OUT; o++) {
			if (out != ~0u && o != out)
				continue;
			p = hd_port_out(u, dev, o);
			if (p && p->bound_to && dest_unit(p->bound_to, &du, &d2, &di) == 0 &&
			    du == HD_UNIT_VIDEOOUT) {
				*odev = d2;
				return 0;
			}
		}
	}
	return -1;
}

static HD_RESULT start_stop(enum hd_unit u, HD_PATH_ID *paths, unsigned int n, int start)
{
	int touched[HD_VIDEOOUT_DEVS] = { 0 }, restart[HD_VIDEOOUT_DEVS] = { 0 };
	HD_RESULT r = HD_OK, r2;
	unsigned int i;

	if (!paths || !n)
		return HD_ERR_NULL_PTR;
	hd_bind_lock();
	for (i = 0; i < n; i++) {
		enum hd_unit pu;
		unsigned int dev, in, out;
		struct hd_port *po, *pi, *ps;
		int odev, was;

		/* u == HD_UNIT_COUNT: paths of any unit (a batch of collected starts) */
		if (hd_path_split(paths[i], &pu, &dev, &in, &out) < 0 || (pu != u && u != HD_UNIT_COUNT) ||
		    in == ~0u) {
			r = HD_ERR_PATH;
			continue;
		}
		po = hd_port_out(pu, dev, out);
		pi = hd_port_in(pu, dev, in);
		if (!po || !po->opened) {
			r = HD_ERR_NOT_OPEN;
			continue;
		}
		/* a videoout input starts only with something bound to it (the vendor's -1) */
		if (start && pu == HD_UNIT_VIDEOOUT && !pi->bound_from) {
			r = HD_ERR_NOT_SUPPORT;
			continue;
		}
		/* a videoout path's state is its input's, the others' their output's */
		ps = pu == HD_UNIT_VIDEOOUT ? pi : po;
		was = ps->started;
		ps->started = start;
		if (path_group(pu, dev, out, in, &odev) == 0 && odev < HD_VIDEOOUT_DEVS) {
			touched[odev] = 1;
			/* starting a running path again applies the current settings */
			if (start && was)
				restart[odev] = 1;
		}
	}
	for (i = 0; i < HD_VIDEOOUT_DEVS; i++) {
		if (!touched[i])
			continue;
		r2 = group_update(i, restart[i]);
		if (r2 != HD_OK)
			r = r2;
	}
	hd_bind_unlock();
	return r;
}

/*
 * Start batching (hd_common_set_max_queue_pathid / _set_start_wait): single
 * starts (hd_*_start, or a list of one) are collected and carried out
 * together, with one graph apply per group, once max_queue_pathid of them
 * are queued or start_wait ms after the first, whichever comes first. A
 * list of several is carried out at once. With max_queue_pathid 1 (the
 * default) every start is carried out at once, as the vendor library's.
 */
#define COLLECT_MAX	256

static struct {
	pthread_mutex_t lock;
	pthread_cond_t cond;
	pthread_t tid;
	int thread, quit;
	HD_PATH_ID path[COLLECT_MAX];
	unsigned int count;
	UINT32 wait_ms, nu;
} collect = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, .wait_ms = 100, .nu = 1 };

/* collect.lock held */
static HD_RESULT collect_flush(void)
{
	HD_RESULT r;

	if (!collect.count)
		return HD_OK;
	r = start_stop(HD_UNIT_COUNT, collect.path, collect.count, 1);
	collect.count = 0;
	memset(collect.path, 0, sizeof(collect.path));
	return r;
}

static void *collect_thread(void *arg)
{
	pthread_mutex_lock(&collect.lock);
	while (!collect.quit) {
		struct timespec ts;

		clock_gettime(CLOCK_REALTIME, &ts);
		ts.tv_nsec += (long)collect.wait_ms * 1000000L;
		ts.tv_sec += ts.tv_nsec / 1000000000L;
		ts.tv_nsec %= 1000000000L;
		pthread_cond_timedwait(&collect.cond, &collect.lock, &ts);
		collect_flush();
	}
	pthread_mutex_unlock(&collect.lock);
	return arg;
}

HD_RESULT hd_bind_start(enum hd_unit u, HD_PATH_ID *paths, unsigned int n)
{
	HD_RESULT r = HD_OK;

	if (!paths || !n)
		return HD_ERR_NULL_PTR;
	if (n != 1)
		return start_stop(u, paths, n, 1);
	pthread_mutex_lock(&collect.lock);
	collect.path[collect.count++] = paths[0];
	if (collect.count >= collect.nu || collect.count == COLLECT_MAX) {
		r = collect_flush();
	} else if (!collect.thread) {
		collect.quit = 0;
		if (pthread_create(&collect.tid, NULL, collect_thread, NULL) == 0)
			collect.thread = 1;
		else
			r = collect_flush();
	}
	pthread_mutex_unlock(&collect.lock);
	return r;
}

/* carries out what is queued and stops the thread (hd_common_uninit) */
void hd_bind_collect_stop(void)
{
	int join;

	pthread_mutex_lock(&collect.lock);
	collect_flush();
	join = collect.thread;
	collect.quit = 1;
	collect.thread = 0;
	pthread_cond_signal(&collect.cond);
	pthread_mutex_unlock(&collect.lock);
	if (join)
		pthread_join(collect.tid, NULL);
}

HD_RESULT hd_bind_collect_set(UINT32 nu, UINT32 wait_ms)
{
	pthread_mutex_lock(&collect.lock);
	if (nu)
		collect.nu = nu;
	if (wait_ms)
		collect.wait_ms = wait_ms;
	if (collect.count >= collect.nu)
		collect_flush();
	pthread_mutex_unlock(&collect.lock);
	return HD_OK;
}

void hd_bind_collect_get(UINT32 *nu, UINT32 *wait_ms)
{
	pthread_mutex_lock(&collect.lock);
	if (nu)
		*nu = collect.nu;
	if (wait_ms)
		*wait_ms = collect.wait_ms;
	pthread_mutex_unlock(&collect.lock);
}

/* the queued path ids: *nu in = room, out = how many were copied */
void hd_bind_collect_list(UINT32 *nu, UINT32 *list)
{
	unsigned int i, c;

	pthread_mutex_lock(&collect.lock);
	c = collect.count;
	if (!c) {
		memset(list, 0, *nu * sizeof(*list));
		*nu = 0;
	} else {
		if (*nu > c)
			*nu = c;
		for (i = 0; i < *nu; i++)
			list[i] = collect.path[i];
	}
	pthread_mutex_unlock(&collect.lock);
}

HD_RESULT hd_bind_stop(enum hd_unit u, HD_PATH_ID *paths, unsigned int n)
{
	/* starts still queued happen first, in the order they were asked for */
	pthread_mutex_lock(&collect.lock);
	collect_flush();
	pthread_mutex_unlock(&collect.lock);
	return start_stop(u, paths, n, 0);
}

int hd_bind_dec_line(unsigned int dev, unsigned int out, int *line_idx, int *graph_id)
{
	unsigned int g;
	int i;

	for (g = 0; g < HD_VIDEOOUT_DEVS; g++) {
		for (i = 0; i < groups[g].nr; i++) {
			const struct hd_line_member *m = &groups[g].lines[i].m[0];

			if (m->unit == HD_UNIT_VIDEODEC && m->dev == dev && m->out == out) {
				*line_idx = groups[g].lines[i].idx;
				*graph_id = groups[g].graph_id;
				return 0;
			}
		}
	}
	return -1;
}

/* the running line a path is on (port: the output; videoout: the input) */
int hd_bind_running_line(enum hd_unit u, unsigned int dev, unsigned int port, struct hd_line *l, int *graph_id)
{
	unsigned int g;
	int i, k;

	for (g = 0; g < HD_VIDEOOUT_DEVS; g++)
		for (i = 0; i < groups[g].nr; i++)
			for (k = 0; k < groups[g].lines[i].nr; k++) {
				const struct hd_line_member *m = &groups[g].lines[i].m[k];

				if (m->unit == u && m->dev == dev && (u == HD_UNIT_VIDEOOUT ? m->in : m->out) == port) {
					*l = groups[g].lines[i];
					*graph_id = groups[g].graph_id;
					return 0;
				}
			}
	return -1;
}

/*
 * A videoproc device's input crop changed: every running line through it
 * gets its vpe entity's new settings (VPD_UPDATE_ENTITY_SETTING); the
 * graph is not rebuilt. Not running: nothing to do, the next apply has it.
 */
HD_RESULT hd_bind_update_crop(unsigned int dev)
{
	HD_RESULT r = HD_OK;
	unsigned int g;
	int i;

	hd_bind_lock();
	for (g = 0; g < HD_VIDEOOUT_DEVS; g++) {
		struct hd_group_desc d;

		d.end_dev = g;
		d.graph_id = groups[g].graph_id;
		d.lines = groups[g].lines;
		d.nr_lines = groups[g].nr;
		for (i = 0; i < groups[g].nr; i++) {
			const struct hd_line *l = &groups[g].lines[i];

			if (l->nr > 1 && l->m[1].unit == HD_UNIT_VIDEOPROC && l->m[1].dev == dev &&
			    hd_chip_graph_update_vpe(&d, l) != HD_OK)
				r = HD_ERR_NG;
		}
	}
	hd_bind_unlock();
	return r;
}

int hd_bind_is_running(enum hd_unit u, unsigned int dev, unsigned int out)
{
	unsigned int g;
	int i, k;

	for (g = 0; g < HD_VIDEOOUT_DEVS; g++)
		for (i = 0; i < groups[g].nr; i++)
			for (k = 0; k < groups[g].lines[i].nr; k++) {
				const struct hd_line_member *m = &groups[g].lines[i].m[k];

				if (m->unit == u && m->dev == dev && (u == HD_UNIT_VIDEOOUT ? m->in : m->out) == out)
					return 1;
			}
	return 0;
}
