# open_em (NA51068)

Replaces `hdal/kflow_common/em/em.ko` (v2.21; v2.x without
`em_get_entity_fail_count` on AHB88N04R-LM): the HDAL entity manager.
The code is NA51103's, unchanged: every file here is a one-line wrapper of
`../../na51103/em/` (see [its README](../../na51103/em/README.md) and
[docs/em-ms.md](../../na51103/docs/em-ms.md)).

| | NA51068 vendor | here |
|---|---|---|
| device | `/dev/em`: ioctls `0x5050` (va to pa), `0x5564`/`0x5565` (property names), `0x5570` (self test) | the same numbers and structures (checked in the vendor's `em_ioctl`) |
| `/proc` | `/proc/videograph/em/{dbglevel,entity,user_process,buffer_alloc}`, `/proc/videograph/event` | the same |
| parameters | `max_vch`, `max_channels`, `latency_debug` | the same |
| exports | 47 | the 47, plus `em_function_init`/`em_function_cleanup` |

The vendor App does not open `/dev/em`; user space reaches em through
`/dev/vpd` (open_vpd). Verdict: **same ABI**, shared as is.

Kernel 4.9: `tasklet_setup()` (5.9) comes from `drivers/common/kcompat`.

Tested in qemu-bench's `nt98323` with `tests/em_selftest` (NA51103's
self test, two test entities through usr_proc and gs-style jobs: 183
checks, 0 failed) and through `tools/vpd68`.
