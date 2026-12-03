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
# board drivers (extdrv). qemu-bench's nt98323 has a 24C02 at 0x50 on I2C 2,
# so open_at24c loads; it models no RTC, codec or video decoder chips, so
# open_rtc_BM and open_es8310 (NBD only) refuse to load there: not counted.
ldt() { m=$1; shift; have "$m" || return 0
	t insmod "open_$m.ko" "$@"; grep -q "^open_$m " /proc/modules && loaded="open_$m $loaded"; }
ld fvideo
ld at24c
ldt rtc_BM
ldt es8310
ld mtprealloc7601Usta

echo "--- interfaces"
if have fvideo; then	# absent decoders read 0xff; unknown command and bad pointer fail
	x test -c /dev/fvideodev
	x bin/xm_video selftest
fi
if have at24c; then	# the 24C02's first 256 bytes, the signature at 0/1, a byte round trip
	x test -c /dev/at24c16
	x bin/xm_e2prom rb 0
	x bin/xm_e2prom rb 1
	x bin/xm_e2prom wb 0x20 0x5a
	x sh -c 'bin/xm_e2prom rb 0x20 | grep -qi 5a'
	t bin/xm_e2prom dump
fi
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
# FTDMAC030 memset and memcpy in the media area (inside 256 MiB for NT98321), checked through /dev/mem
have nvt_dmasys && x bin/dma_util test 0x0a000000 0x10000
have nvt_dmasys && x bin/dma_util set 0x0a100000 0x1000 0x5a5a5a5a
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
	x sh -c 'bin/nvtmem info | grep -q "hdal base 0x065c9000"'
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
have drvdump && x cat /proc/nvt_info/drvdump/info
have nvt_busmon && x test -c /dev/nvt_busmon0
have nvt_busmon && x cat /proc/busmon/help
have nvt_busmon && w "r apbparse" /proc/busmon/cmd
have nvt_tse && x test -c /dev/nvt_drv_tse0
have nvt_tse && x cat /proc/nvt_tse/cmd
have nvt_tse && w "w dbglevel 1" /proc/nvt_tse/cmd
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

echo "--- unload"
for m in $loaded; do x rmmod $m; done
cat /proc/modules
if dmesg | grep -E "WARNING:|BUG:|Oops|Unable to handle|Call trace|Backtrace:"; then
	echo "kernel log shows a problem"; fails=$((fails + 1))
fi
echo "smoke: $fails failure(s)"
exit $fails
