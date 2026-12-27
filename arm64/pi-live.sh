# Raspberry Pi, started from the stick (runs inside the start image, before the system starts; /newroot is the system)
if grep -aq 'Raspberry Pi' /proc/device-tree/model 2>/dev/null; then
    mkdir -p /newroot/etc/X11/xorg.conf.d /newroot/etc/local.d
    # a Pi has one device for drawing (v3d) and another for the screen (vc4): the desktop must take the one with the screen
    cat > /newroot/etc/X11/xorg.conf.d/20-nival-pi.conf <<'X'
Section "OutputClass"
	Identifier "Raspberry Pi screen"
	MatchDriver "vc4"
	Driver "modesetting"
	Option "PrimaryGPU" "true"
EndSection
X
    cat > /newroot/usr/sbin/nival-pi-screen <<'X'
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
    chmod 755 /newroot/usr/sbin/nival-pi-screen
    grep -q nival-pi-screen /newroot/etc/conf.d/lightdm 2>/dev/null || cat >> /newroot/etc/conf.d/lightdm <<'X'
if [ "$RC_CMD" = start ] && [ -x /usr/sbin/nival-pi-screen ]; then /usr/sbin/nival-pi-screen || true; fi   # Nival: which screen on a Raspberry Pi
X
    # the arm64 system was packed with some group numbers of another system: give these files to the right groups again
    gid() { awk -F: -v g="$1" '$1 == g { print $3 }' /newroot/etc/group; }
    give() { [ -n "$(gid "$2")" ] && [ -e "/newroot$4" ] && chown "$1:$(gid "$2")" "/newroot$4" && chmod "$3" "/newroot$4"; }
    give 0 polkitd 750 /etc/polkit-1/rules.d
    give 0 messagebus 4750 /usr/libexec/dbus-daemon-launch-helper
    l=$(awk -F: '$1 == "lightdm" { print $3 }' /newroot/etc/passwd)
    [ -n "$l" ] && { give "$l" lightdm 750 /var/lib/lightdm; give "$l" lightdm 755 /var/lib/lightdm-data; }
    # newer files than the ones in the system image
    for f in $(cd /nival-add && find . -type f | sed 's/^\.//'); do mkdir -p "/run/nival/patch${f%/*}" "/newroot${f%/*}"; cp -a "/nival-add$f" "/newroot$f"; cp -a "/nival-add$f" "/run/nival/patch$f"; done
    # setup copies the original system, then everything in /run/nival/patch over it: installed systems get the same fixes
    P=/run/nival/patch; mkdir -p $P/etc/X11/xorg.conf.d $P/etc/polkit-1 $P/etc/conf.d $P/usr/sbin $P/usr/libexec $P/var/lib
    for f in /etc/X11/xorg.conf.d/20-nival-pi.conf /etc/conf.d/lightdm /usr/sbin/nival-pi-screen /etc/polkit-1/rules.d /usr/libexec/dbus-daemon-launch-helper /var/lib/lightdm /var/lib/lightdm-data; do
        [ -e "/newroot$f" ] && cp -a "/newroot$f" "$P${f%/*}/"; done
    # no desktop or no Wi-Fi after a while: leave the reason on the stick, in nival-log.txt
    cat > /newroot/etc/local.d/zz-nival-pi-log.start <<'X'
#!/bin/sh
( sleep ${NIVAL_LOG_WAIT:-75}; n=$(nmcli -t -f BSSID dev wifi list --rescan yes 2>/dev/null | wc -l)
  pidof jwm >/dev/null && [ "$n" -gt 0 ] && exit 0
  { cat /proc/device-tree/model; echo; uname -a; ls -l /dev/dri /sys/class/drm; for s in /sys/class/drm/*/status; do echo "$s $(cat $s)"; done; ps -o pid,user,args | grep -iE 'xorg|lightdm|greeter|seatd' ; rc-status -a
    echo "==== network, Wi-Fi networks seen: $n"; rfkill; nmcli dev; su nival -s /bin/sh -c "nmcli general permissions"; ls -ld /etc/polkit-1/rules.d /usr/libexec/dbus-daemon-launch-helper /var/lib/lightdm; lsmod | grep -E "brcm|cfg80211"
    for f in /var/log/Xorg.0.log /var/log/Xorg.0.log.old /var/log/lightdm/*.log /home/nival/.xsession-errors; do echo "==== $f"; tail -n 400 "$f"; done; echo "==== kernel"; dmesg; } > /run/nival-log.txt 2>&1
  mount -o remount,rw /run/nival/iso && cp /run/nival-log.txt /run/nival/iso/nival-log.txt; sync; mount -o remount,ro /run/nival/iso
  pidof jwm >/dev/null || echo "Nival: the desktop did not start. The reason is saved on the stick in nival-log.txt." > /dev/tty1 ) &
X
    chmod 755 /newroot/etc/local.d/zz-nival-pi-log.start
fi
