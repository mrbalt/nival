#!/bin/sh
# Nival for arm64, step 1 (root): Alpine's arm64 packages plus everything of Nival's that is not a compiled PC program,
# taken from the finished, privacy-checked regular ISO.     sh stage1.sh NIVAL.ISO WORKFOLDER PACKAGELIST TOPLIST
set -eu; umask 022
QEMU=${QEMU:-/usr/bin/qemu-aarch64}; ISO=$1; W=$2; PK=$3; TOP=$4; R=$W/root
mkdir -p "$W"; grep -q " $W " /proc/mounts || mount -t tmpfs -o size=7G,mode=755 nival-arm "$W"
mkdir -p "$R" "$W/iso" "$W/pc" "$W/apk"
[ -x "$W/qemu-aarch64" ] || install -m 755 "$QEMU" "$W/qemu-aarch64"
# programs for arm64 run through qemu while building
modprobe binfmt_misc 2>/dev/null || true; [ -e /proc/sys/fs/binfmt_misc/register ] || mount -t binfmt_misc binfmt_misc /proc/sys/fs/binfmt_misc
[ -e /proc/sys/fs/binfmt_misc/qemu-aarch64 ] || printf '%s' ':qemu-aarch64:M::\x7fELF\x02\x01\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00\x02\x00\xb7\x00:\xff\xff\xff\xff\xff\xff\xff\x00\xff\xff\xff\xff\xff\xff\xff\xff\xfe\xff\xff\xff:'"$W/qemu-aarch64"':F' > /proc/sys/fs/binfmt_misc/register
[ -e "$R/etc/apk/repositories" ] || { mkdir -p "$R/etc/apk/keys" "$R/dev" "$R/proc" "$R/sys" "$R/run" "$R/tmp"
    cp /usr/share/apk/keys/aarch64/* "$R/etc/apk/keys/"; cp /etc/apk/repositories "$R/etc/apk/"; echo aarch64 > "$R/etc/apk/arch"; }
[ -e "$R/dev/null" ] || { mknod -m 666 "$R/dev/null" c 1 3; mknod -m 666 "$R/dev/zero" c 1 5; mknod -m 666 "$R/dev/random" c 1 8; mknod -m 666 "$R/dev/urandom" c 1 9; }
# the boot image is made at the end, once everything is in
mkdir -p "$R/etc/mkinitfs"; echo 'disable_trigger=yes' > "$R/etc/mkinitfs/mkinitfs.conf"
echo "== packages"
apk add --root "$R" --arch aarch64 --initdb --cache-dir "$W/apk" --no-progress $(cat "$PK") 2>&1 | grep -vE '^\([ 0-9]+/' | tail -20
sort "$TOP" > "$R/etc/apk/world"
rm -rf "$W/apk"
echo "== Nival's own files"
mountpoint -q "$W/iso" || mount -t iso9660 -o ro,loop "$ISO" "$W/iso"; mountpoint -q "$W/pc" || mount -t squashfs -o ro,loop "$W/iso/nival/system.sfs" "$W/pc"
python3 -I "$(dirname "$0")/own.py" "$W/pc" "$R"
# links to Nival's PC builds go back to what arm64 has
for n in "$R"/usr/bin/* "$R"/bin/*; do [ -L "$n" ] || continue; t=$(readlink "$n"); case $t in /usr/lib/nival/*) [ -e "$R$t" ] || { ln -sfn /bin/busybox "$n"; echo "back to BusyBox: ${n##*/}"; } ;; esac; done
