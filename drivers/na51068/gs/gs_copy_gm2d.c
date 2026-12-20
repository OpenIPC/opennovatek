/* SPDX-License-Identifier: GPL-2.0 */
/*
 * NA51068's keep-frame copy (included by NA51103's gs_main.c through
 * GS_COPY_BACKEND): the GM2D engine of open_gm2d (gm2d_submit, looked up
 * at load). NA51068 has no HWCOPY; the GM2D is otherwise idle under an
 * NVR application that does not link libgm2d.
 *
 * A copy's blocks become one command list of ARGB8888 copy blits
 * (gm2d68_copy_list) and one interrupt. The blocks of window places are
 * GS_COPY_STEP (8) bytes wide and placed (gs_sched.c's kf_rects); a frame
 * copied whole goes in rows of GM2D68_LINEAR_ROW bytes. If the engine is
 * busy with a libgm2d list the copy is not started: the frame is then
 * drawn whole by its windows, as without keep-frame.
 */
#include <kdrv_gfx2d/gm2d68.h>

static int (*gm2d_submit_fn)(const unsigned int *list, unsigned int words, gm2d_done_fn done,
			     void *ctx);

struct gs_gm2d {
	struct gs_copy *c;
	unsigned int list[];	/* two blits a block at most, and the end */
};

static void gs_gm2d_done(void *ctx, int ok)
{
	struct gs_gm2d *h = ctx;
	struct gs_copy *c = h->c;

	kfree(h);
	gs_copy_done(c, ok);
	gsp_module_hold(0);
}

int gsp_frame_copy(struct gs_copy *c)
{
	int (*submit)(const unsigned int *, unsigned int, gm2d_done_fn, void *) =
		READ_ONCE(gm2d_submit_fn);
	struct gm2d68_block b[GS_COPY_SEGS];
	unsigned int max = c->n * 2 * GM2D68_BLIT_WORDS + 2;
	struct gs_gm2d *h;
	int i, words;

	if (!submit || c->n < 1 || c->n > GS_COPY_SEGS)
		return -1;
	for (i = 0; i < c->n; i++) {
		b[i].dst = c->seg[i].dst_pa;
		b[i].src = c->seg[i].src_pa;
		b[i].width = c->seg[i].width;
		b[i].height = c->seg[i].height;
		b[i].lineoffset = c->seg[i].lineoffset;
	}
	if (max > GM2D_CWORDS)
		max = GM2D_CWORDS;
	h = kmalloc(sizeof(*h) + max * sizeof(h->list[0]), GFP_ATOMIC);
	if (!h)
		return -1;
	h->c = c;
	words = gm2d68_copy_list(b, c->n, h->list, max);
	if (words < 0) {
		kfree(h);
		return -1;
	}
	gsp_module_hold(1);		/* gs_gm2d_done is called back into this module */
	if (submit(h->list, words, gs_gm2d_done, h)) {
		kfree(h);
		gsp_module_hold(0);
		return -1;
	}
	return 0;
}

static void gs_copy_attach(void)
{
	gm2d_submit_fn = symbol_get(gm2d_submit);
	if (!gm2d_submit_fn)
		pr_info("gs: no GM2D engine (open_gm2d): keep_frame off\n");
}

static void gs_copy_detach(void)
{
	if (!gm2d_submit_fn)
		return;
	gm2d_submit_fn = NULL;
	symbol_put(gm2d_submit);
}

static int gs_copy_ready(void)
{
	return READ_ONCE(gm2d_submit_fn) != NULL;
}
