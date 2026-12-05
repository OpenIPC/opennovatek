// SPDX-License-Identifier: GPL-2.0
/*
 * open_vpd: the /dev/vpd ABI pinned to the sizes and offsets the vendor
 * modules decode and the vendor Apps issue: vpd v2.133 (AArch32) and v2.136
 * (AArch64). Also built on the host by tests/vpd_test.c (LP64: the AArch64
 * values).
 */
#ifndef HOST_TEST
#include <linux/build_bug.h>
#include <linux/stddef.h>
#define VPD_ABI_ASSERT(c, m) static_assert(c, m)
#else
#include <assert.h>
#include <stddef.h>
#define VPD_ABI_ASSERT(c, m) _Static_assert(c, m)
#endif
#include <kflow_common/vpd.h>
#include <nvt_abi.h>
#include "vpd_compat_lib.h"

#define SIZE(t, n) VPD_ABI_ASSERT(sizeof(t) == (n), #t " is " #n " bytes")
#define OFFS(t, f, n) VPD_ABI_ASSERT(offsetof(t, f) == (n), #t "." #f " at " #n)
/* AArch32 (v2.133 / v2.132) and AArch64 (v2.136) values */
#define SIZE2(t, n32, n64) SIZE(t, NVT_ABI(n32, n64))
#define OFFS2(t, f, o32, o64) OFFS(t, f, NVT_ABI(o32, o64))
#define VAL(e, v32, v64) VPD_ABI_ASSERT((e) == NVT_ABI(v32, v64), #e)

/* shared with usr_proc (AHB layout) */
SIZE2(usr_buffer_info_t, 64, 88);
SIZE(usr_video_frame_info_t, 64);
SIZE2(h26x_param_set, 468, 480);

/* graphs */
SIZE2(vpd_channel_fd_t, 20, 24);
SIZE(vpd_pool_t, 124);
SIZE2(vpd_entity_t, 532, 544);
OFFS(vpd_entity_t, pool, 12);
OFFS(vpd_entity_t, sn, 508);
OFFS(vpd_entity_t, e, 512);
OFFS2(vpd_entity_t, priv, 516, 520);
OFFS(vpd_pool_t, gs_flow_rate, 88);
OFFS(vpd_pool_t, count_decuple, 108);
OFFS(vpd_pool_t, enable, 120);
SIZE2(vpd_graph_t, 72, 80);
OFFS(vpd_graph_t, len, VPD32_GRAPH_LEN);
OFFS(vpd_graph_t, id, VPD32_GRAPH_ID);
OFFS(vpd_graph_t, type, VPD32_GRAPH_TYPE);
OFFS(vpd_graph_t, entity_nr, 40);
OFFS2(vpd_graph_t, entity_offs, VPD32_GRAPH_ENTITY_OFFS, 72);
OFFS2(vpd_graph_t, line_offs, VPD32_GRAPH_LINE_OFFS, 76);
SIZE2(vpd_update_entity_t, 568, 584);
OFFS(vpd_update_entity_t, len, VPD32_UPDATE_LEN);
OFFS(vpd_update_entity_t, channel_fd, VPD32_UPDATE_CHFD);
OFFS2(vpd_update_entity_t, id, VPD32_UPDATE_ID, 32);
OFFS2(vpd_update_entity_t, entity, VPD32_UPDATE_ENTITY, 36);
OFFS2(vpd_update_entity_t, entity_offs, VPD32_UPDATE_DATA_OFFS, 580);
SIZE(vpd_get_fd_t, 40);
OFFS2(vpd_get_fd_t, type, 28, 32);
OFFS2(vpd_get_fd_t, get_fd, 32, 36);
SIZE(vpd_usr_proc_fd_t, 24);
SIZE2(vpd_query_graph_t, 8, 16);
SIZE(vpd_graph_list_t, 4);

/* entity data (vplib_get_entityStructSize) */
SIZE(vpd_cap_entity_t, 128);
OFFS(vpd_cap_entity_t, md_offset, 124);
SIZE(vpd_dec_entity_t, 52);
SIZE2(vpd_vpe_1_entity_t, 264, 268);
OFFS(vpd_vpe_1_entity_t, src_rect, 84);
OFFS(vpd_vpe_1_entity_t, dst_fmt, 128);
OFFS(vpd_vpe_1_entity_t, draw_sequence, 200);
OFFS(vpd_vpe_1_entity_t, flip_mode, 232);
OFFS(vpd_vpe_1_entity_t, sub_ratio_thld, 260);
SIZE2(vpd_h26x_enc_entity_t, 732, 744);
OFFS(vpd_h26x_enc_entity_t, slice_type, 128);
OFFS(vpd_h26x_enc_entity_t, profile, 160);
OFFS(vpd_h26x_enc_entity_t, src_fmt, 236);
OFFS(vpd_h26x_enc_entity_t, hdal_params, 264);
SIZE(vpd_mjpege_entity_t, 68);
OFFS(vpd_mjpege_entity_t, rotate_mode, 60);
SIZE(vpd_disp_entity_t, 56);
SIZE(vpd_din_entity_t, 40);
SIZE(vpd_dout_entity_t, 24);
SIZE(vpd_au_grab_entity_t, 1592);
SIZE(vpd_au_render_entity_t, 40);
SIZE(vpd_osg_entity_t, 20);
SIZE(vpd_di_entity_t, 52);

/* system */
SIZE(vpd_version_t, 36);
SIZE(vpd_gmlib_dbg_t, 12);
SIZE2(vpd_send_log_t, 8, 16);
SIZE(vpd_chip_info_t, 28);
SIZE(vpd_cap_sys_info_t, 40);
SIZE2(vpd_lcd_sys_info_t, 228, 240);
OFFS2(vpd_lcd_sys_info_t, lcd_fmt, 196, 204);
SIZE2(vpd_sys_info_t, 8328, 8400);
OFFS(vpd_sys_info_t, cap_info, 164);
OFFS(vpd_sys_info_t, lcd_info, 5284);
SIZE(vpd_sys_spec_info_t, 280);
OFFS(vpd_sys_spec_info_t, h265_qp_ratio_table, 40);
OFFS(vpd_sys_spec_info_t, jpg_qp_ratio_table, 80);
SIZE2(vpd_codec_qp_ratio_t, 8, 16);
SIZE2(vpd_sig_info_t, 64, 80);
OFFS2(vpd_sig_info_t, general_notify, 12, 24);
SIZE2(vpd_pool_size_info_t, 52, 56);
SIZE2(vpd_mem_init_t, 6784, 7424);
SIZE(vpd_clear_pool_blk_t, 36);
OFFS(vpd_clear_pool_blk_t, ddr_id, 0);
OFFS(vpd_clear_pool_blk_t, pool_name, 4);
SIZE2(vpd_flush_data_t, 12, 24);
SIZE2(vpd_get_usr_va_info_t, 12, 24);
SIZE(vpd_hdal_module_info_t, 80);
OFFS(vpd_hdal_module_info_t, arg[VPD_HDAL_INFO_REG], 8);
OFFS(vpd_hdal_module_info_t, arg[VPD_HDAL_INFO_COUNT], 12);
OFFS(vpd_hdal_module_info_t, arg[VPD_HDAL_INFO_PIDS], 16);
OFFS(vpd_hdal_module_info_t, arg[VPD_HDAL_INFO_FLAG], 0x30);
SIZE(vpd_hdal_max_fps_t, 8);
SIZE(vpd_chk_trigger_buf_t, 12);

/* user triggers */
SIZE(usr_proc_fd_t, 24);
SIZE(usr_proc_queue_info_t, 8);
SIZE(usr_proc_stop_trigger_t, 32);
SIZE2(usr_proc_queue_status_t, 40, 48);
SIZE2(usr_proc_trigger_capture_t, 224, 256);
OFFS2(usr_proc_trigger_capture_t, src_bg_dim, 132, 156);
OFFS2(usr_proc_trigger_capture_t, flip_mode, 188, 212);
OFFS2(usr_proc_trigger_capture_t, queue_handle, 212, 236);
SIZE2(usr_proc_trigger_vpe_t, 360, 424);
OFFS2(usr_proc_trigger_vpe_t, scale, 260, 308);
OFFS2(usr_proc_trigger_vpe_t, queue_handle, 324, 372);
OFFS2(usr_proc_trigger_vpe_t, p_next, 332, 388);
OFFS2(usr_proc_trigger_vpe_t, side_info_size, 352, 412);
SIZE2(usr_proc_trigger_osg_t, 144, 176);
OFFS2(usr_proc_trigger_osg_t, queue_handle, 136, 160);
SIZE2(usr_proc_trigger_lcd_t, 192, 224);
OFFS2(usr_proc_trigger_lcd_t, queue_handle, 184, 208);
SIZE2(usr_proc_trigger_au_grab_t, 104, 136);
OFFS2(usr_proc_trigger_au_grab_t, queue_handle, 92, 116);
SIZE2(usr_proc_trigger_au_render_t, 104, 136);
OFFS2(usr_proc_trigger_au_render_t, queue_handle, 88, 112);
SIZE2(usr_proc_trigger_decode_t, 464, 616);
OFFS2(usr_proc_trigger_decode_t, decoded_out_frame_info, 388, 532);
OFFS2(usr_proc_trigger_decode_t, queue_handle, 452, 596);
SIZE2(usr_proc_trigger_adv_encode_t, 760, 856);
OFFS2(usr_proc_trigger_adv_encode_t, enc_type, 260, 332);
OFFS2(usr_proc_trigger_adv_encode_t, jpeg_fps_ratio, 272, 344);
OFFS2(usr_proc_trigger_adv_encode_t, h26x, 276, 348);
OFFS2(usr_proc_trigger_adv_encode_t, h26x.update_mask, 280, 352);
OFFS2(usr_proc_trigger_adv_encode_t, h26x.enc_buf_param, 288, 360);
OFFS2(usr_proc_trigger_adv_encode_t, h26x.rate_control, 368, 440);
OFFS2(usr_proc_trigger_adv_encode_t, h26x.motion_aq, 732, 816);
OFFS2(usr_proc_trigger_adv_encode_t, h26x.param_ver, 740, 824);
OFFS2(usr_proc_trigger_adv_encode_t, out_bs_length, 744, 828);
OFFS2(usr_proc_trigger_adv_encode_t, queue_handle, 752, 836);
#if !NVT_ABI_64
/* the AArch32 offsets the v2.132 conversions work with (vpd_lib.h; vpd_compat.c in AArch64) */
SIZE(usr_buffer_info_t, VPD32_BUF);
OFFS(usr_proc_trigger_capture_t, out_frame_buffer, VPD32_ONE_BUF);
OFFS(usr_proc_trigger_osg_t, in_frame_buffer, VPD32_ONE_BUF);
OFFS(usr_proc_trigger_lcd_t, in_frame_buffer, VPD32_ONE_BUF);
OFFS(usr_proc_trigger_au_grab_t, out_frame_buffer, VPD32_ONE_BUF);
OFFS(usr_proc_trigger_au_render_t, in_frame_buffer, VPD32_ONE_BUF);
OFFS(usr_proc_trigger_vpe_t, in_frame_buffer, 4);		/* VPD32_VPE_BUFS */
OFFS(usr_proc_trigger_vpe_t, out_frame_buffer, 68);
OFFS(usr_proc_trigger_decode_t, in_bs_buffer, 4);		/* VPD32_DEC_BUFS */
OFFS(usr_proc_trigger_decode_t, out_frame_buffer, 68);
OFFS(usr_proc_trigger_decode_t, vps_buffer, 132);
OFFS(usr_proc_trigger_decode_t, sps_buffer, 196);
OFFS(usr_proc_trigger_decode_t, pps_buffer, 260);
OFFS(usr_proc_trigger_decode_t, ref_frame_buffer, 324);
SIZE(usr_proc_trigger_adv_encode_t, VPD32_ENC);
OFFS(usr_proc_trigger_adv_encode_t, in_frame_buffer, 4);	/* VPD32_ENC_BUFS */
OFFS(usr_proc_trigger_adv_encode_t, max_out_bs_buffer, 68);
OFFS(usr_proc_trigger_adv_encode_t, ref_frame_buffer, 196);
OFFS(usr_proc_trigger_adv_encode_t, force_keyframe, VPD32_ENC_KEYFRAME);
OFFS(usr_proc_trigger_adv_encode_t, out_bs_length, VPD32_ENC_OUT);
#endif
SIZE2(usr_proc_cap_cb_info_t, 48, 56);
OFFS2(usr_proc_cap_cb_info_t, p_user_data, 40, 48);
SIZE2(usr_proc_vpe_cb_info_t, 32, 40);
SIZE2(usr_proc_dec_cb_info_t, 88, 104);
OFFS2(usr_proc_dec_cb_info_t, p_user_data, 72, 84);
OFFS2(usr_proc_dec_cb_info_t, timestamp, 76, 92);
SIZE2(usr_proc_adv_enc_cb_info_t, 152, 160);
OFFS2(usr_proc_adv_enc_cb_info_t, stats, 52, 64);
OFFS2(usr_proc_adv_enc_cb_info_t, timestamp, 140, 152);
SIZE2(usr_proc_lcd_cb_info_t, 32, 40);
SIZE2(usr_proc_osg_cb_info_t, 24, 40);
SIZE2(usr_proc_au_grab_cb_info_t, 280, 288);
OFFS2(usr_proc_au_grab_cb_info_t, p_user_data, 276, 280);
SIZE2(usr_proc_au_render_cb_info_t, 24, 32);

/* ioctl numbers as the vendor module decodes them */
VAL(VPD_SET_GRAPH, 0xc0485601, 0xc0505601);
VAL(VPD_UPDATE_ENTITY_SETTING, 0xc2385606, 0xc2485606);
VAL(VPD_GET_PLATFORM_INFO, 0xa0885634, 0xa0d05634);
VAL(VPD_SET_MEM_INIT, 0x5a80564a, 0x5d00564a);
VAL(VPD_GET_SYS_SPEC_INFO, 0x8118563d, 0x8118563d);
VAL(VPD_GET_POOL_INFO, 0xc034564c, 0xc038564c);
VAL(USR_PROC_TRIGGER_CAPTURE, 0xc0e0550e, 0xc100550e);
VAL(USR_PROC_TRIGGER_VPE, 0xc168550a, 0xc1a8550a);
VAL(USR_PROC_TRIGGER_ADV_ENCODE, 0xc2f85511, 0xc3585511);
VAL(USR_PROC_RECV_DATA_AU_GRAB, 0xc1185524, 0xc1205524);
VAL(USR_PROC_TRIGGER_DECODE, 0xc1d0550b, 0xc268550b);
VAL(USR_PROC_QUERY_STATUS, 0xc0285507, 0xc0305507);
VAL(USR_PROC_RECV_DATA_OSG, 0xc0185523, 0xc0285523);
VAL(USR_PROC_RECV_DATA_AU_RENDER, 0xc0185525, 0xc0205525);
VAL(VPD_REQUEST_KEYFRAME, 0x40145614, 0x40185614);
VAL(VPD_QUERY_GRAPH, 0x80085647, 0x80105647);
VAL(VPD_FLUSH, 0xc00c564e, 0xc018564e);
VAL(VPD_GET_USR_VA_INFO, 0xc00c5651, 0xc0185651);
VAL(VPD_SET_ENC_QP_RATIO, 0x40085650, 0x40105650);
VAL(VPD_SEND_LOGMSG, 0x40085633, 0x40105633);
VAL(VPD_GET_SIG_INFO, 0x80405637, 0x80505637);
VAL(VPD_GET_TIMESTAMP2, 0xc008563c, 0xc010563c);
VAL(VPD_GET_HDAL_DDR_INFO, 0xc0105657, 0xc0205657);

/* bitstream transfer */
SIZE(vpd_poll_ret_events_t, 24);
SIZE2(vpd_poll_obj_t, 56, 64);
OFFS2(vpd_poll_obj_t, event, 24, 32);
OFFS2(vpd_poll_obj_t, revent, 28, 36);
SIZE2(vpd_poll_t, 12, 16);
SIZE2(vpd_dout_bs_t, 192, 200);
OFFS2(vpd_dout_bs_t, new_bs, 36, 28);
OFFS2(vpd_dout_bs_t, codec, 40, 32);
OFFS2(vpd_dout_bs_t, bitstream_type, 44, 36);
OFFS(vpd_dout_bs_t, checksum, 56);
OFFS(vpd_dout_bs_t, timestamp, 64);
OFFS(vpd_dout_bs_t, slice_offset, 72);
OFFS(vpd_dout_bs_t, sps_offset, 88);
OFFS(vpd_dout_bs_t, intra_16_mb_num, 108);
OFFS(vpd_dout_bs_t, intra_32_cu_num, 128);
OFFS(vpd_dout_bs_t, psnr_y_mse, 160);
OFFS(vpd_dout_bs_t, motion_ratio, 180);
OFFS(vpd_dout_bs_t, priv, 184);
SIZE2(vpd_get_copy_dout_t, 256, 280);
#if !NVT_ABI_64
/* the AArch32 offsets vpd_bs_to_v2132 / vpd_dout_*_v2132 read and write */
OFFS(vpd_dout_bs_t, extra_len, 4);
OFFS(vpd_dout_bs_t, bs_va, 12);
OFFS(vpd_dout_bs_t, bs_len, 20);
OFFS(vpd_dout_bs_t, bs2_len, 32);
OFFS(vpd_dout_bs_t, ref_frame, 48);
OFFS(vpd_dout_bs_t, reserved13, 52);
OFFS(vpd_dout_bs_t, reserved, 188);
SIZE(vpd_get_copy_dout_t, VPD32_DOUT);
OFFS(vpd_get_copy_dout_t, bs, 20);
OFFS(vpd_get_copy_dout_t, bs_buf_len, 212);
OFFS(vpd_get_copy_dout_t, bs_buf, 216);
OFFS(vpd_get_copy_dout_t, extra_buf_len, 220);
OFFS(vpd_get_copy_dout_t, extra_buf, 224);
OFFS(vpd_get_copy_dout_t, retval, 232);
OFFS(vpd_get_copy_dout_t, priv, 236);
#endif
SIZE2(vpd_multi_dout_t, 480, 520);
OFFS2(vpd_multi_dout_t, dout.bs, 244, 264);
OFFS2(vpd_multi_dout_t, dout.bs_buf_len, 436, 464);
OFFS2(vpd_multi_dout_t, dout.extra_buf, 448, 480);
OFFS2(vpd_multi_dout_t, dout.retval, 456, 492);
SIZE2(vpd_get_copy_multi_bs_t, 8, 16);
#if !NVT_ABI_64
/* the v2.133 entry: AArch32 only (internal in AArch64) */
SIZE(vpd_din_buf_t, 68);
SIZE(vpd_put_copy_din_t, 144);
SIZE(vpd_multi_din_t, 192);
OFFS(vpd_multi_din_t, din.bs_len, 68);
OFFS(vpd_multi_din_t, din.din_buf.fail_job_count, 120);
OFFS(vpd_multi_din_t, din.din_buf.time_ofs, 128);
OFFS(vpd_multi_din_t, din.din_buf.timestamp, 132);
OFFS(vpd_multi_din_t, din.din_buf.ap_timestamp, 140);
OFFS(vpd_multi_din_t, din.reserved, 152);
#endif
/* the v2.132 (NBD) build's entry */
SIZE2(vpd_din_buf_v2132_t, 52, 64);
SIZE2(vpd_put_copy_din_v2132_t, 128, 152);
SIZE2(vpd_multi_din_v2132_t, 176, 208);
OFFS2(vpd_multi_din_v2132_t, din.bs_len, 68, 80);
OFFS2(vpd_multi_din_v2132_t, din.din_buf.va, 84, 100);
OFFS2(vpd_multi_din_v2132_t, din.din_buf.used_size, 96, 120);
OFFS2(vpd_multi_din_v2132_t, din.din_buf.user_flag, 100, 124);
OFFS2(vpd_multi_din_v2132_t, din.din_buf.fail_job_count, 104, 128);
OFFS2(vpd_multi_din_v2132_t, din.din_buf.time_ofs, 112, 136);
OFFS2(vpd_multi_din_v2132_t, din.din_buf.timestamp, 116, 140);
OFFS2(vpd_multi_din_v2132_t, din.din_buf.ap_timestamp, 124, 148);
OFFS2(vpd_multi_din_v2132_t, din.reserved, 136, 164);
SIZE2(vpd_put_copy_multi_bs_t, 12, 16);
SIZE(vpd_free_dout_by_time_t, 16);
VAL(VPD_POLL, 0xc00c5603, 0xc0105603);
VAL(VPD_GET_COPY_MULTI_DOUT, 0xc0085604, 0xc0105604);
VAL(VPD_PUT_COPY_MULTI_DIN, 0xc00c5605, 0xc0105605);
VAL(VPD_FREE_DATAOUT_JOB_BY_TIME, 0xc010561e, 0xc010561e);

/* pulled buffers */
SIZE(usr_enc_info, 104);
SIZE2(vpd_vg_buffer_t, 256, 280);
OFFS(vpd_vg_buffer_t, buffer_info, VPD32_VG_BUF);
OFFS2(vpd_vg_buffer_t, frame_info, 76, 100);
OFFS2(vpd_vg_buffer_t, frame_info.timestamp, 108, 132);
OFFS2(vpd_vg_buffer_t, enc_info, 140, 164);
OFFS2(vpd_vg_buffer_t, post_handling, 244, 268);
OFFS2(vpd_vg_buffer_t, timeout_ms, 248, 272);
SIZE2(vpd_pull_t, 520, 544);
OFFS2(vpd_pull_t, bs, 48, 56);
OFFS2(vpd_pull_t, ddr_id, 232, 240);
OFFS2(vpd_pull_t, timeout_ms, 252, 260);
OFFS(vpd_pull_t, dout, 264);
VAL(VPD_GET_VG_BUFFER, 0xc1005616, 0xc1185616);
VAL(VPD_RELEASE_VG_BUFFER, 0xc1005617, 0xc1185617);
VAL(VPD_PULL_OUT_BUFFER, 0xc1005618, 0xc1185618);
VAL(VPD_RELEASE_OUT_BUFFER, 0xc1005619, 0xc1185619);

/* display */
SIZE2(vpd_clr_win_t, 80, 88);
OFFS2(vpd_clr_win_t, in_width, 20, 24);
OFFS2(vpd_clr_win_t, lcd_vch, 36, 44);
OFFS2(vpd_clr_win_t, mode, 56, 64);
SIZE(vpd_get_clr_win_t, 24);
SIZE(vpd_draw_lines_t, 32);
VAL(VPD_CLEAR_WINDOW, 0x40505628, 0x40585628);
VAL(VPD_GET_CLEAR_STATE, 0x4018562a, 0x4018562a);
VAL(VPD_DRAW_LINE, 0x4020562b, 0x4020562b);
VAL(VPD_GET_DRAW_LINE, 0x4020562c, 0x4020562c);
