#!/bin/sh
# Nival against CachyOS. On each system: restart, plug in the charger, power mode Performance, open only a terminal, then
#   sh run.sh             the full run, about 6 minutes (3D windows open near the end)
#   sh run.sh --compare   only show the comparison
command -v python3 >/dev/null || { echo "Python 3 is missing"; exit 1; }
exec python3 -I "$(cd "$(dirname "$0")" && pwd)/bench.py" "$@"
