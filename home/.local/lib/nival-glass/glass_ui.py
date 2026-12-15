#!/usr/bin/env python3
"""Nival Settings in dark liquid glass.

Every page still runs the code in /usr/lib/nival/bin/settings; this is only a new front.
"""
import json
import math
import os
import runpy
import shutil
import subprocess

import cairo
import gi

gi.require_version("Gtk", "3.0")
gi.require_version("Gdk", "3.0")
from gi.repository import Gdk, Gio, GLib, Gtk

HOME = os.path.expanduser("~")
CLASSIC = "/usr/lib/nival/bin/settings"
EQ = HOME + "/.local/bin/eq"


def classic(function):
    """Run one page (a shell function) from the original settings script."""
    script = 'f=$(mktemp); sed "/^case \\$1 in battery)/,\\$d" %s > "$f"; . "$f"; rm -f "$f"; %s' % (CLASSIC, function)
    return ["sh", "-c", 'PATH="$HOME/.local/lib/nival-glass:$PATH"; ' + script]


def term(title, command):
    return ["kitty", "--title", title, "sh", "-c", command + "; echo; echo 'Press Enter to close'; read x"]


SECTIONS = [
    ("Look", [
        ("Appearance", "Wallpaper, accent, glass", "preferences-desktop-theme", ["sh", "-c", 'PATH="$HOME/.local/lib/nival-glass:$PATH" exec /usr/lib/nival/bin/settings-appearance']),
        ("Monitors", "Screens and scaling", "video-display", "page:monitors"),
        ("Dock", "Icons, previews, clock", "user-desktop", classic("dock")),
        ("Quick menu", "What it shows", "view-grid", classic("quickmenu")),
    ]),
    ("Devices", [
        ("Sound", "Volume and devices", "audio-volume-high", "page:sound"),
        ("Mouse and keyboard", "Speed, repeat, layout", "input-mouse", classic("mouse")),
        ("Screen and lock", "Blanking and auto-lock", "system-lock-screen", classic("power")),
        ("Battery", "Charge and status", "battery", "page:battery"),
        ("Printers", "Add and manage", "printer",
         ["sh", "-c", "doas -n /usr/sbin/nival-printing 2>/dev/null || doas /usr/sbin/nival-printing; system-config-printer"]),
    ]),
    ("Apps", [
        ("Install an app", "Browse the store", "system-software-install", ["/usr/lib/nival/bin/appstore"]),
        ("Software updates", "Upgrade everything", "system-software-update",
         term("Updates", "doas apk update && doas apk upgrade -i")),
        ("Startup apps", "Run at login", "system-run", None),
    ]),
    ("System", [
        ("Security", "Firewall, password, backup", "security-high", classic("security")),
        ("Performance", "Boot time and speed", "utilities-system-monitor", classic("perfpage")),
        ("Snapshots", "Roll back changes", "document-revert", None),
        ("Time zone", "Where you are", "preferences-system-time", term("Time zone", "doas setup-timezone")),
        ("Firmware updates", "Keep hardware current", "application-x-firmware",
         term("Firmware updates", "doas rc-service fwupd start >/dev/null 2>&1; fwupdmgr refresh; echo; "
                                  "fwupdmgr get-updates && fwupdmgr update")),
        ("Keyboard shortcuts", "Every key combo", "input-keyboard", classic("keys")),
        ("About", "This computer", "computer", classic("about")),
    ]),
]


def accent():
    try:
        for line in open(HOME + "/.config/modern/settings.env"):
            if line.startswith("ACCENT="):
                value = line.split("=", 1)[1].strip().strip("'\"")[:7]
                Gdk.RGBA().parse(value)
                return value
    except OSError:
        pass
    return "#5b6cc9"


def css():
    a = Gdk.RGBA()
    a.parse(accent())
    tint = "%d,%d,%d" % (a.red * 255, a.green * 255, a.blue * 255)
    return ("""
* { font-family: Inter; color: #ffffff; outline-color: transparent; -gtk-icon-shadow: none; }
window { background: transparent; }
scrolledwindow, viewport, flowbox, flowboxchild { background: transparent; border: none; box-shadow: none; padding: 0; }
.title { font-size: 28px; font-weight: 800; text-shadow: 0 1px 3px rgba(0,0,0,0.55); }
.dim { color: rgba(255,255,255,0.72); font-size: 11px; text-shadow: 0 1px 2px rgba(0,0,0,0.6); }
.section { color: rgba(255,255,255,0.72); font-size: 12px; font-weight: 700; text-shadow: 0 1px 2px rgba(0,0,0,0.6); }
/* glass: hardly any fill, light caught on the top-left and bottom-right edges */
button, entry, .bubble {
  background-image: linear-gradient(150deg, rgba(255,255,255,0.11), rgba(255,255,255,0.015) 38%, rgba(255,255,255,0.0) 70%, rgba(255,255,255,0.07));
  background-color: rgba(0,0,0,0.34); border: none; text-shadow: 0 1px 2px rgba(0,0,0,0.55);
  box-shadow: inset 1px 1px 0 rgba(255,255,255,0.30), inset -1px -1px 0 rgba(255,255,255,0.14),
              inset 0 0 12px rgba(255,255,255,0.05), 0 8px 22px rgba(0,0,0,0.28);
}
button { border-radius: 28px; padding: 14px; transition: all 200ms ease; }
button:hover, button:focus {
  background-color: rgba(255,255,255,0.10);
  box-shadow: inset 1px 1px 0 rgba(255,255,255,0.75), inset -1px -1px 0 rgba(255,255,255,0.45),
              inset 0 0 18px rgba(255,255,255,0.14), 0 10px 28px rgba(0,0,0,0.35);
}
button:active { background-color: rgba(255,255,255,0.22); }
entry { border-radius: 999px; padding: 9px 16px; caret-color: #ffffff; }
.pill { border-radius: 999px; padding: 7px 18px; }
.round { padding: 7px 14px; }
.pill.on { background-color: rgba(TINT,0.55); }
.bubble { border-radius: 999px; padding: 11px; }
.name { font-weight: 700; font-size: 13px; text-shadow: 0 1px 2px rgba(0,0,0,0.6); }
""").replace("TINT", tint)


def rounded(cr, x, y, w, h, r):
    cr.new_sub_path()
    cr.arc(x + w - r, y + r, r, -math.pi / 2, 0)
    cr.arc(x + w - r, y + h - r, r, 0, math.pi / 2)
    cr.arc(x + r, y + h - r, r, math.pi / 2, math.pi)
    cr.arc(x + r, y + r, r, math.pi, 1.5 * math.pi)
    cr.close_path()


def paint_glass(window, cr):
    """Liquid glass: clear dark body, liquid highlights and a bright, thick-looking rim."""
    w, h = window.get_allocated_width(), window.get_allocated_height()
    clear = window.get_screen().is_composited()
    cr.set_operator(cairo.OPERATOR_SOURCE)
    cr.set_source_rgba(0, 0, 0, 0)
    cr.paint()
    cr.set_operator(cairo.OPERATOR_OVER)
    rounded(cr, 1, 1, w - 2, h - 2, 38)
    cr.set_source_rgba(0, 0, 0, 0.62 if clear else 1)
    cr.fill_preserve()
    a = Gdk.RGBA()
    a.parse(accent())
    for cx, cy, radius, color in ((0, 0, 0.55, (1, 1, 1, 0.09)), (w, h, 0.65, (a.red, a.green, a.blue, 0.10)),
                                  (w * 0.85, 0, 0.35, (1, 1, 1, 0.07))):
        glow = cairo.RadialGradient(cx, cy, 0, cx, cy, max(w, h) * radius)
        glow.add_color_stop_rgba(0, *color)
        glow.add_color_stop_rgba(1, color[0], color[1], color[2], 0)
        cr.set_source(glow)
        cr.fill_preserve()
    cr.new_path()
    # outer rim: lit from the top left, with a second glint on the bottom right
    rim = cairo.LinearGradient(0, 0, w, h)
    for stop, alpha in ((0, 0.85), (0.2, 0.22), (0.55, 0.08), (0.82, 0.18), (1, 0.60)):
        rim.add_color_stop_rgba(stop, 1, 1, 1, alpha)
    cr.set_source(rim)
    for inset, width in ((1, 1.6), (4, 0.6)):
        rounded(cr, inset, inset, w - 2 * inset, h - 2 * inset, 39 - inset)
        cr.set_line_width(width)
        cr.stroke()
    return False


def drag_window(window, event):
    """There is no title bar, so any empty spot moves the window."""
    if event.button == 1:
        window.begin_move_drag(event.button, int(event.x_root), int(event.y_root), event.time)
    return False


def status():
    parts = []
    try:
        mem = {l.split(":")[0]: int(l.split()[1]) for l in open("/proc/meminfo")}
        parts.append("RAM %.1f of %.1f GB free" % (mem["MemAvailable"] / 1048576, mem["MemTotal"] / 1048576))
        parts.append("Disk %d GB free" % (shutil.disk_usage("/").free / 1e9))
        for name in os.listdir("/sys/class/power_supply"):
            if name.startswith("BAT"):
                parts.append("Battery %s%%" % open("/sys/class/power_supply/%s/capacity" % name).read().strip())
    except (OSError, KeyError, ValueError):
        pass
    return "   •   ".join(parts)


def start(command):
    subprocess.Popen(command, start_new_session=True)


class Settings(Gtk.Window):
    def __init__(self):
        super().__init__(title="Settings")
        self.set_default_size(900, 720)
        self.set_position(Gtk.WindowPosition.CENTER)
        self.set_icon_name("preferences-system")
        visual = self.get_screen().get_rgba_visual()
        if visual:
            self.set_visual(visual)
        self.set_decorated(False)      # no window-manager frame, so the glass is really clear
        self.set_app_paintable(True)
        self.connect("draw", paint_glass)
        self.connect("key-press-event", self.key)
        self.add_events(Gdk.EventMask.BUTTON_PRESS_MASK)
        self.connect("button-press-event", drag_window)

        outer = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=14, border_width=24)
        self.add(outer)
        top = Gtk.Box(spacing=16)
        close = self.pill("✕", lambda _b: self.close())
        close.set_tooltip_text("Close")
        close.get_style_context().add_class("round")
        top.pack_end(close, False, False, 0)
        self.back = self.pill("‹  Back", lambda _b: self.go_back())
        self.back.set_no_show_all(True)
        top.pack_start(self.back, False, False, 0)
        heading = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
        self.title = self.label("Settings", "title")
        heading.pack_start(self.title, False, False, 0)
        self.info = self.label(status(), "dim")
        heading.pack_start(self.info, False, False, 0)
        top.pack_start(heading, False, False, 0)
        self.search = Gtk.SearchEntry(placeholder_text="Search settings", width_chars=22, valign=Gtk.Align.CENTER)
        self.search.connect("search-changed", self.filter)
        self.search.connect("activate", self.open_first)
        top.pack_end(self.search, False, False, 0)
        outer.pack_start(top, False, False, 0)

        self.stack = Gtk.Stack(transition_duration=180)
        outer.pack_start(self.stack, True, True, 0)
        scroll = Gtk.ScrolledWindow(hscrollbar_policy=Gtk.PolicyType.NEVER)
        self.stack.add_named(scroll, "home")
        self.page_scroll = Gtk.ScrolledWindow(hscrollbar_policy=Gtk.PolicyType.NEVER)
        self.page = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12, margin_end=8)
        self.page_scroll.add(self.page)
        self.stack.add_named(self.page_scroll, "page")
        self.pages, self.styled, self.asking = {}, set(), None
        self.serve()
        body = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=8, margin_end=8)
        scroll.add(body)
        self.groups, self.all_tiles = [], []
        for section, items in SECTIONS:
            title = self.label(section.upper(), "section")
            title.set_margin_top(8)
            flow = Gtk.FlowBox(selection_mode=Gtk.SelectionMode.NONE, homogeneous=True,
                               max_children_per_line=4, min_children_per_line=3,
                               column_spacing=14, row_spacing=14)
            tiles = []
            for name, about, icon, command in items:
                tile = self.tile(name, about, icon)
                tile.connect("clicked", self.open, name, command)
                flow.add(tile)
                tiles.append((tile, (name + " " + about + " " + section).lower()))
                self.all_tiles.append(tiles[-1])
            flow.set_filter_func(lambda child: self.search.get_text().lower() in
                                 next(t for b, t in self.all_tiles if b is child.get_child()))
            body.pack_start(title, False, False, 0)
            body.pack_start(flow, False, False, 0)
            self.groups.append((title, flow, tiles))
        GLib.timeout_add_seconds(5, self.tick)

    def label(self, text, style):
        label = Gtk.Label(label=text, xalign=0)
        label.get_style_context().add_class(style)
        return label

    def pill(self, text, action):
        button = Gtk.Button(label=text, valign=Gtk.Align.CENTER)
        button.get_style_context().add_class("pill")
        button.connect("clicked", action)
        return button

    def tile(self, name, about, icon):
        button = Gtk.Button()
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=5)
        theme = Gtk.IconTheme.get_default()
        symbol = icon + "-symbolic"
        image = Gtk.Image.new_from_icon_name(symbol if theme.has_icon(symbol) else icon, Gtk.IconSize.DIALOG)
        image.set_pixel_size(22)
        bubble = Gtk.Box(halign=Gtk.Align.START)
        bubble.get_style_context().add_class("bubble")
        bubble.pack_start(image, False, False, 0)
        box.pack_start(bubble, False, False, 4)
        box.pack_start(self.label(name, "name"), False, False, 0)
        detail = self.label(about, "dim")
        detail.set_ellipsize(3)
        box.pack_start(detail, False, False, 0)
        button.add(box)
        return button

    def open(self, _button, name, command):
        if isinstance(command, str):
            self.show_module(command.split(":")[1])
        elif command:
            start(command)
        elif name == "Startup apps":
            start(["sh", "-c", 'S="$HOME/.config/modern/session.sh"; "$HOME/.local/lib/nival-glass/yad" '
                   '--title="Startup commands (one per line, end with &)" --text-info --editable --filename="$S" '
                   '--button=Cancel:1 --button=Save:0 > "$S.new" && mv "$S.new" "$S" || rm -f "$S.new"'])
        else:
            self.snapshots()

    # ---- pages inside this window -----------------------------------------
    def present_page(self, title, widget):
        for child in self.page.get_children():
            self.page.remove(child)
        self.page.pack_start(widget, True, True, 0)
        widget.show_all()
        self.title.set_text(title)
        self.back.show()
        self.search.hide()
        self.stack.set_transition_type(Gtk.StackTransitionType.CROSSFADE)
        self.stack.set_visible_child_name("page")
        self.page_scroll.get_vadjustment().set_value(0)

    def show_home(self):
        self.title.set_text("Settings")
        self.back.hide()
        self.search.show()
        self.stack.set_visible_child_name("home")
        return False

    def go_back(self):
        if self.asking:
            self.answer(252, "")
        self.show_home()

    def style(self, key, extra):
        if key not in self.styled:
            self.styled.add(key)
            provider = Gtk.CssProvider()
            provider.load_from_data(extra.encode())
            Gtk.StyleContext.add_provider_for_screen(Gdk.Screen.get_default(), provider,
                                                     Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION + 2)

    def show_module(self, which):
        """Sound, Battery and Monitors: take the panel out of its own window and show it here."""
        if which not in self.pages:
            module = runpy.run_path(HOME + "/.local/bin/nival-" + which, run_name="embed")
            cls = module["gui"](embed=True) if which == "monitors" else module[which.capitalize()]
            self.style(which, module.get("CSS", ""))
            window = cls()
            panel = window.get_child()
            window.remove(panel)
            panel.set_border_width(0)
            if which == "monitors":
                window.host = Gtk.Box(orientation=Gtk.Orientation.VERTICAL)
                window.host.add(panel)
                panel = window.host
            self.drop_own_header(panel)
            self.pages[which] = (window, panel)
            GLib.set_prgname("nival-settings")
        self.present_page(which.capitalize(), self.pages[which][1])

    def drop_own_header(self, widget):
        """The page's close button and repeated title are not needed here."""
        if isinstance(widget, Gtk.Button) and widget.get_label() in ("✕", "Close"):
            widget.set_no_show_all(True)
            widget.hide()
        elif isinstance(widget, Gtk.Label) and widget.get_text() in ("Sound", "Monitors"):
            widget.set_no_show_all(True)
            widget.hide()
        elif isinstance(widget, Gtk.Container):
            for child in widget.get_children():
                self.drop_own_header(child)

    def serve(self):
        """The older pages are shell scripts that open dialogs; they are answered here instead."""
        path = "%s/nival-settings-%d.sock" % (os.environ.get("XDG_RUNTIME_DIR", "/tmp"), os.getpid())
        if os.path.exists(path):
            os.unlink(path)
        self.service = Gio.SocketService()
        self.service.add_address(Gio.UnixSocketAddress.new(path), Gio.SocketType.STREAM,
                                 Gio.SocketProtocol.DEFAULT, None)
        self.service.connect("incoming", self.incoming)
        os.environ["NIVAL_SETTINGS_SOCK"] = path
        self.connect("destroy", lambda *_: (self.asking and self.answer(252, ""), os.path.exists(path) and os.unlink(path)))

    def incoming(self, _service, connection, _source):
        stream, data = connection.get_input_stream(), b""
        while True:
            chunk = stream.read_bytes(65536, None).get_data()
            if not chunk:
                break
            data += chunk
        request = json.loads(data)
        if self.asking:
            self.answer(252, "")
        self.asking = connection
        dialog = runpy.run_path(HOME + "/.local/lib/nival-glass/yad", run_name="embed")
        parsed = dialog["parse"](request["argv"])
        self.style("dialog", dialog["CSS"][len(css()):])
        content = dialog["Content"](parsed, request["stdin"], self.answered, heading=False)
        self.present_page(parsed[0].get("title", "Settings"), content)
        return True

    def answered(self, code, out):
        self.answer(code, out)
        GLib.timeout_add(700, lambda: self.asking is None and self.show_home() and False)

    def answer(self, code, out):
        connection, self.asking = self.asking, None
        if connection:
            try:
                connection.get_output_stream().write_all(json.dumps({"code": code, "out": out}).encode(), None)
                connection.close(None)
            except GLib.Error:
                pass

    def snapshots(self):
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        for text, command in (("Take a snapshot now", term("Snapshot", "doas nival-snapshot && echo Done")),
                              ("Restore a snapshot", term("Restore", "doas nival-restore")),
                              ("List snapshots", term("Snapshots", "ls /var/snapshots; echo; df -h /"))):
            button = self.pill(text, lambda _b, c=command: start(c))
            box.pack_start(button, False, False, 0)
        self.present_page("Snapshots", box)

    def filter(self, _entry):
        query = self.search.get_text().lower()
        for title, flow, tiles in self.groups:
            flow.invalidate_filter()
            visible = any(query in text for _, text in tiles)
            title.set_visible(visible)
            flow.set_visible(visible)

    def open_first(self, _entry):
        query = self.search.get_text().lower()
        for button, text in self.all_tiles:
            if query and query in text:
                button.clicked()
                return

    def key(self, _window, event):
        if self.stack.get_visible_child_name() == "page":
            if event.keyval == Gdk.KEY_Escape:
                self.go_back()
                return True
            return False
        if event.keyval == Gdk.KEY_Escape:
            if self.search.get_text():
                self.search.set_text("")
            else:
                self.close()
            return True
        if not self.search.is_focus() and Gdk.keyval_to_unicode(event.keyval) > 32:
            self.search.grab_focus_without_selecting()
        return False

    def tick(self):
        self.info.set_text(status())
        return True


def main():
    style = Gtk.CssProvider()
    style.load_from_data(css().encode())
    Gtk.StyleContext.add_provider_for_screen(Gdk.Screen.get_default(), style,
                                             Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION + 1)
    GLib.set_prgname("nival-settings")
    window = Settings()
    window.connect("destroy", Gtk.main_quit)
    window.show_all()
    Gtk.main()


if __name__ == "__main__":
    main()
