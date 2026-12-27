#!/bin/sh
# Nival for arm64, step 3 (root): put the programs in place, take the build tools out, make the boot files and the ISO.
#   sh stage3.sh WORKFOLDER LIVE-INIT INSTALLER RESULT.iso
set -eu; umask 022
W=$1; LIVE=$2; INST=$3; OUT=$4; R=$W/root; O=$R/build/out; I=$W/out
if [ -d "$O" ]; then
    for f in jwm picom nival-dock nival-settings nival-tools nival-boost-app nival-greeter-bin nival-desk nival-hw nival-cores libnival-malloc.so; do [ -s "$O/$f" ] || { echo "missing: $f"; exit 1; }; done
    for h in "$R/home/nival" "$R/etc/skel"; do
        for f in nival-dock nival-settings nival-tools nival-boost-app nival-desk nival-cores nival-applearn nival-burn; do [ ! -s "$O/$f" ] || install -m 755 "$O/$f" "$h/.local/bin/$f"; done
        mkdir -p "$h/.local/lib/nival-wobbly" "$h/.local/lib/nival-glass/bin"; install -m 755 "$O/picom" "$h/.local/lib/nival-wobbly/picom"
        ln -sfn /usr/bin/i3lock-color "$h/.local/lib/nival-glass/bin/i3lock-color"
    done
    chown -R 1000:1000 "$R/home/nival"
    install -m 755 "$O/jwm" "$R/usr/lib/nival/jwm"; install -m 644 "$O/libnival-malloc.so" "$R/usr/lib/nival/libnival-malloc.so"
    mkdir -p "$R/usr/lib/nival/bin"; install -m 755 "$O/nival-greeter-bin" "$O/nival-hw" "$R/usr/lib/nival/bin/"
    apk del --root "$R" --arch aarch64 --no-network .nival-build 2>&1 | tail -1
    rm -rf "$R/build" "$R/etc/resolv.conf.build"
fi
install -m 755 "$INST" "$R/usr/lib/nival/nival-installer.py"

echo "== what is different on arm64"
for l in "$R"/etc/runlevels/*/*; do [ -e "$R/etc/init.d/${l##*/}" ] || rm -f "$l"; done
rm -f "$R/usr/share/nival/obscurant.flatpak" "$R"/usr/lib/nival/bin/nival-events "$R/boot/amd-ucode.img" "$R/boot/intel-ucode.img" "$R/etc/default/intel-ucode"
# Obscurant is only built for PCs so far: the same buttons open Firefox
cat > "$R/usr/lib/nival/bin/obscurant" <<'X'
#!/bin/sh
exec firefox-esr "$@"
X
chmod 755 "$R/usr/lib/nival/bin/obscurant"
find "$R/usr/share/applications" "$R/home/nival/.local/share/applications" "$R/etc/skel/.local/share/applications" -name obscurant.desktop -type f 2>/dev/null | while read -r f; do
    sed -i 's/^Name=.*/Name=Firefox/; s/^Comment=.*/Comment=Web browser/; s/^Icon=.*/Icon=firefox-esr/; s/^StartupWMClass=.*/StartupWMClass=firefox-esr/' "$f"; done
rm -f "$R/usr/share/applications/org.mozilla.firefox-esr.desktop"
# screens, camera and 3D on the Pi; more in usercfg.txt
mkdir -p "$R/etc/nival"; cat > "$R/etc/nival/pi-usercfg.txt" <<'X'
dtoverlay=vc4-kms-v3d
dtparam=audio=on
disable_overscan=1
max_framebuffers=2
X

# which screen the desktop uses on a Pi, before the first-start setup and the login screen
install -m 755 "$(dirname "$0")/nival-pi-screen" "$R/usr/sbin/nival-pi-screen"
grep -q nival-pi-screen "$R/etc/conf.d/lightdm" 2>/dev/null || echo 'if [ "$RC_CMD" = start ] && [ -x /usr/sbin/nival-pi-screen ]; then /usr/sbin/nival-pi-screen || true; fi   # Nival: which screen on a Raspberry Pi' >> "$R/etc/conf.d/lightdm"
grep -q nival-pi-screen "$R/etc/init.d/nival-firstboot" || sed -i 's|^\t# its own X server|\t[ ! -x /usr/sbin/nival-pi-screen ] \|\| /usr/sbin/nival-pi-screen\n&|' "$R/etc/init.d/nival-firstboot"
grep -q nival-pi-screen "$R/etc/init.d/nival-firstboot" || { echo "nival-firstboot could not be changed, stopping."; exit 1; }
# these must belong to the right groups, or nothing may use the network, and services do not start
for c in "polkitd /etc/polkit-1/rules.d" "messagebus /usr/libexec/dbus-daemon-launch-helper" "lightdm /var/lib/lightdm"; do
    [ "$(stat -c %g "$R${c#* }")" = "$(awk -F: -v g="${c%% *}" '$1 == g { print $3 }' "$R/etc/group")" ] || { echo "wrong group: ${c#* }, stopping."; exit 1; }; done
[ -u "$R/usr/libexec/dbus-daemon-launch-helper" ] || { echo "the service helper lost its setuid bit, stopping."; exit 1; }

# the plain screen every computer has: this kernel does not load its driver by itself on UEFI computers
grep -qx simpledrm "$R/etc/modules" || echo simpledrm >> "$R/etc/modules"
install -D -m 755 /etc/apk/commit_hooks.d/nival-snapshot "$R/etc/apk/commit_hooks.d/nival-snapshot"
install -m 755 "$(dirname "$0")/nival-pi-boot" "$R/usr/sbin/nival-pi-boot"; ln -sfn /usr/sbin/nival-pi-boot "$R/etc/apk/commit_hooks.d/nival-pi-boot"
# settings that only exist on PC processors
sed -i '/split_lock_mitigate/d; /nmi_watchdog/d' "$R"/etc/sysctl.d/*.conf

# grub's own script cannot work while building (there is no real drive yet); apk remembers that as an error and would refuse later changes
sed -i '/^f:s$/d' "$R/lib/apk/db/installed"

echo "== boot files"
rm -f "$R/etc/mkinitfs/mkinitfs.conf"
mkdir -p "$R/etc/mkinitfs/features.d"
printf 'kernel/drivers/block/loop.ko*\nkernel/drivers/gpu/drm/sysfb\nkernel/drivers/block/virtio_blk.ko*\nkernel/fs/overlayfs\nkernel/fs/isofs\nkernel/fs/squashfs\nkernel/fs/fat\nkernel/fs/nls\nkernel/fs/exfat\nkernel/fs/ntfs3\n' > "$R/etc/mkinitfs/features.d/nivallive.modules"
# arm64 boards need the drivers of their own chip before they can even see a USB stick
for d in phy clk pinctrl regulator reset gpio soc power pmdomain mailbox interconnect iommu nvmem extcon mfd i2c/busses i2c/muxes spi pci/controller bus dma pwm rtc hwspinlock firmware usb/dwc2 usb/dwc3 usb/host usb/typec usb/common usb/core usb/musb usb/chipidea usb/cdns3 usb/phy usb/roles mmc/host ufs; do
    [ ! -d "$(ls -d "$R"/lib/modules/*-lts)/kernel/drivers/$d" ] || echo "kernel/drivers/$d"; done > "$R/etc/mkinitfs/features.d/nivalarm.modules"
echo 'features="ata base ide scsi usb virtio ext4 nvme mmc keymap nivalarm"' > "$R/etc/mkinitfs/mkinitfs.conf"; echo 'initfscomp="zstd"' >> "$R/etc/mkinitfs/mkinitfs.conf"
cp "$LIVE" "$R/tmp/live-init"; echo 'features="ata base cdrom ide scsi usb virtio nvme mmc ext4 nivallive nivalarm"' > "$R/tmp/live.conf"
LTS=$(basename "$(ls -d "$R"/lib/modules/*-lts)"); RPI=$(basename "$(ls -d "$R"/lib/modules/*-rpi)")
rm -rf "$I"; mkdir -p "$I/boot/grub" "$I/nival" "$W/efi/EFI/BOOT"; echo aarch64 > "$I/nival/arch"
for k in lts:$LTS rpi:$RPI; do ( n=${k%%:*}; v=${k#*:}; chroot "$R" depmod "$v"
    chroot "$R" mkinitfs -c /tmp/live.conf -i /tmp/live-init -o "/tmp/live-$n" "$v" 2>&1 | grep -v '^$' || true
    chroot "$R" mkinitfs -o "/boot/initramfs-$n" "$v" 2>&1 | grep -v '^$' || true ) & done; wait
for n in lts rpi; do [ -s "$R/tmp/live-$n" ] && [ -s "$R/boot/initramfs-$n" ] || { echo "no boot image for $n"; exit 1; }; done
cp "$R/boot/vmlinuz-lts" "$I/boot/vmlinuz"; mv "$R/tmp/live-lts" "$I/boot/initramfs"
cat > "$I/boot/grub/grub.cfg" <<'G'
set timeout=5
menuentry "Nival" {
    linux /boot/vmlinuz quiet preempt=full
    initrd /boot/initramfs
}
menuentry "Nival (run from memory, needs 8 GB)" {
    linux /boot/vmlinuz quiet preempt=full toram
    initrd /boot/initramfs
}
menuentry "Nival (safe graphics)" {
    linux /boot/vmlinuz nomodeset
    initrd /boot/initramfs
}
G
# one start partition for both kinds: ordinary arm64 computers (UEFI) and the Raspberry Pi, whose own firmware reads config.txt there
printf 'search --no-floppy --set=root --file /nival/system.sfs\nset prefix=($root)/boot/grub\nconfigfile $prefix/grub.cfg\n' > "$R/tmp/early.cfg"
chroot "$R" grub-mkimage -O arm64-efi -o /tmp/BOOTAA64.EFI -c /tmp/early.cfg -p /boot/grub part_gpt part_msdos fat iso9660 ext2 exfat ntfs search search_fs_file search_label search_fs_uuid \
    normal configfile linux echo test ls cat all_video gfxterm font gzio reboot halt minicmd loopback sleep true
mv "$R/tmp/BOOTAA64.EFI" "$W/efi/EFI/BOOT/"
P=$W/efi; cp "$R"/boot/*.dtb "$R"/boot/start*.elf "$R"/boot/fixup*.dat "$R/boot/bootcode.bin" "$R/boot/config.txt" "$P/"; cp -r "$R/boot/overlays" "$P/"
cp "$R/boot/vmlinuz-rpi" "$P/"; mv "$R/tmp/live-rpi" "$P/initramfs-rpi"; cp "$R/etc/nival/pi-usercfg.txt" "$P/usercfg.txt"; echo 'quiet console=tty1 preempt=full' > "$P/cmdline.txt"
rm -rf "$R"/tmp/* "$R"/var/cache/apk/* "$R/etc/apk/arch.tmp"; rm -rf "$R/dev"/*
mb=$(( $(du -sm "$P" | cut -f1) + 24 )); rm -f "$W/efi.img"; truncate -s ${mb}M "$W/efi.img"; mformat -i "$W/efi.img" -F -v NIVALBOOT ::; mcopy -s -i "$W/efi.img" "$P"/* ::; rm -rf "$P"

echo "== privacy check"
rm -f "$R/etc/machine-id" "$R/var/lib/dbus/machine-id"          # every computer makes its own at the first start
[ "$(ls "$R/home")" = nival ] || { echo "Unexpected home folders, stopping."; exit 1; }
[ -z "$(ls -A "$R/etc/NetworkManager/system-connections" "$R/root" 2>/dev/null | grep -v -e ':$' -e '^$')" ] || { echo "Private files are in the image, stopping."; exit 1; }
x=$(find "$R/usr" "$R/bin" "$R/sbin" "$R/lib" "$R/home" "$R/etc" -xdev -type f -perm -100 -size +1k 2>/dev/null | while read -r f; do [ "$(od -An -tx1 -N20 "$f" 2>/dev/null | tr -d ' \n' | cut -c1-8,37-40)" = 7f454c463e00 ] && echo "$f"; done | head -5)
[ -z "$x" ] || { echo "PC programs left in the arm64 image: $x"; exit 1; }

echo "== compressing"
mksquashfs "$R" "$I/nival/system.sfs" -comp zstd -Xcompression-level 15 -noappend -no-progress > "$W/pack.log" 2>&1
! grep "^Failed to read" "$W/pack.log" && grep "^Number of files" "$W/pack.log" || { echo "Packing failed, stopping."; tail -3 "$W/pack.log"; exit 1; }
echo "== writing the ISO"
xorriso -as mkisofs -iso-level 3 -V NIVAL -R -J -joliet-long -partition_offset 16 -append_partition 2 C12A7328-F81F-11D2-BA4B-00A0C93EC93B "$W/efi.img" -appended_part_as_gpt \
    -e --interval:appended_partition_2:all:: -no-emul-boot -o "$OUT.new" "$I" 2>&1 | grep -iE 'error|fail|written' || true
[ -s "$OUT.new" ] && mv -f "$OUT.new" "$OUT"; ls -la "$OUT"
