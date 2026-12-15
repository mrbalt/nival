#!/bin/sh
# Build a shareable Nival ISO from this system, without accounts or personal files.
# Run: doas sh make-iso.sh        Result: nival.iso in your Downloads folder.
set -eu
[ "$(id -u)" = 0 ] && [ -n "${DOAS_USER:-}" ] || { echo "Run it as: doas sh $0"; exit 1; }
ME=$DOAS_USER
H=$(getent passwd "$ME" | cut -d: -f6)
SRC="$H/nival-src"
W=/var/tmp/nival-iso
R="$W/root"
OUT="$H/Downloads/nival.iso"
KV=$(uname -r)

echo "== tools"
apk add xorriso squashfs-tools mtools
apk add grub-bios || echo "(no old-style BIOS support: the ISO will start on UEFI PCs only)"
# a copy left by a stopped build is reused, so less space and time are needed
rm -rf "$W/iso" "$W/features"
rm -f "$OUT"   # the old ISO is replaced anyway; removing it first makes room
need=10000; [ -d "$R/usr" ] && need=4500
[ "$(df -Pm /var/tmp | awk 'NR==2{print $4}')" -gt "$need" ] || { echo "Need $need MB free."; exit 1; }
mkdir -p "$R" "$W/iso/boot/grub" "$W/iso/nival" "$W/features"

echo "== copying the system (slow on a USB stick)"
rsync -aHAXx --delete --delete-excluded --info=progress2 \
    --exclude='/proc/*' --exclude='/sys/*' --exclude='/dev/*' --exclude='/run/*' --exclude='/tmp/*' --exclude='/mnt/*' \
    --exclude='/media/*' --exclude='/var/tmp/*' --exclude='/home/*' --exclude='/root/*' --exclude='/root/.*' \
    --exclude='/swapfile' --exclude='/nival-iso-backup' --exclude='/nival-fixes.txt' --exclude='/lost+found/*' --exclude='/boot/efi/*' --exclude='/boot/grub/grub.cfg' --exclude='/boot/extlinux.conf*' \
    --exclude='/var/log/*' --exclude='/var/cache/apk/*' --exclude='/var/cache/cups/*' --exclude='/var/spool/*/*' \
    --exclude='/var/snapshots' --exclude='/var/backups/*' --exclude='/var/lib/docker/*' --exclude='/var/lib/containerd/*' --exclude='/opt/containerd/*' \
    --exclude='/var/cache/lightdm/*' --exclude='/var/cache/fwupd/*' --exclude='/var/lib/fwupd/*' --exclude='/var/lib/upower/*' --exclude='/var/lib/bluetooth/*' --exclude='/var/lib/NetworkManager/*' \
    --exclude='/var/lib/AccountsService/users/*' --exclude='/var/lib/AccountsService/icons/*' \
    --exclude='/var/lib/lightdm/*' --exclude='/var/lib/lightdm-data/*' --exclude='/var/lib/nival*' \
    --exclude='/var/lib/seedrng/*' --exclude='/var/lib/dbus/machine-id' --exclude='/etc/machine-id' \
    --exclude='/etc/NetworkManager/system-connections/*' --exclude='/etc/wpa_supplicant/*.conf' \
    --exclude='/etc/ssh/ssh_host_*' --exclude='/etc/cups/printers.conf*' --exclude='/etc/cups/ppd/*' \
    --exclude='/etc/doas.d/nival-sleep.conf' --exclude='/etc/passwd-' --exclude='/etc/shadow-' --exclude='/etc/group-' \
    / "$R/"

echo "== removing accounts"
others=$(awk -F: '$3>=1000 && $3<60000 {print $1}' "$R/etc/passwd")
for u in $others; do
    chroot "$R" deluser "$u" || true
    chroot "$R" delgroup "$u" 2>/dev/null || true
    sed -i -E "/(^|[^A-Za-z0-9_])$u([^A-Za-z0-9_]|\$)/d" "$R"/etc/doas.conf "$R"/etc/doas.d/*.conf 2>/dev/null || true
    rm -f "$R/var/mail/$u" "$R/etc/subuid-" "$R/etc/subgid-"
    sed -i "/^$u:/d" "$R/etc/subuid" "$R/etc/subgid" 2>/dev/null || true
done
sed -i 's/^root:[^:]*:/root:!:/' "$R/etc/shadow"
sed -i '/^autologin-user/d' "$R/etc/lightdm/lightdm.conf"

# the builder's own signing key and WARP rule carry their name or are personal
for u in $others; do
    rm -f "$R"/etc/apk/keys/"$u"-*.rsa.pub
    awk -v k="R:$u-" 'index($0, k) == 1 { skip = 1; next } skip && /^[aZ]:/ { next } { skip = 0; print }' \
        "$R/lib/apk/db/installed" > "$R/lib/apk/db/installed.new" && cat "$R/lib/apk/db/installed.new" > "$R/lib/apk/db/installed"
    rm -f "$R/lib/apk/db/installed.new"
done
rm -f "$R"/etc/doas.d/*warp* "$R/usr/local/bin/nival-warpctl"
ln -sfn /usr/share/zoneinfo/UTC "$R/etc/localtime"; echo UTC > "$R/etc/timezone"

echo "== desktop for new accounts"
S="$R/etc/skel"
take() { for f in "$@"; do [ -e "$H/$f" ] || continue; mkdir -p "$S/$(dirname "$f")"; cp -a "$H/$f" "$S/$(dirname "$f")/"; done; }
take .jwmrc .local/lib/nival-glass .local/lib/nival-wobbly .local/bin/picom .local/bin/pavucontrol \
     .local/share/icons .local/share/fonts .config/modern .config/alacritty .config/kitty .config/dunst .config/pipewire \
     .config/nival-eq .config/rofi/config.rasi .config/gtk-3.0/gtk.css .config/gtk-3.0/settings.ini .config/gtk-4.0 \
     .config/mimeapps.list .config/user-dirs.dirs
for f in "$H"/.local/bin/nival-* "$H"/.local/share/applications/nival-*.desktop; do take "${f#$H/}"; done
for n in apps appstore quick settings pcmanfm kitty Alacritty; do take ".local/share/applications/$n.desktop"; done
find "$S" \( -name '*.before*' -o -name '*.orig' -o -name '__pycache__' -o -name monitors.json -o -name nival-memlog \) -prune -exec rm -rf {} +
# WARP needs a personal account, so the button is not shared
rm -f "$S/.local/bin/nival-warp" "$S/.local/bin/nival-warp.bak" "$S/.local/share/applications/nival-warp.desktop"
[ -f "$S/.config/modern/nival-dock.json" ] && sed -i -E 's/"win:[0-9]+", //g' "$S/.config/modern/nival-dock.json"
mkdir -p "$S/Pictures/Wallpapers"
cp /usr/share/backgrounds/nival-login.png "$S/Pictures/Wallpapers/current"
grep -rIl "$H" "$S" | xargs -r sed -i "s#$H#/home/nival#g"
# links that point into your home folder
find "$S" -type l | while read -r l; do t=$(readlink "$l"); case $t in "$H"/*) ln -sfn "/home/nival${t#$H}" "$l" ;; esac; done
sed -i "s#$H#/home/nival#g" "$R/etc/init.d/nival-powerd"
chown -R 0:0 "$S"

echo "== live user and setup screen"
cp "$SRC/setup/nival-installer.py" "$SRC/setup/nival-firstboot.py" "$R/usr/lib/nival/"
chroot "$R" adduser -D -s /bin/sh -g "Nival live" nival
for g in wheel audio input video netdev seat lpadmin plugdev; do chroot "$R" addgroup nival $g 2>/dev/null || true; done
chroot "$R" passwd -d nival
echo "permit nopass nival" > "$R/etc/doas.d/zz-nival-live.conf"; chmod 600 "$R/etc/doas.d/zz-nival-live.conf"
# correct the clock from the internet at every boot; read the hardware clock as local time, the way Windows PCs keep it
mkdir -p "$R/etc/runlevels/default"; ln -sfn /etc/init.d/ntpd "$R/etc/runlevels/default/ntpd"
sed -i 's/^clock=.*/clock="local"/' "$R/etc/conf.d/hwclock"
# plug in a USB stick and it mounts under /media, Files shows it with an eject button
install -m 755 "$HOME/nival-fixes/automount/nival-automount" "$R/usr/local/bin/nival-automount"
install -m 644 "$HOME/nival-fixes/automount/70-nival-automount.rules" "$R/etc/udev/rules.d/70-nival-automount.rules"
mkdir -p "$R/media"
printf 'permit nopass :wheel cmd /usr/local/bin/nival-automount\n' > "$R/etc/doas.d/zz-nival-eject.conf"; chmod 600 "$R/etc/doas.d/zz-nival-eject.conf"
# Nival Boost (off until the user turns it on)
install -m 755 "$HOME/nival-fixes/boost/nival-boost" "$R/usr/local/bin/nival-boost"
printf 'permit nopass :wheel cmd /usr/local/bin/nival-boost\n' > "$R/etc/doas.d/zz-nival-boost.conf"; chmod 600 "$R/etc/doas.d/zz-nival-boost.conf"
mkdir -p "$R/etc/lightdm/lightdm.conf.d"
printf '[Seat:*]\nautologin-user=nival\nautologin-user-timeout=0\n' > "$R/etc/lightdm/lightdm.conf.d/50-nival-live.conf"
echo '(sleep 5; mkdir /tmp/.installer-started 2>/dev/null && doas /usr/bin/python3 /usr/lib/nival/nival-installer.py) >/tmp/installer.log 2>&1 &' >> "$R/home/nival/.config/modern/session.sh"
printf '[Desktop Entry]\nType=Application\nName=Install Nival\nExec=doas /usr/lib/nival/nival-installer.py\nIcon=system-software-install\n' \
    > "$R/usr/share/applications/nival-installer.desktop"
rm -f "$R/etc/runlevels/default/nival-firstboot" "$R/etc/nival/firstboot" "$R/etc/nival/preset.json"
printf 'tmpfs\t/tmp\ttmpfs\tnosuid,nodev\t0 0\n' > "$R/etc/fstab"

echo "== privacy check"
bad=$(ls -A "$R/etc/NetworkManager/system-connections" "$R/root" 2>/dev/null | grep -v -e ':$' -e '^$' || true)
[ -z "$bad" ] || { echo "Private files are still in the image, stopping: $bad"; exit 1; }
[ "$(ls "$R/home")" = nival ] || { echo "Unexpected home folders, stopping."; exit 1; }
for u in $others; do
    echo "Files that still mention '$u' (look at these before sharing):"
    grep -rIlw "$u" "$R/etc" "$R/home" "$R/usr/local" "$R/usr/lib/nival" 2>/dev/null | sed "s#$R##" | head -20 || true
done

echo "== boot files"
printf 'kernel/drivers/block/loop.ko*\nkernel/drivers/block/virtio_blk.ko*\nkernel/fs/overlayfs\nkernel/fs/isofs\nkernel/fs/squashfs\nkernel/fs/fat\nkernel/fs/nls\nkernel/fs/exfat\nkernel/fs/ntfs3\n' > "$W/features/nivallive.modules"
echo 'features="ata base cdrom ide scsi usb virtio nvme mmc ext4 nivallive"' > "$W/mk.conf"
mkinitfs -c "$W/mk.conf" -P /etc/mkinitfs/features.d -P "$W/features" -i "$SRC/iso/live-init" -o "$W/iso/boot/initramfs" "$KV"
cp /boot/vmlinuz-nival "$W/iso/boot/vmlinuz"
cp /boot/intel-ucode.img /boot/amd-ucode.img "$W/iso/boot/"
cat > "$W/iso/boot/grub/grub.cfg" <<'G'
set timeout=5
menuentry "Nival" {
    linux /boot/vmlinuz quiet preempt=full
    initrd /boot/intel-ucode.img /boot/amd-ucode.img /boot/initramfs
}
menuentry "Nival (run from memory, needs 8 GB)" {
    linux /boot/vmlinuz quiet preempt=full toram
    initrd /boot/intel-ucode.img /boot/amd-ucode.img /boot/initramfs
}
menuentry "Nival (safe graphics)" {
    linux /boot/vmlinuz nomodeset
    initrd /boot/intel-ucode.img /boot/amd-ucode.img /boot/initramfs
}
G

echo "== compressing (the longest part)"
mksquashfs "$R" "$W/iso/nival/system.sfs" -comp zstd -Xcompression-level 15 -noappend

echo "== writing the ISO"
mkdir -p "$H/Downloads"
grub-mkrescue -o "$OUT" "$W/iso" -- -volid NIVAL -compliance iso_9660_level=3
chown "$ME" "$OUT"
rm -rf "$W"
echo; ls -lh "$OUT"
echo "Done. Test it on a spare USB stick before sharing it."
