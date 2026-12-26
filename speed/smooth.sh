#!/bin/sh
# The kernel's own scheduler, without automatic grouping: fast cores used well, and no late frames when the PC is busy.
#   doas sh ~/nival-fixes/speed/smooth.sh       undo:  doas sh ~/nival-fixes/speed/smooth.sh undo
[ "$(id -u)" = 0 ] || { echo "Run it with doas: doas sh $0"; exit 1; }
G=/proc/sys/kernel/sched_autogroup_enabled S=/etc/sysctl.d/99-nival-scheduler.conf C=/etc/conf.d/nival-scx K=/var/lib/nival-old/speed
mkdir -p $K
if [ "$1" = undo ]; then
    rm -f $S; echo 1 > $G; [ -f $K/nival-scx ] && cp -p $K/nival-scx $C
    rc-service nival-scx stop >/dev/null 2>&1; rc-service nival-scx start >/dev/null 2>&1
    echo "Back to the scheduler from before: $(cat /sys/kernel/sched_ext/root/ops 2>/dev/null || echo none)"; exit 0
fi
[ -f $K/nival-scx ] || cp -p $C $K/nival-scx
rc-service nival-scx stop >/dev/null 2>&1
printf 'SCHEDULER=off\nSCX_FLAGS=""\n' > $C
printf '# one share per program, not per terminal or background job: games stay smooth while the PC is busy\nkernel.sched_autogroup_enabled = 0\n' > $S
echo 0 > $G; sleep 1
echo "Scheduler: $(cat /sys/kernel/sched_ext/root/ops 2>/dev/null || echo "the kernel's own"), grouping: $(cat $G) (0 is off)"
