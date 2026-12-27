#!/bin/sh
# Adds the Raspberry Pi fixes to the start file:   sh pi-start.sh initramfs-rpi-from-the-ISO OUTPUT [init to use instead]
set -eu; H=$(cd "$(dirname "$0")" && pwd); IN=$1; OUT=$2; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
mkdir "$T/a"; zcat "$IN" 2>/dev/null | (cd "$T" && cpio -i --quiet init 2>/dev/null) || true; [ -s "$T/init" ]
awk -v f="$H/pi-live.sh" '/^echo live > \/run\/nival\/mode/ { while ((getline l < f) > 0) print l; ok = 1 } { print } END { exit !ok }' "$T/init" > "$T/a/init"
[ -z "${3:-}" ] || cp "$3" "$T/a/init"; sh -n "$T/a/init"; chmod 755 "$T/a/init"
# newer files than the ones in the system image
install -D -m 755 "$H/../setup/nival-installer.py" "$T/a/nival-add/usr/lib/nival/nival-installer.py"
install -D -m 755 "${REPO:-$HOME/nival-repo}/system/usr/local/bin/nival-automount" "$T/a/nival-add/usr/local/bin/nival-automount"
install -D -m 755 "$H/../setup/nival-firstboot.py" "$T/a/nival-add/usr/lib/nival/nival-firstboot.py"
install -D -m 755 "${REPO:-$HOME/nival-repo}/system/etc/init.d/nival-firstboot" "$T/a/nival-add/etc/init.d/nival-firstboot"
cp "$IN" "$OUT"; n=$(stat -c %s "$OUT"); head -c $(( (4 - n % 4) % 4 )) /dev/zero >> "$OUT"
(cd "$T/a" && find . | cpio -o -H newc -R 0:0 2>/dev/null | gzip -9) >> "$OUT"
