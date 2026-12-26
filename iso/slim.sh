#!/bin/sh
# Takes the builder's own tools (Docker, GitHub's tool, compilers, virtual PC) out of the image. Runs inside it: slim.sh [--try]
# Libraries that Nival's own programs use, but that only came along with the compilers, are kept by name.
set -eu; TRY=; [ "${1:-}" = --try ] && TRY=1
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
OUT="docker docker-cli docker-cli-buildx docker-engine docker-openrc containerd containerd-openrc github-cli
 build-base gcc g++ make patch fortify-headers mingw-w64-gcc qemu-system-x86_64 qemu-ui-gtk qemu-ui-sdl ovmf autoconf autoconf-archive automake libtool gtk-doc"
own() { find /usr/lib/nival /usr/local /usr/lib/libnival* /etc/skel/.local ${EXTRA:-} -type f \( -perm -100 -o -name '*.so*' \) 2>/dev/null | while read -r f; do
    [ "$(head -c 4 "$f" 2>/dev/null | tail -c 3)" = ELF ] && echo "$f"; done; true; }
libs() { while read -r f; do case $f in */nvidia/*) continue ;; esac; ldd "$f" 2>&1 | sed "s#^#$f: #"; done < "$T/own"; true; }
own > "$T/own"; libs > "$T/before"
awk '$3 == "=>" { print $4 }' "$T/before" | sort -u | grep '^/' | xargs -r -n 1 readlink -f | grep -v '^/usr/lib/nival\|^/usr/lib/libnival' | sort -u |
    while read -r l; do apk info -qW "$l" 2>/dev/null; done | sort -u | sed -E 's/-[0-9][^-]*-r[0-9]+$//' > "$T/keep"
{ cat /etc/apk/world; echo $OUT | tr ' ' '\n'; } | sed 's/[=<>~@].*//' | grep -E '^\.nival-|-dev$' > "$T/dev" || true
{ echo $OUT | tr ' ' '\n'; cat "$T/dev"; } | sort -u | while read -r p; do apk info -e "$p" >/dev/null 2>&1 && echo "$p"; done > "$T/del" || true
echo "own programs: $(wc -l < "$T/own"), libraries kept by name: $(wc -l < "$T/keep"), taken out by name: $(wc -l < "$T/del")"
if [ -n "$TRY" ]; then cp "$T/keep" "$T/del" "$T/own" "$T/before" "${TRYDIR:?}/"; exit 0; fi
apk add --no-network --commit-hooks=no $(cat "$T/keep") >/dev/null
apk del --no-network --commit-hooks=no $(cat "$T/del") > "$T/log" 2>&1 || { tail -15 "$T/log"; exit 1; }
tail -1 "$T/log"
for p in docker-engine containerd github-cli gcc g++ mingw-w64-gcc qemu-system-x86_64 musl-dev; do ! apk info -e $p >/dev/null 2>&1 || { echo "Still there: $p"; tail -15 "$T/log"; exit 1; }; done
libs > "$T/after"
grep -iE 'not found|error' "$T/before" | sort -u > "$T/b" || true; grep -iE 'not found|error' "$T/after" | sort -u > "$T/a" || true
if [ -n "$(comm -13 "$T/b" "$T/a")" ]; then echo "Own programs would miss something:"; comm -13 "$T/b" "$T/a" | head; exit 1; fi
