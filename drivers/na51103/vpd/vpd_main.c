// SPDX-License-Identifier: GPL-2.0
/*
 * open_vpd: /dev/vpd, the HDAL video pipe driver (vendor kflow_common/vpd/vpd.ko).
 *
 *	/dev/vpd			ioctls (include/kflow_common/vpd.h), read() and
 *					poll() of notifications, mmap() of physical memory
 *	/proc/videograph/vpd/dbglevel	log level
 *	/proc/videograph/vpd/time_align	(time-align debug, accepted, no effect)
 *	/proc/videograph/vpd/graph	graphs, their entities and em fds (open_vpd)
 *	/proc/videograph/vpd/pool	buffer pools (open_vpd)
 *	/proc/videograph/vpd/dataout	datain/dataout jobs (open_vpd)
 *	/proc/videograph/gmlib/dbglevel, dbg_mode	what libhdal reads back
 *	/proc/videograph/chk_trigger_buf	user-trigger buffer checks
 *
 * The vendor's master/slave (PCIe endpoint) layer (vpmst/vpslv) is not
 * needed on the single-chip boards: its commands are plain calls here.
 */
#include <linux/kernel.h>
#include <linux/miscdevice.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/poll.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/uaccess.h>
#include <linux/soc/nvt/nvtmem.h>
#include <linux/vmalloc.h>
#include <comm/util/info.h>
#include <kwrap/cpu.h>
#include <nvt_drv_sys.h>
#include <nvt_compat.h>
#include "vpd_compat_lib.h"
#include "vpd_int.h"

/* ---- module parameters (names, types and defaults of the vendor's) ---- */

int max_channels = 16;
module_param(max_channels, int, 0444);
MODULE_PARM_DESC(max_channels, "max channels");
unsigned int apply_num = 16;
module_param(apply_num, uint, 0444);
MODULE_PARM_DESC(apply_num, "apply number for speed up");
unsigned int gmlib_dbgmode;
module_param(gmlib_dbgmode, uint, 0644);
MODULE_PARM_DESC(gmlib_dbgmode, "For gmlib, 0:to log, 1:direct print.");
unsigned int gmlib_dbglevel;
module_param(gmlib_dbglevel, uint, 0644);
MODULE_PARM_DESC(gmlib_dbglevel, "0:Off, 1:config, 2:code flow, 3: data flow");
unsigned int vpd_dbglevel;
module_param(vpd_dbglevel, uint, 0644);
MODULE_PARM_DESC(vpd_dbglevel, "0:Off, 1:config, 2:code flow, 3: data flow");
unsigned int quiet;
module_param(quiet, uint, 0444);
MODULE_PARM_DESC(quiet, "Quiet bootup");
static int dmacopy_size = 524288;
module_param(dmacopy_size, int, 0444);
MODULE_PARM_DESC(dmacopy_size, "dmacopy size");
static int vpd_audio_flow_time;
module_param(vpd_audio_flow_time, int, 0444);
MODULE_PARM_DESC(vpd_audio_flow_time, "vpd_audio_flow_time");
int destroy_timeout = 2000;
module_param(destroy_timeout, int, 0644);
MODULE_PARM_DESC(destroy_timeout, "timeout_user");
int debug_user;
module_param(debug_user, int, 0644);
MODULE_PARM_DESC(debug_user, "debug_user");
unsigned int dataout_video_timeout_ms = 300;
module_param(dataout_video_timeout_ms, uint, 0644);
MODULE_PARM_DESC(dataout_video_timeout_ms, "video_timeout_ms");
unsigned int dataout_au_timeout_ms = 400;
module_param(dataout_au_timeout_ms, uint, 0644);
MODULE_PARM_DESC(dataout_au_timeout_ms, "au_timeout_ms");
unsigned int dataout_minors = 356;
module_param(dataout_minors, uint, 0444);
MODULE_PARM_DESC(dataout_minors, "minors");
unsigned int dataout_engines = 1;
module_param(dataout_engines, uint, 0444);
MODULE_PARM_DESC(dataout_engines, "engines");
unsigned int datain_minors = 304;
module_param(datain_minors, uint, 0444);
MODULE_PARM_DESC(datain_minors, "minors");
unsigned int datain_engines = 1;
module_param(datain_engines, uint, 0444);
MODULE_PARM_DESC(datain_engines, "engines");
static int apply_mode;
module_param(apply_mode, int, 0444);
MODULE_PARM_DESC(apply_mode, "Apply Mode");
static int debug_buf;
module_param(debug_buf, int, 0444);
MODULE_PARM_DESC(debug_buf, "debug_buf");
static unsigned int dec_sub_yuv;
module_param(dec_sub_yuv, uint, 0444);
MODULE_PARM_DESC(dec_sub_yuv, "dec_sub_yuv");
static int check_enc_push_in_buf = 1;
module_param(check_enc_push_in_buf, int, 0444);
MODULE_PARM_DESC(check_enc_push_in_buf, "check_enc_push_in_buf");
static int check_vpe_push_out_buf = 1;
module_param(check_vpe_push_out_buf, int, 0444);
MODULE_PARM_DESC(check_vpe_push_out_buf, "check_vpe_push_out_buf");
static int check_vpe_push_in_buf = 1;
module_param(check_vpe_push_in_buf, int, 0444);
MODULE_PARM_DESC(check_vpe_push_in_buf, "check_vpe_push_in_buf");

/* not the vendor's: which of its two builds (and libhdal ABIs) this module stands in for */
static char *vendor_build = "v2.133";
module_param(vendor_build, charp, 0444);
MODULE_PARM_DESC(vendor_build,
		 "vendor vpd build whose 32-bit user ABI to serve: v2.133 (Aug 2023, AHB80N04R-MH-V3, default) or v2.132 (Feb 2023, YK-NBD80N32RA-KL-V3); in AArch64 native callers always get v2.136 (NBD80N36RA-KL-V3)");

#define VPD_GMLIB_MAJOR	1
#define VPD_GMLIB_MINOR	14
#define VPD_GMLIB_IOCTL_VERSION	"1.14"	/* the vendor's "gmlib->ioctl" version */

DEFINE_MUTEX(vpd_lock);

/* ---- state ---- */

static vpd_sys_info_t *sys_info;

/* a display's platform entry (its plane size and format), NULL for none */
const vpd_lcd_sys_info_t *vpd_lcd_info(unsigned int lcd)
{
	if (!sys_info || lcd >= VPD_MAX_LCD_NUM || (sys_info->lcd_info[lcd].word[0] & 0xf) == 0xf)
		return NULL;
	return &sys_info->lcd_info[lcd];
}
static vpd_sys_spec_info_t spec_info;
static vpd_version_t version;
static vpd_hdal_module_info_t hdal_module_info;
static unsigned int max_fps[VPD_MAX_LCD_NUM] = { 30, 30, 30, 30, 30, 30 };
static int sig_nr;
static int lcd_ready;
static int open_count;

/*
 * The platform info starts out with every capture channel, LCD and audio
 * entry marked unused, as the vendor's slvsys_init() leaves it: the ids
 * are signed bit fields and -1 means "none". Left at zero, all 128 capture
 * entries read as channel 0 and libhdal's product_info dump prints a line
 * for each, ~6.8 KB into its 5120-byte malloc()ed buffer, corrupting the
 * App's heap.
 */
static void lcd_set_unused(vpd_lcd_sys_info_t *l)
{
	/* lcdid (3:0) and type (23:16) */
	l->word[0] = (l->word[0] & 0xff00fff0) | 0x00ff000f;
	l->word[1] |= 0xf0;
}

static void sys_info_set_unused(vpd_sys_info_t *si)
{
	int i;

	for (i = 0; i < VPD_MAX_CAPTURE_CHANNEL_NUM; i++) {
		si->cap_info[i].word[0] |= 0x1ff;	/* vcapch */
		si->cap_info[i].word[1] |= 0x1ff;	/* ch */
	}
	for (i = 0; i < VPD_MAX_LCD_NUM; i++)
		lcd_set_unused(&si->lcd_info[i]);
	vpd_au_info_build(si->rest, "");	/* the audio entries */
}

/*
 * The displays' entries, as the vendor's slvsys_init(): from the lines of
 * the LCD drivers' /proc/.../vg_info ("lcd summary information(new)",
 * videoout/vg_lcdinfo.h), each into the first unused lcd_info[]. libhdal
 * takes the desk and window sizes from there (clear window, syscaps).
 */
static const char *const lcd_vg_info[] = {
	"/proc/flcd300_cmn/vg_info", "/proc/flcd200_cmn/vg_info",
};

/* the vendor's mapping of the LCD input format to vpd's format code */
static unsigned int lcd_fmt_code(int infmt)
{
	switch (infmt) {
	case 0:		return 0x20;	/* YUV422 */
	case 3:		return 0x10;	/* YUV420 */
	case 5:		return 0x11;	/* YUV420 SCE */
	case 10:	return 0x33;	/* RGB565 */
	case 12:	return 0x31;	/* ARGB1555 */
	default:	return 0;
	}
}

static void sys_info_lcd_line(vpd_sys_info_t *si, char *line)
{
	vpd_lcd_sys_info_t l;
	int id, type, chip, fps, fmt, mppb, i;
	char fb[24], *c;
	unsigned long fb_addr;

	memset(&l, 0, sizeof(l));
	for (c = line; *c; c++)
		if (*c == '{' || *c == '}')
			*c = ' ';
	if (sscanf(line, "%d %d %x %d %u %u %u %47s %u %u %u %47s %u %u %23s %d %d",
		   &id, &type, &chip, &fps, &l.fb0_win.width, &l.fb0_win.height,
		   &l.desk_res.id, l.desk_res.name, &l.desk_res.width, &l.desk_res.height,
		   &l.output_type.id, l.output_type.name, &l.output_type.width,
		   &l.output_type.height, fb, &fmt, &mppb) != 17)
		return;
	for (i = 0; i < VPD_MAX_LCD_NUM; i++)
		if ((si->lcd_info[i].word[0] & 0xf) == 0xf)
			break;
	if (i == VPD_MAX_LCD_NUM) {
		vpd_err("no free lcd_info for lcd %d type %#x\n", id, type);
		return;
	}
	/* lcdid 3:0, chip 5:4, fps 15:7, type 23:16 */
	l.word[0] = (id & 0xf) | (chip & 3) << 4 | (fps & 0x1ff) << 7 | (type & 0xff) << 16;
	if (!kstrtoul(fb, 16, &fb_addr))
		l.fb_vaddr = fb_addr;
	l.active = 1;
	l.lcd_fmt = lcd_fmt_code(fmt);
	l.max_pixel_per_bits = mppb;
	si->lcd_info[i] = l;
}

/* a driver's /proc text file, NUL-terminated (a page at most), or NULL */
static char *read_proc_text(const char *path)
{
	struct file *f = filp_open(path, O_RDONLY, 0);
	loff_t pos = 0;
	ssize_t n;
	char *buf;

	if (IS_ERR(f))
		return NULL;	/* the driver is not loaded */
	buf = kmalloc(PAGE_SIZE, GFP_KERNEL);
	n = buf ? kernel_read(f, buf, PAGE_SIZE - 1, &pos) : -ENOMEM;
	filp_close(f, NULL);
	if (n < 0) {
		kfree(buf);
		return NULL;
	}
	buf[n] = 0;
	return buf;
}

/*
 * The drivers' /proc texts the platform info is built from. They are read
 * before vpd_lock is taken: reading a seq_file takes its mutex, and
 * /proc/videograph/graph's show takes vpd_lock under that one (lockdep:
 * vpd_lock -> seq_file lock -> vpd_lock).
 */
struct sys_info_texts {
	char *lcd[ARRAY_SIZE(lcd_vg_info)];	/* lcd_vg_info[] */
	char *cap, *cap_ability;	/* vcap316's vg_info, ability */
	char *audio;			/* kflow_audioio's vg_info */
};

static void sys_info_texts_read(struct sys_info_texts *t)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(t->lcd); i++)
		t->lcd[i] = read_proc_text(lcd_vg_info[i]);
	t->cap = read_proc_text("/proc/vcap316/vcap0/vg_info");
	t->cap_ability = read_proc_text("/proc/vcap316/vcap0/ability");
	t->audio = read_proc_text("/proc/videograph/kflow_audioio/vg_info");
}

static void sys_info_texts_free(struct sys_info_texts *t)
{
	int i;

	for (i = 0; i < ARRAY_SIZE(t->lcd); i++)
		kfree(t->lcd[i]);
	kfree(t->cap);
	kfree(t->cap_ability);
	kfree(t->audio);
}

/* buf: one of the LCD vg_info texts (cut into lines here), or NULL */
static void sys_info_read_lcds(vpd_sys_info_t *si, char *buf)
{
	char *line, *next;

	if (buf) {
		for (line = buf; line; line = next) {
			next = strchr(line, '\n');
			if (next)
				*next++ = 0;
			if (*line && *line != '#')
				sys_info_lcd_line(si, line);
		}
	}
}

/*
 * The chip part, as the vendor's slvsys_init(): one chip (libhdal's
 * videoproc refuses every path while this count is 0: "get videoproc
 * minor(-1) failed") and chip 0's DDR id range from nvtmem.
 */
#define SYS_INFO_CHIP_NUM	(0x2066 - 6652)	/* in rest[]: a byte */

static void sys_info_set_chips(vpd_sys_info_t *si)
{
	nvtmem_ddrinfo_t info;
	int i, lo = 10000, hi = -1;

	si->rest[SYS_INFO_CHIP_NUM] = 1;
	memset(&info, 0, sizeof(info));
	nvtmem_get_ddrinfo(&info);
	for (i = 0; i < info.nr_banks && i < MAX_DDR_NR; i++) {
		if (info.bank[i].chip)
			continue;
		lo = min_t(int, lo, info.bank[i].ddrid);
		hi = max_t(int, hi, info.bank[i].ddrid);
	}
	if (lo > 9999 || hi < 0)
		return;
	/* present (1:0), lowest (9:2) and highest (17:10) DDR id */
	si->chip_info[0].word[0] = (si->chip_info[0].word[0] & ~0x3ffffu) | 1 |
				   (lo & 0xff) << 2 | (hi & 0xff) << 10;
}

/*
 * The audio entries from kflow_audioio's vg_info, as the vendor's
 * slvsys_parsing_AuRxInfoParam() / AuTxInfoParam(): libhdal's audio
 * capture and output take their devices from there ("no audio device"
 * with every entry unused).
 */
static void sys_info_update_audio(vpd_sys_info_t *si, const char *buf)
{
	vpd_au_info_build(si->rest, buf ? buf : "");
}

/*
 * The capture channels, as the vendor's slvsys_parsing_cap_vginfo(): one
 * entry per line of vcap316's vg_info table, at index VCH#. libhdal's
 * videocap_open() counts the valid entries (ch >= 0) and refuses every
 * device beyond them ("dev_id(0) is invalid device id") while the table
 * is empty.
 */
static const struct { const char *name; unsigned int id; } cap_scan[] = {
	{ "I", 0 }, { "P", 1 }, { "isp", 1 },
};

static void sys_info_cap_line(vpd_sys_info_t *si, const char *line)
{
	int vch, chip, vcap_id, vcapch, paths, w, h, fps, i;
	unsigned int fd, scan = 0;
	char vlos[16], pi[33];
	vpd_cap_sys_info_t *c;

	if (sscanf(line, "%d %d %d %d %d %x %dx%d %15s %d %32s", &vch, &chip, &vcap_id,
		   &vcapch, &paths, &fd, &w, &h, vlos, &fps, pi) != 11)
		return;
	if (vch < 0 || vch >= VPD_MAX_CAPTURE_CHANNEL_NUM) {
		vpd_err("vcap vg_info: vch(%d) error!\n", vch);
		return;
	}
	for (i = 0; i < ARRAY_SIZE(cap_scan); i++)
		if (!strcmp(pi, cap_scan[i].name))
			scan = cap_scan[i].id;
	c = &si->cap_info[vch];
	/* vcapch 8:0, chipid 10:9, num_of_path 14:11, scan 17:15, fps 26:18 */
	c->word[0] = (c->word[0] & 0xf8000000) | (vcapch & 0x1ff) | (chip & 3) << 9 |
		     (paths & 0xf) << 11 | (scan & 7) << 15 | (fps & 0x1ff) << 18;
	/* ch 8:0, vlos_sts 10:9, cap_vpe_scaling 11 */
	c->word[1] = (c->word[1] & ~0xfffu) | (vch & 0x1ff) | (!strcmp(vlos, "Yes") ? 1 : 0) << 9;
	c->word[2] = (w & 0xffff) | (h & 0xffff) << 16;
	c->engine_minor = fd;
}

/*
 * The scaler limits, as the vendor's slvsys_parsing_cap_ability(): the
 * Scaler_* lines of /proc/vcap316/vcap0/ability into every entry's
 * ability words (H / V down-scale ratio and quantity 4:0 each, the
 * horizontal size limit).
 */
static int cap_ability_value(const char *buf, const char *key)
{
	const char *p = buf ? strstr(buf, key) : NULL;
	int v = 0;

	if (p && (p = strchr(p, ':')) && sscanf(p + 1, "%d", &v) != 1)
		v = 0;
	return v;
}

/* buf (cut into lines here) and ab: vcap316's vg_info and ability texts, or NULL */
static void sys_info_update_caps(vpd_sys_info_t *si, char *buf, const char *ab)
{
	char *line, *next;
	unsigned int ability0, ability1;
	int i;

	ability0 = (cap_ability_value(ab, "Scaler_H_SD_Ratio_Max") & 0x1f) |
		   (cap_ability_value(ab, "Scaler_V_SD_Ratio_Max") & 0x1f) << 5 |
		   (cap_ability_value(ab, "Scaler_H_SD_Ratio_QTY_Max") & 0x1f) << 10 |
		   (cap_ability_value(ab, "Scaler_V_SD_Ratio_QTY_Max") & 0x1f) << 15;
	ability1 = cap_ability_value(ab, "Scaler_H_Size_Max") & 0xffff;
	for (i = 0; i < VPD_MAX_CAPTURE_CHANNEL_NUM; i++) {
		si->cap_info[i].word[0] |= 0x1ff;	/* vcapch */
		si->cap_info[i].word[1] |= 0x1ff;	/* ch */
		si->cap_info[i].ability[0] = ability0;
		si->cap_info[i].ability[1] = ability1;
	}
	for (line = buf; line; line = next) {
		next = strchr(line, '\n');
		if (next)
			*next++ = 0;
		sys_info_cap_line(si, line);
	}
}

static void sys_info_update_lcds(vpd_sys_info_t *si, struct sys_info_texts *t)
{
	int i;

	for (i = 0; i < VPD_MAX_LCD_NUM; i++) {
		memset(&si->lcd_info[i], 0, sizeof(si->lcd_info[i]));
		lcd_set_unused(&si->lcd_info[i]);
	}
	for (i = 0; i < ARRAY_SIZE(t->lcd); i++)
		sys_info_read_lcds(si, t->lcd[i]);
}

/* the chips, the capture channels, the displays and the audio, from t */
static void sys_info_update(vpd_sys_info_t *si, struct sys_info_texts *t)
{
	sys_info_set_chips(si);
	sys_info_update_caps(si, t->cap, t->cap_ability);
	sys_info_update_lcds(si, t);
	sys_info_update_audio(si, t->audio);
}

static const vpd_enc_qp_ratio_t default_h26x_qp_ratio[QP_RATIO_TABLE_NU] = {
	{ 20, 21 }, { 19, 23 }, { 18, 25 }, { 17, 26 }, { 16, 28 }, { 15, 30 }, { 14, 32 },
	{ 13, 35 }, { 12, 37 }, { 11, 42 }, { 10, 43 }, { 9, 45 }, { 8, 47 }, { 7, 51 },
	{ 6, 57 }, { 5, 64 }, { 4, 72 }, { 3, 80 }, { 2, 90 }, { 1, 100 },
};

/* qp 100..1, ratio by tens: 100 72 53 44 38 33 29 25 18 12 */
static void default_jpg_qp_ratio(vpd_enc_qp_ratio_t *t)
{
	static const unsigned char ratio[10] = { 100, 72, 53, 44, 38, 33, 29, 25, 18, 12 };
	int i;

	for (i = 0; i < JPG_QP_RATIO_TABLE_NU; i++) {
		t[i].qp = 100 - i;
		t[i].ratio = ratio[i / 10];
	}
}

/* user-trigger buffer check settings (vendor table) */
static struct {
	const char *name;
	unsigned int chk_in, chk_out;
} chk_buf[8] = {
	{ "videocap", 1, 1 }, { "videoproc", 1, 1 }, { "videodec", 1, 1 }, { "videoenc", 1, 1 },
	{ "videoosg", 1, 1 }, { "videoout", 1, 1 }, { "audio_grab", 1, 1 },
	{ "audio_render", 1, 1 },
};

/* ---- notifications: a ring of VPD_SIG_RING_SIZE, read() or VPD_GET_SIG_INFO ---- */

static vpd_sig_info_t *sig_ring;
static unsigned int sig_head, sig_tail;
static DEFINE_SPINLOCK(sig_lock);
static DECLARE_WAIT_QUEUE_HEAD(sig_wait);

int vpd_send_sig(vpd_sig_info_t *sig)
{
	unsigned long flags;

	if (!open_count || !sig_ring)
		return -1;	/* nobody listens (as the vendor without vpd_task) */
	sig->sig_jiffies = jiffies;
	spin_lock_irqsave(&sig_lock, flags);
	if ((sig_head + 1) % VPD_SIG_RING_SIZE == sig_tail) {
		/* full: the vendor reports and overwrites; the oldest is dropped here */
		sig_tail = (sig_tail + 1) % VPD_SIG_RING_SIZE;
		printm("VP", "vpd_sig is full. max count(%d)\n", VPD_SIG_RING_SIZE);
	}
	sig_ring[sig_head] = *sig;
	sig_head = (sig_head + 1) % VPD_SIG_RING_SIZE;
	spin_unlock_irqrestore(&sig_lock, flags);
	wake_up_interruptible(&sig_wait);
	return 0;
}

static int sig_take(vpd_sig_info_t *out)
{
	unsigned long flags;
	int got = 0;

	spin_lock_irqsave(&sig_lock, flags);
	if (sig_head != sig_tail) {
		*out = sig_ring[sig_tail];
		sig_tail = (sig_tail + 1) % VPD_SIG_RING_SIZE;
		got = 1;
	}
	spin_unlock_irqrestore(&sig_lock, flags);
	if (got)
		out->query_jiffies = jiffies;
	return got;
}

static int notify_hdal_proc(unsigned long arg)
{
	vpd_sig_info_t s;

	memset(&s, 0, sizeof(s));
	s.info_type = INFO_TYPE_HDAL_LOG;
	if (arg)
		strscpy((char *)s.hdal_data.msg, (const char *)arg, sizeof(s.hdal_data.msg));
	return vpd_send_sig(&s) < 0 ? 0 : 1;
}

static int notify_hdal_flow(unsigned long flow)
{
	vpd_sig_info_t s;

	memset(&s, 0, sizeof(s));
	s.info_type = INFO_TYPE_HDAL_FLOW;
	s.hdal_data.flow = flow;
	return vpd_send_sig(&s) < 0 ? 0 : 1;
}

static int notify_gmlib_flow(unsigned long arg)
{
	vpd_sig_info_t s;

	memset(&s, 0, sizeof(s));
	s.info_type = INFO_TYPE_GMLIB_FLOW;
	if (arg)
		strscpy((char *)s.hdal_data.msg, (const char *)arg, sizeof(s.hdal_data.msg));
	return vpd_send_sig(&s) < 0 ? 0 : 1;
}

static struct vpd_operations vpd_ops = { .entity_notify_handler = vpd_entity_notify };

/* ---- vplib exports ---- */

EXPORT_SYMBOL(vplib_timeval_to_jiffies);
EXPORT_SYMBOL(vplib_get_din_timestamp);

/*
 * The vendor adds frames to a datain's timestamp base while the
 * time_align debug proc asks for it; that proc has no effect here.
 */
int vplib_adjust_din_timestamp_base(int fd, int graph_idx, vplibTimeval_t *timeval)
{
	return 0;
}
EXPORT_SYMBOL(vplib_adjust_din_timestamp_base);

/* ---- simple ioctls ---- */

static DECLARE_BITMAP(not_impl_once, 512);	/* nr, +256 for U */

static long not_implemented(unsigned int cmd)
{
	if (!test_and_set_bit(_IOC_NR(cmd) + (_IOC_TYPE(cmd) == 'U' ? 256 : 0), not_impl_once))
		vpd_err("unknown ioctl %c %u (%#x)\n", _IOC_TYPE(cmd), _IOC_NR(cmd), cmd);
	return -1;
}

static long send_log(vpd_arg_t arg)
{
	vpd_send_log_t l;
	char *buf;

	if (vpd_arg_in(&l, arg, sizeof(l)))
		return -EFAULT;
	if (l.length > 318) {
		printm("VP", "log length %u over 319\n", l.length);
		return 0;
	}
	buf = kmalloc(l.length + 1, GFP_KERNEL);
	if (!buf)
		return -ENOMEM;
	if (copy_from_user(buf, (void __user *)(unsigned long)l.str, l.length)) {
		kfree(buf);
		return -EFAULT;
	}
	buf[l.length] = 0;
	printm("AP", "%s", buf);
	kfree(buf);
	return 0;
}

static long set_qp_ratio(vpd_arg_t arg)
{
	vpd_codec_qp_ratio_t q;
	void *dst;
	size_t n;

	if (vpd_arg_in(&q, arg, sizeof(q)))
		return -EFAULT;
	switch (q.codec_type) {
	case 0:
		dst = spec_info.jpg_qp_ratio_table;
		n = sizeof(spec_info.jpg_qp_ratio_table);
		break;
	case 1:
		dst = spec_info.h264_qp_ratio_table;
		n = sizeof(spec_info.h264_qp_ratio_table);
		break;
	case 2:
		dst = spec_info.h265_qp_ratio_table;
		n = sizeof(spec_info.h265_qp_ratio_table);
		break;
	default:
		pr_info("vpd: Unknown codec type(%u)\n", q.codec_type);
		return -EFAULT;
	}
	return copy_from_user(dst, (void __user *)(unsigned long)q.p_table, n) ? -EFAULT : 0;
}

/* the physical address behind a user address (not a kernel one) */
static long usr_va_info(vpd_arg_t arg)
{
	vpd_get_usr_va_info_t u;
	struct vm_area_struct *vma;

	if (vpd_arg_in(&u, arg, sizeof(u)))
		return -EFAULT;
	if (!vpd_user_ok(u.va, 1))
		return -EFAULT;
	u.pa = vos_cpu_get_phy_addr(u.va);
	u.cached = 0;
	mmap_read_lock(current->mm);
	vma = find_vma(current->mm, u.va);
	if (vma && vma->vm_start <= u.va)
		u.cached = pgprot_val(vma->vm_page_prot) == pgprot_val(pgprot_noncached(vma->vm_page_prot)) ? 0 : 1;
	mmap_read_unlock(current->mm);
	if (u.pa == VOS_ADDR_INVALID) {
		u.pa = 0;
		return vpd_arg_out(arg, &u, sizeof(u)) ? -EFAULT : -1;
	}
	return vpd_arg_out(arg, &u, sizeof(u)) ? -EFAULT : 0;
}

/*
 * Cache maintenance of the caller's user memory: a kernel range (whose
 * lines an invalidate would drop) is refused.
 */
static long flush(vpd_arg_t arg)
{
	vpd_flush_data_t f;
	int dir;

	if (vpd_arg_in(&f, arg, sizeof(f)))
		return -EFAULT;
	if (!vpd_user_ok(f.addr_va, f.size))
		return -EFAULT;
	dir = f.dir == VPD_FLUSH_DIR_DMA_TO_DEVICE ? VOS_DMA_TO_DEVICE :
	      f.dir == VPD_FLUSH_DIR_DMA_FROM_DEVICE ? VOS_DMA_FROM_DEVICE : VOS_DMA_BIDIRECTIONAL;
	vpd_dbg("flush va %#lx size %u dir %d\n", f.addr_va, f.size, dir);
	vos_cpu_dcache_sync(f.addr_va, f.size, dir);
	return 0;
}

static long hdal_module_info_set(vpd_arg_t arg)
{
	vpd_hdal_module_info_t m;

	if (vpd_arg_in(&m, arg, sizeof(m)))
		return -EFAULT;
	mutex_lock(&vpd_lock);
	vpd_hdal_info_set(&hdal_module_info, &m);
	mutex_unlock(&vpd_lock);
	return 0;
}

static long max_fps_ioctl(unsigned int cmd, vpd_arg_t arg)
{
	vpd_hdal_max_fps_t f;

	if (vpd_arg_in(&f, arg, sizeof(f)))
		return -EFAULT;
	if (cmd == VPD_SET_HDAL_MAX_FPS) {
		if (f.lcd_idx >= VPD_MAX_LCD_NUM || f.fps > 60)
			return -1;
		max_fps[f.lcd_idx] = f.fps;
		return 0;
	}
	f.fps = f.lcd_idx < VPD_MAX_LCD_NUM ? max_fps[f.lcd_idx] : 30;
	return vpd_arg_out(arg, &f, sizeof(f)) ? -EFAULT : 0;
}

static long chk_buf_ioctl(unsigned int cmd, vpd_arg_t arg)
{
	vpd_chk_trigger_buf_t c;

	if (vpd_arg_in(&c, arg, sizeof(c)))
		return -EFAULT;
	if (c.type >= ARRAY_SIZE(chk_buf))
		return -1;
	if (cmd == VPD_SET_CHK_TRI_BUF_INFO) {
		if (c.chk_in_buf > 1 || c.chk_out_buf > 1)
			return -1;
		chk_buf[c.type].chk_in = c.chk_in_buf;
		chk_buf[c.type].chk_out = c.chk_out_buf;
		return 0;
	}
	c.chk_in_buf = chk_buf[c.type].chk_in;
	c.chk_out_buf = chk_buf[c.type].chk_out;
	return vpd_arg_out(arg, &c, sizeof(c)) ? -EFAULT : 0;
}

static long put_u64(vpd_arg_t arg, u64 v)
{
	return vpd_arg_out(arg, &v, sizeof(v)) ? -EFAULT : 0;
}

static long put_int(vpd_arg_t arg, int v)
{
	return vpd_arg_out(arg, &v, sizeof(v)) ? -EFAULT : 0;
}

/*
 * Every command on its argument (vpd_arg_t): the caller's (vpd_ioctl()) or
 * one a front converted into kernel memory (vpd_kernel_ioctl()).
 */
static long vpd_ioctl_arg(struct file *file, unsigned int cmd, vpd_arg_t arg)
{
	vpd_gmlib_dbg_t dbg;
	vpd_sig_info_t sig;
	unsigned long ts[2];	/* VPD_GET_TIMESTAMP2: two longs */
	int v;

	if (_IOC_TYPE(cmd) == USR_PROC_VOS_IOC_MAGIC)
		return vpd_ioctl_usr(cmd, arg);
	switch (cmd) {
	case VPD_SET_GRAPH:
	case VPD_APPLY:
	case VPD_QUERY_GRAPH:
	case VPD_GET_FD:
	case VPD_UPDATE_ENTITY_SETTING:
	case VPD_REQUEST_KEYFRAME:
	case VPD_ALLOC_USR_PROC_FD:
		return vpd_ioctl_graph(cmd, arg);
	case VPD_SET_MEM_INIT:
	case VPD_SET_MEM_UNINIT:
	case VPD_GET_POOL_INFO:
	case VPD_GET_MEM_INIT_STATE:
	case VPD_CLEAR_ALL_BLK:
	case VPD_CLEAR_BLK_BY_POOL:
	case VPD_GET_HDAL_DDR_INFO:
		return vpd_ioctl_mem(cmd, arg);
	case VPD_GET_GMLIB_DBG_MODE:
		dbg.dbg_level = gmlib_dbglevel;
		dbg.dbg_mode = gmlib_dbgmode;
		dbg.dbg_quiet = quiet;
		return vpd_arg_out(arg, &dbg, sizeof(dbg)) ? -EFAULT : 0;
	case VPD_SEND_LOGMSG:
		return send_log(arg);
	case VPD_GET_PLATFORM_INFO:
		return vpd_arg_out(arg, sys_info, sizeof(*sys_info)) ? -1 : 0;
	case VPD_UPDATE_PLATFORM_INFO:
		return vpd_arg_in(sys_info, arg, sizeof(*sys_info)) ? -1 : 0;
	case VPD_ENV_UPDATE:
		/*
		 * The vendor rebuilds the platform info from nvtmem and the
		 * drivers' /proc vg_info files: the chips, the capture
		 * channels, the displays and the audio.
		 */
		{
			/*
			 * one refresh at a time, from its reads to its update:
			 * a refresh that read earlier does not publish over a
			 * later one (the reads stay outside vpd_lock)
			 */
			static DEFINE_MUTEX(env_update_lock);
			struct sys_info_texts t;

			mutex_lock(&env_update_lock);
			sys_info_texts_read(&t);	/* before vpd_lock */
			mutex_lock(&vpd_lock);
			sys_info_update(sys_info, &t);
			mutex_unlock(&vpd_lock);
			mutex_unlock(&env_update_lock);
			sys_info_texts_free(&t);
		}
		return 0;
	case VPD_GET_PLATFORM_VERSION:
		return vpd_arg_out(arg, &version, sizeof(version)) ? -1 : 0;
	case VPD_GET_SYS_SPEC_INFO:
		return vpd_arg_out(arg, &spec_info, sizeof(spec_info)) ? -1 : 0;
	case VPD_SET_ENC_QP_RATIO:
		return set_qp_ratio(arg);
	case VPD_GET_SIG_INFO:
		memset(&sig, 0, sizeof(sig));
		sig_take(&sig);
		return vpd_arg_out(arg, &sig, sizeof(sig)) ? -EFAULT : 0;
	case VPD_GET_SIG_NR:
		return put_int(arg, sig_nr);
	case VPD_SET_SIG_NR:
		return vpd_arg_in(&sig_nr, arg, sizeof(sig_nr)) ? -EFAULT : 0;
	case VPD_GET_TIMESTAMP:
		return put_int(arg, (unsigned int)get_nvt_jiffies()) ? -1 : 0;
	case VPD_GET_TIMESTAMP2:
		ts[0] = get_nvt_jiffies();
		ts[1] = jiffies;
		return vpd_arg_out(arg, ts, sizeof(ts)) ? -1 : 0;
	case VPD_GET_JIFFIES_U64:
		return put_u64(arg, hwclock_get_longcounter());
	case VPD_FLUSH:
		return flush(arg);
	case VPD_GET_USR_VA_INFO:
		return usr_va_info(arg);
	case VPD_MODULE_INIT_DONE:
		if (vpd_arg_in(&v, arg, sizeof(v)))
			return -EFAULT;
		lcd_ready = v;
		return 0;
	case VPD_SET_HDAL_MODULE_INFO:
		return hdal_module_info_set(arg);
	case VPD_GET_HDAL_MODULE_INFO:
		return vpd_arg_out(arg, &hdal_module_info, sizeof(hdal_module_info)) ? -1 : 0;
	case VPD_SET_HDAL_MAX_FPS:
	case VPD_GET_HDAL_MAX_FPS:
		return max_fps_ioctl(cmd, arg);
	case VPD_SET_CHK_TRI_BUF_INFO:
	case VPD_GET_CHK_TRI_BUF_INFO:
		return chk_buf_ioctl(cmd, arg);
	case VPD_POLL:
	case VPD_GET_COPY_MULTI_DOUT:
	case VPD_PUT_COPY_MULTI_DIN:
	case VPD_FREE_DATAOUT_JOB_BY_TIME:
		return vpd_ioctl_data(cmd, arg);
	case VPD_GET_VG_BUFFER:
	case VPD_RELEASE_VG_BUFFER:
	case VPD_PULL_OUT_BUFFER:
	case VPD_RELEASE_OUT_BUFFER:
	case _IOC(_IOC_READ | _IOC_WRITE, 'V', 22, 248):	/* v2.132 VG buffers */
	case _IOC(_IOC_READ | _IOC_WRITE, 'V', 23, 248):
	case _IOC(_IOC_READ | _IOC_WRITE, 'V', 24, 248):	/* v2.132 pull / release out */
	case _IOC(_IOC_READ | _IOC_WRITE, 'V', 25, 248):
		return vpd_ioctl_vgbuf(cmd, arg);
	case VPD_CLEAR_WINDOW:
	case VPD_GET_CLEAR_STATE:
	case VPD_DRAW_LINE:
	case VPD_GET_DRAW_LINE:
		return vpd_ioctl_disp(cmd, arg);
	}
	not_implemented(cmd);
	return -ENOTTY;
}

/* ---- file operations ---- */

static int vpd_open(struct inode *inode, struct file *file)
{
	mutex_lock(&vpd_lock);
	open_count++;
	mutex_unlock(&vpd_lock);
	return 0;
}

static int vpd_release(struct inode *inode, struct file *file)
{
	mutex_lock(&vpd_lock);
	open_count--;
	mutex_unlock(&vpd_lock);
	return 0;
}

/* one vpd_sig_info_t per read (a 32-bit caller's: 64 bytes); 0 when there is none */
static ssize_t vpd_read(struct file *file, char __user *buf, size_t count, loff_t *ppos)
{
	vpd_sig_info_t s;

#if NVT_HAVE_COMPAT
	if (in_compat_syscall()) {
		unsigned char s32[VPD32_SIG];

		if (count < sizeof(s32))
			return -EINVAL;
		if (!sig_take(&s))
			return 0;
		memset(s32, 0, sizeof(s32));
		vpd_seg_out(vpd_seg_sig, &s, s32);
		return copy_to_user(buf, s32, sizeof(s32)) ? -ERESTARTSYS : sizeof(s32);
	}
#endif
	if (count < sizeof(s))
		return -EINVAL;
	if (!sig_take(&s))
		return 0;
	return copy_to_user(buf, &s, sizeof(s)) ? -ERESTARTSYS : sizeof(s);
}

static __poll_t vpd_poll(struct file *file, poll_table *wait)
{
	poll_wait(file, &sig_wait, wait);
	return sig_head != sig_tail ? EPOLLIN | EPOLLRDNORM : 0;
}

/*
 * [pa, pa + len) inside one of the device tree's HDAL media regions
 * (/hdal-memory/<name> reg = <ddr addr size>, the memory the pools are
 * carved from).
 */
static bool in_hdal_memory(u64 pa, u64 len)
{
	struct device_node *np = of_find_node_by_path("/hdal-memory"), *c;
	u32 ac = 2, sc = 1, reg[8];
	bool ok = false;
	int n, i;

	if (!np)
		return false;
	of_property_read_u32(np, "#address-cells", &ac);
	of_property_read_u32(np, "#size-cells", &sc);
	for_each_child_of_node(np, c) {
		n = of_property_count_u32_elems(c, "reg");
		if (ac < 1 || sc < 1 || ac + sc > ARRAY_SIZE(reg) || n <= 0)
			continue;
		for (i = 0; !ok && i + (int)(ac + sc) <= n; i += ac + sc) {
			u64 start, size;

			if (of_property_read_u32_index(c, "reg", i + ac - 1, &reg[0]) ||
			    of_property_read_u32_index(c, "reg", i + ac + sc - 1, &reg[1]))
				break;
			start = reg[0];		/* the last cell of each (32-bit addresses) */
			size = reg[1];
			ok = pa >= start && pa + len <= start + size;
		}
		if (ok) {
			of_node_put(c);
			break;
		}
	}
	of_node_put(np);
	return ok;
}

/*
 * Maps the physical memory at the page offset (pool memory for libhdal);
 * NONCACHE_FLAG in the offset makes the mapping uncached. The vendor maps
 * any address; here the range has to lie in the HDAL media memory, unless
 * the caller has CAP_SYS_RAWIO (as for /dev/mem): libhdal maps only pool
 * memory, and runs as root on these boards.
 */
static int vpd_mmap(struct file *file, struct vm_area_struct *vma)
{
	unsigned long pgoff = vma->vm_pgoff;
	u64 pa, len;

	if (vma->vm_end < vma->vm_start)
		return -EINVAL;
	if (pgoff & (NONCACHE_FLAG >> PAGE_SHIFT))
		pgoff &= ~(NONCACHE_FLAG >> PAGE_SHIFT);
	pa = (u64)pgoff << PAGE_SHIFT;
	len = vma->vm_end - vma->vm_start;
	if (!in_hdal_memory(pa, len) && !capable(CAP_SYS_RAWIO)) {
		printm("VP", "mmap %#llx+%#llx: not in the HDAL memory\n", pa, len);
		return -EPERM;
	}
	vma->vm_flags |= VM_IO | VM_DONTEXPAND | VM_DONTDUMP;
	if (pgoff != vma->vm_pgoff) {
		vma->vm_pgoff = pgoff;
		vma->vm_page_prot = pgprot_noncached(vma->vm_page_prot);
	}
	return remap_pfn_range(vma, vma->vm_start, pgoff, vma->vm_end - vma->vm_start,
			       vma->vm_page_prot);
}

static long vpd_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	return vpd_ioctl_arg(file, cmd, vpd_uarg((void __user *)arg));
}

long vpd_native_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	return vpd_ioctl(file, cmd, arg);
}

/*
 * A front's converted structure (k) and, for VPD_POLL and the multi copies,
 * its converted array: no address limit is raised, the pointers inside
 * still name the caller's user memory (vpd_arg_t).
 */
long vpd_kernel_ioctl(struct file *file, unsigned int cmd, void *k, void *array)
{
	return vpd_ioctl_arg(file, cmd, vpd_karg(k, array));
}

/* another chip's user ABI can be put in front of vpd_ioctl() (NA51068) */
#ifndef VPD_IOCTL_ENTRY
#define VPD_IOCTL_ENTRY vpd_ioctl
#endif

static const struct file_operations vpd_fops = {
	.owner = THIS_MODULE,
	.open = vpd_open,
	.release = vpd_release,
	.read = vpd_read,
	.poll = vpd_poll,
	.mmap = vpd_mmap,
	.unlocked_ioctl = VPD_IOCTL_ENTRY,
	NVT_COMPAT_IOCTL(vpd_compat_ioctl)
};

static struct miscdevice vpd_dev = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = VPD_DEV_NAME,
	.fops = &vpd_fops,
};

/* ---- /proc ---- */

static struct proc_dir_entry *proc_vpd, *proc_gmlib, *proc_chk;

static ssize_t write_uint(const char __user *buf, size_t count, unsigned int *v)
{
	char s[16];
	unsigned int x;

	if (count >= sizeof(s))
		return -EINVAL;
	if (copy_from_user(s, buf, count))
		return -EFAULT;
	s[count] = 0;
	if (kstrtouint(strim(s), 0, &x))
		return -EINVAL;
	*v = x;
	return count;
}

#define UINT_PROC(name, var, label)						\
static int name##_show(struct seq_file *m, void *v)				\
{										\
	seq_printf(m, label " = %u\n", var);					\
	return 0;								\
}										\
static int name##_open(struct inode *i, struct file *f)				\
{										\
	return single_open(f, name##_show, NULL);				\
}										\
static ssize_t name##_write(struct file *f, const char __user *b, size_t c,	\
			    loff_t *o)						\
{										\
	return write_uint(b, c, &var);						\
}										\
static const struct proc_ops name##_fops = {					\
	.proc_open = name##_open, .proc_read = seq_read,			\
	.proc_write = name##_write, .proc_lseek = seq_lseek,			\
	.proc_release = single_release,						\
}

UINT_PROC(vpd_dbglevel, vpd_dbglevel, "VPD log level (0: off, 1: config, 2: flow, 3: data)");
UINT_PROC(gmlib_dbglevel, gmlib_dbglevel, "gmlib log level");
UINT_PROC(gmlib_dbgmode, gmlib_dbgmode, "gmlib log mode (0: to log, 1: direct print)");

#define SHOW_PROC(name, fn)							\
static int name##_open(struct inode *i, struct file *f)				\
{										\
	return single_open(f, fn, NULL);					\
}										\
static const struct proc_ops name##_fops = {					\
	.proc_open = name##_open, .proc_read = seq_read,			\
	.proc_lseek = seq_lseek, .proc_release = single_release,		\
}

static int time_align_show(struct seq_file *m, void *v)
{
	seq_puts(m, "time align debug: not implemented by open_vpd\n");
	return 0;
}

static int chk_show(struct seq_file *m, void *v)
{
	int i;

	seq_puts(m, "type name          chk_in chk_out\n");
	for (i = 0; i < ARRAY_SIZE(chk_buf); i++)
		seq_printf(m, "%4d %-13s %6u %7u\n", i, chk_buf[i].name, chk_buf[i].chk_in,
			   chk_buf[i].chk_out);
	return 0;
}

SHOW_PROC(time_align, time_align_show);
SHOW_PROC(graph, vpd_proc_graph_show);
SHOW_PROC(pool, vpd_proc_pool_show);
SHOW_PROC(dataout, vpd_dt_proc_show);
SHOW_PROC(chk, chk_show);

static void proc_exit(void)
{
	if (proc_vpd)
		proc_remove(proc_vpd);
	if (proc_gmlib)
		proc_remove(proc_gmlib);
	if (proc_chk)
		proc_remove(proc_chk);
	proc_vpd = proc_gmlib = proc_chk = NULL;
}

static int proc_init(void)
{
	proc_vpd = proc_mkdir("videograph/vpd", NULL);
	proc_gmlib = proc_mkdir("videograph/gmlib", NULL);
	if (!proc_vpd || !proc_gmlib)
		goto fail;
	if (!proc_create("dbglevel", 0644, proc_vpd, &vpd_dbglevel_fops) ||
	    !proc_create("time_align", 0444, proc_vpd, &time_align_fops) ||
	    !proc_create("graph", 0444, proc_vpd, &graph_fops) ||
	    !proc_create("pool", 0444, proc_vpd, &pool_fops) ||
	    !proc_create("dataout", 0444, proc_vpd, &dataout_fops) ||
	    !proc_create("dbglevel", 0644, proc_gmlib, &gmlib_dbglevel_fops) ||
	    !proc_create("dbg_mode", 0644, proc_gmlib, &gmlib_dbgmode_fops))
		goto fail;
	proc_chk = proc_create("videograph/chk_trigger_buf", 0444, NULL, &chk_fops);
	if (!proc_chk)
		goto fail;
	return 0;
fail:
	pr_err("vpd: cannot create /proc/videograph entries (is open_log loaded?)\n");
	proc_exit();
	return -ENOMEM;
}

/* ---- module ---- */

static int __init vpd_init(void)
{
	int ret;

#if NVT_HAVE_COMPAT
	if (vpd_compat_check())
		return -EINVAL;
#endif
	if (vpd_set_vendor_build(vendor_build)) {
		pr_err("open_vpd: vendor_build=%s: v2.133 or v2.132\n", vendor_build);
		return -EINVAL;
	}
	pr_info("open_vpd (gmlib->ioctl v%s, vendor build %s)\n", VPD_GMLIB_IOCTL_VERSION,
		vpd_vendor_build_name());
	register_version(VPD_GMLIB_IOCTL_VERSION);
	/* libhdal sscanf()s its "1.14" with "%d.%d" and wants major << 8 | minor */
	version.version = VPD_GMLIB_MAJOR << 8 | VPD_GMLIB_MINOR;
	strscpy(version.compiler_date, "open_vpd", sizeof(version.compiler_date));
	strscpy(version.compiler_time, "v2.133", sizeof(version.compiler_time));
	memcpy(spec_info.h264_qp_ratio_table, default_h26x_qp_ratio, sizeof(default_h26x_qp_ratio));
	memcpy(spec_info.h265_qp_ratio_table, default_h26x_qp_ratio, sizeof(default_h26x_qp_ratio));
	default_jpg_qp_ratio(spec_info.jpg_qp_ratio_table);
	if (apply_num > 96) {
		pr_info("vpd: apply_num(%u) is over 96\n", apply_num);
		apply_num = 96;
	}
	sys_info = vzalloc(sizeof(*sys_info));
	sig_ring = vzalloc(VPD_SIG_RING_SIZE * sizeof(*sig_ring));
	if (!sys_info || !sig_ring) {
		ret = -ENOMEM;
		goto fail_mem;
	}
	sys_info_set_unused(sys_info);
	{
		struct sys_info_texts t;

		sys_info_texts_read(&t);
		sys_info_update(sys_info, &t);
		sys_info_texts_free(&t);
	}
	ret = vpd_graph_init();
	if (ret)
		goto fail_mem;
	ret = proc_init();
	if (ret)
		goto fail_graph;
	dt_init(DT_DATAIN_TYPE);
	dt_init(DT_DATAOUT_TYPE);
	em_register_vpd_ops(&vpd_ops);
	register_hdal_proc_notifier(notify_hdal_proc);
	register_hdal_flow_notifier(notify_hdal_flow);
	register_gmlib_flow_notifier(notify_gmlib_flow);
	ret = misc_register(&vpd_dev);
	if (ret)
		goto fail_dev;
	return 0;
fail_dev:
	register_hdal_proc_notifier(NULL);
	register_hdal_flow_notifier(NULL);
	register_gmlib_flow_notifier(NULL);
	em_register_vpd_ops(NULL);
	dt_deinit(DT_DATAOUT_TYPE);
	dt_deinit(DT_DATAIN_TYPE);
	proc_exit();
fail_graph:
	vpd_graph_exit();
fail_mem:
	vfree(sig_ring);
	vfree(sys_info);
	return ret;
}

static void __exit vpd_exit(void)
{
	misc_deregister(&vpd_dev);
	vpd_vgbuf_exit();
	vpd_disp_exit();
	register_hdal_proc_notifier(NULL);
	register_hdal_flow_notifier(NULL);
	register_gmlib_flow_notifier(NULL);
	em_register_vpd_ops(NULL);
	vpd_graph_exit();
	vpd_mem_exit();
	dt_deinit(DT_DATAOUT_TYPE);
	dt_deinit(DT_DATAIN_TYPE);
	vpd_queue_exit();
	proc_exit();
	vfree(sig_ring);
	vfree(sys_info);
}

module_init(vpd_init);
module_exit(vpd_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Video Process driver (open replacement of vpd.ko)");
MODULE_VERSION("v2.133");
