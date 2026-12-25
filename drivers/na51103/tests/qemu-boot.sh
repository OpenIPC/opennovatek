#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
#
# Host side of the smoke test: boot qemu-bench's nt98331 (NA51103 in
# AArch32, as Xiongmai's V3 NVRs run it) on a kernel and a board's device
# tree, with an initramfs made of a root filesystem plus the built modules,
# tools, selftests and qemu-smoke.sh, and report qemu-smoke.sh's exit
# status together with the screen checks.
#
#   qemu-boot.sh QEMU ZIMAGE DTB ROOTDIR [LOG]
#
# QEMU is qemu-bench's qemu-system-aarch64, ROOTDIR an unpacked root
# filesystem; it is copied, its /mods gets this tree's open_*.ko,
# tests/*/*.ko, tools and qemu-smoke.sh (a vendor/ directory there is
# kept: qemu-smoke.sh tries those modules too). QEXTRA adds QEMU options
# (-global nvt-h26xdec.hevc-16x2=on for h26xdec_selftest's H.265 part);
# TIMEOUT (seconds, 1500) bounds the run.
#
# Audio: AUDIO_OUT=PREFIX adds the machine's audio-out=PREFIX (what each
# DAI plays goes to PREFIX-dai<n>.raw) and AUDIO_TONE=F the DAIs'
# recording tone (-global nvt-dai.tone-hz=F); with both, for each
# "=== audio-out DAI RATE[/2]" the guest prints, tests/au-tone.py checks that
# PREFIX-dai<DAI>.raw holds the F Hz tone at RATE (/2: stereo frames, left =
# right; a failure fails the run).
#
# Screens: for each "=== shot NAME" the guest prints, tests/qemu-shots.py
# takes a screendump through QEMU's monitor (LOG without .log, -NAME.ppm;
# "cvbs*": the LCD210 / TV encoder console) and checks the ones it knows;
# a failed check, or a missing cvbs shot when flcd200_selftest.ko is in
# (cvbswb with wb_selftest.ko), fails the run. Exit status: 0 passed, 1 failed, 2 the guest did not
# report.
set -u
QEMU=$1 ZIMAGE=$2 DTB=$3 ROOT=$4 LOG=${5:-qemu-smoke.log}
HERE=$(cd "$(dirname "$0")" && pwd)
D=$(dirname "$HERE")
W=$(mktemp -d "${TMPDIR:-/tmp}/na51103-smoke.XXXXXX")
# the monitor socket: a short path (sun_path holds 108 bytes)
MON=$(mktemp -u /tmp/nvt-smoke.XXXXXX)
trap 'rm -rf "$W" "$MON"' EXIT
cp -a "$ROOT" "$W/root"
mkdir -p "$W/root/mods/bin" "$W/root/proc" "$W/root/sys" "$W/root/dev"
rm -f "$W/root/mods/"*.ko
cp "$D"/*/open_*.ko "$W/root/mods/"
for k in "$HERE"/*/*.ko; do [ -f "$k" ] && cp "$k" "$W/root/mods/"; done
for b in "$D"/tools/*; do [ -f "$b" ] && [ -x "$b" ] && cp "$b" "$W/root/mods/bin/"; done
cp "$HERE/qemu-smoke.sh" "$W/root/mods/"
cat > "$W/root/init" <<'INIT'
#!/bin/sh
mount -t proc proc /proc; mount -t sysfs sys /sys; mount -t devtmpfs dev /dev 2>/dev/null
echo "=== smoke init: $(uname -r)"
sh /mods/qemu-smoke.sh /mods
echo "SMOKE-RC=$?"
INIT
chmod +x "$W/root/init"
(cd "$W/root" && find . | cpio -o -H newc --quiet) > "$W/initrd"	# uncompressed: the OpenIPC 5.10 kernel has no gzip ramdisk
expect=
[ -f "$W/root/mods/flcd200_selftest.ko" ] && expect="--expect cvbs"
[ -f "$W/root/mods/wb_selftest.ko" ] && expect="$expect --expect cvbswb"
[ -f "$W/root/mods/jpgview_selftest.ko" ] && expect="$expect --expect jpegview"
# shellcheck disable=SC2086
mach=nt98331,aarch32=on
[ -n "${AUDIO_OUT:-}" ] && mach="$mach,audio-out=$AUDIO_OUT"
[ -n "${AUDIO_TONE:-}" ] && QEXTRA="${QEXTRA:-} -global nvt-dai.tone-hz=$AUDIO_TONE"
timeout "${TIMEOUT:-1500}" "$QEMU" -M "$mach" -m 1G -nographic -no-reboot -nic none -serial stdio \
	-monitor unix:"$MON",server=on,wait=off \
	-kernel "$ZIMAGE" -dtb "$DTB" -initrd "$W/initrd" \
	-append "console=ttyS0,115200 rdinit=/init loglevel=6 panic=1" ${QEXTRA:-} </dev/null >"$LOG" 2>&1 &
qpid=$!
# the guest cannot power off here: QEMU stops once the result is out
python3 "$HERE/qemu-shots.py" "$MON" "$LOG" "${LOG%.log}" $qpid --stop-on SMOKE-RC= $expect > "$W/shots.txt"
shots=$?
wait $qpid
cat "$W/shots.txt"
rc=$(sed -n 's/.*SMOKE-RC=\([0-9]*\).*/\1/p' "$LOG" | tail -1)
[ -n "$rc" ] || { echo "no result, see $LOG"; exit 2; }
aud=0
if [ -n "${AUDIO_OUT:-}" ] && [ -n "${AUDIO_TONE:-}" ]; then
	for spec in $(sed -n 's/.*=== audio-out \([0-9]*\) \([0-9/]*\).*/\1:\2/p' "$LOG"); do
		python3 "$HERE/au-tone.py" "$AUDIO_OUT-dai${spec%%:*}.raw" "${spec#*:}" "$AUDIO_TONE" ||
			aud=$((aud + 1))
	done
fi
[ "$rc" = 0 ] && [ "$shots" = 0 ] && [ "$aud" = 0 ] && { echo "PASS ($LOG)"; exit 0; }
echo "FAIL: $rc step(s), $shots screen check(s), $aud audio check(s), see $LOG"; exit 1
