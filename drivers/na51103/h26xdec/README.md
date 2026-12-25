# open_h26xdec (vendor `hdal/kdrv_videodec/h26xdec.ko`)

The H.264 / H.265 decoder driver. `kflow_videodec` (open_kflow_videodec)
hands it one picture at a time through `kdrv_videodec_h26x_*()`; it
parses what software has to parse, programs the decoder hardware with a
link list and reports the decoded picture back. Registers and sequences:
[docs/h26xdec.md](../docs/h26xdec.md).

Load (`Load_NT98332`):

    insmod open_h26xdec.ko h26xd_max_width=5120 h26xd_max_height=4096 max_total_cam_ch=32 h264_max_support_sps=2

## Status

- **H.264**: I, P and B frame pictures, CAVLC and CABAC, Baseline / Main /
  High 8-bit 4:2:0, reference marking (sliding window and MMCO, long-term
  references), list 0/1 initialisation and modification, output in POC
  order (below).
- Refused (the job fails, status -1): field pictures (MBAFF frames are
  passed on, untested), FMO, 4:2:2 / 4:4:4, more than 8 bits, a picture
  before the first IDR.
- A bitstream in two pieces (a wrapped ring buffer, `in_bs_buffer2`) is
  parsed from a joined copy and given to the hardware as one descriptor
  with chunks from both.
- **H.265**: Main (8-bit 4:2:0): VPS/SPS/PPS and first slice segment
  header parsing, POC, short- and long-term reference picture sets (also
  inter-RPS prediction), the reference picture table and initial lists
  the hardware wants (it parses slice headers and list modifications
  itself), scaling lists, PCM, tiles and WPP flags as the vendor passes
  them, CRA/RASL handling, output bumping with
  `sps_max_num_reorder_pics`, the reduced copy. Needs the CABAC buffer
  from user space (`VDODEC_IOCTL_SET_H265D_CABAC_BUF` via kflow). Register
  image: [docs/h26xdec-h265.md](../docs/h26xdec-h265.md), which lists the
  words and choices not confirmed.
- Not verified on hardware. The register fields come from the NA51068
  SDK's GPL register header, the offsets and sequences from the vendor
  module. In qemu-bench the model decodes with libavcodec what the list
  points it at and checks the register image against the access unit
  itself (sequence/picture words, POCs, reference tables and lists,
  scaling matrices, the H.265 slice-related lengths; a mismatch fails the
  job), so qemu proves what is derived from the bitstream as the doc
  describes it; the doc marks what is unverified on hardware.

## Interface (`include/kdrv_videodec/kdrv_videodec.h`)

| Export | |
|---|---|
| `kdrv_videodec_h26x_open(chip, engine)` | engine `0x3100` H.264, `0x3200` H.265; returns `chip << 24 \| engine << 8 \| slot`; `max_total_cam_ch` channels open at once, in `min(2 x max_total_cam_ch, 128)` slots (a closed channel's slot waits for its teardown while kflow reopens, as on a codec switch with every channel in use); any context (kflow_videodec opens from em's putjob, atomic): it only takes a slot, the parameter set tables (H.264 ~107 KB, H.265 ~305 KB) are allocated by the decoding worker before the channel's first picture (a failure fails that picture) |
| `kdrv_videodec_h26x_close(handle)` | any context: the handle is dead at once and its queued pictures fail; a work item then (under the hardware mutex, not while one of its pictures decodes) outputs the pictures still waiting, frees its references (`free_buf`) and tables, and frees the slot; the decoding worker does the same between two pictures, so other channels' pictures do not hold it back |
| `kdrv_videodec_h26x_set(handle, id, p)` | `0` queue a picture (`KDRV_VDODEC_H26X_DATA *`), `1` callbacks (`KDRV_VDODEC_H26X_CB_OPS *`, once for all handles), `2`/`3` set / release the H.265 CABAC buffer (one for the engine); `0x100` (`H26XD_SET_FLUSH`, ours) process context: returns once the pictures triggered and the channels closed before it are done, their callbacks run (open_kflow_videodec's exit, before its job items go) |
| `kdrv_videodec_h26x_get(handle, id, p)` | `4` chip info `{1, 1, max_total_cam_ch}`, `5` H.265 CABAC buffer size for `{size, w, h}` (the vendor's formula) |
| `kdrv_videodec_h26x_trigger(handle, data)` | start the queued picture `data` |

Started pictures are decoded in order by one worker (one engine), which
calls back with bottom halves off, so that em's completion tasklet runs in
it rather than in a woken ksoftirqd. For each:
the access unit's SPS/PPS update the channel's tables; the first slice
header gives frame_num, POC, list modifications and marking; the
picture goes to the caller's output buffer (Y at `addr_pa`, UV after
`bg_w * bg_h`, line offset `bg_w`, `bg_w x bg_h` from `hdal_rec_bg_dim`)
and, when asked for and wider than `yuv_width_thrd`, a reduced copy to
`sub_out_frame_buffer`. Afterwards `reserve_buf(out pa, handle,
frame_id)` if the picture is kept as a reference, `free_buf` for the
references it displaced. The job is called back (`callback(&data->result)`,
status 0) when its picture is output: pictures wait in the DPB and leave
in POC order once more than `max_num_reorder_frames` (SPS VUI) wait; with
no VUI value, Baseline and streams without B slices so far output at
once, others keep up to `max_num_ref_frames`. An IDR, MMCO 5 or close
outputs everything waiting first. So with B-frames the callbacks come in
display order, not in the order the pictures were triggered; each job's
buffer holds its own picture.

## Module parameters

All of the vendor's are accepted. Used: `max_total_cam_ch` (1..128),
`h26xd_max_width`, `h26xd_max_height`, `h264_max_support_sps` (<= 32),
`h264_max_support_pps` (<= 256), `h265_max_support_sps` (<= 16),
`h265_max_support_pps` (<= 64), `h26xd_dbglevel`, `h26xd_fail_damnit`
(prints every failed job; the vendor stops the flow), `disable_mv_wo`
(1, the vendor's default: H.264 pictures write no co-located MB info,
`REC_COL` 0 and `0x10d8` bit 3 set, so an output buffer needs to hold
the frame alone; 0: each picture writes its 80 bytes a macroblock at
the flow's MB info address after the frame, when the flow says the
buffer has that room. Either way a channel whose VUI announces
reordering, or that has sent a B slice, gets it in buffers of the
driver's own, one per picture slot in use, 288000 bytes at 1280x720,
freed at close: B pictures predict from it), `hw_timeout_delay`
(3750000, the vendor's: the H.265 stages' hardware watchdog in core
clocks, scaled as the vendor's for large pictures and access units; a
stage that stalls, on a keyframe its camera cut short, stops within some
25 ms and the picture fails at once, instead of the list's 500 ms timeout
holding up every channel; 0: none; a large value saturates) with
`real_pclk_rate` (150000000), both not offered on NA51068, whose FIFO
flow keeps its fixed load. A watchdog stop counts as a hardware error in
`/proc` and is logged with the picture (channel, size, NAL type, length),
as a list timeout is with the stages' state. The truncated keyframe is
still lost; only the stall is gone. Accepted and not
used: `h26xd_max_buf_num`, `h265_max_support_vps`, `h265_max_support_st`, `h26xd_dbgpos`,
`h26xd_dbg_mode`, `h26xd_hw_gate`, `h26xd_err_count_thd`,
`address_check`, `lose_pic_handle_flags`, `save_bs_cnt`,
`h264_gap_drop_counter`, `h265_gap_drop_counter`, `h265_fifo_mode`,
`h264d_print_addr`, `h264d_auto_sw_reset`, `callback_wq`, `h264d_clk`,
`h265d_clk`, `dump_bs_msg`, `dump_file_path`.

## /proc/videograph/h26xd

| File | |
|---|---|
| `param`, `mod_param` | the limits in use |
| `counter` | jobs, failures, timeouts, hardware errors; per channel |
| `utilization` | total engine busy time |
| `job` | queued and started pictures |
| `h26xd_dbglevel` | read / write the log level |

The vendor's `h26xd_dbg_mode`, `h26xd_dbgpos`, `local_buf_param`,
`wakeup`, `joblog`, `perf` and `gating_en` are not provided. Without
`open_log` (no `/proc/videograph`) the module loads without proc files.

## Files

| File | |
|---|---|
| `h26xd_main.c` | platform driver, exports, channels, worker, interrupt, proc |
| `h264_ps.c` | NAL scanning, Exp-Golomb, SPS / PPS / slice header (host-buildable) |
| `h264_dpb.c` | POC, list 0, reference marking (host-buildable) |
| `h26xd_hw.c` | link-list commands, H.264 register words, tables, the picture's list (host-buildable) |
| `h265_ps.c` | H.265 VPS/SPS/PPS / slice segment header (host-buildable) |
| `h265_dpb.c` | H.265 POC, RPS, lists (host-buildable; pictures share H.264's slot array and bumping) |
| `h265_hw.c` | the H.265 register image, tables, list (host-buildable) |

## Tests

- `tests/h26xdec_test.c` (`make test`): libx264 streams
  (`tests/gen_h26xdec_data.py`) parsed against ffmpeg's `trace_headers`
  values, x264's weighted-prediction list modifications, B detection,
  sliding window, MMCO 1/3/4, long-term ordering and modification, POC
  type 0 wrap, B lists and output order, link-list encoding, descriptor
  chunking (also two pieces), tables; libx265 streams (IP and B-pyramid):
  SPS/PPS values against `trace_headers`, POCs, RPS and lists, output in
  POC order, inter-RPS prediction, the H.265 register image, tables and
  list.
- `tests/h26xdec_selftest/` (`make selftest`): decodes streams through the
  exports and compares every picture with ffmpeg's decode (FNV-1a of Y and
  of interleaved UV), in callback order against ffmpeg's display order,
  and checks that every reference reserved is freed: the 176x144 H.264
  IDR + 5 P stream, the same IDR as a wrapped bitstream (two pieces), an
  H.264 IPBBPB stream, an x265 IDR + 5 P stream and an x265 B-pyramid
  stream (H.265 output read as 16x2 tiles); then, from
  `tests/h26xdec_more.h`, H.264 with list reordering, two slices a
  picture and the JVT matrices (fall-back rule A), H.264 B-pyramid with
  MMCO, weighted P prediction and explicit PPS scaling lists, H.265
  B-pyramid with two slices and the default scaling lists, and H.265
  GOPs of an IDR then CRAs with explicit SPS scaling lists, each in
  display order against ffmpeg. Last, channels are opened, fed,
  switched to the other codec and closed the way kflow_videodec does
  from em's putjob: under a spinlock with interrupts off and from a
  tasklet, closes landing before, during and after the pictures decode,
  every channel at once (one more refused) and all of them again after
  closing; each job must come back once and every reference be freed
  (with `CONFIG_DEBUG_ATOMIC_SLEEP` a sleeping call there is a `BUG:`
  line, which qemu-smoke.sh fails on). It needs qemu-bench's `nvt-h26xdec`
  with per-job output, replays for held pictures, the whole bitstream
  block, 16x2 output (`hevc-16x2`, on by default) and the register-image
  check (`check`, on by default: a job whose sequence/picture words,
  POCs, reference tables and lists or scaling matrices contradict its
  access unit fails): `-M nt98332,aarch32=on`. There all pass. What qemu
  does not check: the 16x2 byte order (no driver shows it; the model's
  layout, which its VPE reads back), words the bitstream does not decide
  (buffers, SRAM offsets, the reduced copy).

## Differences from the vendor module

- Clean-room, written for this description; nothing of the vendor's code.
- Output order: the vendor appears to call a channel's jobs back in trigger
  order (its callback scheduler walks the job list and stops at the first
  unfinished one); open_h26xdec
  calls them back in display (POC) order (above). Unverified which one the
  HDAL user space expects for B-frame streams.
- One engine, synchronous worker: the vendor pipelines up to two link
  lists and, for H.265, overlaps AD and BIN of consecutive pictures.
- A picture before the first IDR fails instead of being decoded with
  concealment.
- One H.265 picture per list (the vendor's default mode); the vendor can
  also batch several and overlap one picture's BIN with the next's AD.

## Shared with NA51068

`drivers/na51068/h26xdec/` builds these sources for NT98321/NT98323. What
differs per chip is read from `include/kdrv_videodec/h26xd_chip.h` (this
tree's has NA51103's values; NA51068's own header wins there) and, where
`H26XD_CHIP_OWN_LL` is set, the chip's own H.264 / H.265 list and
reduced-copy functions replace those of `h26xd_hw.c` / `h265_hw.c`.
