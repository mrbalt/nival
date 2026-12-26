#!/bin/sh
# Nival for arm64, step 2 (root): rebuild Nival's own programs inside the arm64 system.     sh stage2.sh WORKFOLDER HOME
set -eu; umask 022
W=$1; H=$2; R=$W/root; B=$R/build; S=$H/nival-src
grep -q " $W " /proc/mounts || { echo "run step 1 first"; exit 1; }
cp /etc/resolv.conf "$R/etc/resolv.conf.build"
mkdir -p "$W/apk"
echo "== tools for building"
apk add --root "$R" --arch aarch64 --cache-dir "$W/apk" --no-progress --virtual .nival-build build-base pkgconf cairo-dev pango-dev glib-dev libx11-dev libxext-dev \
    libxrandr-dev libxi-dev libxcb-dev meson samurai libev-dev libconfig-dev pcre2-dev pixman-dev mesa-dev libepoxy-dev dbus-dev uthash-dev \
    xcb-util-image-dev xcb-util-renderutil-dev xcb-util-dev libxft-dev libxpm-dev libxmu-dev libxinerama-dev librsvg-dev gdk-pixbuf-dev fribidi-dev \
    libjpeg-turbo-dev libpng-dev libxrender-dev lightdm-dev autoconf automake gettext-dev 2>&1 | tail -2; [ -x "$R/usr/bin/gcc" ] || { echo "no compiler"; exit 1; }
mkdir -p "$B/keep"; [ -z "${3:-}" ] || mv "$B/out" "$R/build.keep"; rm -rf "$B" ; mkdir -p "$B"; [ -d "$R/build.keep" ] && mv "$R/build.keep" "$B/out" || mkdir "$B/out"
for d in shell greeter desk cores fast; do mkdir "$B/$d"; cp "$S/$d"/*.[ch] "$S/$d/Makefile" "$B/$d/" 2>/dev/null || true; done
cp "$H/nival-repo/shell/nival-burn.c" "$B/"; cp -r "$H/.cache/nival-jwmbuild/jwm-2.4.6" "$B/jwm"; find "$B/jwm" -name "*.o" -delete; rm -f "$B/jwm/src/jwm"; cp -r "$H/nival-repo/compositor" "$B/picom"
mkdir "$B/malloc"; tar xzf "$H/.cache/nival-mimalloc/mimalloc-2.5.2.tar.gz" -C "$B/malloc" --strip-components=1; cp "$S/malloc/build.sh" "$B/malloc/"
cat > "$B/go.sh" <<'G'
cd /build; ok() { [ -s "$1" ] && cp "$1" "/build/out/$2" && echo "built $2" || echo "FAILED $2"; }
one() { case $1 in
    shell) make -C shell clean >/dev/null; make -C shell -j6 >shell.log 2>&1; for f in nival-settings nival-tools nival-boost-app; do ok shell/$f $f; done; ok shell/nival-shell nival-dock ;;
    greeter) make -C greeter >greeter.log 2>&1; ok greeter/nival-greeter-bin nival-greeter-bin ;;
    desk) make -C desk >desk.log 2>&1; ok desk/nival-desk nival-desk; ok desk/nival-hw nival-hw ;;
    cores) make -C cores nival-cores >cores.log 2>&1; ok cores/nival-cores nival-cores ;;
    learn) make -C fast nival-applearn >learn.log 2>&1; ok fast/nival-applearn nival-applearn ;;
    burn) gcc -O3 -s -o burn nival-burn.c -lpthread -lm >burn.log 2>&1; ok burn nival-burn ;;
    malloc) (cd malloc && sh build.sh) >malloc.log 2>&1; ok malloc/libnival-malloc.so libnival-malloc.so ;;
    jwm) (cd jwm && { [ -x configure ] || ./autogen.sh; } && ./configure --prefix=/usr --sysconfdir=/etc --disable-rpath && make -j6) >jwm.log 2>&1; strip jwm/src/jwm; ok jwm/src/jwm jwm ;;
    picom) (cd picom && meson setup out --buildtype=release -Dunittest=false -Dwith_docs=false && ninja -C out -j6) >picom.log 2>&1; strip picom/out/src/picom; ok picom/out/src/picom picom ;;
esac; }
for p in "$@"; do one $p & done; wait
G
chroot "$R" sh /build/go.sh ${3:-shell greeter desk cores learn burn malloc jwm picom}
