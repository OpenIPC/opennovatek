// SPDX-License-Identifier: LGPL-2.1-or-later
/*
 * Host test: the audio units. Playback by user push (the trigger's words),
 * the devices' kflow_audioio parameters, recording (audiocap -> audioenc:
 * a graph of type 3), bitstream playback (audiodec -> audioout: type 4),
 * live sound (audiocap -> audioout: no graph, LIVESOUND on and off) and
 * the audiocap pull (a record trigger and its result). The expected words
 * are what the vendor NA51103 library sent for the same calls
 * (tools/hdal-audio on the NBD80N32RA-KL-V3 vendor stack), with this fake
 * kernel's devices (record and playback device 1, not 0).
 */
#include <string.h>

#include "fake_sys.h"
#include "hdal.h"
#include "kapi.h"

static uint32_t W(const unsigned char *b, unsigned int off)
{
	uint32_t v;

	memcpy(&v, b + off, 4);
	return v;
}

/* the entity record of type t in the last graph, or NULL */
static const unsigned char *entity(unsigned int t)
{
	const vpd_graph_t *g = (const vpd_graph_t *)fk.graph;
	unsigned int o = g->entity_offs;

	while (o) {
		const vpd_entity_t *e = (const vpd_entity_t *)(fk.graph + o + 8);

		if (e->type == t)
			return fk.graph + o + 8;
		o = W(fk.graph, o + 4);
	}
	return NULL;
}

static void test_out(void)
{
	HD_PATH_ID p, c;
	HD_AUDIOOUT_OUT o;
	HD_AUDIOOUT_IN in;
	HD_AUDIOOUT_VOLUME v;
	HD_AUDIOOUT_SYSCAPS caps;
	HD_DEVCOUNT dc;
	HD_AUDIO_FRAME f;

	CHECK_EQ(hd_audioout_init(), HD_OK);
	CHECK_EQ(hd_audioout_open(0, HD_AUDIOOUT_CTRL(0), &c), HD_OK);
	CHECK_EQ(hd_audioout_get(c, HD_AUDIOOUT_PARAM_DEVCOUNT, &dc), HD_OK);
	CHECK_EQ(dc.max_dev_count, 2);
	CHECK_EQ(hd_audioout_get(c, HD_AUDIOOUT_PARAM_SYSCAPS, &caps), HD_OK);
	CHECK_EQ(caps.max_in_count, 2);
	CHECK_EQ(caps.max_out_count, 1);
	CHECK_EQ(caps.dev_caps, 0x3a02);
	CHECK_EQ(caps.in_caps[1], 0x120);
	CHECK_EQ(caps.support_out_sr[0], 0x149);
	CHECK_EQ(hd_audioout_open(HD_AUDIOOUT_IN(0, 0), HD_AUDIOOUT_OUT(0, 0), &p), HD_OK);
	CHECK_EQ(p, 0x11000101);
	CHECK_EQ(fk.nr_au_open, 1);
	CHECK_EQ(fk.au_open_fd, 0x80000000u);
	/* defaults: 8 kHz 16-bit mono, the input at 8 kHz, volume 50 */
	CHECK_EQ(hd_audioout_get(p, HD_AUDIOOUT_PARAM_OUT, &o), HD_OK);
	CHECK_EQ(o.sample_rate, 8000);
	CHECK_EQ(o.sample_bit, 16);
	CHECK_EQ(o.mode, HD_AUDIO_SOUND_MODE_MONO);
	CHECK_EQ(hd_audioout_get(p, HD_AUDIOOUT_PARAM_VOLUME, &v), HD_OK);
	CHECK_EQ(v.volume, 50);
	/* OUT: SET_BASIC {tx, chip, dev, rate, bits, type, 0, the input's rate} */
	o.sample_rate = HD_AUDIO_SR_48000;
	o.mode = HD_AUDIO_SOUND_MODE_STEREO;
	CHECK_EQ(hd_audioout_set(p, HD_AUDIOOUT_PARAM_OUT, &o), HD_OK);
	CHECK_EQ(fk.au_basic.is_tx, 1);
	CHECK_EQ(fk.au_basic.dev, 1);
	CHECK_EQ(fk.au_basic.sample_rate, 48000);
	CHECK_EQ(fk.au_basic.sample_size, 16);
	CHECK_EQ(fk.au_basic.channel_type, 2);
	CHECK_EQ(fk.au_basic.target_rate, 8000);
	o.mode = 3;
	CHECK_EQ(hd_audioout_set(p, HD_AUDIOOUT_PARAM_OUT, &o), HD_ERR_PARAM);
	in.sample_rate = HD_AUDIO_SR_16000;
	CHECK_EQ(hd_audioout_set(p, HD_AUDIOOUT_PARAM_IN, &in), HD_OK);
	CHECK_EQ(fk.au_basic.sample_rate, 0);
	CHECK_EQ(fk.au_basic.target_rate, 16000);
	v.volume = 101;
	CHECK_EQ(hd_audioout_set(p, HD_AUDIOOUT_PARAM_VOLUME, &v), HD_ERR_PARAM);
	v.volume = 70;
	CHECK_EQ(hd_audioout_set(p, HD_AUDIOOUT_PARAM_VOLUME, &v), HD_OK);
	CHECK_EQ(fk.au_volume.is_tx, 1);
	CHECK_EQ(fk.au_volume.dev, 1);
	CHECK_EQ(fk.au_volume.volume, 70);
	/* a push: the playback trigger, its result not queued */
	memset(&f, 0, sizeof(f));
	f.sign = MAKEFOURCC('A', 'F', 'R', 'M');
	f.size = 0x800;
	f.phy_addr[0] = 0x11b00000;
	f.bit_width = HD_AUDIO_BIT_WIDTH_16;
	f.sound_mode = HD_AUDIO_SOUND_MODE_MONO;
	f.sample_rate = HD_AUDIO_SR_8000;
	CHECK_EQ(hd_audioout_push_in_buf(p, &f, 500), HD_OK);
	CHECK_EQ(fk.nr_trig_aur, 1);
	CHECK_EQ(fk.trig_aur.fd, 0x80000000u);
	CHECK_EQ(fk.trig_aur.in.addr_pa, 0x11b00000u);
	CHECK_EQ(fk.trig_aur.in.size, 0x800);
	CHECK(!strcmp(fk.trig_aur.in.pool_name, "au_dec_ddr0"));
	CHECK_EQ(fk.trig_aur.param.ch_bmp, 1);	/* audioout device 0 */
	CHECK_EQ(fk.trig_aur.param.sample_rate, 8000);
	CHECK_EQ(fk.trig_aur.param.bit_width, 16);
	CHECK_EQ(fk.trig_aur.param.mode, 1);
	CHECK_EQ(fk.trig_aur.param.codec_type, 1);
	CHECK_EQ(fk.trig_aur.p_user_data, 0xea);
	CHECK_EQ(fk.trig_aur.is_cb_put_queue, 1);	/* (the vendor's: 0) */
	CHECK(fk.trig_aur.queue_handle != 0);
#if !KAPI_LP64
	/* the v2.132 trigger as the NBD vendor library sends it: 96 bytes */
	if (fake_build() == VPD_ABI_V2132) {
		CHECK_EQ(fk.raw_cmd, 0xc0605513ul);
		CHECK_EQ(W(fk.raw, 0), 0x80000000u);
		CHECK_EQ(W(fk.raw, 8), 0x11b00000u);
		CHECK_EQ(W(fk.raw, 16), 0x800u);
		CHECK_EQ(W(fk.raw, 0x2c), 0u);	/* the pool name's rest zero */
		CHECK_EQ(W(fk.raw, 0x40), 1u);
		CHECK_EQ(W(fk.raw, 0x44), 8000u);
		CHECK_EQ(W(fk.raw, 0x50), 1u);
		CHECK_EQ(W(fk.raw, 0x58), 0xeau);
		CHECK_EQ(W(fk.raw, 0x5c), 1u);
	} else {
		CHECK_EQ(fk.raw_cmd, 0xc0685513ul);
	}
#endif
	/* more pushes than the queue holds: the results (the fake's at once) make room */
	fk.nr_trig_aur = 0;
	for (int i = 0; i < 6; i++)
		CHECK_EQ(hd_audioout_push_in_buf(p, &f, 0), HD_OK);
	CHECK_EQ(fk.nr_trig_aur, 6);
	f.phy_addr[0] = 0x11b00002;	/* not 4-byte aligned */
	CHECK_EQ(hd_audioout_push_in_buf(p, &f, 500), HD_ERR_NOT_SUPPORT);
	f.phy_addr[0] = 0x11b00000;
	CHECK_EQ(hd_audioout_push_in_buf(p, &f, 10001), HD_ERR_NOT_SUPPORT);
	CHECK_EQ(hd_audioout_close(p), HD_OK);
	CHECK_EQ(fk.nr_au_close, 1);
	CHECK_EQ(hd_audioout_close(c), HD_OK);
	CHECK_EQ(hd_audioout_uninit(), HD_OK);
}

static void test_cap(void)
{
	HD_PATH_ID p, p1;
	HD_AUDIOCAP_IN in;
	HD_AUDIOCAP_AEC aec;
	HD_AUDIOCAP_DEV_CONFIG dc;
	HD_AUDIOCAP_SYSCAPS caps;
	HD_AUDIO_FRAME f;

	CHECK_EQ(hd_audiocap_init(), HD_OK);
	CHECK_EQ(hd_audiocap_open(HD_AUDIOCAP_IN(0, 0), HD_AUDIOCAP_OUT(0, 0), &p), HD_OK);
	CHECK_EQ(p, 0x10000101);
	CHECK_EQ(fk.au_open_fd, 0x81000000u);
	/* a device the platform does not mark multi-channel has one output, as the vendor's */
	CHECK_EQ(hd_audiocap_open(HD_AUDIOCAP_IN(0, 0), HD_AUDIOCAP_OUT(0, 1), &p1), HD_ERR_IO);
	CHECK_EQ(hd_audiocap_get(p, HD_AUDIOCAP_PARAM_SYSCAPS, &caps), HD_OK);
	CHECK_EQ(caps.max_out_count, 1);
	CHECK_EQ(caps.dev_caps, 0x4202);
	CHECK_EQ(hd_audiocap_get(p, HD_AUDIOCAP_PARAM_IN, &in), HD_OK);
	CHECK_EQ(in.sample_rate, 8000);
	CHECK_EQ(in.frame_sample, 1024);
	CHECK_EQ(hd_audiocap_get(p, HD_AUDIOCAP_PARAM_OUT_AEC, &aec), HD_OK);
	CHECK_EQ(aec.leak_estimate_value, 62);
	CHECK_EQ(aec.notch_radius, 500);
	aec.enabled = TRUE;
	CHECK_EQ(hd_audiocap_set(p, HD_AUDIOCAP_PARAM_OUT_AEC, &aec), HD_ERR_PARAM);
	in.frame_sample = 320;
	CHECK_EQ(hd_audiocap_set(p, HD_AUDIOCAP_PARAM_IN, &in), HD_OK);
	CHECK_EQ(fk.au_basic.is_tx, 0);
	CHECK_EQ(fk.au_basic.dev, 1);
	CHECK_EQ(fk.au_basic.sample_rate, 8000);
	CHECK_EQ(fk.au_basic.channel_type, 1);
	CHECK_EQ(fk.au_basic.minor, 0);
	in.mode = 3;
	CHECK_EQ(hd_audiocap_set(p, HD_AUDIOCAP_PARAM_IN, &in), HD_ERR_PARAM);
	memset(&dc, 0, sizeof(dc));
	dc.data_pool[0].frame_sample_size = 322;
	CHECK_EQ(hd_audiocap_set(p, HD_AUDIOCAP_PARAM_DEV_CONFIG, &dc), HD_ERR_PARAM);
	dc.data_pool[0].frame_sample_size = 640;
	dc.data_pool[0].mode = HD_AUDIOCAP_POOL_ENABLE;
	dc.data_pool[0].counts = HD_AUDIOCAP_SET_COUNT(20, 0);
	CHECK_EQ(hd_audiocap_set(p, HD_AUDIOCAP_PARAM_DEV_CONFIG, &dc), HD_OK);
	CHECK_EQ(hd_audiocap_get(p, HD_AUDIOCAP_PARAM_DEV_CONFIG, &dc), HD_OK);
	CHECK_EQ(dc.data_pool[0].max_counts, 200);
	/* a pull: one frame recorded into a buffer of the record pool */
	fk.recv_aug.status = 1;
	fk.recv_aug.timestamp = 1234;
	fk.recv_aug.ch[0].size = 640;
	memset(&f, 0, sizeof(f));
	CHECK_EQ(hd_audiocap_pull_out_buf(p, &f, 500), HD_OK);
	CHECK_EQ(fk.nr_trig_aug, 1);
	CHECK_EQ(fk.trig_aug.fd, 0x81000000u);
	CHECK_EQ(fk.trig_aug.out.size, 640);
	CHECK_EQ(fk.trig_aug.param.ch_bmp, 1);
	CHECK_EQ(fk.trig_aug.param.frame_samples, 320);
	CHECK_EQ(fk.trig_aug.param.mode, 1);
	CHECK_EQ(f.sign, MAKEFOURCC('A', 'F', 'R', 'M'));
	CHECK_EQ(f.size, 640);
	CHECK_EQ(f.phy_addr[0], 0x20000000);
	CHECK_EQ(f.timestamp, 1234000);
	CHECK_EQ(hd_audiocap_release_out_buf(p, &f), HD_OK);
	/* 64 buffers taken here and not released: the next pull is refused, not untracked */
	{
		int i, n = fk.nr_trig_aug;

		for (i = 0; i < 64; i++) {
			memset(&f, 0, sizeof(f));
			CHECK_EQ(hd_audiocap_pull_out_buf(p, &f, 500), HD_OK);
		}
		memset(&f, 0, sizeof(f));
		CHECK_EQ(hd_audiocap_pull_out_buf(p, &f, 500), HD_ERR_NOBUF);
		CHECK_EQ(fk.nr_trig_aug, n + 64);
		f.sign = MAKEFOURCC('A', 'F', 'R', 'M');
		f.phy_addr[0] = 0x20000000;
		for (i = 0; i < 64; i++)
			CHECK_EQ(hd_audiocap_release_out_buf(p, &f), HD_OK);
		memset(&f, 0, sizeof(f));
		CHECK_EQ(hd_audiocap_pull_out_buf(p, &f, 500), HD_OK);
		CHECK_EQ(hd_audiocap_release_out_buf(p, &f), HD_OK);
	}
	/* a frame whose byte size does not fit 31 bits is refused before any buffer */
	in.mode = HD_AUDIO_SOUND_MODE_MONO;
	in.frame_sample = 0x40000000;
	CHECK_EQ(hd_audiocap_set(p, HD_AUDIOCAP_PARAM_IN, &in), HD_OK);
	memset(&f, 0, sizeof(f));
	CHECK_EQ(hd_audiocap_pull_out_buf(p, &f, 500), HD_ERR_PARAM);
	in.frame_sample = 320;
	CHECK_EQ(hd_audiocap_set(p, HD_AUDIOCAP_PARAM_IN, &in), HD_OK);
	fk.recv_aug.status = -1;
	CHECK_EQ(hd_audiocap_pull_out_buf(p, &f, 500), HD_ERR_FAIL);
	CHECK_EQ(hd_audiocap_close(p), HD_OK);
	CHECK_EQ(hd_audiocap_uninit(), HD_OK);
}

/* audiocap -> audioenc: the vendor's type-3 graph */
static void test_rec(void)
{
	HD_PATH_ID cp, ep;
	HD_AUDIOCAP_IN in;
	HD_AUDIOCAP_DEV_CONFIG dc;
	HD_AUDIOENC_OUT eo;
	const unsigned char *e;
	const vpd_entity_t *ent;
	const vpd_au_grab_entity_t *g;
	char name[64];

	CHECK_EQ(hd_audiocap_init(), HD_OK);
	CHECK_EQ(hd_audioenc_init(), HD_OK);
	CHECK_EQ(hd_audiocap_open(HD_AUDIOCAP_IN(0, 0), HD_AUDIOCAP_OUT(0, 0), &cp), HD_OK);
	CHECK_EQ(hd_audioenc_open(HD_AUDIOENC_IN(0, 0), HD_AUDIOENC_OUT(0, 0), &ep), HD_OK);
	CHECK_EQ(ep, 0x12000101);
	memset(&dc, 0, sizeof(dc));
	dc.data_pool[0].mode = HD_AUDIOCAP_POOL_ENABLE;
	dc.data_pool[0].frame_sample_size = 640;
	dc.data_pool[0].counts = HD_AUDIOCAP_SET_COUNT(20, 0);
	CHECK_EQ(hd_audiocap_set(cp, HD_AUDIOCAP_PARAM_DEV_CONFIG, &dc), HD_OK);
	CHECK_EQ(hd_audiocap_get(cp, HD_AUDIOCAP_PARAM_IN, &in), HD_OK);
	in.frame_sample = 320;
	CHECK_EQ(hd_audiocap_set(cp, HD_AUDIOCAP_PARAM_IN, &in), HD_OK);
	eo.codec_type = 6;
	eo.aac_adts = 0;
	CHECK_EQ(hd_audioenc_set(ep, HD_AUDIOENC_PARAM_OUT, &eo), HD_ERR_PARAM);
	eo.codec_type = HD_AUDIO_CODEC_PCM;
	CHECK_EQ(hd_audioenc_set(ep, HD_AUDIOENC_PARAM_OUT, &eo), HD_OK);
	CHECK_EQ(hd_audiocap_bind(HD_AUDIOCAP_OUT(0, 0), HD_AUDIOENC_IN(0, 0)), HD_OK);
	fk.nr_set_graph = 0;
	CHECK_EQ(hd_audiocap_start(cp), HD_OK);
	CHECK_EQ(fk.nr_set_graph, 0);
	CHECK_EQ(hd_audioenc_start(ep), HD_OK);
	CHECK_EQ(fk.nr_set_graph, 1);
	CHECK_EQ(((vpd_graph_t *)fk.graph)->type, 3);
	CHECK_EQ(((vpd_graph_t *)fk.graph)->entity_nr, 2);
	CHECK_EQ(((vpd_graph_t *)fk.graph)->line_nr, 1);
	e = entity(VPD_AU_GRAB_ENTITY);
	CHECK(e != NULL);
	if (e) {
		ent = (const vpd_entity_t *)e;
		g = (const vpd_au_grab_entity_t *)(e + sizeof(vpd_entity_t));
		CHECK_EQ((uint32_t)ent->sn, 0x81001000u);
		CHECK_EQ(ent->ap_bindfd, 0x10000101u);
		CHECK_EQ(ent->feature, 1);
		CHECK_EQ(ent->pool[0].type, 31);
		snprintf(name, sizeof(name), "aud_enc_%#x", 0x81001000u);
		CHECK(!strcmp(ent->pool[0].name, name));
		CHECK_EQ(ent->pool[0].fps, 30);
		CHECK_EQ(ent->pool[0].dst_fmt, 0x90);
		CHECK_EQ(ent->pool[0].gs_flow_rate, 0x10001);
		CHECK_EQ(ent->pool[0].size, 640);
		CHECK_EQ(ent->pool[0].count_decuple, 200);
		CHECK_EQ(ent->pool[0].max_counts, 20);
		CHECK_EQ(ent->pool[0].enable, 1);
		CHECK_EQ(ent->pool[1].enable, 0);
		CHECK_EQ(g->au_group_no, VPD_NULL);
		CHECK_EQ(g->sample_rate, 8000);
		CHECK_EQ(g->sample_bits, 16);
		CHECK_EQ(g->tracks, 1);
		CHECK_EQ(g->ch_bmp, 1);
		CHECK_EQ(g->ch_bmp2, 0);
		CHECK_EQ(g->frame_samples, 320);
		CHECK_EQ(g->pch_count, 1);
		CHECK_EQ(g->pch_param[0].pch, 0);
		CHECK_EQ(g->pch_param[0].vch, 0);
		CHECK_EQ(g->pch_param[0].enc_type, 1);
		CHECK_EQ(g->pch_param[0].bitrate, VPD_NULL);
		CHECK_EQ(g->pch_param[0].buf_offset, 0);
		CHECK_EQ(g->pch_param[0].buf_size, 640);
		CHECK_EQ(g->pch_param[1].pch, VPD_NULL);
	}
	e = entity(VPD_DOUT_ENTITY);
	CHECK(e != NULL);
	if (e) {
		ent = (const vpd_entity_t *)e;
		CHECK_EQ((uint32_t)ent->sn, 0x71000100u);
		CHECK_EQ(ent->ap_bindfd, 0x12000101u);
		CHECK_EQ(ent->feature, 0);
		CHECK_EQ(ent->pool[0].type, 35);
		CHECK_EQ(ent->pool[0].name[0], 0);
		CHECK_EQ(W(e, sizeof(vpd_entity_t)), 0);
		CHECK_EQ(W(e, sizeof(vpd_entity_t) + 4), 0);
		CHECK_EQ(W(e, sizeof(vpd_entity_t) + 8), VPD_NULL);
	}
	/*
	 * raw AAC (aac_adts FALSE): the ADTS headers are taken out of a
	 * pulled bitstream; one that cannot be mapped goes back to the kernel
	 * and the pull fails, not handed out with its headers
	 */
	eo.codec_type = HD_AUDIO_CODEC_AAC;
	eo.aac_adts = 0;
	CHECK_EQ(hd_audioenc_set(ep, HD_AUDIOENC_PARAM_OUT, &eo), HD_OK);
	{
		static const unsigned char adts[7] = { 0xff, 0xf1, 0x58, 0x40, 0x02, 0x9f, 0xfc };
		HD_AUDIO_BS bs;
		int rel = fk.nr_release;

		memcpy(fake_mem + 0x1000, adts, 7);	/* a 20-byte frame: 13 bytes of access unit */
		memset(fake_mem + 0x1007, 0x5a, 13);
		fk.pull.bs_pa = FAKE_MEM_BASE + 0x1000;
		fk.pull.bs_len = 20;
		fk.mmap_fail = 1;
		CHECK_EQ(hd_audioenc_pull_out_buf(ep, &bs, 0), HD_ERR_SYS);
		CHECK_EQ(fk.nr_release, rel + 1);
		fk.mmap_fail = 0;
		CHECK_EQ(hd_audioenc_pull_out_buf(ep, &bs, 0), HD_OK);
		CHECK_EQ(bs.size, 13);
		CHECK_EQ(fake_mem[0x1000], 0x5a);
		CHECK_EQ(hd_audioenc_release_out_buf(ep, &bs), HD_OK);
		CHECK_EQ(fk.nr_release, rel + 2);
	}
	/* stopped: an empty graph of the same type */
	CHECK_EQ(hd_audiocap_stop(cp), HD_OK);
	CHECK_EQ(fk.nr_set_graph, 2);
	CHECK_EQ(((vpd_graph_t *)fk.graph)->type, 3);
	CHECK_EQ(((vpd_graph_t *)fk.graph)->entity_nr, 0);
	CHECK_EQ(hd_audioenc_stop(ep), HD_OK);
	CHECK_EQ(hd_audiocap_unbind(HD_AUDIOCAP_OUT(0, 0)), HD_OK);
	CHECK_EQ(hd_audiocap_close(cp), HD_OK);
	CHECK_EQ(hd_audioenc_close(ep), HD_OK);
	CHECK_EQ(hd_audioenc_uninit(), HD_OK);
	CHECK_EQ(hd_audiocap_uninit(), HD_OK);
}

/* audiodec -> audioout: the vendor's type-4 graph, and a push into it */
static void test_play(void)
{
	HD_PATH_ID dp, op;
	HD_AUDIODEC_PATH_CONFIG pc;
	HD_AUDIODEC_IN in;
	HD_AUDIO_BS bs;
	HD_AUDIODEC_SEND_LIST sl;
	const unsigned char *e;
	const vpd_entity_t *ent;
	const vpd_au_render_entity_t *r;
	char buf[64];

	CHECK_EQ(hd_audiodec_init(), HD_OK);
	CHECK_EQ(hd_audioout_init(), HD_OK);
	CHECK_EQ(hd_audiodec_open(HD_AUDIODEC_IN(0, 0), HD_AUDIODEC_OUT(0, 0), &dp), HD_OK);
	CHECK_EQ(dp, 0x13000101);
	CHECK_EQ(hd_audioout_open(HD_AUDIOOUT_IN(0, 0), HD_AUDIOOUT_OUT(0, 0), &op), HD_OK);
	CHECK_EQ(hd_audiodec_get(dp, HD_AUDIODEC_PARAM_PATH_CONFIG, &pc), HD_OK);
	CHECK_EQ(pc.data_pool[0].frame_sample_size, 0x800);
	CHECK_EQ(pc.data_pool[0].counts, 100);
	CHECK_EQ(hd_audiodec_get(dp, HD_AUDIODEC_PARAM_IN, &in), HD_OK);
	CHECK_EQ(in.codec_type, HD_AUDIO_CODEC_PCM);
	in.codec_type = 6;
	CHECK_EQ(hd_audiodec_set(dp, HD_AUDIODEC_PARAM_IN, &in), HD_ERR_PARAM);
	memset(&bs, 0, sizeof(bs));
	bs.phy_addr = 0x11b0d000;
	bs.size = 0x800;
	CHECK_EQ(hd_audiodec_push_in_buf(dp, &bs, NULL, 500), HD_ERR_NOT_AVAIL);
	pc.data_pool[0].mode = HD_AUDIODEC_POOL_ENABLE;
	pc.data_pool[0].max_counts = 0;
	CHECK_EQ(hd_audiodec_set(dp, HD_AUDIODEC_PARAM_PATH_CONFIG, &pc), HD_OK);
	CHECK_EQ(hd_audiodec_bind(HD_AUDIODEC_OUT(0, 0), HD_AUDIOOUT_IN(0, 0)), HD_OK);
	fk.nr_set_graph = 0;
	CHECK_EQ(hd_audiodec_start(dp), HD_OK);
	CHECK_EQ(hd_audioout_start(op), HD_OK);
	CHECK_EQ(fk.nr_set_graph, 1);
	CHECK_EQ(((vpd_graph_t *)fk.graph)->type, 4);
	e = entity(VPD_DIN_ENTITY);
	CHECK(e != NULL);
	if (e) {
		const vpd_din_entity_t *din = (const vpd_din_entity_t *)(e + sizeof(vpd_entity_t));

		ent = (const vpd_entity_t *)e;
		CHECK_EQ((uint32_t)ent->sn, 0x700000c0u);
		CHECK_EQ(ent->ap_bindfd, 0x13000101u);
		CHECK_EQ(ent->feature, 9);
		CHECK_EQ(ent->pool[0].type, 32);
		CHECK(!strcmp(ent->pool[0].name, "aud_dec_0x700000c0"));
		CHECK_EQ(ent->pool[0].size, 0x800);
		CHECK_EQ(ent->pool[0].count_decuple, 100);
		CHECK_EQ(ent->pool[0].max_counts, 10);
		CHECK_EQ(din->pch, 0);
		CHECK_EQ(din->fmt, 0x90);
		CHECK_EQ((uint32_t)din->dim.w, VPD_NULL);
		CHECK_EQ(ent->pool[0].vch, 1);	/* the audioout's kflow device */
		CHECK_EQ(din->attr_vch, 1);
		CHECK_EQ(din->is_audio, 1);
	}
	e = entity(VPD_AU_RENDER_ENTITY);
	CHECK(e != NULL);
	if (e) {
		ent = (const vpd_entity_t *)e;
		r = (const vpd_au_render_entity_t *)(e + sizeof(vpd_entity_t));
		CHECK_EQ((uint32_t)ent->sn, 0x80001000u);
		CHECK_EQ(ent->ap_bindfd, 0x11000101u);
		CHECK_EQ(ent->feature, 0x4000);
		CHECK_EQ(ent->pool[0].type, 35);
		CHECK_EQ(r->src_vch, 1);
		CHECK_EQ(r->ch_bmp, 2);
		CHECK_EQ(r->ch_bmp2, 0);
		CHECK_EQ(r->resample_ratio, 100);
		CHECK_EQ(r->encode_type, 1);
		CHECK_EQ(r->block_size, 1024);
		CHECK_EQ(r->sync_with_lcd_vch, 0);
		CHECK_EQ(r->sample_rate, 8000);
		CHECK_EQ(r->sample_bits, 16);
		CHECK_EQ(r->tracks, 1);
	}
	/* bitstreams: into the line's datain */
	CHECK_EQ(hd_audiodec_push_in_buf(dp, &bs, NULL, 500), HD_OK);
	CHECK_EQ(fk.din_nr, 1);
	CHECK_EQ(fk.din[0].din.channel_fd.line_idx, 0);
	CHECK_EQ(fk.din[0].din.channel_fd.id, 1);
	CHECK_EQ(fk.din[0].din.bs_len, 0x800);
	memset(&sl, 0, sizeof(sl));
	sl.path_id = dp;
	sl.user_bs.p_user_buf = buf;
	sl.user_bs.user_buf_size = sizeof(buf);
	CHECK_EQ(hd_audiodec_send_list(&sl, 1, 500), HD_OK);
	CHECK_EQ(sl.retval, 0);
	CHECK_EQ(fk.din[0].din.bs_len, sizeof(buf));
	CHECK_EQ(hd_audiodec_stop(dp), HD_OK);
	CHECK_EQ(hd_audioout_stop(op), HD_OK);
	CHECK_EQ(hd_audiodec_unbind(HD_AUDIODEC_OUT(0, 0)), HD_OK);
	CHECK_EQ(hd_audiodec_close(dp), HD_OK);
	CHECK_EQ(hd_audioout_close(op), HD_OK);
	CHECK_EQ(hd_audiodec_uninit(), HD_OK);
	CHECK_EQ(hd_audioout_uninit(), HD_OK);
}

/* audiocap -> audioout: live sound, no graph */
static void test_live(void)
{
	HD_PATH_ID cp, op;

	CHECK_EQ(hd_audiocap_init(), HD_OK);
	CHECK_EQ(hd_audioout_init(), HD_OK);
	CHECK_EQ(hd_audiocap_open(HD_AUDIOCAP_IN(0, 0), HD_AUDIOCAP_OUT(0, 0), &cp), HD_OK);
	CHECK_EQ(hd_audioout_open(HD_AUDIOOUT_IN(1, 0), HD_AUDIOOUT_OUT(1, 0), &op), HD_OK);
	CHECK_EQ(hd_audiocap_bind(HD_AUDIOCAP_OUT(0, 0), HD_AUDIOOUT_IN(1, 0)), HD_OK);
	fk.nr_set_graph = 0;
	fk.nr_au_live = 0;
	CHECK_EQ(hd_audiocap_start(cp), HD_OK);
	CHECK_EQ(fk.nr_au_live, 0);
	CHECK_EQ(hd_audioout_start(op), HD_OK);
	CHECK_EQ(fk.nr_au_live, 1);
	CHECK_EQ(fk.au_live.rx_dev, 1);
	CHECK_EQ(fk.au_live.rx_ch, 0);
	CHECK_EQ(fk.au_live.tx_dev, 4);
	CHECK_EQ(fk.au_live.enable, 1);
	CHECK_EQ(hd_audiocap_stop(cp), HD_OK);
	CHECK_EQ(fk.nr_au_live, 2);
	CHECK_EQ(fk.au_live.enable, 0);
	CHECK_EQ(hd_audioout_stop(op), HD_OK);
	CHECK_EQ(fk.nr_au_live, 2);
	CHECK_EQ(fk.nr_set_graph, 0);
	CHECK_EQ(hd_audiocap_unbind(HD_AUDIOCAP_OUT(0, 0)), HD_OK);
	CHECK_EQ(hd_audiocap_close(cp), HD_OK);
	CHECK_EQ(hd_audioout_close(op), HD_OK);
	CHECK_EQ(hd_audioout_uninit(), HD_OK);
	CHECK_EQ(hd_audiocap_uninit(), HD_OK);
}

int main(void)
{
	HD_COMMON_MEM_INIT_CONFIG mc;

	CHECK_EQ(hd_common_init(1), HD_OK);
	memset(&mc, 0, sizeof(mc));
	mc.pool_info[0].type = HD_COMMON_MEM_AU_ENC_AU_GRAB_OUT_POOL;
	mc.pool_info[0].blk_size = 0x100000;
	mc.pool_info[0].blk_cnt = 1;
	mc.pool_info[0].start_addr = 0x11800000;
	CHECK_EQ(hd_common_mem_init(&mc), HD_OK);
	test_out();
	test_cap();
	test_rec();
	test_play();
	test_live();
	hd_common_uninit();
	printf("audio_test: %s (%d failures)\n", test_failures ? "FAIL" : "ok", test_failures);
	return test_failures != 0;
}
