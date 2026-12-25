#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# Host side of the smoke test: boot qemu-bench's nt98323 (or nt98321)
# machine on the OpenIPC 4.9 kernel and a board's own device tree, with an
# initramfs made of a stock root filesystem plus the built modules, tools,
# selftests and qemu-smoke.sh, and report qemu-smoke.sh's exit status.
#
#   qemu-boot.sh QEMU ZIMAGE DTB ROOTDIR [MACHINE] [LOG]
#
# QEMU is qemu-bench's qemu-system-arm, ZIMAGE the kernel's
# arch/arm/boot/zImage, DTB the board's tree (the flash dump's 0x10000
# partition: NT98323 boards for nt98323, NT98321 for nt98321) and ROOTDIR an
# unpacked stock root squashfs (any NA51068 board's). Nothing in ROOTDIR is
# changed: it is copied. The modules come from the directory this script is
# in (../*/open_*.ko, ./*/*.ko, ../tools/*); with ONLY="kwrap log ..." in
# the environment, only those open_<name>.ko are taken. Exit status: 0 when the smoke
# test passed, 1 when it failed, 2 when the guest did not report.
# Linux gets the boards' share of the DDR (mem=, 0x65C9000 bytes as in their
# trees' /memory; MEM= overrides); the rest, from 0x65C9000, is the trees'
# hdal-memory "media" area, which nvtmem and the DMA tests use.
# RAM= sets the guest's DDR; by default it is the machine's, which
# qemu-bench sets to its board's (nt98321: the AHB80N04R-MH's 256 MiB;
# nt98323: 512 MiB). The AHB88N04R-LM's 128 MiB tree wants RAM=128M
# MEM=81920K, as QEMU puts the initrd and the tree at half the RAM it loads
# into, which would be past that board's 80 MiB of Linux.
# BOARD=<name> picks that board's vg_boot.sh parameters in qemu-smoke.sh
# (default: by the tree's chip); TIMEOUT (seconds, 1500) bounds the run.
# With ffmpeg and python3 on the host, the pictures the encoder selftests
# log are decoded and checked against their source (venc_psnr.py; a
# failure there counts as a failed step). With MACHINE's audio-out=<prefix>,
# the live sound the guest played is checked in <prefix>-ssp1.raw and
# -ssp6.raw (au68_live_check.py; a failure counts as a failed step).
# Screens: for each "=== shot NAME" the guest prints, NA51103's
# tests/qemu-shots.py takes a screendump through QEMU's monitor (LOG
# without .log, -NAME.ppm; "cvbs*": qemu-bench's LCD210 / TV encoder
# console) and checks the ones it knows; a failed check, or a missing
# cvbs shot when flcd200_selftest.ko is in, fails the run.
set -u
QEMU=$1 ZIMAGE=$2 DTB=$3 ROOT=$4 MACHINE=${5:-nt98323} LOG=${6:-qemu-smoke.log}
HERE=$(cd "$(dirname "$0")" && pwd)
D=$(dirname "$HERE")
W=$(mktemp -d "${TMPDIR:-/tmp}/na51068-smoke.XXXXXX")
# the monitor socket: a short path (sun_path holds 108 bytes)
MON=$(mktemp -u /tmp/nvt-smoke.XXXXXX)
trap 'rm -rf "$W" "$MON"' EXIT
cp -a "$ROOT" "$W/root"
mkdir -p "$W/root/mods/bin" "$W/root/proc" "$W/root/sys" "$W/root/dev"
if [ -n "${ONLY:-}" ]; then
	for m in $ONLY; do cp "$D/$m/open_$m.ko" "$W/root/mods/" 2>/dev/null || cp "$D"/*/"open_$m.ko" "$W/root/mods/"; done
else
	cp "$D"/*/open_*.ko "$W/root/mods/"
fi
for k in "$HERE"/*/*.ko; do [ -f "$k" ] && cp "$k" "$W/root/mods/"; done
for b in "$D"/tools/*; do [ -f "$b" ] && [ -x "$b" ] && cp "$b" "$W/root/mods/bin/"; done
cp "$HERE/qemu-smoke.sh" "$W/root/mods/"
[ -n "${BOARD:-}" ] && echo "$BOARD" > "$W/root/mods/board"
cat > "$W/root/init" <<'INIT'
#!/bin/sh
mount -t proc proc /proc; mount -t sysfs sys /sys; mount -t devtmpfs dev /dev 2>/dev/null
mount -t tmpfs tmpfs /var 2>/dev/null; mkdir -p /var/tmp /mnt/mtd
echo "=== smoke init: $(uname -r)"
sh /mods/qemu-smoke.sh /mods
echo "SMOKE-RC=$?"
# init ends here: the kernel panics, and with panic=1 and -no-reboot QEMU quits
INIT
chmod +x "$W/root/init"
(cd "$W/root" && find . | cpio -o -H newc --quiet | gzip -1) > "$W/initrd.gz"
expect=
[ -f "$W/root/mods/flcd200_selftest.ko" ] && [ -f "$W/root/mods/open_flcd200-pip.ko" ] && expect="--expect cvbs"
[ -f "$W/root/mods/wb_selftest.ko" ] && [ -f "$W/root/mods/open_flcd200-pip.ko" ] &&
	[ -f "$W/root/mods/open_flcd300-pip.ko" ] && expect="$expect --expect cvbswb"
# jpgview_selftest runs when every module it needs is there (qemu-smoke.sh's JV_MODS)
jv=1; for m in kdrv_jpg kflow_videodec usr_proc em kflow_vpe flcd300-common; do
	[ -f "$W/root/mods/open_$m.ko" ] || jv=
done
[ -f "$W/root/mods/jpgview_selftest.ko" ] && [ -n "$jv" ] && expect="$expect --expect jpegview"
timeout "${TIMEOUT:-1500}" "$QEMU" -M "$MACHINE" ${RAM:+-m "$RAM"} -nographic -no-reboot -nic none -serial stdio \
	-monitor unix:"$MON",server=on,wait=off \
	-kernel "$ZIMAGE" -dtb "$DTB" -initrd "$W/initrd.gz" \
	-append "console=ttyS0,115200 rdinit=/init mem=${MEM:-104228K} panic=1" </dev/null >"$LOG" 2>&1 &
qpid=$!
python3 "$D/../na51103/tests/qemu-shots.py" "$MON" "$LOG" "${LOG%.log}" $qpid $expect > "$W/shots.txt"
shots=$?
wait $qpid
cat "$W/shots.txt"
rc=$(sed -n 's/.*SMOKE-RC=\([0-9]*\).*/\1/p' "$LOG" | tail -1)
[ -n "$rc" ] || { echo "no result, see $LOG"; exit 2; }
# the encoder selftests' pictures, decoded with ffmpeg and checked against
# their source (skipped, not failed, when the engine wrote only filler)
if grep -aq ": bs .* pic " "$LOG" && command -v ffmpeg >/dev/null && command -v python3 >/dev/null; then
	python3 "$D/../na51103/tests/venc_psnr.py" "$LOG"
	[ $? = 1 ] && rc=$((rc + 1))
fi
# live sound (qemu-smoke.sh's "audio68 live" steps): what the machine's
# "audio-out" files hold for SSP1 (device 0) and SSP6 (device 1, stereo
# frames, left = right) must show
# live sound, the writer's tone replacing it, live sound, silence, judged
# against what the guest's engine counted it played (its "live: device D
# played ..." line: not wall-clock timing, so a starved guest is judged
# by what it did); a missing file or a failed check counts as a failed step
aout=$(echo "$MACHINE" | sed -n 's/.*audio-out=\([^,]*\).*/\1/p')
for p in 0:ssp1:8000 1:ssp6:48000/2; do
	d=${p%%:*} f=${p#*:}
	grep -aq "live: device $d from" "$LOG" || continue
	# shellcheck disable=SC2046
	python3 "$HERE/au68_live_check.py" "$aout-${f%:*}.raw" "${f#*:}" $(sed -n \
		"s/.*live: device $d played \([0-9]*\) gaps \([0-9]*\) stall \([0-9]*\) before \([0-9]*\) after \([0-9]*\).*/\1 \2 \3 \4 \5/p" \
		"$LOG" | tr -d '\r' | tail -1) || rc=$((rc + 1))
done
[ "$rc" = 0 ] && [ "$shots" = 0 ] && { echo "PASS ($LOG)"; exit 0; }
echo "FAIL: $rc step(s), $shots screen check(s), see $LOG"; exit 1
