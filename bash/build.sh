#!/bin/sh
# Nival's Bash: the same source, fixes and options as Alpine's, but built for speed instead of size (-O3, trained with real scripts).
# Works on every 64-bit PC. Run inside the unpacked, patched source. Result: ./bash
set -e
conf() { ./configure --prefix=/usr --bindir=/bin --mandir=/usr/share/man --infodir=/usr/share/info --with-curses --disable-nls --enable-readline \
    --without-bash-malloc --with-installed-readline CFLAGS="-O3 -fno-plt -fno-semantic-interposition $1 -DSYS_BASHRC='\"/etc/bash/bashrc\"'" LDFLAGS="-Wl,-O1,--as-needed,-z,now $1" >conf.log 2>&1
    make y.tab.c >make.log 2>&1; make -j10 builtins/libbuiltins.a >>make.log 2>&1; make -j10 >>make.log 2>&1; }
P=$PWD/prof; rm -rf "$P"; mkdir "$P"
conf "-fprofile-generate -fprofile-update=atomic -fprofile-dir=$P"
cat > train.sh <<'T'
f() { local a=$1 b; b=${a#*-}; [[ $b == *x* ]] && return 1; echo "${b%%.*}"; }
declare -A m; n=()
for ((i = 0; i < 30000; i++)); do ((x += i % 7)); s=${x:0:3}; m[$((i % 97))]+=$s; [ "$i" -gt 5 ] && :; case $s in 1*) k=1;; *2) k=2;; esac; done
for i in {1..4000}; do n+=("item-$i.txt"); f "a-$i.b" >/dev/null; done
for v in "${n[@]}"; do w=${v//t/T}; w=${w^^}; [[ $v =~ ([0-9]+) ]] && z=${BASH_REMATCH[1]}; printf -v q '%05d' "$z"; done
while IFS=' ' read -r a b c; do t=$b; done < <(for i in {1..6000}; do echo "one $i three four"; done)
i=0; while [ $i -lt 20000 ]; do i=$((i + 1)); done
for i in {1..150}; do r=$(echo "$i" | cat); done; echo "${#m[@]} ${#n[@]} $r" ; IFS=,; echo "${n[*]:0:3}"; cat <<< "$s" >/dev/null; sort <(echo b) <(echo a) >/dev/null
T
for i in 1 2 3; do ./bash train.sh; done
make clean >/dev/null 2>&1
conf "-fprofile-use=$P -fprofile-dir=$P -fprofile-partial-training -Wno-missing-profile -Wno-coverage-mismatch"
strip bash; ls -la bash; ./bash --version | head -1
