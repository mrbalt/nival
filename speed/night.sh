#!/bin/sh
# The speed changes of 2026-12-25: medium memory pages, a SQLite that sorts in memory, a quicker gzip.   undo: sh night.sh undo   (as root)
[ "$(id -u)" = 0 ] || { echo "Run it with doas: doas sh $0"; exit 1; }
D=$(cd "$(dirname "$0")" && pwd); K=/var/lib/nival-old/night; Q=/usr/lib/libsqlite3.so.3.54.1; P=/sys/kernel/mm/transparent_hugepage/hugepages-64kB/enabled; I=/etc/init.d/nival-perf
mkdir -p $K
if [ "$1" = undo ]; then
    [ -f $K/nival-perf ] && cp -p $K/nival-perf $I; echo never > $P
    [ -f $K/libsqlite3 ] && [ -f $Q ] && cp -p $K/libsqlite3 $Q.new && mv -f $Q.new $Q; [ -f $K/gzip ] && cp -p $K/gzip /bin/gzip.new && mv -f /bin/gzip.new /bin/gzip; echo "Undone."; exit 0
fi
[ -f $K/nival-perf ] || cp -p $I $K/nival-perf
[ -f $K/libsqlite3 ] || cp -p $Q $K/libsqlite3 || exit 1
grep -q hugepages-64kB $I || sed -i '/# give back huge pages that are mostly empty/i\    # medium pages (64 KB): programs get memory in fewer, bigger steps. About 10 MB more for a browser\n    case $r in lite*) ;; *) echo always > /sys/kernel/mm/transparent_hugepage/hugepages-64kB/enabled 2>/dev/null ;; esac' $I
sh -n $I || { cp -p $K/nival-perf $I; echo "STOPPED: the service file came out wrong, put back."; exit 1; }
echo always > $P
# a newer SQLite from Alpine simply replaces this one
[ -f $Q ] && install -m 755 "$D/sqlite/libsqlite3.so.3.54.1" $Q.new && mv -f $Q.new $Q
# GNU gzip built with clang: 12% faster. A newer one from Alpine replaces it too
[ -f $K/gzip ] || cp -p /bin/gzip $K/gzip
[ -f "$D/gzip/gzip" ] && install -m 755 "$D/gzip/gzip" /bin/gzip.new && mv -f /bin/gzip.new /bin/gzip
echo "Pages: $(cat $P)"
