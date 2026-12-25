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
# The media steps need qemu-bench's NA51103 models (branch na51103-hdal-models)
# and, for h26xdec_selftest's H.265 checks, -global nvt-h26xdec.hevc-16x2=on.
# venc_selftest / venc_e2e log their coded pictures ("bs" lines): on the
# host, venc_psnr.py <console log> decodes them against their source
# (real pictures need qemu-bench built with x264 / x265).
# Order constraints: em_selftest's test capture/JPEG entities hold their types,
# so capture and the encoders come after it is removed; jpg_selftest and
# venc_selftest run before open_kflow_videoenc (kdrv_jpg's callback is global).
cd "${1:-/mods}" || exit 1
export LD_LIBRARY_PATH=/lib:/usr/lib
fails=0
# x: must succeed. t: needs a chip or GPIO read-back QEMU does not model,
# so its status is shown but not counted.
x() { echo "+ $*"; "$@"; rc=$?; echo "  rc=$rc"; [ $rc -eq 0 ] || fails=$((fails + 1)); return $rc; }
t() { echo "+ $*"; "$@"; echo "  rc=$? (not counted)"; }
w() { echo "+ echo $1 > $2"; echo "$1" > "$2"; rc=$?; echo "  rc=$rc"; [ $rc -eq 0 ] || fails=$((fails + 1)); }
# nd: a driver for a chip the board does not fit -- it must refuse to load
# with -ENODEV, as on the real boards.
nd() { echo "+ $*"; out=$("$@" 2>&1); rc=$?; [ -n "$out" ] && echo "$out"; echo "  rc=$rc (want ENODEV)"
	case "$out" in *"No such device"*) [ $rc -ne 0 ] && return 0 ;; esac; fails=$((fails + 1)); return 1; }
# o: a driver for a chip only some boards fit (or none: XmLT8612C, which
# the firmware never loads) -- it loads, or refuses with -ENODEV when the
# board (qemu-bench's board= defaults) has no such chip; either passes.
o() { echo "+ $*"; out=$("$@" 2>&1); rc=$?; [ -n "$out" ] && echo "$out"; echo "  rc=$rc"
	[ $rc -eq 0 ] && return 0
	case "$out" in *"No such device"*) echo "  (no chip on this board)"; return 0 ;; esac
	fails=$((fails + 1)); return 1; }
# vcap_selftest's source: on the AHB80N04R-MH-V3 the AHD receiver
# (qemu-bench's nt98331 wires an NVP6158C on I2C 1, its port n on VI n),
# programmed by the selftest; on the NVRs the BT.1120 pair
case "$(cat /proc/device-tree/model 2>/dev/null)" in
*AHB*)	vst="ahd=1 ahd_bus=1 ahd_port=0";;
*)	vst=;;
esac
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
# display: the encoders, LCD310, LCD210 (Load_NT98331's order and parameters)
x insmod open_lcd_codec.ko
x insmod open_nvt_tve100.ko vga_dac_skip_ctrl=1 hotplug_enable=0
x insmod open_nvt_hdmi20.ko
x insmod open_flcd300-common.ko vga_dac_bootlogo=1
x insmod open_flcd300-drv.ko
x insmod open_flcd300-pip.ko gui_ddr=0 suspend_state=1
x insmod open_flcd200-common.ko
x insmod open_flcd200-drv.ko
x insmod open_flcd200-pip.ko gui_ddr=0 suspend_state=1
# audio
x insmod open_nvt_audio.ko
x insmod open_kflow_audio.ko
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
	a=; [ $s = vpe ] && a="model_columns=1 pixels=1"	# qemu-bench's model: a 2-column scale, rotation, masks, filters
	[ $s = dei ] && a="pixels=1"	# qemu-bench's model deinterlaces
	x insmod ${s}_selftest.ko $a && dmesg | grep "${s}_selftest:"
	x rmmod ${s}_selftest
done
x insmod open_ddr_arb.ko
w "w dy_pri 5 1 0" /proc/nvt_drv_sys/dram_info
x cat /proc/nvt_drv_sys/dram_info
# Xiongmai drivers, in loadpublic's order
for m in XmCommon XmDemux XmGpio XmGpioI2c; do x insmod open_$m.ko; done
x insmod open_XmVideo.ko g_aResetGpio=2,26 g_I2C=1
# loadpublic loads XmE2prom on both boards, which fit no EEPROM (the
# hardware ID is the crypto HWID in the SPI NOR): no chip, no module
nd insmod open_XmE2prom.ko g_aSCL=2,20 g_aSDA=2,21
x test ! -e /dev/at24c16
o insmod open_XmPse.ko
o insmod open_XmLT8612C.ko
x insmod open_mtprealloc.ko
x insmod open_XmDs18b20.ko
cat /proc/modules
ls -l /dev | grep -E "kdrv_|kflow_|nvt_vos|log_vg|dma_util|usr_proc| em$| ms$|xm_|at24|XmDs|pse|lt86|fvideodev|hdal_lcd|hdmi20|tve100|fb[0-9]"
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
if [ -c /dev/xm_pse ]; then
	# XmLT8612C (refused above: no LT8619C) shares XmPse's GPIO2_8/GPIO2_9
	# bus; its cancel must leave the bus to XmPse. The reset makes the
	# thread read the revision again (0xffff: the chip did not answer).
	x bin/xm_pse rd 0xe8 1 3 2
	x bin/xm_pse reset
	sleep 3
	x sh -c 'v=$(bin/xm_pse info) && echo "$v" && case "$v" in hwRev:0xffff*) exit 1;; esac'
else
	t bin/xm_pse info
fi
t cat /proc/pseinfo
w t /proc/nvt_jiffies/nvt_jiffies_cmd
# display
x test -c /dev/hdal_lcd300_0
x test -c /dev/hdmi20
x test -c /dev/tve100
x test -c /dev/hdal_lcd200_0
x cat /proc/flcd_codec/codec_reg_info
x bin/flcd300 hdal
x bin/flcd300 edid
# HDMI hotplug: hdmi_selftest has the host plug monitors in, swap and pull
# them out ("=== qom /machine/hdmi ..." lines, run by qemu-shots.py on
# qemu-bench's nvt-hdmi) and checks what open_nvt_hdmi20 makes of it
hdmi_st() {
	[ -f hdmi_selftest.ko ] || return 0
	x insmod hdmi_selftest.ko && dmesg | grep "hdmi_selftest:" && x rmmod hdmi_selftest
	dmesg | grep -q "hdmi_selftest: 0 failures" || { echo "hdmi_selftest failed"; fails=$((fails + 1)); }
	x cat /proc/flcd_codec/hdmi20
	x sh -c 'grep -q "^unplugs [2-9]" /proc/flcd_codec/hdmi20'
}
if [ -e /proc/fb ]; then	# kernels with CONFIG_FB (the nt98331 / nt98332 ones since firmware #3068)
	# the framebuffers come with the HDAL's SET_MP_INIT (suspend_state=1), as
	# the App does it: 1080p desktop, HDMI 1080p60, the planes' memory past
	# the kernel's
	x test ! -e /dev/fb1
	x bin/lcd300mp init 8 14 0x0c000000 0x0d000000
	x test -c /dev/fb1
	x bin/flcd300 mode 8 14 /dev/fb1
	x bin/flcd300 selftest /dev/fb1
	x bin/flcd300 bars /dev/fb1
	if [ -f flcd300_selftest.ko ]; then
		x insmod flcd300_selftest.ko hold_ms=200 && dmesg | grep "flcd300_selftest:" &&
			x rmmod flcd300_selftest
		dmesg | grep -q "flcd300_selftest: 0 failures" || { echo "flcd300_selftest failed"; fails=$((fails + 1)); }
	fi
	hdmi_st			# with the 1080p60 mode up: the transmitter restarts
	# the hardware cursor at (100, 100) on the 1080p screen (qemu-shots.py
	# checks "hdcursor"); the colour blocks are flcd300_selftest's
	x bin/flcd300 cursor 100 100 1500 /dev/fb1
	x cat /proc/flcd300/ygamma
	w "0 20" /proc/flcd300/brightness
	x sh -c 'grep -q "Plane0, current brightness value is 20" /proc/flcd300/brightness'
	w "0 0" /proc/flcd300/brightness
	x bin/lcd300mp uninit
	x test ! -e /dev/fb1
else
	hdmi_st
fi
x cat /proc/flcd300/lcdc_state
x cat /proc/flcd300/pip
x cat /proc/flcd_codec/hdmi20
x bin/flcd200 init 0
x bin/flcd200 info
x cat /proc/flcd200/statistic
# CVBS: GUI bars on plane 1 (kernels with framebuffers) over the
# selftest's video bars; it prints "=== shot cvbs" while they are up
# (qemu-shots.py checks the screendump)
if [ -e /proc/fb ]; then
	x bin/flcd200 bars && echo "=== cvbs gui"
fi
if [ -f flcd200_selftest.ko ]; then
	x insmod flcd200_selftest.ko && dmesg | grep "flcd200_selftest:" && x rmmod flcd200_selftest
	dmesg | grep -q "flcd200_selftest: 0 failures" || { echo "flcd200_selftest failed"; fails=$((fails + 1)); }
fi
# LCD210's colour management (the vendor's proc files) and hardware cursor:
# brightness +60 over the GUI bars ("=== shot cvbsiq"), the cursor at
# (100, 100) ("cvbscursor"); qemu-shots.py checks both
if [ -e /proc/fb ]; then
	x cat /proc/flcd200/saturation
	w 60 /proc/flcd200/brightness
	x sh -c 'grep -q "value is 60" /proc/flcd200/brightness'
	echo "=== shot cvbsiq"
	sleep 2
	w 0 /proc/flcd200/brightness
	x bin/flcd200 cursor 100 100 1500
fi
# LCD310's write-back mirrored on LCD210 (the vendor's HD -> CVBS copy):
# wb_selftest prints "=== shot cvbswb" while the CVBS output shows it
if [ -f wb_selftest.ko ]; then
	x insmod wb_selftest.ko && dmesg | grep "wb_selftest:" && x rmmod wb_selftest
fi
# audio
x test -c /dev/kflow_audioio
x cat /proc/nvt_audio/dump_dts
x cat /proc/videograph/kflow_audioio/param
# the I2S port the board tree enables: 1 on the AHB80N04R-MH-V3 (the AHD
# receiver's 16-channel TDM), 0 on the NBD80N32RA-KL-V3 (the ES8310, 2 ch)
au=$(awk '$1 == "RX" && $5 != 0 { sub(":", "", $3); print $3; exit }' /proc/videograph/kflow_audioio/param)
au=${au:-1}
echo "audio port $au"
x bin/kflow_audioio test $au $au
# au_selftest: grab and render jobs, then the TX loopback (record dev
# 4 + port, open only while the port's RX is) getting back what a render
# job on TX1 and on TX2 (playback dev 5 + port) played
if [ -f au_selftest.ko ]; then
	x bin/kflow_audioio open rx $au; x bin/kflow_audioio open tx $au
	x bin/kflow_audioio open lb $au; x bin/kflow_audioio open tx2 $au
	x insmod au_selftest.ko rec_dev=$au play_dev=$au lb_dev=$((au + 4)) tx2_dev=$((au + 5)) &&
		dmesg | grep "au_selftest:"; x rmmod au_selftest
	x bin/kflow_audioio close tx2 $au; x bin/kflow_audioio close lb $au
	x bin/kflow_audioio close tx $au; x bin/kflow_audioio close rx $au
fi
x cat /proc/nvt_audio/dump_ch_cfg
# live sound from the 8 kHz port to the HDMI port's 48 kHz, up-sampled: with
# qemu-boot.sh's AUDIO_OUT / AUDIO_TONE the host checks the tone in what
# the HDMI port played (the "=== audio-out" line names the DAI and rate, /2:
# the port's stereo frames)
if [ "$(awk '$1 == "TX" && $3 == "4:" { print $5 }' /proc/videograph/kflow_audioio/param)" = 48000 ] &&
   [ "$(awk -v d="$au:" '$1 == "RX" && $3 == d { print $5 }' /proc/videograph/kflow_audioio/param)" = 8000 ]; then
	x bin/kflow_audioio live $au 0 4 on
	sleep 2
	x bin/kflow_audioio status tx 4
	x bin/kflow_audioio live $au 0 4 off
	echo "=== audio-out 4 48000/2"		# stereo frames, left = right
fi
# video input chips
x test -c /dev/fvideodev
x bin/xm_video selftest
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
	[ -f vcap_selftest.ko ] && x insmod vcap_selftest.ko updummy=1 $vst && dmesg | grep "vcap_selftest:" && x rmmod vcap_selftest
	w 0 /proc/videograph/vcap0/repeat_dummy
	if [ -f vcap_selftest.ko ]; then
		x insmod vcap_selftest.ko fatal=1 $vst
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
	[ -f vcap_selftest.ko ] && x insmod vcap_selftest.ko dup=1 $vst && x rmmod vcap_selftest &&
		x sh -c 'dmesg | grep "vcap_selftest: vi_dup"'
	x rmmod open_vcap316_host0
	x rmmod open_vcap316_common
fi
# encoders (after em_selftest: its test JPEG entity is gone)
x insmod open_kdrv_jpg.ko jpeg_enc_max_chn=18 jpeg_dec_max_chn=8
x insmod open_kdrv_venc.ko h26x_enc_max_width=1920 h26x_enc_max_height=1920 max_total_cam_ch=10 h26x_enc_set_info_pool=0 h26xe_clk=285000000 h26xe_clk=380000000
[ -f jpg_selftest.ko ] && x insmod jpg_selftest.ko && dmesg | grep "jpg_selftest:" && x rmmod jpg_selftest
# a decoded JPEG on the HD screen, the vendor's user playback (usr_proc's
# decode and VPE triggers): "=== shot jpegview" (qemu-shots.py checks it)
if [ -f jpgview_selftest.ko ]; then
	x insmod jpgview_selftest.ko && dmesg | grep "jpgview_selftest:" && x rmmod jpgview_selftest
	dmesg | grep -q "jpgview_selftest: 0 failures" || { echo "jpgview_selftest failed"; fails=$((fails + 1)); }
fi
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
for m in kflow_videoenc nvt_vencrc kdrv_venc; do x rmmod open_$m; done
# the AI ABI (Load_NT98331's kdrv_ai, kflow_ai): versions, a network
# opened and run once, which comes back failed (no NPU engine)
x insmod open_kdrv_ai.ko
x insmod open_kflow_ai.ko
x bin/kflow_ai
x cat /proc/kflow_ai_net/info
x cat /proc/kdrv_ai/info
for m in kflow_ai kdrv_ai; do x rmmod open_$m; done
[ -f h26xdec_selftest.ko ] && x rmmod h26xdec_selftest
for m in kflow_videodec h26xdec kdrv_jpgdec kdrv_jpg; do x rmmod open_$m; done
grep -q "^open_kflow_dei " /proc/modules && x rmmod open_kflow_dei && x rmmod open_kdrv_dei
for m in kflow_gfx kdrv_age kdrv_ssca kflow_osg kdrv_osg kflow_vpe kdrv_vpe; do x rmmod open_$m; done
for m in XmLT8612C XmPse; do grep -q "^open_$m " /proc/modules && x rmmod open_$m; done
for m in XmDs18b20 mtprealloc XmVideo XmGpioI2c XmGpio XmDemux XmCommon ddr_arb usr_proc \
	 kflow_audio nvt_audio flcd200-pip flcd200-drv flcd200-common flcd300-pip flcd300-drv \
	 flcd300-common nvt_hdmi20 nvt_tve100 lcd_codec gs em ms log nvt_drv_sys nvt_dmasys kdrv_hwcopy kwrap; do
	x rmmod open_$m
done
# CVBS plug detection (the boards load nvt_tve100 with it off): the LCD210
# stack again with hotplug_enable=1 and a short tick; the TV the model has
# on the cable is found, the host pulls it out and puts it back ("=== qom"
# lines, qemu-shots.py)
w8() { n=0; while [ $n -lt 20 ]; do [ "$(dmesg | grep -c "$1")" -ge "$2" ] && return 0; sleep 1; n=$((n + 1)); done; return 1; }
cvbs_plug() {
	for m in kwrap kdrv_hwcopy nvt_dmasys nvt_drv_sys log ms em lcd_codec; do x insmod open_$m.ko || return; done
	x insmod open_nvt_tve100.ko hotplug_enable=1 cvbs_time_intvl=20
	for m in flcd200-common flcd200-drv; do x insmod open_$m.ko; done
	x insmod open_flcd200-pip.ko gui_ddr=0 suspend_state=1
	x bin/flcd200 init 0
	x w8 "CVBS DETECT PLUG IN" 1
	echo "=== qom /machine/tve100 cvbs-plugged off"
	x w8 "CVBS DETECT PLUG OUT" 1
	echo "=== qom /machine/tve100 cvbs-plugged on"
	x w8 "CVBS DETECT PLUG IN" 2
	x bin/flcd200 uninit
	for m in flcd200-pip flcd200-drv flcd200-common nvt_tve100 lcd_codec em ms log nvt_drv_sys nvt_dmasys kdrv_hwcopy kwrap; do
		x rmmod open_$m
	done
}
cvbs_plug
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
