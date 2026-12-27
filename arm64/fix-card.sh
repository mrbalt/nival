#!/bin/sh
# Repairs a Nival that is already installed on a Pi's card or drive (made before the screen and Wi-Fi fixes).
# On the Pi, started from the Nival stick:   doas sh /run/nival/iso/fix-card.sh
fix() { # $1: the installed system
    mkdir -p "$1/etc/X11/xorg.conf.d"
    printf 'Section "OutputClass"\n\tIdentifier "Raspberry Pi screen"\n\tMatchDriver "vc4"\n\tDriver "modesetting"\n\tOption "PrimaryGPU" "true"\nEndSection\n' > "$1/etc/X11/xorg.conf.d/20-nival-pi.conf"
    cat > "$1/usr/sbin/nival-pi-screen" <<'X'
#!/bin/sh
# Raspberry Pi: picks the device the desktop is shown on, before the login screen starts.
# HDMI (vc4) when something is plugged in there; otherwise a screen on the ribbon cable (DSI), which is a device of its own on a Pi 5.
SYS=${SYS:-/sys/class/drm}; X=${X:-/etc/X11/xorg.conf.d}
grep -aq 'Raspberry Pi' "${MODEL:-/proc/device-tree/model}" 2>/dev/null || exit 0
on() { for s in "$SYS"/card*-$1-*/status; do [ "$(cat "$s" 2>/dev/null)" = connected ] && { c=${s%/status}; c=${c##*/}; echo "${c%%-*}"; return 0; }; done; return 1; }
t=0; until on HDMI-A >/dev/null || on DSI >/dev/null || [ $t -ge ${WAIT:-6} ]; do sleep 1; t=$((t + 1)); done
rm -f "$X/21-nival-pi-ribbon.conf"
if ! on HDMI-A >/dev/null && c=$(on DSI); then
    rm -f "$X/20-nival-pi.conf"
    printf 'Section "Device"\n\tIdentifier "Raspberry Pi ribbon screen"\n\tDriver "modesetting"\n\tOption "kmsdev" "/dev/dri/%s"\nEndSection\n' "$c" > "$X/21-nival-pi-ribbon.conf"
else
    printf 'Section "OutputClass"\n\tIdentifier "Raspberry Pi screen"\n\tMatchDriver "vc4"\n\tDriver "modesetting"\n\tOption "PrimaryGPU" "true"\nEndSection\n' > "$X/20-nival-pi.conf"
fi
exit 0
X
    chmod 755 "$1/usr/sbin/nival-pi-screen"
    grep -q nival-pi-screen "$1/etc/conf.d/lightdm" 2>/dev/null || cat >> "$1/etc/conf.d/lightdm" <<'X'
if [ "$RC_CMD" = start ] && [ -x /usr/sbin/nival-pi-screen ]; then /usr/sbin/nival-pi-screen || true; fi   # Nival: which screen on a Raspberry Pi
X
    gid() { awk -F: -v g="$1" '$1 == g { print $3 }' "$R/etc/group"; }; R=$1
    give() { [ -n "$(gid "$2")" ] && [ -e "$R$4" ] && chown "$1:$(gid "$2")" "$R$4" && chmod "$3" "$R$4"; }
    give 0 polkitd 750 /etc/polkit-1/rules.d; give 0 messagebus 4750 /usr/libexec/dbus-daemon-launch-helper
    l=$(awk -F: '$1 == "lightdm" { print $3 }' "$R/etc/passwd"); give "$l" lightdm 750 /var/lib/lightdm; give "$l" lightdm 755 /var/lib/lightdm-data
    ls -ld "$R/etc/polkit-1/rules.d" "$R/usr/libexec/dbus-daemon-launch-helper" "$R/etc/X11/xorg.conf.d/20-nival-pi.conf"
}
[ "${1:-}" = --dir ] && { fix "$2"; exit; }
[ "$(id -u)" = 0 ] || { echo "Run it with doas."; exit 1; }
n=0; T=$(mktemp -d)
for d in $(blkid | awk -F: '/TYPE="ext4"/ { print $1 }'); do
    grep -q "^$d / " /proc/mounts && continue
    mount "$d" "$T" 2>/dev/null || continue
    if [ -e "$T/usr/lib/nival/jwm" ] && [ -e "$T/usr/sbin/nival-pi-boot" ]; then echo "Nival found on $d, repairing..."; fix "$T" && n=$((n + 1)); fi
    sync; umount "$T"
done
# a ribbon screen set up on the stick: the same line for the card
l=$(grep -h '^dtoverlay=vc4-kms-dsi' "$(dirname "$0")/usercfg.txt" 2>/dev/null)
[ $n -gt 0 ] && [ -n "$l" ] && for d in $(blkid | awk -F: '/TYPE="vfat"/ { print $1 }'); do
    mount "$d" "$T" 2>/dev/null || continue
    if [ -e "$T/usercfg.txt" ] && grep -q '^root=' "$T/cmdline.txt" 2>/dev/null; then grep -qxF "$l" "$T/usercfg.txt" || echo "$l" >> "$T/usercfg.txt"; echo "Ribbon screen set up on $d."; fi
    sync; umount "$T"
done
rmdir "$T"
[ $n -gt 0 ] && echo "Done. Turn the Pi off, take the stick out and start it from the card." || { echo "No installed Nival was found on a card or drive."; exit 1; }
