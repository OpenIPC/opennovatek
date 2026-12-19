// SPDX-License-Identifier: GPL-2.0
/*
 * open_gs text output: /proc/videograph/graph, gs/sch, gs/stat, gs/perf,
 * left_frames, and gs_print_all_structure_values(). The formats are this
 * module's own. The caller holds gs_lock (gs_main.c prints into a buffer
 * and copies it out afterwards). Builds on the host too.
 */
#include "gs_core.h"

#ifndef HOST_TEST
#include <linux/kernel.h>
#include <stdarg.h>
#else
#include <stdarg.h>
#endif

void gs_printf(struct gs_out *o, const char *fmt, ...)
{
	char line[256];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	o->put(o, line);
}

static const char *state_name(int s)
{
	switch (s) {
	case VS_IDLE:
		return "idle";
	case VS_RUNNING:
		return "running";
	case VS_STOPPING:
		return "stopping";
	default:
		return "finished";
	}
}

static const char *status_name(int s)
{
	static const char *const n[] = { "enable", "no_pj", "direct_cb", "direct_cb_buf" };

	return s >= 0 && s < 4 ? n[s] : "?";
}

static void show_flags(struct gs_out *o, unsigned int f)
{
	static const struct {
		unsigned int bit;
		const char *name;
	} t[] = {
		{ EN_FLOW_BY_TICK, "tick" }, { EN_NOT_CARE_CB_FAIL, "nocare_fail" },
		{ EN_NON_BLOCKING, "nonblock" }, { EN_STOP_WHEN_APPLY, "stop_apply" },
		{ EN_NEED_INBUF, "need_inbuf" }, { EN_HIGH_PRIO, "high" },
		{ EN_TICK_ONE_JOB, "tick_one" }, { EN_LOW_FRAMERATE, "low_fps" },
		{ EN_SEQ_FIRST, "seq_first" }, { EN_SEQ_LAST, "seq_last" },
		{ EN_NEED_TWO_JOB, "two_job" }, { EN_TIMESTAMP_FILLER, "ts_fill" },
		{ EN_REF_CLOCK, "refclk" }, { EN_GROUP, "group" }, { EN_ONSITE, "onsite" },
	};
	unsigned int i;

	for (i = 0; i < sizeof(t) / sizeof(t[0]); i++)
		if (f & t[i].bit)
			gs_printf(o, " %s", t[i].name);
}

static void show_ver(struct gs_out *o, struct gs_ver *v, int mode)
{
	struct gs_list *l;
	int i;

	gs_printf(o, " ver %d id %d %s enodes %d jobs %d buffers %d%s\n", v->ver_no, v->id,
		  state_name(v->state), v->nenode, v->jobs, v->rbs,
		  v->notify_pending ? " notify-pending" : "");
	gs_for_each(l, &v->bnodes) {
		struct gs_bnode *b = gs_entry(l, struct gs_bnode, link);

		gs_printf(o, "  [%s] count %d (max %d min %d real %d) alive %d pool %s", b->name,
			  b->info.count, b->max_cnt, b->min_cnt, b->real_cnt, b->nrb,
			  b->pool[0] ? b->pool[0]->name : "-");
		gs_printf(o, " src");
		for (i = 0; i < b->nsrc; i++)
			gs_printf(o, " %s(%x)", b->src[i]->name, b->src[i]->fd);
		gs_printf(o, " dst");
		for (i = 0; i < b->ndst; i++)
			gs_printf(o, " %s(%x)", b->dst[i]->name, b->dst[i]->fd);
		gs_printf(o, "%s\n", b->kf ? " keep-frame" : "");
	}
	gs_for_each(l, &v->enodes) {
		struct gs_enode *e = gs_entry(l, struct gs_enode, link);

		gs_printf(o, "  %s fd %x in [%s] out [%s] %s", e->name, e->fd,
			  e->in ? e->in->name : "-", e->out ? e->out->name : "-",
			  status_name(e->status));
		if (mode == GRAPH_INFO_RATIO_MODE || e->ratio_in != e->ratio_out)
			gs_printf(o, " ratio %d:%d", e->ratio_in, e->ratio_out);
		if (e->group_id)
			gs_printf(o, " group %#x/%d", e->group_id, e->group_prio);
		if (e->flags & EN_REF_CLOCK)
			gs_printf(o, " clock %d", e->clk_fps);
		show_flags(o, e->flags);
		gs_printf(o, "\n");
		if (mode == MODE_PERF || mode == MODE_STAT)
			gs_printf(o, "    jobs %d put %u ok %u fail %u dircb %u skip %u repeat %u nobuf %u refused %u kept %u%s\n",
				  e->jobs, e->cnt.putjob, e->cnt.cb_succ, e->cnt.cb_fail,
				  e->cnt.dircb, e->cnt.skip, e->cnt.repeat, e->cnt.nobuf,
				  e->cnt.pj_fail, e->cnt.kept, e->blocked ? " (waits for a buffer)" : "");
		if ((mode == MODE_PERF || mode == MODE_STAT) && (e->flags & EN_FLOW_BY_TICK))
			gs_printf(o, "    ticks %u waited %u dropped %u%s\n", e->cnt.tick,
				  e->cnt.tick_wait, e->cnt.tick_drop, e->tick_due ? " (tick due)" : "");
	}
}

void gs_show_graph(struct gs_out *o, int mode)
{
	struct gs_list *gl, *l;

	gs_for_each(gl, &gs.graphs) {
		struct gs_graph *g = gs_entry(gl, struct gs_graph, link);

		gs_printf(o, "graph %s (current ver %d) runs %u\n", g->name[0] ? g->name : "-",
			  g->curr ? g->curr->ver_no : -1, g->runs);
		gs_for_each(l, &g->vers) {
			struct gs_ver *v = gs_entry(l, struct gs_ver, link);

			if (mode == MODE_GRAPH_OLD_STYLE && v != g->curr)
				continue;
			show_ver(o, v, mode);
		}
	}
	if (mode == GRAPH_INFO_POOL_MODE) {
		gs_for_each(l, &gs.pools) {
			struct gs_pool *p = gs_entry(l, struct gs_pool, link);
			int i, n = 0;

			for (i = 0; p->layout && i < GS_LAYOUT_ITEMS; i++)
				n += p->layout->item[i].valid;
			gs_printf(o, "pool %s %s size %#x ddr %u users %d layout items %d hybrid %d%s\n",
				  p->name, p->type == POOL_FIXED_SIZE ? "fixed" : "var", p->size,
				  p->ddr, p->users, n, p->layout ? p->layout->hybridid : 0,
				  p->layout_modified ? " (modified)" : "");
		}
	}
}

void gs_show_sch(struct gs_out *o)
{
	struct gs_list *l;
	int i;

	gs_printf(o, "jobs %u buffers %u alloc_fail %u putjob_fail %u notified %u forced %u apply %u\n",
		  gs.jobs_live, gs.rbs_live, gs.alloc_fail, gs.putjob_fail, gs.notified, gs.forced,
		  gs.apply_id);
	gs_printf(o, "group frames put %u (after the timeout %u)\n", gs.grp_put, gs.grp_timeout);
	gs_printf(o, "keep-frame %s: frames copied %u (as window blocks %u, %llu bytes), copies failed %u, copies not needed %u\n",
		  gs.kf_dead ? "off (copies failed)" : gsp_keep_frame() ? "on" : "off", gs.kf_copies, gs.kf_rect_copies, gs.kf_bytes,
		  gs.kf_copy_fail, gs.kf_nocopy);
	gs_for_each(l, &gs.groups) {
		struct gs_grp *g = gs_entry(l, struct gs_grp, link);

		gs_printf(o, "group %#x %s frame %u: jobs %#llx turned %#llx since %llu\n", g->id,
			  g->bn->name, g->out->id, g->have, g->turned, g->first_ms);
	}
	for (i = 0; i < GS_MAX_CLOCKS; i++) {
		struct gs_clk *c = &gs.clk[i];

		if (c->used)
			gs_printf(o, "clock %d fd %x fps %d %s ticks %u time %llu reports %u\n", i,
				  c->fd, c->fps,
				  c->sim ? "simulated" : c->registered ? "entity" : "pending",
				  c->ticks, c->time_ms, c->ent_calls);
	}
	gs_for_each(l, &gs.jobs) {
		struct gs_job *j = gs_entry(l, struct gs_job, link);

		gs_printf(o, "job %u %s fd %x ver %u in %x out %x age %d ms\n", j->em.id, j->en->name,
			  j->em.fd, j->em.ver, j->in ? j->in->info.buf[0].addr_pa : 0,
			  j->out ? j->out->info.buf[0].addr_pa : 0,
			  (int)(gsp_jiffies() - j->jiffies));
	}
	gs_for_each(l, &gs.orphans) {
		struct gs_rb *rb = gs_entry(l, struct gs_rb, link);

		gs_printf(o, "tagged buffer %x (from a finished version)\n", rb->info.buf[0].addr_pa);
	}
	for (i = 0; i < GS_MAX_NO_STOP; i++)
		if (gs.no_stop[i].fd && gs.no_stop[i].enable)
			gs_printf(o, "no em stop: fd %x\n", gs.no_stop[i].fd);
}

void gs_show_stat(struct gs_out *o)
{
	gs_show_graph(o, MODE_STAT);
}

void gs_show_left_frames(struct gs_out *o, const char *name)
{
	struct gs_list *gl, *l;

	gs_for_each(gl, &gs.graphs) {
		struct gs_graph *g = gs_entry(gl, struct gs_graph, link);

		if (!g->curr)
			continue;
		gs_for_each(l, &g->curr->enodes) {
			struct gs_enode *e = gs_entry(l, struct gs_enode, link);
			struct gs_list *rl;
			int n = 0;

			if (name && name[0] && strncmp(e->name, name, GS_MAX_NAME_LEN))
				continue;
			if (!e->in) {
				gs_printf(o, "entity(%s) has no in-buffer.\n", e->name);
				continue;
			}
			gs_for_each(rl, &e->in->rbs) {
				struct gs_rb *rb = gs_entry(rl, struct gs_rb, link);

				if (rb->state == RB_OUT_WAIT ||
				    (e->dst_idx >= 0 && (rb->pending & (1ULL << e->dst_idx))))
					n++;
			}
			gs_printf(o, "entity(%s:%d) fd(%#x) left_frames(%u)\n", e->name,
				  EM_FD_MINOR(e->fd), e->fd, n);
		}
	}
}
