#!/bin/sh
# Compare the layout of the kernel structures drivers reach into between
# two prepared 4.9.118 build trees (make prepare modules_prepare), e.g. one
# configured with the SDK's na51068_evb_defconfig_nor_release and one with
# the firmware's config. abi-check/abi.c is offsetof()/sizeof() over 87
# members; it is compiled for each tree and the numbers compared.
#
#   abi-check.sh <kernel source> <SDK-config build dir> <other build dir>
set -e
[ $# -eq 3 ] || { sed -n '2,9p' "$0"; exit 1; }
here=$(cd "$(dirname "$0")" && pwd)
tmp=$(mktemp -d)
cp "$here/abi-check/abi.c" "$here/abi-check/Kbuild" "$tmp/"
for k in "$2" "$3"; do
	make -s -C "$1" O="$k" ARCH=arm CROSS_COMPILE="$CROSS_COMPILE" \
		M="$tmp" abi.o >/dev/null 2>&1 || test -f "$tmp/abi.o"
	"${CROSS_COMPILE}objcopy" -O binary -j .rodata "$tmp/abi.o" \
		"$tmp/$(basename "$k").bin"
	rm -f "$tmp/abi.o"
done
if cmp "$tmp/$(basename "$2").bin" "$tmp/$(basename "$3").bin"; then
	echo "same layout"
else
	python3 -c "
import struct, sys
a = open(sys.argv[1], 'rb').read(); b = open(sys.argv[2], 'rb').read()
A = struct.unpack('<%dI' % (len(a) // 4), a); B = struct.unpack('<%dI' % (len(b) // 4), b)
for i, (x, y) in enumerate(zip(A, B)):
    if x != y: print('entry %d: %d vs %d' % (i, x, y))" \
		"$tmp/$(basename "$2").bin" "$tmp/$(basename "$3").bin"
	exit 1
fi
