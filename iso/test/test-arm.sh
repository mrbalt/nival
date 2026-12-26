#!/bin/sh
# Tests nival-arm64.iso on emulated computers (slow: no hardware help):  test-arm.sh live|pi|install|start WORKFOLDER ISO QEMU_FOLDER
# QEMU_FOLDER: qemu-system-aarch64 and qemu-img unpacked from Alpine's packages (usr/bin, usr/share/qemu)
set -u; H=$(cd "$(dirname "$0")" && pwd); D=$2; ISO=$3; Q=$4/usr; mkdir -p "$D"; cd "$D" || exit 1
V="$Q/bin/qemu-system-aarch64 -L $Q/share/qemu -L /usr/share/qemu -display none"
fw() { cp $Q/share/qemu/edk2-aarch64-code.fd $1.code; truncate -s 64M $1.code; rm -f $1.vars; truncate -s 64M $1.vars; echo "-drive if=pflash,format=raw,readonly=on,file=$1.code -drive if=pflash,format=raw,file=$1.vars"; }
get() { while [ $# -gt 0 ]; do xorriso -osirrox on -indev "$ISO" -extract "$1" "$2" >/dev/null 2>&1; chmod u+w "$2"; shift 2; done; }
shot() { python3 -I "$H/hmp.py" $D/$1 "screendump $D/$1.ppm" >/dev/null && ffmpeg -loglevel error -y -i $1.ppm -vf scale=800:-1 $1.png && ls -la $1.png; }
case $1 in
live) timeout ${T:-330} $V -M virt -cpu cortex-a76 -accel tcg,thread=multi -smp 5 -m 2400 $(fw live) -device ramfb -device qemu-xhci -device usb-kbd -device usb-tablet -nic none \
        -drive if=none,id=u,format=raw,readonly=on,file="$ISO" -device usb-storage,drive=u -serial file:live.serial -monitor unix:$D/live,server,nowait > live.log 2>&1 &
    sleep $((${T:-330} - 8)); shot live; wait ;;
pi) # what a Pi's own firmware reads: the small second partition
    o=$(sfdisk -d "$ISO" | awk '/type=C12A7328/ { for (i = 1; i < NF; i++) if ($i == "start=") { sub(",", "", $(i + 1)); print $(i + 1) } }')
    for f in vmlinuz-rpi:k initramfs-rpi:i bcm2711-rpi-4-b.dtb:b config.txt:c cmdline.txt:l; do mcopy -n -o -i "$ISO@@$((o * 512))" ::${f%:*} ${f#*:} || { echo "Not in the Pi partition: ${f%:*}"; exit 1; }; done
    rm -f sd; $Q/bin/qemu-img create -q -f qcow2 -b "$ISO" -F raw sd 2G
    timeout ${T:-330} $V -M raspi4b -accel tcg,thread=multi -kernel k -initrd i -dtb b -append "console=tty1 preempt=full" -drive if=sd,format=qcow2,file=sd -serial file:pi.serial -monitor unix:$D/pi,server,nowait > pi.log 2>&1 &
    sleep $((${T:-330} - 8)); shot pi; wait ;;
install) l=$(xorriso -indev "$ISO" -find /boot -maxdepth 1 2>/dev/null | tr -d "'"); get "$(echo "$l" | grep vmlinuz | grep -v rpi | head -1)" k2 "$(echo "$l" | grep initramfs | grep -v rpi | head -1)" i2
    sh "$H/test-pc.sh" make-init "$D"; n=$(stat -c %s i2); { cat i2; head -c $(( (4 - n % 4) % 4 )) /dev/zero; cat x.cpio; } > initrd; rm -f disk serial; truncate -s 20G disk
    timeout 1500 $V -M virt -cpu cortex-a76 -accel tcg,thread=multi -smp 8 -m 2600 $(fw inst) -kernel k2 -initrd initrd -append "quiet console=ttyAMA0" -device ramfb -nic none -device qemu-xhci \
        -drive if=none,id=u,format=raw,readonly=on,file="$ISO" -device usb-storage,drive=u -drive if=none,id=d,format=raw,file=disk -device virtio-blk-pci,drive=d -serial file:serial > inst.log 2>&1
    strings serial | tail -30; grep -aq '^finished 0' serial ;;
start) timeout ${T:-240} $V -M virt -cpu cortex-a76 -accel tcg,thread=multi -smp 8 -m 2400 $(fw start) -device ramfb -nic none -drive if=none,id=d,format=raw,file=disk -device virtio-blk-pci,drive=d -monitor unix:$D/start,server,nowait > start.log 2>&1 &
    sleep $((${T:-240} - 8)); shot start; wait ;;
esac
