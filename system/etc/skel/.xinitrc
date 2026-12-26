# start the whole session with a D-Bus session bus (notifications, portals, Flatpak and keyring need it)
if [ -z "$DBUS_SESSION_BUS_ADDRESS" ] && command -v dbus-run-session >/dev/null; then exec dbus-run-session -- sh "$0" "$@"; fi
export ENV="$HOME/.shrc"
export BROWSER="/usr/lib/nival/bin/obscurant"
export XDG_CURRENT_DESKTOP=JWM
export PATH="$HOME/.local/bin:/usr/lib/nival/bin:$PATH"
# VM screen gets a fixed size; real PCs keep the monitor's own best mode
if xrandr | grep -q '^Virtual-1 connected'; then xrandr --output Virtual-1 --mode 1920x1080 --dpi 126; else xrandr --dpi 126; fi
# games: keep up to 10 GB of compiled shaders so they don't stutter again next time (Mesa)
# resolution chosen in Settings > Appearance
[ -f "$HOME/.config/modern/resolution" ] && read -r o m < "$HOME/.config/modern/resolution" && xrandr --output "$o" --mode "$m" 2>/dev/null
export MESA_SHADER_CACHE_MAX_SIZE=10G
xsetroot -solid '#1e2a3a'
# audio starts in the background, so the desktop does not wait for it
(
    if pgrep -x pipewire >/dev/null; then pkill -x wireplumber; pkill -x pipewire-pulse; pkill -x pipewire; sleep 0.5; fi
    pipewire >/dev/null 2>&1 &
    i=0; while [ ! -S "$XDG_RUNTIME_DIR/pipewire-0" ] && [ $i -lt 40 ]; do sleep 0.05; i=$((i + 1)); done
    wireplumber >/dev/null 2>&1 &
    pipewire-pulse >/dev/null 2>&1 &
) &
[ -e /dev/virtio-ports/com.redhat.spice.0 ] && spice-vdagent >/dev/null 2>&1
# no accessibility bus (saves ~12 MB and some start-up time per GTK app)
export NO_AT_BRIDGE=1 GTK_A11Y=none
# services D-Bus starts on demand (like the Flatpak portal) must see it too
dbus-update-activation-environment NO_AT_BRIDGE GTK_A11Y DISPLAY XAUTHORITY 2>/dev/null
# apps you open use mimalloc: much faster with many threads; tuned to hand memory back quickly.
# skipped in lite mode (each app would use ~7 MB more)
if [ -e /usr/lib/libmimalloc.so.2 ] && ! grep -q '^lite' /run/nival-perf 2>/dev/null && [ ! -e "$HOME/.config/modern/no-mimalloc" ]; then
    export LD_PRELOAD=/usr/lib/libmimalloc.so.2 MIMALLOC_ARENA_EAGER_COMMIT=0 MIMALLOC_EAGER_COMMIT=0 MIMALLOC_PURGE_DELAY=100 MIMALLOC_ARENA_RESERVE=256KiB MIMALLOC_ALLOW_THP=1 MIMALLOC_ALLOW_LARGE_OS_PAGES=0
fi
# Nival's own faster memory, text and sorting functions (src: fast/); off with an empty file ~/.config/modern/no-fast
if [ -e /usr/lib/libnival-fast.so ] && [ ! -e "$HOME/.config/modern/no-fast" ]; then export LD_PRELOAD="/usr/lib/libnival-fast.so${LD_PRELOAD:+:$LD_PRELOAD}"; fi
# Nival's own jwm build: clicks in Steam's menus work (src: jwm/); off with an empty file ~/.config/modern/no-own-jwm
for own in "$HOME/.local/lib/nival-jwm/jwm" /usr/lib/nival/jwm; do
    if [ ! -e "$HOME/.config/modern/no-own-jwm" ] && "$own" -v >/dev/null 2>&1; then exec "$own"; fi
done
exec jwm
