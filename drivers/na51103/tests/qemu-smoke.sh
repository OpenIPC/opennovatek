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
# decoders (Load_NT98332's order); h26xdec_selftest.ko (make selftest)
# decodes H.264 / H.265 streams through open_h26xdec and checks them against
# ffmpeg (qemu-bench's nvt-h26xdec with -global nvt-h26xdec.hevc-16x2=on)
x insmod open_kdrv_jpgdec.ko
x insmod open_h26xdec.ko h26xd_max_width=5120 h26xd_max_height=4096 max_total_cam_ch=32 h264_max_support_sps=2
x insmod open_kflow_videodec.ko
if [ -f h26xdec_selftest.ko ]; then
	x insmod h26xdec_selftest.ko; dmesg | grep "h26xdec_selftest:"
	dmesg | grep -q "h26xdec_selftest: PASS" || { echo "h26xdec_selftest failed"; fails=$((fails + 1)); }
fi
# video process, OSG and 2D engines, in Load_NT98331's order
x insmod open_kdrv_vpe.ko
x insmod open_kflow_vpe.ko mod_init=1 max_chip_num=1 max_eng_num=1 max_minor_num=255 max_total_cam_ch=18 sw_bal_mode=1
# kdrv_dei/kflow_dei: DVR (AHB) board only
if [ -d /sys/bus/platform/devices/f0610000.dei ]; then
x insmod open_kdrv_dei.ko sw_bal_mode=1
x insmod open_kflow_dei.ko max_chip_num=1 max_eng_num=1 max_minor_num=255 max_total_cam_ch=2
fi
x insmod open_kdrv_osg.ko
x insmod open_kflow_osg.ko max_pattern_width=1280 max_pattern_width=48 max_win=4
x insmod open_kdrv_ssca.ko
x insmod open_kdrv_age.ko
x insmod open_kflow_gfx.ko
x cat /proc/kdrv_osg/info
x cat /proc/videograph/kflow_osg/dump_info
x cat /proc/videograph/kflow_gfx/ver
x bin/vpe_ioctl
x bin/osg_test
x bin/gfx_test all
x bin/gfx_test pixels
[ -d /sys/bus/platform/devices/f0610000.dei ] && x bin/dei_ioctl
for s in vpe osg dei; do
	[ -f ${s}_selftest.ko ] || continue
	[ $s = dei ] && [ ! -d /sys/bus/platform/devices/f0610000.dei ] && continue
	a=; [ $s = vpe ] && a=model_columns=1	# qemu-bench's column model checks a 2-column scale
	x insmod ${s}_selftest.ko $a && dmesg | grep "${s}_selftest:"
	x rmmod ${s}_selftest
done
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
ls -l /dev | grep -E "kdrv_|kflow_|nvt_vos|log_vg|dma_util|usr_proc| em$| ms$|xm_|at24|XmDs|pse|lt86"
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
# capture (AHB80N04R-MH-V3), as Load_NT98331 loads it; after em_selftest,
# whose test capture entity holds TYPE_CAPTURE. In qemu-bench's nt98331
# the nvt-vcap316 model captures a test pattern; vcap_selftest.ko puts
# capture jobs through em and checks the frames.
if [ -f open_vcap316_common.ko ]; then
	x insmod open_vcap316_common.ko vi_dup=0
	x insmod open_vcap316_host0.ko sync_time_div=90 ts_sync_time=300
	w "1 4 0 0 3 58" /proc/vcap316/vcap0/scaler_rule
	w "4 4 0 0 15 34" /proc/vcap316/vcap0/scaler_rule
	x cat /proc/vcap316/version
	x cat /proc/vcap316/vcap0/scaler_rule
	x bin/vcap_ioctl info
	x bin/vcap_ioctl vi 1
	x bin/vcap_ioctl host
	w 1 /proc/videograph/vcap0/repeat_dummy
	[ -f vcap_selftest.ko ] && x insmod vcap_selftest.ko updummy=1 && dmesg | grep "vcap_selftest:" && x rmmod vcap_selftest
	w 0 /proc/videograph/vcap0/repeat_dummy
	if [ -f vcap_selftest.ko ]; then
		x insmod vcap_selftest.ko fatal=1
		w 99 /proc/vcap316/vcap0/vcap0.0/dbg_mode
		x grep "Fatal reset: 1" /proc/vcap316/vcap0/vcap0.0/diagnostic/global
		x rmmod vcap_selftest
		x sh -c 'dmesg | grep "vcap_selftest: after fatal reset: ok"'
	fi
	x cat /proc/videograph/vcap0/info
	x rmmod open_vcap316_host0
	x rmmod open_vcap316_common
	# normal mode: the device is built at probe from vi_mode
	x insmod open_vcap316_common.ko
	x insmod open_vcap316_host0.ko sys_mode=0 vi_mode=3,1
	x cat /proc/vcap316/vcap0/vcap0.0/status
	w 0 /proc/vcap316/vcap0/vcap0.0/diagnostic/channel
	x cat /proc/vcap316/vcap0/vcap0.0/diagnostic/channel
	w 1 /proc/vcap316/vcap0/vcap0.0/diagnostic/clear
	x rmmod open_vcap316_host0
	x rmmod open_vcap316_common
	# VI duplication: a twin VI serves paths 4..7
	x insmod open_vcap316_common.ko vi_dup=1
	x insmod open_vcap316_host0.ko
	[ -f vcap_selftest.ko ] && x insmod vcap_selftest.ko dup=1 && x rmmod vcap_selftest &&
		x sh -c 'dmesg | grep "vcap_selftest: vi_dup"'
	x rmmod open_vcap316_host0
	x rmmod open_vcap316_common
fi
# encoders (after em_selftest: its test JPEG entity is gone)
x insmod open_kdrv_jpg.ko jpeg_enc_max_chn=18 jpeg_dec_max_chn=8
x insmod open_kdrv_venc.ko h26x_enc_max_width=1920 h26x_enc_max_height=1920 max_total_cam_ch=10 h26x_enc_set_info_pool=0 h26xe_clk=285000000 h26xe_clk=380000000
[ -f jpg_selftest.ko ] && x insmod jpg_selftest.ko && dmesg | grep "jpg_selftest:" && x rmmod jpg_selftest
[ -f venc_selftest.ko ] && x insmod venc_selftest.ko && dmesg | grep "venc_selftest:" && x rmmod venc_selftest
x insmod open_nvt_vencrc.ko
x insmod open_kflow_videoenc.ko
x test -c /dev/videoenc
[ -f venc_e2e.ko ] && x insmod venc_e2e.ko && dmesg | grep "venc_e2e:" && x rmmod venc_e2e
x bin/videoenc test
x cat /proc/kdrv_venc/info
x cat /proc/kdrv_jpeg/job
x cat /proc/vencrc/info
x cat /proc/videograph/kflow_videoenc/h26x_job
for m in kflow_videoenc nvt_vencrc kdrv_venc kdrv_jpg; do x rmmod open_$m; done
[ -f h26xdec_selftest.ko ] && x rmmod h26xdec_selftest
for m in kflow_videodec h26xdec kdrv_jpgdec; do x rmmod open_$m; done
grep -q "^open_kflow_dei " /proc/modules && x rmmod open_kflow_dei && x rmmod open_kdrv_dei
for m in kflow_gfx kdrv_age kdrv_ssca kflow_osg kdrv_osg kflow_vpe kdrv_vpe; do x rmmod open_$m; done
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
