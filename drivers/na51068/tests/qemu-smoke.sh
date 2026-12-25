#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# On-target smoke test for the NA51068 open modules: load every open_*.ko in
# the order of the vendor's vg_boot.sh (AHB80N04R-MH, AHB80N16T-LM-V2,
# NBD80N32RA-KL) with its parameters, poke the devices and /proc files, run
# the selftest modules that are present, and unload everything again.
# Run as root from the directory holding the modules (tools under bin/):
#   qemu-smoke.sh [dir]
# Exits with the number of failed steps; a kernel warning or oops counts.
cd "${1:-/mods}" || exit 1
fails=0
# x: must succeed. t: needs hardware QEMU does not model; shown, not counted.
x() { echo "+ $*"; "$@"; rc=$?; echo "  rc=$rc"; [ $rc -eq 0 ] || fails=$((fails + 1)); return $rc; }
t() { echo "+ $*"; "$@"; echo "  rc=$? (not counted)"; }
w() { echo "+ echo $1 > $2"; echo "$1" > "$2"; rc=$?; echo "  rc=$rc"; [ $rc -eq 0 ] || fails=$((fails + 1)); }
have() { [ -f "open_$1.ko" ]; }
# the board, for its vg_boot.sh parameters: qemu-boot.sh's BOARD (the file
# board), else by the tree's chip (/nvt_info/BIN_NAME)
[ -f board ] && BOARD=$(cat board)
if [ -z "${BOARD:-}" ]; then
	case "$(tr -d '\0' < /proc/device-tree/nvt_info/BIN_NAME 2>/dev/null)" in
	FW98321*) BOARD=AHB80N04R-MH;;
	*) BOARD=AHB80N16T-LM-V2;;
	esac
fi
echo "board $BOARD"
# the board tree's HDAL media area (hdal-memory/media: base, size); the
# test buffers sit in its top 32 MiB
case "$BOARD" in
AHB88N04R-LM)	HB=$((0x05000000)); HS=$((0x03000000));;	# 128 MiB of DDR
AHB80N04R-MH)	HB=$((0x065c9000)); HS=$((0x09a37000));;	# 256 MiB
*)		HB=$((0x065c9000)); HS=$((0x19a37000));;	# 512 MiB (NT98323)
esac
TA=$((HB + HS - 0x2000000))
hx() { printf "0x%08x" "$1"; }
echo "hdal $(hx $HB) + $(hx $HS), test area $(hx $TA)"
# nd: a driver for a chip the board does not fit -- it must refuse to load
# with -ENODEV, as on the real boards.
nd() { echo "+ $*"; out=$("$@" 2>&1); rc=$?; [ -n "$out" ] && echo "$out"; echo "  rc=$rc (want ENODEV)"
	case "$out" in *"No such device"*) [ $rc -ne 0 ] && return 0 ;; esac; fails=$((fails + 1)); return 1; }
# vcap_selftest's source: on the AHB DVRs the first NVP6158C's BT.656 stream
# on XCAP0 (its I2C bus: fvideo's), on the NVR the BT.1120 pair
case "$BOARD" in
AHB80N16T-LM-V2)	vst="ahd=1 ahd_bus=0";;
AHB*)			vst="ahd=1 ahd_bus=1";;
*)			vst=;;
esac
loaded=
ld() { m=$1; shift; have "$m" || { echo "- open_$m.ko not built, skipped"; return 0; }
	x insmod "open_$m.ko" "$@" && loaded="open_$m $loaded"; }

# HDAL core, in vg_boot.sh's order
ld kwrap
ld nvt_dmasys
ld nvtmem
ld log log_ksize=64 crash_notify=/mnt/mtd/crash.sh
have log && w /var /proc/videograph/dumplog
ld ms max_channels=8
ld em max_channels=8
# display (group "out"): vg_boot.sh's lines; tve100 and hdmi20 first, the
# LCD commons import their platform_* calls
ld lcd_codec
ld nvt_tve100 hotplug_enable=0
ld nvt_hdmi20 hdmi_vid144_support=0 hotplug_enable=0
ld flcd300-common
ld flcd300-pip suspend_state=1
ld flcd200-common
ld flcd200-pip suspend_state=1

# video process, OSD and 2D (group vp), in vg_boot.sh's order with its
# parameters for the board (AHB80N16T-LM-V2's in DVR mode by default)
case "$BOARD" in
AHB80N04R-MH)
	VPE_P="max_minor_num=40 max_md_lv_num=8 max_total_cam_ch=32"; DI_P="max_minor_num=16"
	OSG_P="max_pattern_width=1280 max_pattern_height=48 max_minor_num=32 max_win=96";;
AHB88N04R-LM)	# no DEI321 and no GM2D on this board
	VPE_P="max_minor_num=40 max_md_lv_num=8 max_total_cam_ch=16"; DI_P=
	OSG_P="max_pattern_width=640 max_pattern_height=24 max_minor_num=16 max_win=64";;
NBD80N32RA-KL)
	VPE_P="max_minor_num=255 max_md_lv_num=0 max_total_cam_ch=64"; DI_P="max_minor_num=1"
	OSG_P="max_pattern_width=2560 max_pattern_height=96 max_minor_num=4 max_win=16";;
*)
	VPE_P="max_minor_num=64 max_md_lv_num=4 max_total_cam_ch=64"; DI_P="max_minor_num=32"
	OSG_P="max_pattern_width=2560 max_pattern_height=96 max_minor_num=32 max_win=128";;
esac
ld vpe321_drv
ld kflow_vpe mod_init=1 max_chip_num=1 max_eng_num=1 $VPE_P
if [ -n "$DI_P" ]; then
	ld dei321_drv
	ld kflow_di max_chip_num=1 max_eng_num=1 $DI_P
fi
ld kdrv_osg
ld kflow_osg $OSG_P
if [ -n "$DI_P" ]; then
	ld gm2d
	have gm2d && w 0 /proc/ssca/gating_en
fi

# audio (group "out"): the FTSSP010 ports and the em entities
ld nvt_audio
ld kflow_audio
ld drvdummy
ld drvdump
ld kdrv_fdt
ld nvt_busmon
ld nvt_tse
ld gs max_channels=8
ld usr_proc
# em_selftest (make selftest): two test entities (capture 0x10 engine 1,
# jpeg 0x33 minor 2) through em's job flows, via usr_proc and gs-style jobs
if [ -f em_selftest.ko ] && have usr_proc; then
	x insmod em_selftest.ko && loaded="em_selftest $loaded"
	dmesg | grep "em_selftest:"
	dmesg | grep -q "em_selftest: [0-9]* checks, 0 failed" || { echo "em_selftest failed"; fails=$((fails + 1)); }
fi
ld vpd quiet=0 max_channels=8
ld ddr_arb
ld kdrv_irdet
# board drivers (extdrv). vg_boot.sh loads at24c on every board, but none
# fits an EEPROM (the hardware ID is the crypto HWID in the SPI NOR): it
# must refuse to load with -ENODEV. open_rtc_BM and open_es8310 (NBD only)
# need qemu-bench's board chips (its novatek-board-chips models): not counted.
ldt() { m=$1; shift; have "$m" || return 0
	t insmod "open_$m.ko" "$@"; grep -q "^open_$m " /proc/modules && loaded="open_$m $loaded"; }
ld fvideo
have at24c && nd insmod open_at24c.ko
ldt rtc_BM
ldt es8310
ld mtprealloc7601Usta
# the encoders (group "enc"), vg_boot.sh's order and parameters.  The
# kdrv selftests run before open_kflow_videoenc: kdrv_jpg's callbacks are
# global, as the vendor's.  open_kflow_videoenc registers em's JPEG type,
# which em_selftest's test entity holds: it and venc_e2e (usr_proc, em, the
# flow, the drivers) come at the end, once em_selftest is out.
# A selftest fails its insmod when a check fails.
# Their coded pictures ("$t: bs" lines, venc_bs_dump.h) go out whole, for
# qemu-boot.sh's venc_psnr.py.
st() { t=$1; shift; [ -f "$t.ko" ] || return 0; x insmod "$t.ko" "$@"
	dmesg | grep "$t:" | grep -v "$t: bs " | tail -60; dmesg | grep "$t: bs "
	grep -q "^$t " /proc/modules && x rmmod "$t"; }
ld kdrv_jpg
st jpg68_selftest
ld h26xenc h26x_enc_max_width=3840 h26x_enc_max_height=2160 h26x_enc_max_chn=36 max_total_cam_ch=36
st venc_selftest
ld nvt_vencrc
st venc_selftest

# decoders (vg_boot.sh: kdrv_jpg, h26xdec, kflow_videodec; AHB80N16T-LM-V2's
# parameters). h26xdec_selftest.ko (make selftest) decodes H.264 / H.265
# streams through open_h26xdec and checks every picture against ffmpeg's
# (qemu-bench's nvt-h26xdec, na51068=on on nt98321 / nt98323)
ld h26xdec h26xd_max_width=3840 h26xd_max_height=2160 max_total_cam_ch=32 h265_max_support_vps=2 h265_max_support_sps=2
if [ -f h26xdec_selftest.ko ] && have h26xdec; then
	x insmod h26xdec_selftest.ko && loaded="h26xdec_selftest $loaded"
	dmesg | grep "h26xdec_selftest:"
	dmesg | grep -q "h26xdec_selftest: PASS" || { echo "h26xdec_selftest failed"; fails=$((fails + 1)); }
fi
if [ -f h26xdec68_selftest.ko ] && have h26xdec; then	# NA51068's reduced copy
	x insmod h26xdec68_selftest.ko && loaded="h26xdec68_selftest $loaded"
	dmesg | grep "h26xdec68_selftest:"
	dmesg | grep -q "h26xdec68_selftest: PASS" || { echo "h26xdec68_selftest failed"; fails=$((fails + 1)); }
fi
# kflow_videodec after the selftests: it sets open_h26xdec's callbacks last.
# Without a kdrv_jpg, the JPEG decoder interface is stubbed for vdec68_e2e.
if [ -f kdrv_jpg68_stub.ko ] && ! have kdrv_jpg; then
	x insmod kdrv_jpg68_stub.ko && loaded="kdrv_jpg68_stub $loaded"
fi
ld kflow_videodec
# usr_proc -> em -> open_kflow_videodec -> open_h26xdec (and the JPEG path), against ffmpeg
if [ -f vdec68_e2e.ko ] && have kflow_videodec && have usr_proc; then
	x insmod vdec68_e2e.ko && loaded="vdec68_e2e $loaded"
	dmesg | grep "vdec68_e2e:"
	dmesg | grep -q "vdec68_e2e: PASS" || { echo "vdec68_e2e failed"; fails=$((fails + 1)); }
fi
# a decoded JPEG on the HD screen, the vendor's user playback (usr_proc's
# decode and VPE triggers, the UV swap for the decoder's CbCr picture):
# "=== shot jpegview" (qemu-shots.py checks it)
# (JV_MODS: the modules it needs, the same list qemu-boot.sh expects the shot by)
JV_MODS="kdrv_jpg kflow_videodec usr_proc em kflow_vpe flcd300-common"
jv=1; for m in $JV_MODS; do have "$m" || jv=; done
if [ -f jpgview_selftest.ko ] && [ -n "$jv" ]; then
	x insmod jpgview_selftest.ko && dmesg | grep "jpgview_selftest:" && x rmmod jpgview_selftest
	dmesg | grep -q "jpgview_selftest: 0 failures" || { echo "jpgview_selftest failed"; fails=$((fails + 1)); }
fi
if have kflow_videodec; then	# the App's hardware spec query (0x90 bytes), the H.265 work buffer ioctls
	x test -c /dev/vdodec_ioctl
	x bin/vdodec68 spec
	x bin/vdodec68 cabac
	x cat /proc/videograph/kflow_videodec/engine_spec
	x cat /proc/videograph/kflow_videodec/chn
	x cat /proc/videograph/h26xd/param
	x cat /proc/videograph/h26xd/counter
	x cat /proc/videograph/h26xd/dbglevel
fi

echo "--- interfaces"
if have fvideo; then	# absent decoders read 0xff; unknown command and bad pointer fail
	x test -c /dev/fvideodev
	x bin/xm_video selftest
fi
have at24c && x test ! -e /dev/at24c16	# no EEPROM, no device
grep -q "^open_rtc_BM " /proc/modules && x test -c /dev/rtc_BM8563
grep -q "^open_es8310 " /proc/modules && x test -c /dev/ES8310dev
x test -c /dev/nvt_vos
x bin/nvt_vos
for f in /proc/nvt_vos /proc/videograph /proc/hdal /proc/nvtmem /proc/nvt_drv_sys; do
	[ -e $f ] && ls $f
done
have log && x cat /proc/hdal/version
have log && x bin/log_vg printm hello-from-user
have nvt_dmasys && x test -c /dev/dma_util
# FTDMAC030 memset and memcpy in the media area, checked through /dev/mem
have nvt_dmasys && x bin/dma_util test $(hx $((TA + 0x1e00000))) 0x10000
have nvt_dmasys && x bin/dma_util set $(hx $((TA + 0x1f00000))) 0x1000 0x5a5a5a5a
if have ddr_arb; then	# vg_boot.sh's commands, then the read-out must show them
	for c in "w pri 5 0" "w dynamic_pri 1 2" "w dynamic_pri 7 2" "w grant 0 2" "w grant 1 2" \
		"w grant 2 4" "w grant 3 2" "w grant 4 2" "w grant 5 2" "w grant 6 8" "w grant 7 2"; do
		w "$c" /proc/nvt_drv_sys/dram_info
	done
	x cat /proc/nvt_drv_sys/dram_info
	x grep -q "dy_pri  X    H    X    X    X    X    X    H" /proc/nvt_drv_sys/dram_info
	x grep -q "grant   2    2    4    2    2    2    8    2" /proc/nvt_drv_sys/dram_info
	x test -c /dev/nvt_ddr_arb0
	w "w monitor_start 0 40 2" /proc/nvt_drv_sys/dram_info
	w "w monitor_stop 0" /proc/nvt_drv_sys/dram_info
	w "w mon_start 6" /proc/nvt_drv_sys/dram_info
	w "w mon_stop 6" /proc/nvt_drv_sys/dram_info
	w "w start 0 10 1 10000000 100000" /proc/nvt_drv_sys/dram_protect
	w "w stop 0" /proc/nvt_drv_sys/dram_protect
	echo "w bogus 1" > /proc/nvt_drv_sys/dram_info 2>/dev/null && { echo "bogus command accepted"; fails=$((fails + 1)); }
fi
if have nvtmem; then	# the board tree's HDAL area and DDR map; a CMA buffer if the tree has CMA
	x test -c /dev/nvtmem0
	x cat /proc/nvtmem/dram_map
	x cat /proc/nvtmem/version
	x bin/nvtmem info
	x sh -c "bin/nvtmem info | grep -q 'hdal base $(hx $HB)'"
	t bin/nvtmem cma
fi
if have kdrv_irdet; then	# the App's sequence; qemu-bench's IR model gets frames over QMP only
	x test -c /dev/nvt_irdet0
	x cat /proc/irdet/help
	w "w ch 8" /proc/irdet/cmd
	x bin/irdet proto 0
	x bin/irdet regs
	x sh -c 'bin/irdet regs | grep -q "0x1c: 0x00000007"'
	x bin/irdet get
	x sh -c 'bin/irdet wait 100; [ $? -eq 3 ]'	# no frame: ETIME after 100 ms
	echo "w rt 9" > /proc/irdet/cmd 2>/dev/null && { echo "bad protocol accepted"; fails=$((fails + 1)); }
fi
if have h26xenc; then
	x cat /proc/kdrv_h26xe/info
	x cat /proc/kdrv_h26xe/engine
fi
have kdrv_jpg && x cat /proc/kdrv_jpg/cmd /proc/kdrv_jpg/swgating /proc/kdrv_jpg/utilization
# jpg68_selftest's decodes went through the engine (qemu-bench's jpg68 decodes)
[ -f jpg68_selftest.ko ] && have kdrv_jpg && x grep -q "([1-9][0-9]* by the engine)" /proc/kdrv_jpg/cmd
have nvt_vencrc && x cat /proc/vencrc/info
have drvdump && x cat /proc/nvt_info/drvdump/info
have nvt_busmon && x test -c /dev/nvt_busmon0
have nvt_busmon && x cat /proc/busmon/help
have nvt_busmon && w "r apbparse" /proc/busmon/cmd
have nvt_tse && x test -c /dev/nvt_drv_tse0
have nvt_tse && x cat /proc/nvt_tse/cmd
have nvt_tse && w "w dbglevel 1" /proc/nvt_tse/cmd
# the TS demuxer's data path (qemu-bench's nvt-tse): register read-back,
# then demux runs (block lists, adaptation fields, errors) checked byte for byte
have nvt_tse && w "w reg" /proc/nvt_tse/cmd
have nvt_tse && w "w demux" /proc/nvt_tse/cmd && dmesg | grep "tse: demux"
have em && x cat /proc/videograph/em/entity
have ms && x cat /proc/videograph/ms/ver
if have vpd; then	# the NA51068 user ABI (vpd68.h) through open_vpd/open_gs/open_ms
	x test -c /dev/vpd
	x test -c /dev/gs
	x test -c /dev/ms
	x bin/vpd68 all
	grep -q "^em_selftest " /proc/modules && x bin/vpd68 cap
	x cat /proc/videograph/graph
	x cat /proc/videograph/ms/cache
fi

# capture (open_vcap316_*): vg_boot.sh loads both without parameters after
# em and writes four scaler rules. qemu-bench's nt98321/nt98323 have the
# nvt-vcap316 model (na51068=on): vcap_selftest.ko puts capture jobs
# through em and checks the frames and motion detection. em_selftest's
# test capture entity would hold TYPE_CAPTURE: it goes first.
if have vcap316_common; then
	if grep -q "^em_selftest " /proc/modules; then
		x rmmod em_selftest
		loaded=$(echo "$loaded" | sed 's/em_selftest //')
	fi
	x insmod open_vcap316_common.ko
	x insmod open_vcap316_host0.ko
	for r in "1 4 0 0 3 58" "2 4 0 0 3 58" "3 4 0 0 7 50" "4 4 0 0 15 34"; do
		w "$r" /proc/vcap316/vcap0/scaler_rule
	done
	x cat /proc/vcap316/version
	x grep -q "Version : 0.2.12" /proc/vcap316/version
	x cat /proc/vcap316/vcap0/scaler_rule
	x test -c /dev/vcap0
	x bin/vcap_ioctl info
	x bin/vcap_ioctl vi 1
	x bin/vcap_ioctl host
	if [ -f vcap_selftest.ko ]; then
		w 1 /proc/videograph/vcap0/repeat_dummy
		x insmod vcap_selftest.ko updummy=1 $vst && x rmmod vcap_selftest
		dmesg | grep "vcap_selftest:"
		w 0 /proc/videograph/vcap0/repeat_dummy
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
	x cat /proc/vcap316/vcap0/vcap0.0/diagnostic/channel
	w 1 /proc/vcap316/vcap0/vcap0.0/diagnostic/clear
	x rmmod open_vcap316_host0
	x rmmod open_vcap316_common
	# VI duplication: a minor-5 job is captured by the twin VI's channel
	x insmod open_vcap316_common.ko vi_dup=1
	x insmod open_vcap316_host0.ko
	if [ -f vcap_selftest.ko ]; then
		x insmod vcap_selftest.ko dup=1 $vst && x rmmod vcap_selftest
		x sh -c 'dmesg | grep "vcap_selftest: vi_dup"'
	fi
	x rmmod open_vcap316_host0
	x rmmod open_vcap316_common
fi

if have kflow_videoenc; then
	grep -q "^em_selftest " /proc/modules && x rmmod em_selftest &&
		loaded=$(echo " $loaded " | sed 's/ em_selftest / /')
	ld kflow_videoenc
	x test -c /dev/videoenc
	x cat /proc/videograph/kflow_videoenc/engine_spec
	have usr_proc && st venc_e2e
fi

# display and audio (group "out")
if have flcd300-pip; then	# LCD310 + HDMI: qemu-bench's nvt-lcd300 (vtc), nvt-hdmi, EDID on I2C 3
	x test -c /dev/hdal_lcd300_0
	x test -c /dev/hdmi20
	x test ! -e /dev/fb1	# suspend_state=1: the framebuffers come with SET_MP_INIT
	x cat /proc/flcd_codec/codec_reg_info
	x bin/flcd300 hdal
	x bin/flcd300 edid
	x bin/lcd300mp init 8 14 $(hx $TA) $(hx $((TA + 0x1000000)))	# the App's SET_MP_INIT: 1080p, HDMI
	x test -c /dev/fb1
	x cat /proc/flcd300_cmn/vg_info
	x bin/flcd300 selftest /dev/fb1
	x bin/flcd300 bars /dev/fb1
	[ -f flcd300_selftest.ko ] && x insmod flcd300_selftest.ko hold_ms=200 &&
		dmesg | grep "flcd300_selftest:" && x rmmod flcd300_selftest
	x cat /proc/flcd300/lcdc_state
	x cat /proc/flcd_codec/hdmi20
	# the hardware cursor at (100, 100) on the 1080p screen ("hdcursor")
	x bin/flcd300 cursor 100 100 1500 /dev/fb1
	# HDMI hotplug: monitors plugged in, swapped, pulled out by the host
	# (hdmi_selftest's "=== qom" lines, qemu-shots.py on qemu-bench's nvt-hdmi)
	if [ -f hdmi_selftest.ko ]; then
		x insmod hdmi_selftest.ko && dmesg | grep "hdmi_selftest:" && x rmmod hdmi_selftest
		dmesg | grep -q "hdmi_selftest: 0 failures" ||
			{ echo "hdmi_selftest failed"; fails=$((fails + 1)); }
		x cat /proc/flcd_codec/hdmi20
		x sh -c 'grep -q "^unplugs [2-9]" /proc/flcd_codec/hdmi20'
	fi
	x bin/lcd300mp uninit
	x test ! -e /dev/fb1
fi
if have flcd200-pip; then	# LCD210 + TVE100 (CVBS): qemu-bench's nvt-lcd210, the lcd210 console
	x test -c /dev/hdal_lcd200_0
	x test -c /dev/tve100
	x test ! -e /dev/fb0	# none until SET_MP_INIT (LCD310's went with its uninit)
	x bin/flcd200 init 0
	x test -c /dev/fb0	# the lowest free numbers here, fb3..fb5 on the board
	x cat /proc/fb
	x bin/flcd200 info
	x cat /proc/flcd200_cmn/vg_info
	# GUI bars on plane 1 over the selftest's video bars; it prints
	# "=== shot cvbs" while they are up (qemu-shots.py checks the screendump)
	x bin/flcd200 bars && echo "=== cvbs gui"
	if [ -f flcd200_selftest.ko ]; then
		x insmod flcd200_selftest.ko && dmesg | grep "flcd200_selftest:" && x rmmod flcd200_selftest
		dmesg | grep -q "flcd200_selftest: 0 failures" ||
			{ echo "flcd200_selftest failed"; fails=$((fails + 1)); }
	fi
	# colour management (brightness +60, "cvbsiq") and the hardware cursor
	# ("cvbscursor"), checked by qemu-shots.py
	w 60 /proc/flcd200/brightness
	echo "=== shot cvbsiq"
	sleep 2
	w 0 /proc/flcd200/brightness
	x bin/flcd200 cursor 100 100 1500
	# LCD310's write-back on LCD210 (the HD -> CVBS mirror); "=== shot cvbswb"
	have flcd300-pip && [ -f wb_selftest.ko ] && x insmod wb_selftest.ko &&
		dmesg | grep "wb_selftest:" && x rmmod wb_selftest
fi
if have kflow_audio; then	# qemu-bench nvt-ftssp010: TDM channel k hears 250 (k + 1) Hz
	x test -c /dev/nvt_audev
	x test -c /dev/gm_audev
	x bin/audio68 test			# the commands, before and after INIT_DSP
	x bin/audio68 init			# the boards' configuration: SSP1 16 ch, SSP6 HDMI
	x bin/audio68 rec 0 3200 /var/r0.raw
	x sh -c 'bin/audio68 freq /var/r0.raw | grep -q " 24[0-9] Hz"'
	x bin/audio68 rec 5 3200 /var/r5.raw
	x sh -c 'bin/audio68 freq /var/r5.raw | grep -q " 149[0-9] Hz"'
	x bin/audio68 tone 0 1000 200		# SSP1, 8 kHz
	x bin/audio68 tone 1 1000 200		# SSP6 (HDMI), x6 to 48 kHz
	have usr_proc && [ -f au68_selftest.ko ] && x insmod au68_selftest.ko tone=1 &&
		dmesg | grep "au68_selftest:" && x rmmod au68_selftest
	x cat /proc/dsp/dsp_dump_ssp_status
	x cat /proc/videograph/audio/info
	sleep 1				# let the queued playback out: the devices back to the driver
	# live sound: TDM channel 5 (1500 Hz) on device 0 (SSP1, 8 kHz) and 1
	# (SSP6, x6 = 48 kHz) in the engine; a writer's 1 kHz tone replaces it,
	# it resumes once the writer ran dry (an underrun), SET_RUNMODE 1 stops
	# it. The engine's delay: 7 periods +-1. What the model played is
	# checked on the host by qemu-boot.sh (au68_live_check.py).
	for d in 0 1; do
		x sh -c "bin/audio68 live $d 5 600 1000 300 > /var/lv.txt; r=\$?; cat /var/lv.txt; exit \$r"
		x sh -c 'grep -q "live from 5, delay [678] periods" /var/lv.txt'
	done
	x sh -c 'grep -q "current play mode = 1" /proc/dsp/dsp_playmode'
	x cat /proc/dsp/dsp_dump_ssp_status
	x bin/audio68 uninit
fi

# group vp: the engines' selftests need qemu-bench's NA51068 media models
# (VPE321, DEI321, OSG, GM2D/SSCA; branch na51068-vp-models)
if have vpe321_drv; then	# VPE321: list engine and the scaler model's pixels
	x cat /proc/kdrv_vpe321/gating_en
	if [ -f vpe321_selftest.ko ]; then
		x insmod vpe321_selftest.ko pixels=3 pa=$(hx $TA) && x rmmod vpe321_selftest
		dmesg | grep -q "vpe321_selftest: [0-9]* checks, 0 failed" || { echo "vpe321_selftest failed"; fails=$((fails + 1)); }
	fi
fi
if have kflow_vpe; then	# /dev/kflow_vpe as Sofia's HDAL uses it; em jobs through the entity
	x test -c /dev/kflow_vpe
	x cat /proc/kflow_vpe/ver
	x bin/vpe68_ioctl
	if [ -f kflow_vpe68_selftest.ko ] && have em; then
		# 300 generated em jobs: the vendor's flow finishes 164 of them (recorded)
		x insmod kflow_vpe68_selftest.ko n=300 seed=3 && x rmmod kflow_vpe68_selftest
		dmesg | grep -q "kflow_vpe68_selftest: 164 jobs finished, 136 failed, 0 chains timed out" ||
			{ echo "kflow_vpe68_selftest failed"; fails=$((fails + 1)); }
		# the fd's masks, a pattern image and TMNR in em jobs, against qemu-bench's model
		x insmod kflow_vpe68_selftest.ko pixels=1 && x rmmod kflow_vpe68_selftest
		dmesg | grep "kflow_vpe68_selftest: \(FAIL\|pixels\)"
		dmesg | grep -q "kflow_vpe68_selftest: pixels: [0-9]* checks, 0 failed" ||
			{ echo "kflow_vpe68_selftest pixels failed"; fails=$((fails + 1)); }
	fi
	x cat /proc/kflow_vpe/dump_info
fi
if have kflow_di && [ -n "$DI_P" ]; then	# /dev/kflow_di: the vendor's limits and defaults; woven fields
	x test -c /dev/kflow_di
	x cat /proc/kdrv_dei321/version
	x cat /proc/kdrv_dei321/gating_en
	x cat /proc/videograph/di/ver
	x cat /proc/videograph/di/hw_info
	x bin/di_ioctl
	if [ -f di_selftest.ko ]; then
		x insmod di_selftest.ko pixels=1 && loaded="di_selftest $loaded"
		dmesg | grep "di_selftest:"
		dmesg | grep -q "di_selftest: [0-9]* checks, 0 failed" || { echo "di_selftest failed"; fails=$((fails + 1)); }
	fi
	x cat /proc/videograph/di/dump_info
	x cat /proc/kdrv_dei321/util
fi
if have kflow_osg; then	# /dev/kflow_osg: tables, windows, masks, HW spec, the NA51068 init command
	x test -c /dev/kflow_osg
	x bin/osg68
fi
if [ -f osg_selftest.ko ] && have kflow_osg && have usr_proc; then
	x insmod osg_selftest.ko pa=$(hx $((TA + 0x1800000))) && x rmmod osg_selftest
	dmesg | grep -q "osg_selftest: [0-9]* checks, 0 failed" || { echo "osg_selftest failed"; fails=$((fails + 1)); }
fi
if have gm2d && [ -n "$DI_P" ]; then	# /dev/gm2d: fills, lines, blits, rotation, the SSCA behind the GM2D's lists
	x test -c /dev/gm2d
	x sh -c 'grep -q "ssca_auto_gating_en = 0" /proc/ssca/gating_en'
	# lists from the kernel (gm2d_submit: open_gs's keep-frame copies), then the user's again
	if [ -f gm2d_kselftest.ko ]; then
		# insmod fails when a check does (an earlier run's line in dmesg proves nothing)
		if x insmod gm2d_kselftest.ko pa=$(hx $TA); then
			x rmmod gm2d_kselftest
		else
			echo "gm2d_kselftest failed"; fails=$((fails + 1))
		fi
		x sh -c 'grep "kernel lists" /proc/gm2d/share_buf'
	fi
	x bin/gm2d all
fi

echo "--- unload"
for m in $loaded; do x rmmod $m; done
# CVBS plug detection (vg_boot.sh loads nvt_tve100 with it off): the LCD210
# stack again with hotplug_enable=1 and a short tick; the TV the model has
# on the cable is found, the host pulls it out and puts it back ("=== qom"
# lines, qemu-shots.py)
w8() { n=0; while [ $n -lt 20 ]; do [ "$(dmesg | grep -c "$1")" -ge "$2" ] && return 0; sleep 1; n=$((n + 1)); done; return 1; }
if have flcd200-pip; then
	echo "--- CVBS plug detection"
	loaded=
	ld kwrap
	ld nvt_dmasys
	ld nvtmem
	ld log
	ld ms max_channels=8
	ld em max_channels=8
	ld lcd_codec
	ld nvt_tve100 hotplug_enable=1 cvbs_time_intvl=20
	ld flcd200-common
	ld flcd200-pip suspend_state=1
	x bin/flcd200 init 0
	x w8 "CVBS DETECT PLUG IN" 1
	echo "=== qom /machine/tve100 cvbs-plugged off"
	x w8 "CVBS DETECT PLUG OUT" 1
	echo "=== qom /machine/tve100 cvbs-plugged on"
	x w8 "CVBS DETECT PLUG IN" 2
	x bin/flcd200 uninit
	for m in $loaded; do x rmmod $m; done
fi
cat /proc/modules
if dmesg | grep -E "WARNING:|BUG:|Oops|Unable to handle|Call trace|Backtrace:"; then
	echo "kernel log shows a problem"; fails=$((fails + 1))
fi
echo "smoke: $fails failure(s)"
exit $fails
