#!/bin/sh
# Faster sort, gzip and friends, and the best CPU scheduler for this PC.
#   doas sh ~/nival-fixes/speed/install.sh       undo:  doas sh ~/nival-fixes/speed/install.sh undo
[ "$(id -u)" = 0 ] || { echo "Run it with doas: doas sh $0"; exit 1; }
D=$(cd "$(dirname "$0")" && pwd) K=/var/lib/nival-old/speed; mkdir -p $K
if [ "$1" = undo ]; then
    [ -f $K/nival-scx ] && cp -p $K/nival-scx /etc/conf.d/nival-scx && { rc-service nival-scx stop; rc-service nival-scx start; } >/dev/null 2>&1
    [ -f $K/added ] && apk del $(cat $K/added) && rm -f $K/added
    echo "The scheduler and small tools from before are back."; exit 0
fi
[ -f $K/nival-scx ] || cp -p /etc/conf.d/nival-scx $K/nival-scx
new=; for p in coreutils gzip; do apk info -e $p >/dev/null || new="$new $p"; done
if [ -n "$new" ]; then if apk add $new; then echo "$new" >> $K/added; else echo "Could not get$new: is there internet? Going on without."; fi; fi
exec python3 -I "$D/tune.py" "${VS:-$D/../../nival-bench/vs}"
