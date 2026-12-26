#!/bin/sh
# A test, changes nothing for good:  doas sh ~/nival-fixes/speed/front.sh
[ "$(id -u)" = 0 ] || { echo "Run it with doas: doas sh $0"; exit 1; }
exec python3 -I "$(cd "$(dirname "$0")" && pwd)/front.py"
