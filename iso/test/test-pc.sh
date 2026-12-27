#!/bin/sh
# Tests nival.iso in virtual PCs, all in memory:  test-pc.sh live|small|install|start  WORKFOLDER [ISO]
set -u; H=$(cd "$(dirname "$0")" && pwd); D=$2; ISO=${3:-$HOME/Downloads/nival.iso}; mkdir -p "$D"; cd "$D" || exit 1
Q="qemu-system-x86_64 -enable-kvm -cpu host -vga std -display none -nic none"
make_init() {   # the live start, plus an install without questions
    rm -rf c; mkdir c
    python3 -I - "$H/../live-init" <<'MAKE'
import os, sys
s = open(sys.argv[1]).read(); a = "exec switch_root"; assert s.count(a) == 1
s = s.replace(a, r'''cat > /newroot/etc/local.d/t.start <<'X'
#!/bin/sh
( python3 - <<'P'
import sys,importlib.util
s=importlib.util.spec_from_file_location("i","/usr/lib/nival/nival-installer.py"); i=importlib.util.module_from_spec(s); s.loader.exec_module(i)
d=i.disks(); print(d,flush=True); lay=i.Layout(d[0]); i.plan_erase(lay,False)
print("notes:",i.install(lay,{"swap":0,"wait":3,"tune":["wifi"]},lambda f,t:"%" in t or print(f,t,flush=True)))
P
echo "finished $?"; mkdir -p /mnt/t; mount -o ro /dev/vda2 /mnt/t || mount -o ro /dev/vda1 /mnt/t; cat /mnt/t/etc/nival/tuned /mnt/t/etc/nival-storage.conf; ls /mnt/t/etc/runlevels/default | tr "\n" " "; echo; umount /mnt/t; sync; poweroff ) > $(ls /dev/ttyAMA0 /dev/ttyS0 2>/dev/null | head -1) 2>&1 &
X
chmod 755 /newroot/etc/local.d/t.start
''' + a)
open("c/init", "w").write(s); os.chmod("c/init", 0o755)
MAKE
    (cd c && echo init | cpio -o -H newc > ../x.cpio 2>/dev/null)
}
case $1 in
make-init) make_init ;;
live)   # through the ISO's own boot menu, new and old style
    timeout 75 $Q -m 2300 -smp 4 -bios /usr/share/OVMF/OVMF.fd -cdrom "$ISO" -monitor unix:$D/u,server,nowait > u.log 2>&1 &
    timeout 75 $Q -m 2300 -smp 4 -cdrom "$ISO" -monitor unix:$D/b,server,nowait > b.log 2>&1 &
    sleep 62; for v in u b; do python3 -I "$H/hmp.py" $D/$v "screendump $D/$v.ppm" >/dev/null; done; wait
    ffmpeg -loglevel error -y -i u.ppm -i b.ppm -filter_complex "[0]scale=800:600[a];[1]scale=800:600[b];[a][b]hstack" live.png; ls -la live.png ;;
small)  # setup on small and normal screens without a graphics chip: every window must show its page
    L="800x480:2000 800x600:3300 1280x800:3300 1920x1080:2000"
    for q in $L; do r=${q%:*}; timeout 75 qemu-system-x86_64 -enable-kvm -cpu host -vga none -device VGA,edid=on,xres=${r%x*},yres=${r#*x} -display none -nic none -m ${q#*:} -smp 4 \
        -bios /usr/share/OVMF/OVMF.fd -cdrom "$ISO" -monitor unix:$D/z$r,server,nowait > z$r.log 2>&1 & done
    sleep 56; for q in $L; do python3 -I "$H/hmp.py" $D/z${q%:*} "screendump $D/z${q%:*}.ppm" >/dev/null; done; wait
    ffmpeg -loglevel error -y $(for q in $L; do echo "-i z${q%:*}.ppm"; done) -filter_complex "[0]scale=640:400[a];[1]scale=640:400[b];[2]scale=640:400[c];[3]scale=640:400[d];[a][b]hstack[x];[c][d]hstack[y];[x][y]vstack" small.png; ls -la small.png ;;
install) # the real installer code, on an empty 20 GB disk
    xorriso -osirrox on -indev "$ISO" -extract /boot/vmlinuz vmlinuz -extract /boot/initramfs initramfs >/dev/null 2>&1; chmod u+w vmlinuz initramfs
    make_init
    n=$(stat -c %s initramfs); { cat initramfs; head -c $(( (4 - n % 4) % 4 )) /dev/zero; cat x.cpio; } > initrd
    rm -f disk serial; truncate -s 20G disk
    timeout 420 $Q -m 2500 -smp 6 -bios /usr/share/OVMF/OVMF.fd -kernel vmlinuz -initrd initrd -append quiet -cdrom "$ISO" -drive if=virtio,format=raw,file=disk -serial file:serial > i.log 2>&1
    strings serial | tail -30; grep -aq '^finished 0' serial ;;
start)  # what was installed
    timeout 60 $Q -m 2200 -smp 4 -bios /usr/share/OVMF/OVMF.fd -drive if=virtio,format=raw,file=disk -monitor unix:$D/s,server,nowait > s.log 2>&1 &
    sleep 48; python3 -I "$H/hmp.py" $D/s "screendump $D/s.ppm" >/dev/null; wait; ffmpeg -loglevel error -y -i s.ppm -vf scale=800:-1 start.png; ls -la start.png ;;
esac
