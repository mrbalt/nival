#!/bin/sh
# Login screen, power modes and fan control in C, the quicker Boost, and old backups out of the way.
#   doas sh ~/nival-fixes/polish/install.sh          undo:  doas sh ~/nival-fixes/polish/install.sh undo
[ "$(id -u)" = 0 ] || { echo "Run it with doas: doas sh $0"; exit 1; }
D=$(cd "$(dirname "$0")" && pwd) K=/var/lib/nival-old/polish L=/usr/lib/nival/bin
FILES="/usr/local/bin/nival-greeter /etc/init.d/nival-powerd /etc/init.d/nival-fan-guard"
has_fans() { [ "$(cat /sys/class/dmi/id/board_name 2>/dev/null)" = 8DD0 ]; }
back() { for f in $FILES; do [ -f "$K$f" ] && cp -p "$K$f" "$f"; done; }
# always stop with the service file that started it, before that file is changed
halt() { rc-service nival-powerd stop >/dev/null 2>&1; [ -f /etc/init.d/nival-fan-guard ] && rc-service nival-fan-guard stop >/dev/null 2>&1; }
restart() { rc-service nival-powerd restart >/dev/null 2>&1; [ -f /etc/init.d/nival-fan-guard ] && rc-service nival-fan-guard restart >/dev/null 2>&1; }
if [ "$1" = undo ]; then halt; back; restart; echo "The old login screen, power and fan control are back. (Boost: doas sh $D/../boost/install.sh undo. Tidied files: /var/lib/nival-old/bin)"; exit 0; fi

sh "$D/../boost/install.sh"                                     # also puts every overclock back to normal first
for f in $FILES; do [ -f "$f" ] && [ ! -f "$K$f" ] && mkdir -p "$K${f%/*}" && cp -p "$f" "$K$f"; done
for b in nival-greeter-bin nival-hw; do install -m 755 "$D/$b" $L/$b.new && mv $L/$b.new $L/$b || exit 1; done
if ldd $L/nival-greeter-bin 2>&1 | grep -qiE 'not found|error'; then echo "Login screen: a library is missing, kept the old one"
else install -m 755 "$D/nival-greeter" /usr/local/bin/nival-greeter.new && mv /usr/local/bin/nival-greeter.new /usr/local/bin/nival-greeter && echo "Login screen: new"; fi

halt
home=$(sed -n 's/^command_args="\(.*\)"$/\1/p' $K/etc/init.d/nival-powerd)
cat > /etc/init.d/nival-powerd <<END
#!/sbin/openrc-run
description="Nival power modes"
supervisor=supervise-daemon
command=$L/nival-hw
command_args="power ${home:-/home}"
pidfile=/run/nival-powerd.pid
respawn_delay=2
respawn_max=0
depend() { after local tlp; }
END
[ -f $K/etc/init.d/nival-fan-guard ] && sed "s#^command=.*#command=$L/nival-hw\ncommand_args=fans#" $K/etc/init.d/nival-fan-guard > /etc/init.d/nival-fan-guard
chmod 755 /etc/init.d/nival-powerd /etc/init.d/nival-fan-guard 2>/dev/null
rm -f /run/nival-power.status /run/nival-power.status.nap /run/nival-fans/status
restart; sleep 6; ok=1
[ -s /run/nival-power.status ] || ok=0
if has_fans; then [ -s /run/nival-fans/status ] || ok=0; fi
if [ $ok = 1 ]; then echo "Power and fans: new   ($(cat /run/nival-power.status); fans $(cat /run/nival-fans/status 2>/dev/null))"
else halt; cp -p "$K/etc/init.d/nival-powerd" /etc/init.d/; [ -f $K/etc/init.d/nival-fan-guard ] && cp -p $K/etc/init.d/nival-fan-guard /etc/init.d/; restart; echo "Power and fans: the new ones did not answer, the old ones are back"; fi

mkdir -p /var/lib/nival-old/bin; n=0
for f in $L/*.before-*; do [ -f "$f" ] && mv "$f" /var/lib/nival-old/bin/ && n=$((n + 1)); done
echo "Tidied: $n old files moved to /var/lib/nival-old/bin"
