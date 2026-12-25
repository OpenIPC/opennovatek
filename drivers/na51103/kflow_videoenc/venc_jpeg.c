// SPDX-License-Identifier: GPL-2.0
/*
 * open_kflow_videoenc: the JPEG entity ("mje", TYPE_JPEG_ENC) over
 * open_kdrv_jpg.
 */
#include <linux/kernel.h>
#include <kwrap/cpu.h>
#include <comm/log.h>
#include "venc_int.h"

#define JPEG_DEF_CHIPS		1
#define JPEG_DEF_CHNS		32

static INT32 jpeg_cb(VOID *info, VOID *user_data);

static KDRV_CALLBACK_FUNC jpeg_cb_ops = {
	.callback = jpeg_cb,
};

static int jpg_chn_open(struct venc_chn *c)
{
	int id = kdrv_videoenc_jpeg_open(c->chip, EM_FD_ENGINE(c->fd));

	if (id < 0)
		return id;
	c->kdrv_id = id;
	if (kdrv_videoenc_jpeg_set(id, VDOJPGE_SET_JPEG_CB_FUN, &jpeg_cb_ops) < 0) {
		kdrv_videoenc_jpeg_close(id);
		return -EIO;
	}
	return 0;
}

static void jpg_chn_close(struct venc_chn *c)
{
	kdrv_videoenc_jpeg_close(c->kdrv_id);
	c->kdrv_id = -1;
}

static int jpeg_start(struct venc_job *j)
{
	struct venc_chn *c = j->chn;
	struct video_entity_job_t *job = j->job;
	struct video_property_t pre[10];
	const char *why = NULL;
	int r;

	venc_jpeg_parse_props(&c->jin, job->in_prop.p, job->in_prop.max_p_num);
	/*
	 * A graph's bitstream buffer (enc_out, a variable pool) exists only
	 * after the preprocess: read the job's buffers after it, as h26x does.
	 */
	memset(pre, 0, sizeof(pre));
	if (video_preprocess(job, pre) < 0) {
		venc_err(c->eng, "{chn%u} video preprocess fail\n", c->minor);
		return -EIO;
	}
	j->preprocessed = 1;
	j->post_param = 1024;		/* until it is coded */
	if (venc_jpeg_param(&c->jin, job, &j->jparam, &why) < 0) {
		venc_err(c->eng, "{chn%u} job %u: %s (fmt %#x)\n", c->minor, job->id, why,
			 c->jin.src_fmt);
		return -EINVAL;
	}
#ifndef VENC_JPEG_NO_RC	/* a kdrv_jpg without rate control (NA51068) */
	{
		KDRV_VDOJPGE_RC rc;

		venc_jpeg_rc(&c->jin, &rc);
		if (!c->jrc_set || memcmp(&rc, &c->jrc, sizeof(rc))) {
			r = kdrv_videoenc_jpeg_set(c->kdrv_id, VDOJPGE_SET_JPEG_RC, &rc);
			if (r < 0) {
				venc_err(c->eng, "chn(%u): set rc param fail\n", c->minor);
				return r;
			}
			c->jrc = rc;
			c->jrc_set = 1;
		}
	}
#endif
	venc_log(c->eng, 2, "@@ param: jid(%u) addr(%#x,%#x) bs(%#x) bs_sz(%u) quality(%u) wh(%u,%u)\n",
		 job->id, j->jparam.y_addr, j->jparam.c_addr, j->jparam.bs_addr_pa,
		 j->jparam.bs_size, j->jparam.quality, j->jparam.encode_width,
		 j->jparam.encode_height);
	r = kdrv_videoenc_jpeg_set(c->kdrv_id, VDOJPGE_SET_JPEG_PARAM, &j->jparam);
	if (r < 0) {
		venc_err(c->eng, "chn(%u): set param fail\n", c->minor);
		return r;
	}
	j->state = VJ_TRIGGERED;
	venc_log(c->eng, 1, "chn(%u): trigger, jid(%u)\n", c->minor, job->id);
	r = kdrv_videoenc_jpeg_trigger(c->kdrv_id, j);
	if (r < 0) {
		j->state = VJ_PREPARE;
		venc_err(c->eng, "chn(%u): trigger failed, jid(%u) ret(%d)\n", c->minor, job->id, r);
		return r;
	}
	return 0;
}

/* kdrv's completion: (result, the job item), any context */
static INT32 jpeg_cb(VOID *info, VOID *user_data)
{
	KDRV_VDOJPGE_RESULT *res = info;
	struct venc_job *j = user_data;
	struct video_entity_job_t *job;
	struct video_buf_t *out;
	int ok;

	if (!res) {
		pr_err("kflow_videoenc: KDRV_VDOJPGE_RESULT is NULL.\n");
		return 0;
	}
	if (!j || j->magic != VENC_JOB_MAGIC) {
		pr_err("kflow_videoenc: Invalid jpeg job data. p(%p) magic(%#x)\n", j,
		       j ? j->magic : 0);
		return 0;
	}
	job = j->job;
	ok = res->status == KDRV_VDOJPGE_OK;
	if (job->out_prop.p)
		venc_jpeg_result_props(res, job->out_prop.p, job->out_prop.max_p_num);
	j->chn->last_bs_len = ok ? res->bs_len : 0;
	j->post_param = ok && res->bs_len ? res->bs_len : 1024;	/* what of the buffer is used */
	out = &job->out_buf.buf[0];
	if (ok && res->bs_len && out->addr_va) {
		vos_cpu_dcache_sync(out->addr_va, res->bs_len, VOS_DMA_FROM_DEVICE_NON_ALIGN);
		if (kflow_venc_dbg_bs) {
			const u8 *b = (const u8 *)(uintptr_t)out->addr_va;

			printm("JE", "jpge jid(%u) len(%u) bs: %*ph ... %*ph\n", job->id,
			       res->bs_len, (int)min_t(u32, res->bs_len, 16), b,
			       (int)min_t(u32, res->bs_len, 8),
			       b + res->bs_len - min_t(u32, res->bs_len, 8));
		}
	}
	venc_job_done(j, ok);
	return 0;
}

static int jpeg_stop_fd(unsigned int fd)
{
	return venc_stop_fd(&venc_jpeg, fd);
}

struct venc_engine venc_jpeg = {
	.name = "jpeg",
	.tag = "JE",
	.start = jpeg_start,
	.open = jpg_chn_open,
	.close = jpg_chn_close,
};

/*
 * The JPEG entity's channels: as the vendor's jpegenc_vg_init(), the
 * module info kdrv gives for the H.26x side (VDOENC_GET_MODULE_INFO:
 * h26xenc's h26x_enc_max_chn), JPEG_DEF_CHNS without it. libhdal numbers
 * its JPEG paths after the H.26x ones (the AHB80N16T-LM-V2's Sofia opens
 * minors 32 and 33 with 36 H.26x channels); a fixed 32 refused them.
 */
int venc_jpeg_setup(void)
{
	KDRV_VDOENC_MODULE_INFO info;
	int r;

	memset(&info, 0, sizeof(info));
	venc_jpeg.max_chip = JPEG_DEF_CHIPS;
	venc_jpeg.max_chn = JPEG_DEF_CHNS;
	if (kdrv_videoenc_get(0, VDOENC_GET_MODULE_INFO, &info) >= 0 && info.max_chip &&
	    info.max_chn_id) {
		venc_jpeg.max_chip = info.max_chip;
		venc_jpeg.max_chn = max_t(unsigned int, info.max_chn_id, JPEG_DEF_CHNS);
	}
	r = venc_engine_init(&venc_jpeg, TYPE_JPEG_ENC, "mje");
	if (r)
		return r;
	venc_jpeg.ops.stop = jpeg_stop_fd;
	return 0;
}
