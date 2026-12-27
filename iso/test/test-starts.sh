#!/bin/sh
# test-starts.sh WORKFOLDER [COUNT]: starts what test-pc.sh installed COUNT times at once, on a busy computer.
# Finds faults that only happen now and then (2026-12: the device service crashed in about 1 of 15 starts).
set -u; H=$(cd "$(dirname "$0")" && pwd); cd "$1" || exit 1; D=$PWD; n=${2:-5}
for i in 1 2 3 4 5 6 7 8; do timeout 22 sh -c 'while :; do :; done' & done
for i in $(seq $n); do rm -f r$i.ppm; timeout 52 qemu-system-x86_64 -enable-kvm -cpu host -vga std -display none -nic none -m 1300 -smp 4 -bios /usr/share/OVMF/OVMF.fd \
    -drive if=virtio,format=raw,file=disk,snapshot=on -monitor unix:$D/r$i,server,nowait > r$i.log 2>&1 & done
sleep 45; for i in $(seq $n); do python3 -I "$H/hmp.py" "$D/r$i" "screendump $D/r$i.ppm" >/dev/null & done; wait
bad=0; for i in $(seq $n); do s=$(gzip -c r$i.ppm | wc -c); [ "$s" -gt 100000 ] && w=ok || { w=STUCK; bad=$((bad+1)); }; echo "start $i: $w ($s)"; done
[ $bad = 0 ]
