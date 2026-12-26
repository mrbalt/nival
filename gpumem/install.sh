#!/bin/sh
# doas sh install.sh           full memory speed for the NVIDIA card in games
# doas sh install.sh 150       the same, and 150 MHz more core speed in games, for the card in this PC only
# doas sh install.sh 0         no extra core speed any more        undo: doas sh install.sh undo
[ "$(id -u)" = 0 ] || { echo "Run it with doas: doas sh $0"; exit 1; }
D=$(cd "$(dirname "$0")" && pwd); S=nival-gpumem; C=/etc/nival-gpu.conf
case "$1" in ''|undo) ;; *[!0-9]*) echo "Give a number from 0 to 200"; exit 1 ;; *) [ "$1" -le 200 ] || { echo "200 is the most"; exit 1; } ;; esac
rc-service $S stop >/dev/null 2>&1
if [ "$1" = undo ]; then rc-update del $S default >/dev/null 2>&1; rm -f /etc/init.d/$S /usr/lib/nival/bin/$S $C; echo "Removed."; exit 0; fi
install -m 755 $D/$S /usr/lib/nival/bin/$S && install -m 755 $D/$S.init /etc/init.d/$S || exit 1
if [ "$1" = 0 ]; then rm -f $C; elif [ -n "$1" ]; then
    id=$(nvidia-smi --id=0 --query-gpu=uuid --format=csv,noheader); case $id in GPU-*) echo "$id $1" > $C; chmod 644 $C ;; *) echo "The card did not answer, no extra core speed set" ;; esac; fi
rc-update add $S default >/dev/null 2>&1; rc-update -u >/dev/null 2>&1; rc-service $S start
sleep 1; rc-service $S status; [ -s $C ] && echo "In games: +$(awk '{ print $2 }' $C) MHz, for this card only"
