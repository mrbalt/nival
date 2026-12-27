#!/bin/sh
# Makes the image for the Raspberry Pi out of the finished arm64 ISO, without root:   sh pi-image.sh nival-arm64.iso nival-pi.img
# The Pi's own firmware reads one plain FAT32 partition, the first on the stick, with an old-style (MBR) table. The ISO has it second, behind a GPT table.
set -eu; ISO=$1; OUT=$2; T=$(mktemp -d "$(dirname "$OUT")/.pi-image.XXXXXX"); trap 'rm -rf "$T"' EXIT INT TERM HUP
o=$(sfdisk -d "$ISO" | awk '/type=C12A7328/ { for (i = 1; i < NF; i++) if ($i == "start=") { sub(",", "", $(i + 1)); print $(i + 1) } }'); [ -n "$o" ]
mkdir "$T/b"; mcopy -s -n -Q -i "$ISO@@$((o * 512))" '::*' "$T/b/"; rm -rf "$T/b/EFI"
sh "$(dirname "$0")/pi-start.sh" "$T/b/initramfs-rpi" "$T/i"; mv "$T/i" "$T/b/initramfs-rpi"; cp "$(dirname "$0")/fix-card.sh" "$T/b/"
n=$(xorriso -indev "$ISO" -find /nival/system.sfs -exec report_lba 2>/dev/null | awk -F, '/File data lba/ { print $2 + 0, $4 + 0 }'); lba=${n% *}; size=${n#* }; [ "$size" -gt 1000000000 ]
mb=$(( size / 1048576 + $(du -sm "$T/b" | cut -f1) + 64 ))
rm -f "$OUT"; truncate -s $(( mb + 4 ))M "$OUT"
printf 'label: dos\nstart=8192, size=%s, type=c, bootable\n' $(( mb * 2048 )) | sfdisk -q "$OUT"
D="$OUT@@$((8192 * 512))"; mformat -i "$D" -F -T $(( mb * 2048 )) -h 255 -s 63 -H 8192 -v NIVALPI ::
for f in "$T"/b/*; do mcopy -s -i "$D" "$f" ::; done
mmd -i "$D" ::nival; echo aarch64 > "$T/arch"; mcopy -i "$D" "$T/arch" ::nival/arch
# straight from the ISO: no second copy on this drive
tail -c +$(( lba * 2048 + 1 )) "$ISO" | head -c "$size" | mcopy -i "$D" - ::nival/system.sfs
a=$(tail -c +$(( lba * 2048 + 1 )) "$ISO" | head -c "$size" | sha256sum | cut -d' ' -f1); b=$(mtype -i "$D" ::nival/system.sfs | sha256sum | cut -d' ' -f1); [ "$a" = "$b" ] || { echo "The system file does not match, stopping."; rm -f "$OUT"; exit 1; }
sfdisk -l "$OUT" | tail -2; mdir -i "$D" :: | tail -1; mdir -i "$D" ::nival; ls -la "$OUT"
