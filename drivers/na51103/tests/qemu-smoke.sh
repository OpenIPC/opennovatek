#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# On-target smoke test: load every open_*.ko in the order of the vendor load
# scripts (Load_NT98331, loadpublic), poke their devices and /proc files with
# the vendor tools and ours, and unload them again. Run as root from a
# directory holding the modules and, under bin/, the tools from tools/ plus
# the stock firmware's XmGpio and XmDemux:  qemu-smoke.sh [dir]
# If em_selftest.ko (make selftest) is there, it runs open_em's job flow
# through two test entities and usr_proc; vendor .ko's found under vendor/
# are tried last, not counted (4.19 builds: expected to be refused).
# Exits non-zero if a step fails or the kernel log shows a warning.
cd "${1:-/mods}" || exit 1
export LD_LIBRARY_PATH=/lib:/usr/lib
fails=0
# x: must succeed. t: needs a chip or GPIO read-back QEMU does not model,
# so its status is shown but not counted.
x() { echo "+ $*"; "$@"; rc=$?; echo "  rc=$rc"; [ $rc -eq 0 ] || fails=$((fails + 1)); return $rc; }
t() { echo "+ $*"; "$@"; echo "  rc=$? (not counted)"; }
w() { echo "+ echo $1 > $2"; echo "$1" > "$2"; rc=$?; echo "  rc=$rc"; [ $rc -eq 0 ] || fails=$((fails + 1)); }
# HDAL core, in Load_NT98331's order
x insmod open_kwrap.ko
x insmod open_kdrv_hwcopy.ko
x insmod open_nvt_dmasys.ko
x insmod open_nvt_drv_sys.ko
x insmod open_log.ko log_ksize=64 crash_notify=/mnt/mtd/crash.sh
w /var /proc/videograph/dumplog
x insmod open_ms.ko max_channels=4
x insmod open_em.ko max_channels=4
x insmod open_gs.ko max_channels=4 preset_frame_width=0 preset_frame_height=0
x insmod open_usr_proc.ko
[ -f em_selftest.ko ] && x insmod em_selftest.ko && dmesg | grep "em_selftest:"
x insmod open_vpd.ko quiet=1 max_channels=16
x test -c /dev/vpd
x bin/vpd all
x bin/vpd mem
# a capture -> jpeg graph through /dev/vpd over em_selftest's test entities
[ -f em_selftest.ko ] && x bin/vpd cap
x insmod open_ddr_arb.ko
w "w dy_pri 5 1 0" /proc/nvt_drv_sys/dram_info
x cat /proc/nvt_drv_sys/dram_info
# Xiongmai drivers, in loadpublic's order
for m in XmCommon XmDemux XmGpio XmGpioI2c; do x insmod open_$m.ko; done
x insmod open_XmE2prom.ko g_aSCL=2,20 g_aSDA=2,21
x insmod open_XmPse.ko
x insmod open_XmLT8612C.ko
x insmod open_mtprealloc.ko
x insmod open_XmDs18b20.ko
cat /proc/modules
ls -l /dev | grep -E "nvt_vos|log_vg|dma_util|usr_proc| em$| ms$|xm_|at24|XmDs|pse|lt86"
ls /proc/videograph /proc/hdal /proc/nvt_vos /proc/kdrv_hwcopy 2>&1
x cat /proc/hdal/version
x cat /proc/videograph/em/entity
x cat /proc/videograph/em/user_process
x cat /proc/videograph/em/buffer_alloc
x cat /proc/videograph/event
w 1 /proc/videograph/em/dbglevel
x cat /proc/videograph/ms/cache
x cat /proc/videograph/ms/ver
x cat /proc/videograph/graph
x test -c /dev/gs
x test -c /dev/em
x test -c /dev/ms
x bin/nvt_vos
x bin/log_vg printm hello-from-user
x bin/log_vg
x bin/dma_util test 0x9600000 0x10000
x bin/dma_util set 0x9600000 0x1000 0x5a5a5a5a
x bin/XmGpio print
t bin/xm_gpio_test selftest 3 15
x bin/XmDemux print
t bin/xm_e2prom dump
t bin/xm_pse info
t cat /proc/pseinfo
w t /proc/nvt_jiffies/nvt_jiffies_cmd
x rmmod open_vpd
[ -f em_selftest.ko ] && x rmmod em_selftest
for m in XmDs18b20 mtprealloc XmLT8612C XmPse XmE2prom XmGpioI2c XmGpio XmDemux XmCommon ddr_arb usr_proc gs em ms log nvt_drv_sys nvt_dmasys kdrv_hwcopy kwrap; do x rmmod open_$m; done
# what the kernel prints for real problems ("default", "warnning" in
# ordinary boot messages are not)
if dmesg | grep -E "Oops|BUG:|WARNING:|Unable to handle|Internal error|Call trace|refcount_t|list_(add|del) corruption"; then
	echo "kernel log has warnings"
	fails=$((fails + 1))
fi
# stock modules that sit on em/ms: built for 4.19.148, so 5.10 refuses them
for f in vendor/*.ko; do [ -f "$f" ] && t insmod "$f"; done
echo "failed steps: $fails"
[ $fails -eq 0 ]
