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
copies with the GM2D here, NA51068 having no HWCOPY engine
(`gs_copy_gm2d.c`, through `GS_COPY_BACKEND` in the shared `gs_main.c`):
`open_gm2d`'s `gm2d_submit`, looked up at load (`open_gm2d` loads first,
as in `vg_boot.sh`). A copy's blocks become one command list of copy
blits, the bytes as ARGB8888 pixels (blend ONE / ZERO, libgm2d's copy),
and one interrupt; the window blocks are placed and sized in steps of 8
bytes (`GS_COPY_STEP`, the engine's 2-pixel width step), a frame copied
whole goes in 4096-byte rows. When a libgm2d list has the engine the copy
is not started and the frame is drawn whole, as without keep-frame.

`keep_frame` is on by default, as on NA51103. On an NT98321
(AHB8008R-LME-NVT, 1080p50, a 4x4 live view of 10 H.265/H.264
sub-streams, the whole stack loaded as at boot): VPE321 jobs 300/s to
137/s, its utilisation 24 % to 11 %, repeats 53-55 % to 0; about 30
copies a second of the kept windows' blocks (1.06 MB a frame), none
failed, the engine never busy; LCD310 underruns 0 in 100 s; the DDR
arbiter's utilisation 54-60 % to 62-64 %; CPU and decoding unchanged;
the composed frames (read from the video plane) show every tile
updating, no stale or torn windows. `echo 0 >
/sys/module/open_gs/parameters/keep_frame` turns it off.
