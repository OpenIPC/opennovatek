#!/bin/sh
# Link the NT9832x SDK's prebuilt HDAL / VOS kernel objects into modules for
# another build of its kernel (4.9.118), for instance OpenIPC/linux
# novatek-nt9832x as OpenIPC/firmware builds it.
#
#   relink.sh <na51068_linux_sdk> <kernel source> <kernel build dir> <out dir>
#
# CROSS_COMPILE as for the kernel. The SDK's Makefiles are only read for
# their object lists (print.mk includes one in kbuild mode and prints
# obj-m and <module>-objs); the objects are copied with a Kbuild of ours
# and linked by the kernel's own modpost. Check the kernel config first
# (abi-check.sh): the objects were compiled against the SDK's
# na51068_evb_defconfig_nor_release, and a config that moves fields of
# task_struct, inode, page ... links fine and then misbehaves.
set -e
[ $# -eq 4 ] || { sed -n '2,14p' "$0"; exit 1; }
sdk=$(cd "$1" && pwd); ksrc=$(cd "$2" && pwd); kout=$(cd "$3" && pwd)
mkdir -p "$4"; out=$(cd "$4" && pwd)
here=$(cd "$(dirname "$0")" && pwd)
stage=$out/stage
rm -rf "$stage"
python3 -I "$here/stage.py" "$sdk" "$kout" "$stage" | grep -v '^SKIP' || true
# the dummy modules are placeholders of the SDK's build
sed -i '/dummy/d' "$stage/Kbuild"
make -C "$ksrc" O="$kout" ARCH=arm CROSS_COMPILE="$CROSS_COMPILE" \
	M="$stage" modules
mkdir -p "$out/ko"
find "$stage" -name '*.ko' | while read -r ko; do
	"${CROSS_COMPILE}strip" --strip-unneeded --remove-section=.comment \
		--remove-section=.note -o "$out/ko/$(basename "$ko")" "$ko"
done
ls "$out/ko"
