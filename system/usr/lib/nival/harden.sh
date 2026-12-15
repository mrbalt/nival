#!/bin/sh
# run with: doas sh /usr/lib/nival/harden.sh
set -e
echo "== Updating"; apk update; apk upgrade
echo "== Firewall (blocks incoming connections)"
apk add nftables
cat > /etc/nftables.nft <<'N'
#!/usr/sbin/nft -f
flush ruleset
table inet filter {
    chain input {
        type filter hook input priority 0; policy drop;
        iif "lo" accept
        ct state established,related accept
        ct state invalid drop
        meta l4proto { icmp, ipv6-icmp } accept
        udp dport { 68, 546 } accept
    }
    chain forward { type filter hook forward priority 0; policy drop; }
    chain output  { type filter hook output priority 0; policy accept; }
}
N
rc-update add nftables default
rc-service nftables restart
echo "== Remote login (SSH) off"
rc-service sshd stop || true; rc-update del sshd default || true
echo "== Unused admin service off"
rc-service polkit stop || true; rc-update del polkit default || true
echo "== Daily automatic updates"
mkdir -p /etc/periodic/daily
printf '#!/bin/sh\napk update && apk upgrade 2>&1 | logger -t autoupdate\n' > /etc/periodic/daily/autoupdate
chmod 755 /etc/periodic/daily/autoupdate
rc-update add crond default
echo "== Require a password for installs again"
rm -f /etc/doas.d/zz-apk.conf
echo "All done."
