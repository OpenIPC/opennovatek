#!/bin/sh
# relink.sh <kernel build tree> <kdrv_videoprocess.ko> <out.ko>
# CROSS_COMPILE names the toolchain the tree was built with.
set -e
[ $# = 3 ] || { echo "usage: relink.sh <kernel build tree> <in.ko> <out.ko>" >&2; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
K=$1
tmp=$(mktemp -d)
trap 'rm -rf "${tmp:?}"' EXIT
"${CROSS_COMPILE}gcc" -marm -march=armv7-a -mfloat-abi=soft -mfpu=vfp \
	-mabi=aapcs-linux -mno-unaligned-access -Os -fno-common -fno-pic -fno-pie \
	-ffreestanding -nostdinc -fno-unwind-tables -fno-asynchronous-unwind-tables \
	-fno-stack-protector -mapcs -mno-sched-prolog -fno-omit-frame-pointer \
	-fshort-wchar -D__KERNEL__ -D__LINUX_ARM_ARCH__=7 \
	-I"$K/include" -I"$K/arch/arm/include" -I"$K/arch/arm/include/generated" \
	-I"$K/include/uapi" -I"$K/arch/arm/include/uapi" \
	-I"$K/arch/arm/include/generated/uapi" -I"$K/include/generated/uapi" \
	-include "$K/include/linux/kconfig.h" \
	-include "$K/include/linux/compiler_types.h" \
	-c "$here/dce_lut_sync.c" -o "$tmp/fix.o"
python3 -I "$here/relink.py" "${CROSS_COMPILE}ld" "$2" "$tmp/fix.o" "$tmp/out.ko"
cp "$tmp/out.ko" "$3" # only a module whose call was redirected
