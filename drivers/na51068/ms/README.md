# open_ms (NA51068)

Replaces `hdal/kflow_common/ms/ms.ko` (v2.33; the AHB88N04R-LM build lacks
five exports): HDAL memory service, object caches and buffer pools. The
code is NA51103's (one-line wrappers of `../../na51103/ms/`, see
[its README](../../na51103/ms/README.md) and [docs/em-ms.md](../../na51103/docs/em-ms.md)),
behind one NA51068 difference:

| ioctl on `/dev/ms` | NA51068 (SDK `ms_ioctl.h`) | NA51103 |
|---|---|---|
| `USR_MS_ALLOC_BUFFER` / `USR_MS_FREE_BUFFER` | `0xC0404D01` / `0xC0404D02`, `ms_usr_buffer_info_t` (64 bytes) | `0xC0604D01` / `0xC0604D02`, the same plus a 32-byte owner name |
| `USR_MS_GET_BUFFER_SZ`, `USR_MS_POOL_LAYOUT`, `USR_MS_GET_POOL_BUF_INFO` | same numbers and layouts | |
| `USR_MS_GET_POOL_SIZE`, `USR_MS_SET_RINGBUF_STATE` | not in the SDK | kept |

`ms_main.c` here renames the shared `ms_pool_ioctl()` call to
`ms68_pool_ioctl()`, which moves the 64-byte structure into NA51103's with
an empty owner name (= the pool's name) and back. Both numbers are taken.

`/proc/videograph/ms/*`, the parameter `max_channels` (plus NA51103's
`max_pools`, `cache_run_cnt_alarm`) and the 46 exports (plus five) are the
vendor's. Verdict: **same IP, different ABI** in two ioctls.

Kernel 4.9: `msp_varlen_layout()` keeps a 1.9 KiB table on the stack; the
Kbuild raises the frame warning limit to NA51103's 2048 for it.

Not built: `ms1.ko` (AHB80N04R-MH only, no version, not loaded by
vg_boot.sh): an older build with `alloc_unit_size` and `ms_user_alloc_buf`/
`ms_user_free_buf`/`ms_get_pool_by_name`/unit-test exports, left in the
firmware's module tarball.
