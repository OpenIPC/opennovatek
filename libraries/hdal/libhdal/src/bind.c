// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Open HDAL: unit devices, their ports, bindings and the start/stop logic.
 *
 * As in Novatek's HDAL, binding sends nothing to the kernel. A *line* is a
 * bound chain from a videodec or videocap output through a videoproc device
 * to a videoout or videoenc input (or from a videocap output straight into
 * a videoenc); it runs when every port on it is started. A *group* is one
 * kernel graph; as in the vendor library, the video end devices (videoout,
 * videoenc) share it: an end device takes a slot of the first group in use
 * with one free when its first line starts, keeps it while any of its lines
 * runs, and its lines are numbered slot * 64 + input. Whenever a start or
 * stop changes a group's running lines (or a running path is started again,
 * which is how applications apply new settings), the whole group's graph is
 * rebuilt and applied; when its last line stops, the graph is released.
 *
 * Audio: a line is audiocap -> audioenc (recording), audiodec -> audioout
 * (playback of bitstreams) or audiocap -> audioout (live sound). An audio
 * end device (audioenc, audioout) has a group of its own (a graph has one
 * audio type); its lines are numbered by the end device's input. Live
 * sound lines have no graph (KFLOW_AUDIOIO_IOC_LIVESOUND, graph.c).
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
	[HD_UNIT_VIDEOENC] = { HD_DAL_VIDEOENC_BASE, HD_VIDEOENC_DEVS, HD_VIDEOENC_PORTS, HD_VIDEOENC_PORTS },
	[HD_UNIT_VIDEOCAP] = { HD_DAL_VIDEOCAP_BASE, HD_VIDEOCAP_DEVS, 1, HD_VIDEOCAP_PORTS },
	[HD_UNIT_AUDIOCAP] = { HD_DAL_AUDIOCAP_BASE, HD_AUDIOCAP_DEVS, 1, HD_AUDIOCAP_PORTS },
	[HD_UNIT_AUDIOOUT] = { HD_DAL_AUDIOOUT_BASE, HD_AUDIOOUT_DEVS, HD_AUDIOOUT_PORTS, 1 },
	[HD_UNIT_AUDIOENC] = { HD_DAL_AUDIOENC_BASE, HD_AUDIOENC_DEVS, HD_AUDIOENC_PORTS, HD_AUDIOENC_PORTS },
	[HD_UNIT_AUDIODEC] = { HD_DAL_AUDIODEC_BASE, HD_AUDIODEC_DEVS, HD_AUDIODEC_PORTS, HD_AUDIODEC_PORTS },
};

/* a unit whose path is its input port (one output shared by its inputs) */
static int in_unit(enum hd_unit u)
{
	return u == HD_UNIT_VIDEOOUT || u == HD_UNIT_AUDIOOUT;
}

static int audio_unit(enum hd_unit u)
{
	return u == HD_UNIT_AUDIOCAP || u == HD_UNIT_AUDIOOUT || u == HD_UNIT_AUDIOENC || u == HD_UNIT_AUDIODEC;
}

static pthread_mutex_t bind_mutex = PTHREAD_MUTEX_INITIALIZER;
static struct hd_port *ports_in[HD_UNIT_COUNT], *ports_out[HD_UNIT_COUNT];
static struct hd_port ctrl_open[HD_UNIT_COUNT][HD_VIDEOPROC_DEVS];
static int unit_inited[HD_UNIT_COUNT];

/* the groups: graph, vpd group number, end-device slots, the lines it was built with */
struct slot {
	int used;
	enum hd_unit unit;
	unsigned int dev;
};

static struct group {
	int audio;			/* an audio end device's own group */
	int graph_id;
	unsigned int groupfd;
	struct slot slot[HD_GROUP_SLOTS];
	struct hd_line lines[HD_GROUP_LINES];
	int nr;
} groups[HD_GROUPS];

/* the end devices: the videoouts, the videoencs, the audioouts, the audioencs */
#define END_DEVS	(HD_VIDEOOUT_DEVS + HD_VIDEOENC_DEVS + HD_AUDIOOUT_DEVS + HD_AUDIOENC_DEVS)

static void end_dev(unsigned int e, enum hd_unit *u, unsigned int *dev)
{
	static const struct { enum hd_unit u; unsigned int n; } ends[] = {
		{ HD_UNIT_VIDEOOUT, HD_VIDEOOUT_DEVS }, { HD_UNIT_VIDEOENC, HD_VIDEOENC_DEVS },
		{ HD_UNIT_AUDIOOUT, HD_AUDIOOUT_DEVS }, { HD_UNIT_AUDIOENC, HD_AUDIOENC_DEVS },
	};
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(ends) - 1 && e >= ends[i].n; i++)
		e -= ends[i].n;
	*u = ends[i].u;
	*dev = e;
}

const struct hd_line_member *hd_line_member(const struct hd_line *l, enum hd_unit u)
{
	int k;

	for (k = 0; k < l->nr; k++)
		if (l->m[k].unit == u)
			return &l->m[k];
	return NULL;
}

/* vpd group numbers: the first free one, from 1, as the vendor library */
static unsigned int groupfd_new(void)
{
	unsigned int fd, g;

	for (fd = 1; fd < 136; fd++) {
		for (g = 0; g < HD_GROUPS; g++)
			if (groups[g].groupfd == fd)
				break;
		if (g == HD_GROUPS)
			return fd;
	}
	return 0;
}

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
	/* a videodec, videoenc, audioenc or audiodec path pairs input n with output n */
	if ((u == HD_UNIT_VIDEODEC || u == HD_UNIT_VIDEOENC || u == HD_UNIT_AUDIOENC || u == HD_UNIT_AUDIODEC) &&
	    in != out) {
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
	/* videoproc, audiocap: one input shared by output paths */
	if (in_unit(u) ? pi->opened : po->opened) {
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
	/* a videoout / audioout path is its input; a videoproc path its output */
	if (!po || !pi || !(in_unit(u) ? pi->opened : po->opened)) {
		hd_bind_unlock();
		return HD_ERR_NOT_OPEN;
	}
	if (in_unit(u) ? pi->started : po->started) {
		hd_bind_unlock();
		return HD_ERR_STATE;
	}
	if (in_unit(u)) {
		unsigned int i, any = 0;

		pi->opened = 0;
		for (i = 0; i < units[u].ins; i++)
			any |= hd_port_in(u, dev, i)->opened;
		po->opened = any;
	} else if (u == HD_UNIT_VIDEOPROC || u == HD_UNIT_AUDIOCAP) {
		unsigned int o, any = 0;

		po->opened = 0;
		for (o = 0; o < units[u].outs; o++)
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
	/*
	 * the flows this library builds: videodec / videocap -> videoproc ->
	 * videoout / videoenc, videocap -> videoenc; audiocap -> audioenc /
	 * audioout, audiodec -> audioout
	 */
	if (!(((u == HD_UNIT_VIDEODEC || u == HD_UNIT_VIDEOCAP) && du == HD_UNIT_VIDEOPROC) ||
	      (u == HD_UNIT_VIDEOCAP && du == HD_UNIT_VIDEOENC) ||
	      (u == HD_UNIT_VIDEOPROC && (du == HD_UNIT_VIDEOOUT || du == HD_UNIT_VIDEOENC)) ||
	      (u == HD_UNIT_AUDIOCAP && (du == HD_UNIT_AUDIOENC || du == HD_UNIT_AUDIOOUT)) ||
	      (u == HD_UNIT_AUDIODEC && du == HD_UNIT_AUDIOOUT)))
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

/*
 * The line ending at input ein of end device edev (a videoout or videoenc),
 * if it is complete: 1 if it runs (every member's port started), 0 if not,
 * -1 if there is no complete line. l->idx is left 0.
 */
static int line_of(enum hd_unit eu, unsigned int edev, unsigned int ein, struct hd_line *l)
{
	struct hd_port *e_in = hd_port_in(eu, edev, ein);
	struct hd_port *e_out = hd_port_out(eu, edev, in_unit(eu) ? 0 : ein);
	HD_OUT_ID src;
	enum hd_unit su;
	unsigned int sdev, sout, pdev = 0, pout = 0;
	struct hd_port *s_out, *p_out = NULL, *p_in;
	int run;

	if (!e_in || !e_out || !e_in->opened || !e_in->bound_from)
		return -1;
	src = e_in->bound_from;
	/* audio: [audiocap or audiodec, audioenc or audioout] */
	if (audio_unit(eu)) {
		if (hd_unit_dev(HD_UNIT_AUDIOCAP, HD_GET_DEV(src), &sdev) == 0)
			su = HD_UNIT_AUDIOCAP;
		else if (hd_unit_dev(HD_UNIT_AUDIODEC, HD_GET_DEV(src), &sdev) == 0)
			su = HD_UNIT_AUDIODEC;
		else
			return -1;
		sout = HD_GET_OUT(src) - 1;
		s_out = hd_port_out(su, sdev, sout);
		if (!s_out || !s_out->opened)
			return -1;
		memset(l, 0, sizeof(*l));
		l->m[l->nr++] = (struct hd_line_member){ su, sdev, su == HD_UNIT_AUDIODEC ? sout : 0, sout };
		l->m[l->nr++] = (struct hd_line_member){ eu, edev, ein, eu == HD_UNIT_AUDIOOUT ? 0 : ein };
		return s_out->started && (eu == HD_UNIT_AUDIOOUT ? e_in->started : e_out->started);
	}
	if (hd_unit_dev(HD_UNIT_VIDEOPROC, HD_GET_DEV(src), &pdev) == 0) {
		pout = HD_GET_OUT(src) - 1;
		p_out = hd_port_out(HD_UNIT_VIDEOPROC, pdev, pout);
		p_in = hd_port_in(HD_UNIT_VIDEOPROC, pdev, 0);
		if (!p_out || !p_in)
			return -1;
		if (!p_in->bound_from) {
			/*
			 * nothing bound into the videoproc: its pictures come by
			 * hd_videoproc_send_list() (a datain), to a display, as the
			 * vendor's
			 */
			if (eu != HD_UNIT_VIDEOOUT || !p_out->opened)
				return -1;
			memset(l, 0, sizeof(*l));
			l->m[l->nr++] = (struct hd_line_member){ HD_UNIT_VIDEOPROC, pdev, 0, pout };
			l->m[l->nr++] = (struct hd_line_member){ eu, edev, ein, 0 };
			return p_out->started && e_in->started;
		}
		src = p_in->bound_from;
	}
	if (hd_unit_dev(HD_UNIT_VIDEODEC, HD_GET_DEV(src), &sdev) == 0)
		su = HD_UNIT_VIDEODEC;
	else if (hd_unit_dev(HD_UNIT_VIDEOCAP, HD_GET_DEV(src), &sdev) == 0)
		su = HD_UNIT_VIDEOCAP;
	else
		return -1;
	/* videocap -> videoenc is the only line without a videoproc */
	if (!p_out && !(su == HD_UNIT_VIDEOCAP && eu == HD_UNIT_VIDEOENC))
		return -1;
	sout = HD_GET_OUT(src) - 1;
	s_out = hd_port_out(su, sdev, sout);
	if (!s_out)
		return -1;
	memset(l, 0, sizeof(*l));
	l->m[l->nr++] = (struct hd_line_member){ su, sdev, su == HD_UNIT_VIDEODEC ? sout : 0, sout };
	if (p_out)
		l->m[l->nr++] = (struct hd_line_member){ HD_UNIT_VIDEOPROC, pdev, 0, pout };
	l->m[l->nr++] = (struct hd_line_member){ eu, edev, ein, eu == HD_UNIT_VIDEOOUT ? 0 : ein };
	/* a videoout path's state is its input's, the others' their output's */
	run = s_out->started && (!p_out || p_out->started) &&
	      (eu == HD_UNIT_VIDEOOUT ? e_in->started : e_out->started);
	return run;
}

static int line_has(const struct hd_line *l, enum hd_unit u, unsigned int dev, unsigned int port)
{
	int k;

	for (k = 0; k < l->nr; k++)
		if (l->m[k].unit == u && l->m[k].dev == dev && (in_unit(u) ? l->m[k].in : l->m[k].out) == port)
			return 1;
	return 0;
}

/* the group and slot of an end device, or -1 */
static int slot_of(enum hd_unit u, unsigned int dev, unsigned int *g, unsigned int *k)
{
	unsigned int i, j;

	for (i = 0; i < HD_GROUPS; i++)
		for (j = 0; j < HD_GROUP_SLOTS; j++)
			if (groups[i].slot[j].used && groups[i].slot[j].unit == u && groups[i].slot[j].dev == dev) {
				*g = i;
				*k = j;
				return 0;
			}
	return -1;
}

/*
 * A slot for an end device: a video one the first video group in use with
 * one free, else the first unused group; an audio one an unused group of
 * its own.
 */
static int slot_take(enum hd_unit u, unsigned int dev)
{
	unsigned int i, j, pass;
	int audio = audio_unit(u);

	for (pass = audio; pass < 2; pass++) {
		for (i = 0; i < HD_GROUPS; i++) {
			int in_use = 0;

			for (j = 0; j < HD_GROUP_SLOTS; j++)
				in_use |= groups[i].slot[j].used;
			if (in_use != !pass || (in_use && groups[i].audio))
				continue;
			for (j = 0; j < HD_GROUP_SLOTS; j++) {
				if (!groups[i].slot[j].used) {
					groups[i].slot[j] = (struct slot){ 1, u, dev };
					groups[i].audio = audio;
					return 0;
				}
			}
		}
	}
	return -1;
}

/* does end device e have a running line (one with the port of path p, if p) */
static int end_runs(unsigned int e, const HD_PATH_ID *p)
{
	enum hd_unit eu, pu;
	unsigned int edev, i, dev, in, out;
	struct hd_line l;

	end_dev(e, &eu, &edev);
	if (!ports_in[eu])
		return 0;
	if (p && hd_path_split(*p, &pu, &dev, &in, &out) < 0)
		return 0;
	for (i = 0; i < units[eu].ins; i++)
		if (line_of(eu, edev, i, &l) == 1 && (!p || line_has(&l, pu, dev, in_unit(pu) ? in : out)))
			return 1;
	return 0;
}

/*
 * Rebuild group g from the current states; apply when its running lines
 * changed, or when forced (a running path of it was started again).
 */
static HD_RESULT group_update(unsigned int g, const struct hd_port *const *restarted, unsigned int nrestart,
			      const HD_PATH_ID *paths)
{
	struct group *gr = &groups[g];
	static struct hd_line lines[HD_GROUP_LINES];
	struct hd_group_desc d;
	unsigned int i, k;
	HD_RESULT r;
	int nr = 0, force = 0, n;

	for (k = 0; k < HD_GROUP_SLOTS; k++) {
		const struct slot *sl = &gr->slot[k];

		if (!sl->used || !ports_in[sl->unit])
			continue;
		for (i = 0; i < units[sl->unit].ins && k * 64 + i < HD_GROUP_LINES; i++) {
			if (line_of(sl->unit, sl->dev, i, &lines[nr]) == 1) {
				/* an audio end device has the group to itself: its input is the index */
				lines[nr].idx = gr->audio ? i : k * 64 + i;
				nr++;
			}
		}
	}
	for (i = 0; i < nrestart && !force; i++) {
		enum hd_unit pu;
		unsigned int dev, in, out;

		if (!restarted[i] || hd_path_split(paths[i], &pu, &dev, &in, &out) < 0)
			continue;
		for (n = 0; n < nr && !force; n++)
			force = line_has(&lines[n], pu, dev, in_unit(pu) ? in : out);
	}
	for (n = 0; n < nr; n++)
		lines[n].groupfd = gr->groupfd;
	if (!force && nr == gr->nr && !memcmp(lines, gr->lines, nr * sizeof(lines[0])))
		return HD_OK;
	if (nr && !gr->groupfd) {
		gr->groupfd = groupfd_new();
		for (n = 0; n < nr; n++)
			lines[n].groupfd = gr->groupfd;
	}
	d.groupfd = gr->groupfd;
	d.graph_id = gr->graph_id;
	d.lines = lines;
	d.nr_lines = nr;
	d.prev = gr->lines;
	d.nr_prev = gr->nr;
	/*
	 * A running live view whose capture output size changed: as the vendor
	 * library, the graph without the live-view lines first, then the whole.
	 */
	if (nr && gr->graph_id) {
		int changed = 0, ntmp = 0;

		for (n = 0; n < nr && !changed; n++)
			changed = hd_cap_lv_changed(&lines[n]);
		if (changed) {
			static struct hd_line tmp[HD_GROUP_LINES];
			struct hd_group_desc t = d;

			for (n = 0; n < nr; n++)
				if (!hd_cap_lv_line(&lines[n]))
					tmp[ntmp++] = lines[n];
			t.lines = tmp;
			t.nr_lines = ntmp;
			if (hd_chip_graph_apply(&t) != HD_OK)
				return HD_ERR_NG;
			d.graph_id = t.graph_id;
		}
	}
	if (nr)
		r = hd_chip_graph_apply(&d);
	else if (gr->graph_id || gr->nr)
		r = hd_chip_graph_release(&d);
	else
		r = HD_OK;
	if (r != HD_OK)
		return HD_ERR_NG;
	gr->graph_id = nr ? d.graph_id : 0;
	if (!nr)
		gr->groupfd = 0;
	for (n = 0; n < nr; n++)
		hd_cap_lv_applied(&lines[n]);
	memcpy(gr->lines, lines, nr * sizeof(lines[0]));
	gr->nr = nr;
	return HD_OK;
}

/*
 * The groups after a start or stop: end devices with a running line and no
 * slot get one (in the order of the paths that started them), the groups
 * are rebuilt, and end devices left with no running line give theirs up.
 */
static HD_RESULT groups_update(const struct hd_port *const *restarted, unsigned int n, const HD_PATH_ID *paths)
{
	unsigned int e, i, g, k;
	HD_RESULT r = HD_OK, r2;

	for (i = 0; i <= n; i++) {
		for (e = 0; e < END_DEVS; e++) {
			enum hd_unit eu;
			unsigned int edev;

			end_dev(e, &eu, &edev);
			if (slot_of(eu, edev, &g, &k) == 0 || !end_runs(e, i < n ? &paths[i] : NULL))
				continue;
			if (slot_take(eu, edev) < 0)
				HDAL_ERR("no group slot for an end device");
		}
	}
	for (g = 0; g < HD_GROUPS; g++) {
		r2 = group_update(g, restarted, n, paths);
		if (r2 != HD_OK)
			r = r2;
	}
	for (e = 0; e < END_DEVS; e++) {
		enum hd_unit eu;
		unsigned int edev;

		end_dev(e, &eu, &edev);
		if (slot_of(eu, edev, &g, &k) == 0 && !end_runs(e, NULL)) {
			groups[g].slot[k].used = 0;
			if (groups[g].audio)
				groups[g].audio = 0;
		}
	}
	return r;
}

static HD_RESULT start_stop(enum hd_unit u, HD_PATH_ID *paths, unsigned int n, int start)
{
	const struct hd_port **restarted;
	struct hd_port **changed;
	unsigned char *before;
	HD_RESULT r = HD_OK, r2;
	unsigned int i;

	if (!paths || !n)
		return HD_ERR_NULL_PTR;
	restarted = calloc(n, sizeof(*restarted));
	changed = calloc(n, sizeof(*changed));
	before = calloc(n, 1);
	if (!restarted || !changed || !before) {
		free(restarted);
		free(changed);
		free(before);
		return HD_ERR_NOMEM;
	}
	hd_bind_lock();
	for (i = 0; i < n; i++) {
		enum hd_unit pu;
		unsigned int dev, in, out;
		struct hd_port *po, *pi, *ps;
		int was;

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
		/* a videoout / audioout path's state is its input's, the others' their output's */
		ps = in_unit(pu) ? pi : po;
		was = ps->started;
		changed[i] = ps;
		before[i] = (unsigned char)was;
		ps->started = start;
		/* starting a running path again applies the current settings */
		if (start && was)
			restarted[i] = ps;
	}
	r2 = groups_update(restarted, n, paths);
	if (r2 != HD_OK) {
		/*
		 * a group the kernel refused keeps its graph: the paths go back
		 * to what they were, and the groups that did change are laid
		 * out again from them, so that ports and graphs agree
		 */
		r = r2;
		for (i = n; i-- > 0;)
			if (changed[i])
				changed[i]->started = before[i];
		memset(restarted, 0, n * sizeof(*restarted));
		if (groups_update(restarted, n, paths) != HD_OK)
			HDAL_ERR("the graphs before a failed %s could not be restored", start ? "start" : "stop");
	}
	hd_bind_unlock();
	free(before);
	free(changed);
	free(restarted);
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

	for (g = 0; g < HD_GROUPS; g++) {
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

/* the running line that starts at videoproc dev's output out (fed by send_list) */
int hd_bind_proc_line(unsigned int dev, unsigned int out, int *line_idx, int *graph_id)
{
	unsigned int g;
	int i;

	for (g = 0; g < HD_GROUPS; g++) {
		for (i = 0; i < groups[g].nr; i++) {
			const struct hd_line_member *m = &groups[g].lines[i].m[0];

			if (m->unit == HD_UNIT_VIDEOPROC && m->dev == dev && m->out == out) {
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

	for (g = 0; g < HD_GROUPS; g++)
		for (i = 0; i < groups[g].nr; i++)
			for (k = 0; k < groups[g].lines[i].nr; k++) {
				const struct hd_line_member *m = &groups[g].lines[i].m[k];

				if (m->unit == u && m->dev == dev && (in_unit(u) ? m->in : m->out) == port) {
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
	for (g = 0; g < HD_GROUPS; g++) {
		struct hd_group_desc d;

		d.groupfd = groups[g].groupfd;
		d.graph_id = groups[g].graph_id;
		d.lines = groups[g].lines;
		d.nr_lines = groups[g].nr;
		d.prev = groups[g].lines;
		d.nr_prev = groups[g].nr;
		for (i = 0; i < groups[g].nr; i++) {
			const struct hd_line *l = &groups[g].lines[i];
			const struct hd_line_member *m = hd_line_member(l, HD_UNIT_VIDEOPROC);

			if (m && m->dev == dev && hd_chip_graph_update_vpe(&d, l) != HD_OK)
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

	for (g = 0; g < HD_GROUPS; g++)
		for (i = 0; i < groups[g].nr; i++)
			for (k = 0; k < groups[g].lines[i].nr; k++) {
				const struct hd_line_member *m = &groups[g].lines[i].m[k];

				if (m->unit == u && m->dev == dev && (in_unit(u) ? m->in : m->out) == out)
					return 1;
			}
	return 0;
}
