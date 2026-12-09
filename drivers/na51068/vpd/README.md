# open_vpd (NA51068)

Replaces `hdal/kflow_common/vpd/vpd.ko` (v2.67 on AHB80N04R-MH,
AHB80N16T-LM-V2, NBD80N32RA-KL; v1.14 on AHB88N04R-LM): `/dev/vpd`, the
kernel side of the HDAL library that the App (`Sofia`) links statically.

The driver is NA51103's (one-line wrappers of `../../na51103/vpd/`, see
[its README](../../na51103/vpd/README.md) and [docs/vpd.md](../../na51103/docs/vpd.md)).
Its user ABI is not: the NT98321/NT98323 App is built with the NA51068 SDK's
HDAL, whose structures are older and smaller than the Xiongmai NA51103
build's. Every ioctl number the App issues is the one the SDK's
`vpd_ioctl.h`/`trig_ioctl.h` give (scanned in its code: none of NA51103's
different numbers appears), so the SDK headers' layouts are the ABI here.
They are restated in [`include/kflow_common/vpd68.h`](../include/kflow_common/vpd68.h).

## The NA51068 front

`vpd_main.c` puts `vpd68_ioctl()` ([vpd_abi68.c](vpd_abi68.c)) in front of
the shared handler (the `VPD_IOCTL_ENTRY` hook in NA51103's file). For an
NA51068 structure it converts the user's data into NA51103's layout in
kernel memory ([vpd68_conv.c](vpd68_conv.c)), runs the shared handler on it
(`vpd_kernel_ioctl()`: the handler reads and writes that structure, and the
converted arrays of `VPD_POLL` and the multi copies, in place; no address
limit is raised), and converts the result back. Pointers inside the
structures (bitstreams, pictures) still name the caller's user memory: the
handler checks them (`access_ok`) and copies them with `copy_*_user()`
under the caller's own limit, so a kernel address there fails with
`-EFAULT` and is neither read nor written. Anything else goes straight through, so the
NA51103 numbers keep working where they differ.

| ioctl | NA51068 | NA51103 | conversion |
|---|---|---|---|
| `USR_PROC_TRIGGER_VPE` / `PUSH_LIST_VPE` | `0xC128550A` / `0x..0C`, 296 bytes | 360 | the `p_next` chain (at most 16, `vpe_num` for the list) into one kernel array, read in place |
| `USR_PROC_TRIGGER_DECODE` | `0xC1A0550B`, 416 | 464 | buffers 60 -> 64, frame info 40 -> 64; decoded type/size back |
| `USR_PROC_TRIGGER_CAPTURE` | `0xC0C0550E`, 192 | 224 | `cap_method` 0 |
| `USR_PROC_TRIGGER_OSG` / `LCD` | 120 / 160 | 144 / 192 | `is_cb_put_queue` 0 (LCD) |
| `USR_PROC_TRIGGER_ADV_ENCODE` | `0xC2C05511`, 704 | 760 | H.26x: `h26x_param_set` 452 -> 468 (64-byte rate control block, NA51103's 16 extra bytes zero); JPEG: `rc_mode`/`init_quality`/`bitrate` into NA51103's quality/qp/VBR/frame rate (`src_framerate`, 1) |
| `USR_PROC_TRIGGER_AU_GRAB` / `AU_RENDER` | 96 | 104 | buffer |
| `USR_PROC_RECV_DATA_VPE` / `DEC` / `ADV_ENC` / `LCD` | 24 / 80 / 144 / 24 | 32 / 88 / 152 / 32 | `queue_handle`, `wait_ms` in; result out without `ddr_id`, `buf_type2`, `bs_info` |
| `USR_PROC_RECV_DATA_OSG` | same number, other order | | no `addr_pa` |
| `VPD_SET_GRAPH` | same number | | an entity's `sn` splits as NA51068's vpd splits it (`vpem_create_entity()`: chip [19:16], engine [15:8], minor [7:0]; NA51103: [23:20], [19:12], [11:0]), so the HDMI audio render's `0x80000101` is engine 1 minor 1; entities re-laid with NA51103's data sizes (decoder 44 -> 52, datain 24 -> 40 with `dim` = `buf_dim`, MJPEG 64 -> 68 with the SDK's rate control turned into NA51103's, H.26x 716 -> 732); entity chain, header and line links re-pointed; the graph id written back |
| `VPD_UPDATE_ENTITY_SETTING` | same number | | the header: the graph id first, then the channel (NA51103: the channel, then the id); the entity data converted as above |
| `VPD_CLEAR_WINDOW` | same number | | the channel last (NA51103: first) |
| `VPD_GET/UPDATE_PLATFORM_INFO` | `0xB2105634` / `0x72105635`, 12816 bytes | 8328 | the capture and display part (6652 bytes) shared; the NA51068 tail (audio, codec, spec, buffer formats) kept as the App last set it, except the audio grab/render entries, built from `/proc/audio/au_info` at first use and on `VPD_ENV_UPDATE` as the vendor |
| `VPD_GET_SYS_SPEC_INFO` | 120 | 280 | the JPEG table's first 20 entries |
| `VPD_SET_MEM_INIT` / `VPD_GET_POOL_INFO` | 4096 / 32 per pool (one shared pool: the boards' Sofia); 5632 / 44 (`0x5600564A` / `0xC02C564C`, four shared pools: the NT9832x SDK's libhdal v1.02.024) | 6784 / 52 | `attr` 0, the shared pools past the caller's `VPD_END_POOL`, no DDR table |
| `VPD_CLEAR_ALL_BLK` | `('V', 78, int)` | `('V', 85)` | renumbered |
| `VPD_POLL` | same number | | poll objects 44 -> 56 (other order, no time stamp) |
| `VPD_GET_COPY_MULTI_DOUT` | same number | | 448 -> 480 per entry; bitstream descriptions 160 <- 192; NA51103's `retval` in `priv[0]` |
| `VPD_PUT_COPY_MULTI_DIN` | same number | | 160 -> 192 per entry; the SDK's `ap_timestamp`/`user_flag` beside the buffer go into it |
| `VPD_GET/RELEASE_VG_BUFFER` | `0xC0E05616` / `17`, 224 | 256 | buffer and frame info; `entity_fd` is the entity's `sn` (as `VPD_SET_GRAPH` splits it): the em fd a graph set up for it is waited on (`vpd_sn_em_fd()`; the two packings agree only for engine 0, so a capture channel past 0, engine 4, 8, 12, timed out), any other value as it is |
| `VPD_PULL_OUT_BUFFER` | `0xC0E05618` | `0xC1005618` | the SDK's `vpd_pull_t` (456) <-> NA51103's (520) |
| `VPD_RELEASE_OUT_BUFFER` | `0xC0E05619`, the vendor reads 232 bytes | 256 | `vpd_get_copy_dout_t` |
| `VPD_GET_JIFFIES_U64` | | | answered here: `get_nvt_jiffies_u64()` (ms) |
| `VPD_FLUSH_BY_CPU` | `0xC0145653` | none | as `VPD_FLUSH` |
| `VPD_ADJUST_TIMESTAMP`, `VPD_SET_USR_ENV_SETTING`, `VPD_ADJUST_CVBS_VISION` | NA51068 only | none | accepted, no effect (logged once) |

The rest (graph apply/query/fd, queues, status, stop, fds, flush, time,
signals and `read()`, logs, version, clear state, the `/proc` files,
`mmap`) has the same numbers and layouts on both.

Exports: the vendor's 18, `vplib_get_timeval()` (here: nvt_jiffies) among
them, plus NA51103's `vg_del_count_to_queue`. Parameters: the vendor's 19
(`quiet`, `max_channels`, `apply_num`, `dataout_*`, `datain_*`, ...) plus
NA51103's three.

Verdict: **same IP, different ABI**: shared driver, NA51068 user ABI in
front.

## Not verified

- `VPD_PULL_OUT_BUFFER`: the SDK declares it with `vpd_vg_buffer_t`'s size;
  the front takes the SDK's `vpd_pull_t`, as NA51103's driver takes its own
  `vpd_pull_t` behind a vg_buffer-sized number. Not traced in the App.
- JPEG encode and MJPEG rate control: the SDK's `rc_mode`/`init_quality`
  (and `fps_ratio`) are mapped onto the fields the open JPEG encoder reads;
  the vendor kernel's use of them is not traced.
- Datain `dim` (NA51103's source size) is taken from `buf_dim`.
- Xiongmai changed several NA51103 structures (marked "XM" in NA51103's
  `vpd.h`); the NA51068 vendor module may have its own changes that the SDK
  header does not show. The ioctl sizes match the SDK; layouts inside equal
  sizes are the SDK's.

Nothing here raises the address limit (`set_fs()`): the fronts of vpd, gs
(`GS_IOC_GET_LEFT_FRAMES`) and ms (`USR_MS_ALLOC_BUFFER` / `FREE_BUFFER`)
call the shared code's kernel-side functions on their converted copies.

## Tests

- `tests/vpd68_test.c` (host): the SDK sizes and ioctl numbers, every
  conversion, and graph descriptions re-laid and then accepted by the shared
  graph check with links on the same entities.
- `tools/vpd68` (qemu smoke): platform information round trip (shared part
  and the NA51068 tail), spec table, time, memory pools in the SDK layout,
  a datain -> dataout graph in the SDK layout (set, apply, query, fd,
  `GS_IOC_GET_LEFT_FRAMES` in the SDK layout, release), result queues, and
  with `em_selftest.ko` a capture -> MJPEG graph that runs jobs.
- `vpd_mem.c` renames its table pointer: `<linux/mm.h>` (pulled in by
  kcompat on 4.9) declares the kernel's `mem_init()`.
EOF