// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * NA51103: user triggers (unbound paths) and buffers pulled from running
 * lines.
 *
 * Every opened path gets an em fd of its entity type (VPD_ALLOC_USR_PROC_FD)
 * and a result queue at open, as the vendor library does. An unbound push
 * is one asynchronous job (USR_PROC_TRIGGER_DECODE / _VPE / _LCD) whose
 * result goes to the path's queue; pull_out_buf takes it from there
 * (USR_PROC_RECV_DATA_*). On a running line, pull_out_buf instead holds the
 * next buffer an entity of the line reads or writes (VPD_GET_VG_BUFFER)
 * until release_out_buf.
 *
 * Structure layouts: the vpd v2.132 ones, which the boards' vendor library
 * and their vpd (and open_vpd with vendor_build=v2.132) use: a buffer
 * description (usr_buffer_info_t) is 60 bytes. They are the AArch32
 * layouts; a 64-bit kernel's are not known yet, so on AArch64 these calls
 * return HD_ERR_NOT_SUPPORT.
 */
#include <errno.h>
#include <string.h>

#include "hdal_int.h"
#include "na51103.h"

typedef struct {
	unsigned int type;
	int chip, engine, minor;
	int fd;
} KAPI_PACKED usr_proc_fd_t;
KAPI_SIZE(usr_proc_fd_t, 24, 24);

typedef struct {
	kulong queue_handle;
} KAPI_PACKED usr_proc_queue_info_t;

typedef struct {
	usr_proc_fd_t usr_proc_fd;
	int mode;
} KAPI_PACKED usr_proc_stop_trigger_t;
KAPI_SIZE(usr_proc_stop_trigger_t, 32, 32);

typedef struct {
	usr_proc_fd_t usr_proc_fd;
	kulong queue_handle;
	unsigned int left_frames;
	unsigned int done_frames;
	unsigned int dti_buf_cnt;
} KAPI_PACKED usr_proc_queue_status_t;
KAPI_SIZE(usr_proc_queue_status_t, 40, 48);

/* a buffer: v2.132 (60 bytes; v2.133 has one more word after size) */
typedef struct {
	int ddr_id;
	uint32_t addr_pa;
	uint32_t addr_va;
	int size;
	uint32_t addr_pa2;
	uint32_t addr_va2;
	int size2;
	char pool_name[32];
} __attribute__((packed)) usr_buf_t;
_Static_assert(sizeof(usr_buf_t) == 60, "usr_buf_t");

/* a picture's description (64 bytes) */
typedef struct {
	uint32_t type;			/* vpd buffer type */
	uint32_t w, h;
	uint32_t bg_w, bg_h;		/* VG buffers: the buffer's size */
	uint32_t poc_info;
	uint32_t src_fmt;		/* decode: the codec */
	uint32_t pad;
	uint64_t timestamp;
	uint32_t sub_yuv_ratio;
	uint32_t pathid;
	uint32_t dec_out_mode;
	uint32_t max_ref_num;
	uint32_t extra[2];
} __attribute__((packed)) usr_frame_info_t;
_Static_assert(sizeof(usr_frame_info_t) == 64, "usr_frame_info_t");

typedef struct {
	uint32_t fd;
	usr_buf_t in_bs, out, vps, sps, pps, ref;
	usr_frame_info_t info;
	uint32_t queue_handle;
	uint32_t p_user_data;
} __attribute__((packed, aligned(8))) usr_trigger_decode_t;
_Static_assert(sizeof(usr_trigger_decode_t) == 440, "usr_trigger_decode_t");

typedef struct {
	uint32_t x, y, w, h;
} usr_rect_t;

typedef struct {
	uint32_t fd;
	usr_buf_t in, out;
	usr_frame_info_t in_info, out_info;
	usr_rect_t src_rect, dst_rect;
	uint32_t transform_enable, flip_mode, rotate_mode;
	uint32_t quality_enable, di_mode, dn_mode, shrp_mode, false_color;
	uint32_t queue_handle;
	uint32_t p_user_data;
	uint32_t p_next;
	uint32_t vpe_num;
	uint32_t uv_swap;
	uint32_t sub_ratio_thld;
	uint32_t side_info_ofs;
	uint32_t side_info_size;
	uint32_t tail;			/* v2.132 only; the vendor library sends "not set" */
} __attribute__((packed, aligned(8))) usr_trigger_vpe_t;
_Static_assert(sizeof(usr_trigger_vpe_t) == 352, "usr_trigger_vpe_t");

typedef struct {
	uint32_t fd;
	usr_buf_t in;
	usr_frame_info_t info;
	uint32_t lcd_ch, src_fps, src_fmt, src_xy;
	uint32_t src_w, src_h, bg_w, bg_h, disp1_w, disp1_h, disp1_xy, feature;
	uint32_t is_cb_put_queue;
	uint32_t queue_handle;
	uint32_t p_user_data;
} __attribute__((packed, aligned(8))) usr_trigger_lcd_t;
_Static_assert(sizeof(usr_trigger_lcd_t) == 192, "usr_trigger_lcd_t");

/* results */
typedef struct {
	uint32_t queue_handle;
	int32_t wait_ms;
	uint32_t fd;
	int32_t status;
	uint32_t w, h, w2, h2, bg_w, bg_h, bg_w2, bg_h2;
	uint32_t buf_type, buf_type2;
	uint32_t addr_pa, addr_pa2;
	uint32_t poc_info;
	uint32_t ddr_id;
	uint32_t p_user_data;
	uint64_t timestamp;
} __attribute__((packed, aligned(8))) usr_recv_dec_t;
_Static_assert(sizeof(usr_recv_dec_t) == 88, "usr_recv_dec_t");

typedef struct {
	uint32_t queue_handle;
	int32_t wait_ms;
	uint32_t fd;
	uint32_t ddr_id;
	uint32_t addr_pa;
	int32_t status;
	uint32_t p_user_data;
} __attribute__((packed, aligned(8))) usr_recv_vpe_t;
_Static_assert(sizeof(usr_recv_vpe_t) == 32, "usr_recv_vpe_t");

/* VPD_GET/RELEASE_VG_BUFFER (v2.132: 248 bytes) */
typedef struct {
	uint32_t bind_fd;
	uint32_t entity_type;
	uint32_t entity_fd;
	usr_buf_t buf;
	usr_frame_info_t info;
	uint32_t enc_info[26];
	uint32_t post_handling;
	int32_t timeout_ms;
} __attribute__((packed, aligned(8))) vpd_vg_buffer_t;
_Static_assert(sizeof(vpd_vg_buffer_t) == 248, "vpd_vg_buffer_t");

#define VPD_ALLOC_USR_PROC_FD		_IOWR('V', 73, usr_proc_fd_t)
#define VPD_GET_VG_BUFFER		_IOWR('V', 22, vpd_vg_buffer_t)
#define VPD_RELEASE_VG_BUFFER		_IOWR('V', 23, vpd_vg_buffer_t)
#define USR_PROC_CREATE_CB_QUEUE	_IOWR('U', 4, usr_proc_queue_info_t)
#define USR_PROC_DESTROY_CB_QUEUE	_IOWR('U', 5, usr_proc_queue_info_t)
#define USR_PROC_STOP_TRIGGER		_IOWR('U', 6, usr_proc_stop_trigger_t)
#define USR_PROC_QUERY_STATUS		_IOWR('U', 7, usr_proc_queue_status_t)
#define USR_PROC_TRIGGER_VPE		_IOWR('U', 10, usr_trigger_vpe_t)
#define USR_PROC_TRIGGER_DECODE		_IOWR('U', 11, usr_trigger_decode_t)
#define USR_PROC_PUSH_LIST_VPE		_IOWR('U', 12, usr_trigger_vpe_t)
#define USR_PROC_TRIGGER_LCD		_IOWR('U', 16, usr_trigger_lcd_t)
#define USR_PROC_RECV_DATA_VPE		_IOWR('U', 31, usr_recv_vpe_t)
#define USR_PROC_RECV_DATA_DEC		_IOWR('U', 32, usr_recv_dec_t)

#define USR_PROC_STOP_FD		0
#define USR_PROC_STOP_FD_BUF_CLEAR	2
#define USR_LCD_USER_DATA		0x7b	/* what the vendor library sends */

/* the result of a job: 1 done; errno 15 from a RECV: nothing came in time */
static HD_RESULT recv_result(int r, int err, int status)
{
	if (r < 0)
		return err == 15 ? HD_ERR_TIMEDOUT : HD_ERR_SYS;
	return status == 1 ? HD_OK : HD_ERR_FAIL;
}

int hd_chip_usr_fd(unsigned int em_type, unsigned int chip, unsigned int engine, unsigned int minor)
{
	usr_proc_fd_t f;

	memset(&f, 0, sizeof(f));
	f.type = em_type;
	f.chip = chip;
	f.engine = engine;
	f.minor = minor;
	if (hd_sys_ioctl(g_nvt.vpd_fd, VPD_ALLOC_USR_PROC_FD, &f, 0) < 0)
		return 0;
	return f.fd;
}

int hd_chip_usr_queue(unsigned long *handle)
{
	usr_proc_queue_info_t q;

	memset(&q, 0, sizeof(q));
	if (hd_sys_ioctl(g_nvt.vpd_fd, USR_PROC_CREATE_CB_QUEUE, &q, 0) < 0) {
		*handle = 0;
		return -1;
	}
	*handle = q.queue_handle;
	return 0;
}

void hd_chip_usr_stop(int fd, int clear)
{
	usr_proc_stop_trigger_t s;

	if (!fd)
		return;
	memset(&s, 0, sizeof(s));
	s.usr_proc_fd.fd = fd;
	s.mode = clear ? USR_PROC_STOP_FD_BUF_CLEAR : USR_PROC_STOP_FD;
	hd_sys_ioctl(g_nvt.vpd_fd, USR_PROC_STOP_TRIGGER, &s, 0);
}

void hd_chip_usr_queue_free(unsigned long queue)
{
	usr_proc_queue_info_t q;

	if (!queue)
		return;
	q.queue_handle = queue;
	hd_sys_ioctl(g_nvt.vpd_fd, USR_PROC_DESTROY_CB_QUEUE, &q, 0);
}

HD_RESULT hd_chip_usr_status(int fd, unsigned long queue, UINT32 *left, UINT32 *done, UINT32 *dti)
{
	usr_proc_queue_status_t s;

	memset(&s, 0, sizeof(s));
	s.usr_proc_fd.fd = fd;
	s.queue_handle = queue;
	if (hd_sys_ioctl(g_nvt.vpd_fd, USR_PROC_QUERY_STATUS, &s, 0) < 0)
		return HD_ERR_NG;
	*left = s.left_frames;
	*done = s.done_frames;
	*dti = s.dti_buf_cnt;
	return HD_OK;
}

/* a physical address inside the HDAL memory of the frame's DDR */
static int pa_ok(UINTPTR pa, unsigned int ddr)
{
	unsigned int d;

	return pa && hd_chip_ddr_of_pa(pa, &d) == 0 && d == ddr;
}

/* the size ms knows for a buffer, or 0 when it is not one of its buffers */
static UINT32 ms_buffer_size(UINTPTR pa, unsigned int ddr)
{
	ms_query_size_t q;
	int fd = hd_chip_ms_fd();

	if (fd < 0 || ddr >= 9)
		return 0;
	memset(&q, 0, sizeof(q));
	q.addr_pa = pa;
	q.ddr_id = ddr;
	if (hd_sys_ioctl(fd, USR_MS_GET_BUFFER_SZ, &q, 0) < 0)
		return 0;
	return q.free_size;
}

/* gives a buffer a job handed back to ms (the vendor's tag for that) */
HD_RESULT hd_chip_usr_free(UINTPTR pa, unsigned int ddr)
{
	ms_alloc_info_t a;
	int fd = hd_chip_ms_fd();

	if (fd < 0 || !pa)
		return HD_ERR_NG;
	memset(&a, 0, sizeof(a));
	a.info.ddr_id = ddr;
	a.info.addr_pa = pa;
	a.info.alloc_tag = MS_ALLOC_TAG_USER;
	return hd_sys_ioctl(fd, USR_MS_FREE_BUFFER, &a, 0) < 0 ? HD_ERR_NG : HD_OK;
}

static int lp64_refuse(void)
{
	if (KAPI_LP64) {
		HDAL_ERR("user triggers: the 64-bit kernel structures are not supported yet");
		return 1;
	}
	return 0;
}

/* ---- decoder ---- */

static UINT32 dec_sign(HD_VIDEO_CODEC codec)
{
	switch (codec) {
	case HD_CODEC_TYPE_H265: return MAKEFOURCC('2', '6', '5', 'D');
	case HD_CODEC_TYPE_H264: return MAKEFOURCC('2', '6', '4', 'D');
	case HD_CODEC_TYPE_JPEG: return MAKEFOURCC('J', 'P', 'G', 'D');
	default: return 0;
	}
}

/* the decoder's output format per codec, and the codec as vpd names it */
static HD_VIDEO_PXLFMT dec_out_fmt(HD_VIDEO_CODEC codec)
{
	return codec == HD_CODEC_TYPE_H265 ? HD_VIDEO_PXLFMT_YUV420_MB2 : HD_VIDEO_PXLFMT_YUV420;
}

HD_RESULT hd_chip_dec_push(const struct hd_trig_dec *t, const HD_VIDEODEC_BS *bs, HD_VIDEO_FRAME *f)
{
	usr_trigger_decode_t d;
	HD_VIDEO_FRAME *sub = NULL;
	UINT32 sign = dec_sign(t->codec), size0, size1 = 0;

	if (lp64_refuse())
		return HD_ERR_NOT_SUPPORT;
	if (!t->max_w || !t->max_h || !sign)
		return HD_ERR_NG;
	if (f->sign != sign)
		return HD_ERR_NG;
	size0 = hd_common_mem_calc_buf_size(f);
	if (!size0)
		return HD_ERR_NG;
	if (f->p_next && ((HD_VIDEO_FRAME *)f->p_next)->sign == sign) {
		sub = (HD_VIDEO_FRAME *)f->p_next;
		size1 = hd_common_mem_calc_buf_size(sub);
		if (!size1)
			return HD_ERR_NG;
		sub->p_next = NULL;
	}
	if (!pa_ok(f->phy_addr[0], f->ddr_id) || (sub && !pa_ok(sub->phy_addr[0], sub->ddr_id)) ||
	    !pa_ok(bs->phy_addr, bs->ddr_id))
		return HD_ERR_PARAM;
	memset(&d, 0, sizeof(d));
	d.fd = t->fd;
	d.in_bs.ddr_id = bs->ddr_id;
	d.in_bs.addr_pa = bs->phy_addr;
	d.in_bs.size = bs->size;
	strcpy(d.in_bs.pool_name, "disp_dec_out");
	d.out.ddr_id = f->ddr_id;
	d.out.addr_pa = f->phy_addr[0];
	d.out.size = size0;
	if (sub) {
		d.out.addr_pa2 = sub->phy_addr[0];
		d.out.size2 = size1;
	}
	d.info.type = nvt_buf_type(dec_out_fmt(t->codec));
	d.info.w = t->max_w;
	d.info.h = t->max_h;
	d.info.poc_info = f->poc_info;
	d.info.src_fmt = t->codec;
	d.info.timestamp = bs->timestamp;
	d.info.sub_yuv_ratio = t->sub_ratio;
	d.info.pathid = f->reserved[0];
	d.info.max_ref_num = t->max_ref;
	d.queue_handle = t->queue;
	d.p_user_data = f->blk;
	if (hd_sys_ioctl(g_nvt.vpd_fd, USR_PROC_TRIGGER_DECODE, &d, 0) < 0) {
		if (errno == ENOENT)
			HDAL_ERR("the output frame %#lx is still in use: pull it before pushing it again",
				 (unsigned long)f->phy_addr[0]);
		return HD_ERR_SYS;
	}
	return HD_OK;
}

/* the chroma plane of a 4:2:0 frame (format 5.0C....) after a bg-sized luma plane */
static UINTPTR uv_plane(HD_VIDEO_PXLFMT fmt, UINTPTR pa, UINT32 bw, UINT32 bh)
{
	if (((UINT32)fmt >> 28) != 5 || (((UINT32)fmt >> 16) & 0xff) != 0x0c)
		return 0;
	return pa + hd_frame_size(bw, bh, fmt) * 2 / 3;
}

HD_RESULT hd_chip_dec_pull(const struct hd_trig_dec *t, HD_VIDEO_FRAME *f, INT32 wait_ms)
{
	usr_recv_dec_t r;
	HD_VIDEO_FRAME *sub;
	int ret;

	if (lp64_refuse())
		return HD_ERR_NOT_SUPPORT;
	if (!t->queue)
		return HD_ERR_NG;
	memset(&r, 0, sizeof(r));
	r.queue_handle = t->queue;
	r.wait_ms = wait_ms;
	ret = hd_sys_ioctl(g_nvt.vpd_fd, USR_PROC_RECV_DATA_DEC, &r, 0);
	if (ret < 0)
		return recv_result(ret, errno, 0);
	if (!pa_ok(r.addr_pa, r.ddr_id))
		return HD_ERR_PARAM;
	f->sign = dec_sign(t->codec);
	f->ddr_id = r.ddr_id;
	f->phy_addr[0] = r.addr_pa;
	f->dim.w = r.w;
	f->dim.h = r.h;
	f->reserved[0] = r.bg_w;
	f->reserved[1] = r.bg_h;
	if (r.buf_type)
		f->pxlfmt = nvt_pxlfmt(r.buf_type);
	f->poc_info = r.poc_info;
	f->timestamp = r.timestamp;
	f->blk = r.p_user_data;
	if (uv_plane(f->pxlfmt, r.addr_pa, r.bg_w, r.bg_h))
		f->phy_addr[1] = uv_plane(f->pxlfmt, r.addr_pa, r.bg_w, r.bg_h);
	sub = (HD_VIDEO_FRAME *)f->p_next;
	if (sub && r.addr_pa2) {
		sub->ddr_id = r.ddr_id;
		sub->phy_addr[0] = r.addr_pa2;
		sub->dim.w = r.w2;
		sub->dim.h = r.h2;
		sub->reserved[0] = r.bg_w2;
		sub->reserved[1] = r.bg_h2;
		if (r.buf_type2)
			sub->pxlfmt = nvt_pxlfmt(r.buf_type2);
		sub->poc_info = r.poc_info;
		sub->timestamp = r.timestamp;
	}
	if (r.status == 1)
		return HD_OK;
	return r.status == -2 ? HD_ERR_FAIL : HD_ERR_NG;
}

/* ---- scaler ---- */

/*
 * vpd reads a job group of VPD_VPE_GROUP entries at once (and uses the first
 * vpe_num), so the argument is always the whole array.
 */
#define VPD_VPE_GROUP	16

HD_RESULT hd_chip_vpe_push(const struct hd_trig_vpe *t, const HD_VIDEO_FRAME *in, HD_VIDEO_FRAME *out)
{
	usr_trigger_vpe_t group[VPD_VPE_GROUP], *v = group;
	UINT32 out_size, in_w = t->in_dim.w, in_h = t->in_dim.h;
	UINTPTR out_pa;
	unsigned int out_ddr;
	UINTPTR user;

	if (lp64_refuse())
		return HD_ERR_NOT_SUPPORT;
	if (in->ddr_id > 8)
		return HD_ERR_NG;
	out_size = hd_frame_size(t->bg.w, t->bg.h, t->out_fmt);
	if (!out_size)
		return HD_ERR_NG;
	if (!in_w || !in_h) {
		in_w = t->bg.w;
		in_h = t->bg.h;
	}
	if (out) {
		UINT32 have = ms_buffer_size(out->phy_addr[0], out->ddr_id);

		if (have && have < out_size)
			return HD_ERR_NOBUF;
		if (!pa_ok(out->phy_addr[0], out->ddr_id))
			return HD_ERR_PARAM;
		out_pa = out->phy_addr[0];
		out_ddr = out->ddr_id;
		user = out->blk;
	} else {
		/* no frame given: one from the common pool, given back by release_out_buf */
		if (hd_mem_alloc_blk("", out_size, 0, &out_pa) < 0)
			return HD_ERR_NOMEM;
		out_ddr = 0;
		user = 0;
	}
	if (!pa_ok(in->phy_addr[0], in->ddr_id))
		return HD_ERR_PARAM;
	memset(group, 0, sizeof(group));
	v->fd = t->fd;
	v->in.ddr_id = in->ddr_id;
	v->in.addr_pa = in->phy_addr[0];
	v->in.size = hd_frame_size(in->dim.w, in->dim.h, in->pxlfmt);
	v->out.ddr_id = out_ddr;
	v->out.addr_pa = out_pa;
	v->out.size = out_size;
	v->in_info.type = nvt_buf_type(in->pxlfmt);
	v->in_info.w = in_w;
	v->in_info.h = in_h;
	v->in_info.pathid = in->reserved[0];
	v->out_info.type = nvt_buf_type(t->out_fmt);
	v->out_info.w = t->bg.w;
	v->out_info.h = t->bg.h;
	v->src_rect.x = t->crop.x;
	v->src_rect.y = t->crop.y;
	v->src_rect.w = t->crop.w;
	v->src_rect.h = t->crop.h;
	v->dst_rect.x = t->dst.x;
	v->dst_rect.y = t->dst.y;
	v->dst_rect.w = t->dst.w ? t->dst.w : (out ? out->dim.w : t->bg.w);
	v->dst_rect.h = t->dst.h ? t->dst.h : (out ? out->dim.h : t->bg.h);
	/* direction: flip 1 vertical, 2 horizontal; rotate 1 left (270), 2 right (90) */
	if ((t->dir & HD_VIDEO_DIR_MIRRORX) && (t->dir & HD_VIDEO_DIR_MIRRORY))
		v->flip_mode = 3;
	else if (t->dir & HD_VIDEO_DIR_MIRRORX)
		v->flip_mode = 2;
	else if (t->dir & HD_VIDEO_DIR_MIRRORY)
		v->flip_mode = 1;
	switch ((UINT32)t->dir & HD_VIDEO_DIR_ROTATE_MASK) {
	case HD_VIDEO_DIR_ROTATE_90: v->rotate_mode = 2; break;
	case HD_VIDEO_DIR_ROTATE_270: v->rotate_mode = 1; break;
	case HD_VIDEO_DIR_ROTATE_180: v->flip_mode = 3; break;
	default: break;
	}
	v->transform_enable = v->flip_mode || v->rotate_mode;
	v->queue_handle = t->queue;
	v->p_user_data = user;
	v->vpe_num = 1;
	v->side_info_ofs = hd_dec_side_offset(in_w, in_h);
	v->side_info_size = hd_dec_side_size(in_w, in_h);
	v->tail = VPD_NULL;
	if (hd_sys_ioctl(g_nvt.vpd_fd, USR_PROC_TRIGGER_VPE, group, 0) < 0) {
		if (errno == ENOENT)
			HDAL_ERR("the output frame %#lx is still in use: pull it before pushing it again",
				 (unsigned long)out_pa);
		if (!out)
			hd_mem_free_blk(out_pa, 0);
		return HD_ERR_SYS;
	}
	return HD_OK;
}

HD_RESULT hd_chip_vpe_pull(const struct hd_trig_vpe *t, HD_VIDEO_FRAME *f, INT32 wait_ms)
{
	usr_recv_vpe_t r;
	int ret;

	if (lp64_refuse())
		return HD_ERR_NOT_SUPPORT;
	if (!t->queue)
		return HD_ERR_NG;
	memset(&r, 0, sizeof(r));
	r.queue_handle = t->queue;
	r.wait_ms = wait_ms;
	ret = hd_sys_ioctl(g_nvt.vpd_fd, USR_PROC_RECV_DATA_VPE, &r, 0);
	if (ret < 0)
		return errno == 15 ? HD_ERR_TIMEDOUT : HD_ERR_SYS;
	if (!pa_ok(r.addr_pa, r.ddr_id))
		return HD_ERR_PARAM;
	f->ddr_id = r.ddr_id;
	f->phy_addr[0] = r.addr_pa;
	f->dim.w = t->bg.w;
	f->dim.h = t->bg.h;
	f->pxlfmt = t->out_fmt;
	f->blk = r.p_user_data;
	return r.status == 1 ? HD_OK : HD_ERR_FAIL;
}

/* ---- display ---- */

HD_RESULT hd_chip_lcd_push(unsigned int lcd, int fd, unsigned long queue, const HD_VIDEO_FRAME *f)
{
	const vpd_lcd_sys_info_t *li = nvt_lcd(lcd);
	usr_trigger_lcd_t l;

	if (lp64_refuse())
		return HD_ERR_NOT_SUPPORT;
	if ((UINT32)f->pxlfmt != (UINT32)nvt_pxlfmt(li->lcd_fmt))
		return HD_ERR_NOT_ALLOW;
	if (!pa_ok(f->phy_addr[0], f->ddr_id))
		return HD_ERR_PARAM;
	memset(&l, 0, sizeof(l));
	l.fd = fd;
	l.in.ddr_id = f->ddr_id;
	l.in.addr_pa = f->phy_addr[0];
	l.in.size = hd_frame_size(f->dim.w, f->dim.h, f->pxlfmt);
	l.info.type = nvt_buf_type(f->pxlfmt);
	l.info.w = f->dim.w;
	l.info.h = f->dim.h;
	l.info.pathid = f->reserved[0];
	l.lcd_ch = lcd;
	l.src_fps = f->reserved[1] >= 1 && f->reserved[1] <= 60 ? f->reserved[1] : 30;
	l.src_fmt = (UINT32)f->pxlfmt == HD_VIDEO_PXLFMT_YUV422_ONE ? 0x20 : 0x10;
	l.src_w = l.bg_w = f->dim.w;
	l.src_h = l.bg_h = f->dim.h;
	l.feature = 1;
	l.is_cb_put_queue = f->reserved[2] == 1;
	l.queue_handle = queue;
	l.p_user_data = USR_LCD_USER_DATA;
	if (hd_sys_ioctl(g_nvt.vpd_fd, USR_PROC_TRIGGER_LCD, &l, 0) < 0) {
		if (errno == ENOENT)
			HDAL_ERR("the frame %#lx is still in use: pull it before pushing it again",
				 (unsigned long)f->phy_addr[0]);
		return HD_ERR_SYS;
	}
	return HD_OK;
}

void hd_chip_lcd_dim(unsigned int lcd, UINT32 *w, UINT32 *h)
{
	const vpd_lcd_sys_info_t *li = nvt_lcd(lcd);

	*w = li->fb0_win.width;
	*h = li->fb0_win.height;
}

/* ---- buffers of a running line (VPD_GET/RELEASE_VG_BUFFER) ---- */

/* the dimensions a frame of this format really covers */
static void align_up_dim(HD_VIDEO_PXLFMT fmt, UINT32 *w, UINT32 *h)
{
	unsigned int aw = 1, ah = 1;

	switch ((UINT32)fmt) {
	case HD_VIDEO_PXLFMT_YUV422_ONE: aw = 8; ah = 2; break;
	case HD_VIDEO_PXLFMT_YUV420_MB: aw = 16; ah = 16; break;
	case HD_VIDEO_PXLFMT_YUV420_MB2: aw = 16; ah = 4; break;
	case HD_PXLFMT_MB3: aw = 64; ah = 16; break;
	case HD_VIDEO_PXLFMT_YUV420_NVX3: case HD_VIDEO_PXLFMT_YUV422_NVX3: aw = 32; ah = 2; break;
	case HD_VIDEO_PXLFMT_YUV420: case HD_VIDEO_PXLFMT_YUV420_W8: aw = 16; ah = 2; break;
	default: break;
	}
	*w = HD_ALIGN_UP(*w, aw);
	*h = HD_ALIGN_UP(*h, ah);
}

HD_RESULT hd_chip_line_pull(const struct hd_line_buf *lb, HD_VIDEO_FRAME *f, INT32 wait_ms)
{
	vpd_vg_buffer_t v;
	UINT32 w, h;
	int r;

	if (lp64_refuse())
		return HD_ERR_NOT_SUPPORT;
	memset(&v, 0, sizeof(v));
	v.bind_fd = lb->linefd;
	v.entity_type = lb->entity_type;
	v.entity_fd = lb->entity_fd;
	v.post_handling = lb->output;
	v.timeout_ms = wait_ms;
	r = hd_sys_ioctl(g_nvt.vpd_fd, VPD_GET_VG_BUFFER, &v, 0);
	if (r < 0)
		return errno == 15 ? HD_ERR_TIMEDOUT : HD_ERR_SYS;
	f->ddr_id = v.buf.ddr_id;
	f->phy_addr[0] = v.buf.addr_pa;
	f->pxlfmt = nvt_pxlfmt(v.info.type);
	w = v.info.w;
	h = v.info.h;
	align_up_dim(f->pxlfmt, &w, &h);
	f->dim.w = w;
	f->dim.h = h;
	f->timestamp = v.info.timestamp;
	return f->phy_addr[0] ? HD_OK : HD_ERR_NG;
}

HD_RESULT hd_chip_line_release(const struct hd_line_buf *lb, const HD_VIDEO_FRAME *f)
{
	vpd_vg_buffer_t v;

	if (lp64_refuse())
		return HD_ERR_NOT_SUPPORT;
	/* as the vendor library: the line, the entity type and the buffer */
	memset(&v, 0, sizeof(v));
	v.bind_fd = lb->linefd;
	v.entity_type = lb->entity_type;
	v.buf.ddr_id = f->ddr_id;
	v.buf.addr_pa = f->phy_addr[0];
	return hd_sys_ioctl(g_nvt.vpd_fd, VPD_RELEASE_VG_BUFFER, &v, 0) < 0 ? HD_ERR_SYS : HD_OK;
}
