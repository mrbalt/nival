export XCURSOR_THEME=Nival-triangle; echo "Xcursor.theme: Nival-triangle" | xrdb -merge 2>/dev/null; xsetroot -xcf "$HOME/.local/share/icons/Nival-triangle/cursors/left_ptr" 42 2>/dev/null
xset s 600 -dpms # blank
pkill -x xautolock; (for wait in 1 8; do sleep $wait; pgrep -x xautolock >/dev/null || setsid xautolock -time 10 -locker "$HOME/.local/bin/nival-lock" >/dev/null 2>&1 & done) >/dev/null 2>&1 & # autolock
pkill -f '[l]ocal/bin/nival-snap'; setsid "$HOME/.local/bin/nival-snap" >/dev/null 2>&1 & # window snapping
pgrep -f '[l]ocal/bin/nival-hotplug' >/dev/null || { setsid "$HOME/.local/bin/nival-hotplug" >/dev/null 2>&1 & } # monitors
pkill -f '[l]ocal/bin/nival-dock$'; [ -e "$HOME/.config/modern/old-dock" ] || { setsid "$HOME/.local/bin/nival-dock" >/dev/null 2>&1 & } # glass dock
pkill -f '[l]ocal/bin/nival-awake'; setsid "$HOME/.local/bin/nival-awake" >/dev/null 2>&1 & # no lock while watching
# the TV gets its own copy of the wallpaper, made at its size so the gradient stays smooth
# (skipped as soon as a different wallpaper is chosen, because that one is newer)
W="$HOME/Pictures/Wallpapers"
if [ "$W/tv.png" -nt "$W/current" ] && xrandr --listmonitors | grep -q '1: .*HDMI-1'; then
    feh --no-fehbg --bg-fill "$W/current" "$W/tv.png"
fi
(sleep 6; "$HOME/.local/bin/nival-warm") >/dev/null 2>&1 & # quicker first opens
pkill -f "[l]ocal/bin/nival-touch"; setsid "$HOME/.local/bin/nival-touch" >/dev/null 2>&1 & # touchscreen
