# open_usr_proc (NA51068)

Replaces `hdal/kflow_common/usr/usr_proc.ko` (v2.13; v2.4 on AHB88N04R-LM):
user-triggered jobs into em. The code is NA51103's, unchanged (one-line
wrappers of `../../na51103/usr_proc/`, see [its README](../../na51103/usr_proc/README.md)).

`/dev/usr_proc` has no ioctls; `/proc/videograph/user_trigger_log_level`,
no parameters, the same 17 exports. The user-trigger structures the App
passes go through `/dev/vpd`, where open_vpd's NA51068 front converts them
(see [../vpd/README.md](../vpd/README.md)); the kernel-side structures
(`usr_param_vpe_t`, `usr_*_cb_info` ...) are internal to the open modules.
Verdict: **same ABI** at its own interfaces.

Load it after open_ms and open_em (vg_boot.sh loads it after gs).
