# NA51068 (NT98321, NT98323): HDAL kernel modules

The NT9832x Linux SDK v1.02.024 ships its media drivers (HDAL `k_driver`,
`k_flow`, VOS `kwrap`) **only as compiled objects**: no `.c` for any of
them. Nothing here is a source for them. What is here links those objects
into modules for another build of the SDK's kernel, as OpenIPC/firmware's
`novatek-osdrv-nt9832x` package ships them, and checks that the kernel can
take them.

| File | What |
|---|---|
| `relink.sh` | the SDK's objects, the kernel tree and build dir in; stripped `.ko` out |
| `stage.py`, `print.mk` | read each SDK module Makefile's object list (in kbuild mode, `CONFIG_NVT_IVOT_PLAT_NA51068=y`) and copy the objects with a Kbuild of ours |
| `abi-check.sh`, `abi-check/abi.c` | compare `offsetof()`/`sizeof()` of 87 members of the structures drivers use between two kernel build trees |

    CROSS_COMPILE=arm-openipc-linux-musleabihf- \
        ./relink.sh na51068_linux_sdk linux build-nt98323 out

## The kernel config matters

The objects were compiled against `na51068_evb_defconfig_nor_release`.
Nothing checks layouts at load time (no `MODVERSIONS`; the vermagic is
only `4.9.118 SMP preempt mod_unload ARMv7 p2v8`), so a kernel config that
moves a field loads the modules and then reads the wrong memory. OpenIPC's
trimmed config had dropped `CGROUPS` and the group scheduler (they shift
`task_struct` from `se` on: `pid` by 16 bytes), `MEMCG`, `CPUSETS`,
`BLK_CGROUP`/`CGROUP_WRITEBACK`, `PERF_EVENTS`, `SCHED_AUTOGROUP`, `QUOTA`
and `FS_POSIX_ACL` (`inode.i_private` by 24). With those back,
`abi-check.sh` reports the same layout as the SDK's config.

The display modules also need `cfb_fillrect`/`cfb_copyarea`/`cfb_imageblit`
in the kernel (`FB_SIMPLE` selects them).

## The modules

40 link (`kwrap`, `nvtmem`, `nvt_dmasys`, `log`, `ms`, `em`, `gs`, `vpd`,
`usr_proc`, `lcd_codec`, `nvt_tve100`, `nvt_hdmi20`, `flcd300-common/-pip`
(LCD310), `flcd200-common/-pip` (LCD210), `vpe321_drv`, `kflow_vpe`,
`dei321_drv`, `kflow_di`, `vcap316_common/_host0`, `h26xenc`,
`kflow_videoenc`, `h26xdec`, `kflow_videodec`, `kdrv_jpg`, `kdrv_osg`,
`kflow_osg`, `gm2d`, `nvt_audio`, `kflow_audio`, `ddr_arb`, `kdrv_rpc`,
`nvt_ipc`, `nvt_busmon`, `kdrv_irdet`, `nvt_tse`, `drvdump`, `kdrv_fdt`).
`kdrv_fdt` declares no licence. The SDK's NVR product script loads
`nvt_vencrc`, which has no objects in the SDK.

Checked under qemu-bench `nt98323`: the NVR set of the SDK's
`hdal_product/NVR_8CH/vg_boot.sh`, 29 modules, loads in its order with its
parameters, no oops. Removing them does not work: `gm2d`'s remove oopses
in `ssca_clk_disable()` on a register window it has already unmapped.

The user-space side (`libhdal.so`, `libvos.so`, `libvendor_*.so`) is built
for uClibc (`libc.so.0`) and is not usable on a musl image.
