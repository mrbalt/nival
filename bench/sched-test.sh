#!/bin/sh
# Compares the three CPU schedulers. Run in a terminal as yourself:  sh sched-test.sh
# doas asks for your password to switch; your own choice is put back at the end.
cd "$(dirname "$0")" || exit 1
. /etc/conf.d/nival-scx
mine=${SCHEDULER:-off}
load=
stop_load() { [ -n "$load" ] && kill $load 2>/dev/null; load=; }
finish() { stop_load; echo; echo "Putting back: $mine"; doas /usr/sbin/nival-scx-set "$mine"; }
doas true || exit 1
trap finish EXIT
trap 'exit 1' INT TERM HUP
n=$(./frames calibrate)
printf '\n%-12s %-6s %8s %11s %13s\n' scheduler load "late %" "typical ms" "worst 1% ms"
for round in 1 2; do
    for s in off scx_lavd scx_bpfland; do
        doas /usr/sbin/nival-scx-set $s >/dev/null || exit 1
        sleep 3
        printf '%-12s %-6s %8s %11s %13s\n' $s none $(./frames $n 10)
        for i in $(seq $(( $(nproc) * 2 ))); do setsid timeout 30 sh -c 'while :; do :; done' & load="$load $!"; done
        sleep 2
        printf '%-12s %-6s %8s %11s %13s\n' $s busy $(./frames $n 10)
        stop_load
        sleep 5
    done
done
