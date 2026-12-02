#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# On-target smoke test: load every open_*.ko in the order of the vendor load
# scripts (Load_NT98331, loadpublic), poke their devices and /proc files with
# the vendor tools and ours, and unload them again. Run as root from a
# directory holding the modules and, under bin/, the tools from tools/ plus
# the stock firmware's XmGpio and XmDemux:  qemu-smoke.sh [dir]
cd "${1:-/mods}"
export LD_LIBRARY_PATH=/lib:/usr/lib
x() { echo "+ $*"; "$@"; echo "  rc=$?"; }
# HDAL core, in Load_NT98331's order
x insmod open_kwrap.ko
x insmod open_kdrv_hwcopy.ko
x insmod open_nvt_dmasys.ko
x insmod open_nvt_drv_sys.ko
x insmod open_log.ko log_ksize=64 crash_notify=/mnt/mtd/crash.sh
echo /var > /proc/videograph/dumplog; echo "dumplog write rc=$?"
x insmod open_usr_proc.ko
x insmod open_ddr_arb.ko
echo w dy_pri 5 1 0 > /proc/nvt_drv_sys/dram_info; echo "dram_info write rc=$?"
cat /proc/nvt_drv_sys/dram_info
# Xiongmai drivers, in loadpublic's order
for m in XmCommon XmDemux XmGpio XmGpioI2c; do x insmod open_$m.ko; done
x insmod open_XmE2prom.ko g_aSCL=2,20 g_aSDA=2,21
x insmod open_XmPse.ko
x insmod open_XmLT8612C.ko
x insmod open_mtprealloc.ko
x insmod open_XmDs18b20.ko
cat /proc/modules
ls -l /dev | grep -E "nvt_vos|log_vg|dma_util|usr_proc|xm_|at24|XmDs|pse|lt86"
ls /proc/videograph /proc/hdal /proc/nvt_vos /proc/kdrv_hwcopy 2>&1
cat /proc/hdal/version
x bin/nvt_vos
x bin/log_vg printm hello-from-user
x bin/log_vg
x bin/dma_util test 0x9600000 0x10000
x bin/dma_util set 0x9600000 0x1000 0x5a5a5a5a
x bin/XmGpio print
x bin/xm_gpio_test selftest 3 15
x bin/XmDemux print
x bin/xm_e2prom dump
x bin/xm_pse info
cat /proc/pseinfo
echo t > /proc/nvt_jiffies/nvt_jiffies_cmd; echo "jiffies test rc=$?"
for m in XmDs18b20 mtprealloc XmLT8612C XmPse XmE2prom XmGpioI2c XmGpio XmDemux XmCommon ddr_arb usr_proc log nvt_drv_sys nvt_dmasys kdrv_hwcopy kwrap; do x rmmod open_$m; done
dmesg | grep -i -E "oops|bug|warn|unable|fault"
