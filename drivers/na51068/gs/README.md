# open_gs (NA51068)

Replaces `hdal/kflow_common/gs/gs.ko` (v2.45): the graph service. The code
is NA51103's (one-line wrappers of `../../na51103/gs/`, see
[its README](../../na51103/gs/README.md) and [docs/gs.md](../../na51103/docs/gs.md)),
with the NA51068 form of one ioctl in front (`gs_main.c`, through the
`GS_IOCTL_ENTRY` hook in the shared file):

| ioctl on `/dev/gs` | NA51068 (SDK `gs_ioctl.h`) | NA51103 |
|---|---|---|
| `GS_IOC_GET_LEFT_FRAMES` | `0xC0104701`, 16 bytes: `entity_fd`, `number_of_frames`, `done_frames`, `dti_buf_cnt` | `0xC0184701`, 24 bytes with `path_fd` (0 here: the first branch) |
| `GS_IOC_GET/SET_NOT_CALL_EM_STOP` | same | same |
| `GS_IOC_USR_INIT_FRAME`, `GS_IOC_QUERY_TICK_TIME` | not in the SDK | kept |

Parameters (`max_channels`, `max_pools`, `preset_frame_width/height`,
`sch_head_latency`, `def_*_cnt`, `dbg_*`) and `/proc/videograph/gs/*` as the
vendor's. Exports: the vendor's 42 but `sch_adjust_timestamp` (the vendor
vpd calls it for `VPD_ADJUST_TIMESTAMP`, which open_vpd accepts without
effect); NA51103's `sch_get_timesync_ongoing_version` and
`sch_query_current_tick_time` in addition. Verdict: **same IP, different
ABI** in one ioctl.

Not built: `gs1.ko` (AHB80N04R-MH only, not loaded): an older build without
`preset_frame_*` and with `gs_set_buffer_count_by_buffer_handle` (the
AHB88N04R-LM gs.ko is the same generation).

Keep-frame (NA51103's display frames kept, unchanged windows not scaled
again; see [its README](../../na51103/gs/README.md#keep-frame-not-the-vendors))
is built but off here: NA51068 has no HWCOPY engine, and gs has no other
copy engine wired (`GS_NO_HWCOPY`). It would need an asynchronous copy
of a display frame (an FTDMAC030 channel of its own through dmaengine, as
`open_nvt_dmasys` takes one, or the 2D engine) behind `gsp_frame_copy()`,
and a measurement of the memory bus at 1080p60 first: a full-frame copy
reads and writes the frame once more each tick.
