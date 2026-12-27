#!/bin/sh
# Build a shareable Nival ISO from this system, without accounts or personal files.
# Run: doas sh make-iso.sh        Result: nival.iso in your Downloads folder.
set -eu
umask 022                            # files in the image must be readable for everyone
[ "$(id -u)" = 0 ] && [ -n "${DOAS_USER:-}" ] || { echo "Run it as: doas sh $0"; exit 1; }
ME=$DOAS_USER
H=$(getent passwd "$ME" | cut -d: -f6)
SRC="$H/nival-src"
W=/var/tmp/nival-iso
R="$W/ram/root"
KV=$(uname -r)

# one build at a time: the end of one would take away the layer of the other
exec 9>/run/nival-iso.lock; flock -n 9 || { echo "Another build is still running."; exit 1; }

echo "== tools"
have() { for p in "$@"; do apk info -e "$p" >/dev/null 2>&1 || return 1; done; }
have xorriso squashfs-tools mtools || apk add --commit-hooks=no xorriso squashfs-tools mtools
have grub-bios || apk add --commit-hooks=no grub-bios || echo "(no old-style BIOS support: the ISO will start on UEFI PCs only)"
# Nothing is copied: the image is a thin layer on top of the running system. Changes for the image land in that layer only, so
# the system itself stays as it is, and a build needs about 3 GB instead of 10 (the layer is in memory).
gone() {
    grep -q " $R " /proc/mounts && { umount "$R" 2>/dev/null || umount -l "$R"; }
    grep -q " $W/ram " /proc/mounts && { umount "$W/ram" 2>/dev/null || umount -l "$W/ram"; }
    # never delete through something that is still mounted
    if grep -q " $W" /proc/mounts; then echo "Still in use, left alone: $W"; return 1; fi
    rm -rf "$W"
}
[ ! -d "$W" ] || gone
trap gone EXIT; trap 'exit 1' INT TERM HUP
ISODIR=${NIVAL_ISO_DIR:-$H/Downloads}; OUT="$ISODIR/nival.iso"      # another place, for example a stick with more space
# with enough memory the compressed system goes there too: a USB stick that reads and writes at once is very slow
I="$W/iso"; free=$(awk '/^MemAvailable/ { print int($2 / 1024) }' /proc/meminfo)
if [ "$free" -gt 7000 ]; then I="$W/ram/iso"
else [ "$(df -Pm /var/tmp | awk 'NR==2{print $4}')" -gt 3500 ] || { echo "Need 3500 MB free in /var/tmp."; exit 1; }; fi
[ "$(df -Pm "$ISODIR" | awk 'NR==2{print $4}')" -gt 3000 ] || { echo "Need 3000 MB free in $ISODIR."; exit 1; }
mkdir -p "$W/ram" "$W/features"
modprobe overlay 2>/dev/null || true
mount -t tmpfs -o size=6G,mode=755 nival-iso "$W/ram"
mkdir -p "$R" "$W/ram/up" "$W/ram/work" "$I/boot/grub" "$I/nival"
mount -t overlay nival-iso -o "lowerdir=/,upperdir=$W/ram/up,workdir=$W/ram/work" "$R"
# from here on things are deleted in the image: be sure it is the layer and not the system
grep -q "^nival-iso $R overlay " /proc/mounts || { echo "The layer is not there, stopping."; exit 1; }
[ "$(stat -c %d "$R")" != "$(stat -c %d /)" ] || { echo "The layer is the system itself, stopping."; exit 1; }

echo "== leaving out personal and temporary files"
# one line each, relative to the system; "dir/*" empties a folder but keeps it
cat > "$W/leave-out" <<'X'
proc/*
sys/*
dev/*
run/*
tmp/*
mnt/*
media/*
var/tmp/*
home/*
root/*
swapfile
nival-iso-backup
nival-fixes.txt
lost+found/*
boot/efi/*
boot/grub/grub.cfg
boot/extlinux.conf*
var/log/*
var/cache/apk/*
var/cache/cups/*
var/spool/*/*
var/snapshots
var/backups/*
var/lib/docker/*
var/lib/containerd/*
opt/containerd/*
var/cache/lightdm/*
var/cache/fwupd/*
var/lib/fwupd/*
var/lib/upower/*
var/lib/bluetooth/*
var/lib/NetworkManager/*
var/lib/AccountsService/users/*
var/lib/AccountsService/icons/*
var/lib/lightdm/*
var/lib/lightdm-data/*
var/lib/nival*
var/lib/seedrng/*
var/lib/dbus/machine-id
etc/machine-id
etc/NetworkManager/system-connections/*
etc/wpa_supplicant/*.conf
etc/ssh/ssh_host_*
etc/cups/printers.conf*
etc/cups/ppd/*
etc/local.d/nival-power.start
etc/local.d/nival-sleep.start
etc/nival-power.conf
etc/nival-gpu.conf
etc/nival-fans.conf
var/cache/rc/*
etc/doas.d/nival-sleep.conf
etc/passwd-
etc/shadow-
etc/group-
X
( cd "$R" && set +f && while read -r p; do
    case $p in */'*') d=${p%/*}; case $d in *'*'*) for q in $d; do [ -d "$q" ] && find "$q" -mindepth 1 -maxdepth 1 -exec rm -rf {} +; done ;;
                                     *) [ -d "$d" ] && find "$d" -mindepth 1 -maxdepth 1 -exec rm -rf {} + ;; esac ;;
               *) for q in $p; do case /$q/ in */./*|*/../*) continue ;; esac; [ -e "$q" ] || [ -L "$q" ] && rm -rf "$q"; done ;; esac
  done < "$W/leave-out"; true )

echo "== leaving out tools that were only needed to compile things here"
for p in autoconf automake libtool autoconf-archive gtk-doc libxml2-dev upower-dev libevdev-dev; do
    chroot "$R" apk info -e "$p" >/dev/null 2>&1 && echo "$p"
done > "$W/buildonly" || true
# shellcheck disable=SC2046
[ ! -s "$W/buildonly" ] || chroot "$R" apk del --no-network --commit-hooks=no $(cat "$W/buildonly") || echo "(could not remove them, not a problem)"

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
# choices and habits of the person who builds this: new people get asked the overclocking warning themselves
rm -f "$S/.config/modern/boost-agreed" "$S/.config/modern/warm.list" "$S"/.config/modern/no-*
# how the desktop starts, and Nival's own jwm (clicks in Steam's menus work)
install -m 644 "$SRC/iso/skel-xinitrc" "$S/.xinitrc"
install -m 755 "$H/.local/lib/nival-jwm/jwm" "$R/usr/lib/nival/jwm"
# big games open more than 4096 files
grep -qs '^rc_ulimit' "$R/etc/conf.d/lightdm" || echo 'rc_ulimit="-Hn 524288"   # Nival: big games open more than 4096 files' >> "$R/etc/conf.d/lightdm"
# faster parts of Nival's own: the first start checks what the new PC can do, until then everything uses what works everywhere
ln -sfn python3.14 "$R/usr/bin/python3"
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

echo "== leaving out the builder's own tools (Docker, GitHub's tool, compilers, virtual PC)"
cp "$SRC/iso/slim.sh" "$R/tmp/slim.sh"
mknod -m 666 "$R/dev/null" c 1 3
chroot "$R" sh /tmp/slim.sh || { echo "Leaving out the tools did not work, stopping."; exit 1; }
rm -f "$R/tmp/slim.sh" "$R/dev/null"; chroot "$R" delgroup docker 2>/dev/null || true
find "$R/etc/runlevels" -type l | while read -r l; do [ -e "$R$(readlink "$l")" ] || { echo "service gone: ${l##*/}"; rm -f "$l"; }; done

echo "== live user and setup screen"
cp "$SRC/setup/nival-installer.py" "$SRC/setup/nival-firstboot.py" "$R/usr/lib/nival/"
# newer than on this PC: window effects that also work without a graphics chip
for f in picom-lite modern-panels; do install -m 755 "$SRC/../nival-repo/system/usr/lib/nival/bin/$f" "$R/usr/lib/nival/bin/$f"; done
# settings that fit the PC: setup makes them, and every start checks that it is still the same PC
install -m 755 "$SRC/optimize/nival-optimize" "$R/usr/lib/nival/bin/nival-optimize"; ln -sfn ../lib/nival/bin/nival-optimize "$R/usr/sbin/nival-optimize"
rm -f "$R/etc/nival/tuned" "$R/etc/nival-storage.conf" "$R/etc/nival-perf.conf"
grep -q nival-optimize "$R/etc/init.d/nival-perf" || sed -i 's|^    r=$(detect); echo "$r" > /run/nival-perf.*|    [ ! -s /etc/nival/tuned ] \|\| /usr/lib/nival/bin/nival-optimize check\n&|' "$R/etc/init.d/nival-perf"
grep -q nival-optimize "$R/etc/init.d/nival-perf" || { echo "nival-perf could not be changed, stopping."; exit 1; }
chroot "$R" adduser -D -s /bin/sh -g "Nival live" nival
for g in wheel audio input video netdev seat lpadmin plugdev; do chroot "$R" addgroup nival $g 2>/dev/null || true; done
chroot "$R" passwd -d nival
echo "permit nopass nival" > "$R/etc/doas.d/zz-nival-live.conf"; chmod 600 "$R/etc/doas.d/zz-nival-live.conf"
# correct the clock from the internet at every boot; read the hardware clock as local time, the way Windows PCs keep it
mkdir -p "$R/etc/runlevels/default"; ln -sfn /etc/init.d/ntpd "$R/etc/runlevels/default/ntpd"
sed -i 's/^clock=.*/clock="local"/' "$R/etc/conf.d/hwclock"
# plug in a USB stick and it mounts under /media, Files shows it with an eject button
install -m 755 "$H/nival-fixes/automount/nival-automount" "$R/usr/local/bin/nival-automount"
install -m 644 "$H/nival-fixes/automount/70-nival-automount.rules" "$R/etc/udev/rules.d/70-nival-automount.rules"
mkdir -p "$R/media"
printf 'permit nopass :wheel cmd /usr/local/bin/nival-automount\n' > "$R/etc/doas.d/zz-nival-eject.conf"; chmod 600 "$R/etc/doas.d/zz-nival-eject.conf"
# Nival Boost (off until the user turns it on)
install -m 755 "$H/nival-fixes/boost/nival-boost" "$R/usr/local/bin/nival-boost"
printf 'permit nopass :wheel cmd /usr/local/bin/nival-boost\n' > "$R/etc/doas.d/zz-nival-boost.conf"; chmod 600 "$R/etc/doas.d/zz-nival-boost.conf"
mkdir -p "$R/etc/lightdm/lightdm.conf.d"
printf '[Seat:*]\nautologin-user=nival\nautologin-user-timeout=0\n' > "$R/etc/lightdm/lightdm.conf.d/50-nival-live.conf"
echo '(sleep 5; mkdir /tmp/.installer-started 2>/dev/null && doas /usr/bin/python3 /usr/lib/nival/nival-installer.py) >/tmp/installer.log 2>&1 &' >> "$R/home/nival/.config/modern/session.sh"
printf '[Desktop Entry]\nType=Application\nName=Install Nival\nExec=doas /usr/lib/nival/nival-installer.py\nIcon=system-software-install\n' \
    > "$R/usr/share/applications/nival-installer.desktop"
rm -f "$R/etc/runlevels/default/nival-firstboot" "$R/etc/nival/firstboot" "$R/etc/nival/preset.json"
printf 'tmpfs\t/tmp\ttmpfs\tnosuid,nodev\t0 0\n' > "$R/etc/fstab"

echo "== are Nival's own parts in it, and do they start"
for c in "bash -c :" "awk 1 /etc/os-release" "sed p /etc/os-release" "tar --version" "sha256sum /etc/os-release" "python3 -c 0" "env LD_PRELOAD=/usr/lib/nival/libnival-malloc.so python3 -c 0"; do
    chroot "$R" $c >/dev/null || { echo "Does not work in the image: $c, stopping."; exit 1; }
done
chroot "$R" /usr/lib/nival/jwm -v >/dev/null || { echo "jwm does not start in the image, stopping."; exit 1; }
for f in etc/skel/.xinitrc etc/conf.d/lightdm home/nival/.xinitrc usr/lib/nival/libnival-malloc.so usr/lib/nival/bash usr/bin/mawk home/nival/.local/bin/nival-cores home/nival/.local/bin/nival-steam-games home/nival/.local/bin/nival-upscale home/nival/.local/bin/nival-steam; do
    [ -s "$R/$f" ] || { echo "Missing in the image: $f, stopping."; exit 1; }
done

echo "== privacy check"
for f in etc/nival-gpu.conf home/nival/.config/modern/boost-agreed home/nival/.config/modern/warm.list; do
    [ ! -e "$R/$f" ] || { echo "Personal setting still in the image: $f, stopping."; exit 1; }
done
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
mkinitfs -c "$W/mk.conf" -P /etc/mkinitfs/features.d -P "$W/features" -i "$SRC/iso/live-init" -o "$I/boot/initramfs" "$KV"
cp /boot/vmlinuz-nival "$I/boot/vmlinuz"
cp /boot/intel-ucode.img /boot/amd-ucode.img "$I/boot/"
cat > "$I/boot/grub/grub.cfg" <<'G'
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
echo x86_64 > "$I/nival/arch"
mksquashfs "$R" "$I/nival/system.sfs" -comp zstd -Xcompression-level 15 -noappend -no-progress 2>&1 | tee "$W/pack.log"
# it only warns about files it could not read, and puts empty ones in the image
! grep -q "^Failed to read" "$W/pack.log" || { echo "Some files could not be read, stopping."; exit 1; }
grep -q "^Number of files" "$W/pack.log" && grep -q "^nival-iso $R overlay " /proc/mounts || { echo "Packing did not finish, stopping."; exit 1; }

echo "== writing the ISO"
grub-mkrescue -o "$OUT.new" "$I" -- -volid NIVAL -compliance iso_9660_level=3
mv -f "$OUT.new" "$OUT"
chown "$ME" "$OUT"
echo; ls -lh "$OUT"
echo "Done. Test it on a spare USB stick before sharing it."
