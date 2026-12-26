#!/usr/bin/env python3
"""Nival's dock in dark liquid glass. Every icon (pinned app, open window, clock) can be dragged anywhere.

Pinned apps are the launcher_item_app lines of ~/.config/modern/plasma.tint2rc, so the Dock settings page
keeps working. The left-to-right order is saved in ~/.config/modern/nival-dock.json.
To go back to the old dock: touch ~/.config/modern/old-dock && jwm -restart
"""
import array
import ctypes
import json
import math
import os
import re
import runpy
import signal
import subprocess
import traceback
import sys
import time

import cairo
import gi

gi.require_version("Gtk", "3.0")
gi.require_version("Gdk", "3.0")
gi.require_version("PangoCairo", "1.0")
from gi.repository import Gdk, GdkPixbuf, Gio, GLib, Gtk, Pango, PangoCairo

HOME = os.path.expanduser("~")
MODERN = HOME + "/.config/modern"
CONF = MODERN + "/plasma.tint2rc"
STATE = MODERN + "/nival-dock.json"
RUN = os.environ.get("XDG_RUNTIME_DIR", "/tmp")
HEIGHT, LIFT, PAD = 84, 32, 14               # on the laptop; other screens get the SMALL set
SMALL = 60, 22, 10
GAP = 15                                    # room for the line between pinned and open
BIG = 1.3                                   # icons are loaded this much larger, for the zoom


def read(path):
    try:
        with open(path) as f:
            return f.read()
    except OSError:
        return ""


# ---------------------------------------------------------------- window information, straight from X
x11 = ctypes.CDLL("libX11.so.6")
x11.XOpenDisplay.restype = ctypes.c_void_p
x11.XDefaultRootWindow.argtypes = [ctypes.c_void_p]
x11.XDefaultRootWindow.restype = ctypes.c_ulong
x11.XInternAtom.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
x11.XInternAtom.restype = ctypes.c_ulong
x11.XGetAtomName.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
x11.XGetAtomName.restype = ctypes.c_void_p
x11.XFree.argtypes = [ctypes.c_void_p]
x11.XGetWindowProperty.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_ulong, ctypes.c_long, ctypes.c_long,
                                   ctypes.c_int, ctypes.c_ulong] + [ctypes.c_void_p] * 5
XERROR = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p)
x11.XSetErrorHandler.argtypes = [XERROR]
x11.XSetErrorHandler.restype = ctypes.c_void_p
# a window can close while it is being read; that must not end the dock
ignore_errors = XERROR(lambda _display, _event: 0)


def window_pid(window):
    """The real process behind a window, asked from the X server: sandboxed apps do not tell the truth."""
    xcb, res = ctypes.CDLL("libxcb.so.1"), ctypes.CDLL("libxcb-res.so.0")
    libc = ctypes.CDLL(None)
    xcb.xcb_connect.restype = ctypes.c_void_p
    xcb.xcb_disconnect.argtypes = [ctypes.c_void_p]
    res.xcb_res_query_client_ids.restype = ctypes.c_uint
    res.xcb_res_query_client_ids.argtypes = [ctypes.c_void_p, ctypes.c_uint32, ctypes.c_void_p]
    res.xcb_res_query_client_ids_reply.restype = ctypes.c_void_p
    res.xcb_res_query_client_ids_reply.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_void_p]
    libc.free.argtypes = [ctypes.c_void_p]
    c = xcb.xcb_connect(None, None)
    try:
        spec = (ctypes.c_uint32 * 2)(window, 2)                 # 2 = local process id
        reply = res.xcb_res_query_client_ids_reply(c, res.xcb_res_query_client_ids(c, 1, spec), None)
        if not reply:
            return 0
        head = (ctypes.c_uint32 * 3).from_address(reply)        # type, length, number of answers
        data = (ctypes.c_uint32 * (8 + head[1])).from_address(reply)
        pid = data[11] if head[2] and data[10] >= 4 else 0      # client, mask, byte length, pid
        libc.free(reply)
        return pid
    finally:
        xcb.xcb_disconnect(c)


class X:
    def __init__(self):
        self.d = x11.XOpenDisplay(None)
        self.root = x11.XDefaultRootWindow(self.d)
        x11.XSetErrorHandler(ignore_errors)

    def atom(self, name):
        return x11.XInternAtom(self.d, name.encode(), False)

    def prop(self, window, name):
        """A list of numbers for 32-bit properties, bytes for text ones."""
        kind, fmt = ctypes.c_ulong(), ctypes.c_int()
        n, after, data = ctypes.c_ulong(), ctypes.c_ulong(), ctypes.c_void_p()
        status = x11.XGetWindowProperty(self.d, window, self.atom(name), 0, 1 << 20, False, 0, ctypes.byref(kind),
                                        ctypes.byref(fmt), ctypes.byref(n), ctypes.byref(after), ctypes.byref(data))
        if status or not data.value:
            return []
        if fmt.value == 32:
            out = list((ctypes.c_ulong * n.value).from_address(data.value))
        else:
            out = ctypes.string_at(data.value, n.value)
        x11.XFree(data)
        return out

    def names(self, atoms):
        out = []
        for a in atoms:
            p = x11.XGetAtomName(self.d, a)
            if p:
                out.append(ctypes.string_at(p).decode())
                x11.XFree(p)
        return out

    def windows(self):
        out = []
        for w in self.prop(self.root, "_NET_CLIENT_LIST"):
            kinds = " ".join(self.names(self.prop(w, "_NET_WM_WINDOW_TYPE")) + self.names(self.prop(w, "_NET_WM_STATE")))
            if any(k in kinds for k in ("TYPE_DOCK", "TYPE_DESKTOP", "SKIP_TASKBAR")) or "dockpreview" in self.wm_class(w):
                continue
            out.append(w)
        return out

    def wm_class(self, w):
        parts = bytes(self.prop(w, "WM_CLASS")).split(b"\0")
        return parts[1].decode(errors="replace") if len(parts) > 1 else ""

    def title(self, w):
        return bytes(self.prop(w, "_NET_WM_NAME") or self.prop(w, "WM_NAME")).decode(errors="replace")

    def active(self):
        return (self.prop(self.root, "_NET_ACTIVE_WINDOW") or [0])[0]


# ---------------------------------------------------------------- icons
def surface(pixbuf):
    s = cairo.ImageSurface(cairo.FORMAT_ARGB32, pixbuf.get_width(), pixbuf.get_height())
    cr = cairo.Context(s)
    Gdk.cairo_set_source_pixbuf(cr, pixbuf, 0, 0)
    cr.paint()
    return s


def icon_from(name, size):
    try:
        if name.startswith("/"):
            return surface(GdkPixbuf.Pixbuf.new_from_file_at_size(name, size, size))
        theme = Gtk.IconTheme.new()
        theme.set_custom_theme("Papirus-Dark")
        info = theme.lookup_icon(name, size, Gtk.IconLookupFlags.FORCE_SIZE)
        return surface(info.load_icon()) if info else None
    except GLib.Error:
        return None


def window_icon(x, w, size):
    cls = x.wm_class(w)
    if "obscurant" in cls.lower():
        return icon_from(MODERN + "/dock-icons/globe.png", size)
    for name in (cls, cls.lower()):
        found = name and icon_from(name, size)
        if found:
            return found
    data, best, i = x.prop(w, "_NET_WM_ICON"), None, 0
    while i + 2 <= len(data):
        width, height = data[i], data[i + 1]
        if not width or not height or i + 2 + width * height > len(data):
            break
        if best is None or (width >= size and (best[0] < size or width < best[0])) or (best[0] < size and width > best[0]):
            best = (width, height, i + 2)
        i += 2 + width * height
    if not best:
        return icon_from("application-x-executable", size)
    width, height, at = best
    pixels = array.array("I")
    for p in data[at:at + width * height]:
        a = (p >> 24) & 255
        r, g, b = (((p >> shift) & 255) * a // 255 for shift in (16, 8, 0))
        pixels.append(a << 24 | r << 16 | g << 8 | b)
    big = cairo.ImageSurface.create_for_data(memoryview(pixels), cairo.FORMAT_ARGB32, width, height, width * 4)
    out = cairo.ImageSurface(cairo.FORMAT_ARGB32, size, size)
    cr = cairo.Context(out)
    cr.scale(size / width, size / height)
    cr.set_source_surface(big, 0, 0)
    cr.paint()
    return out


def rounded(cr, x, y, w, h, r):
    r = min(r, w / 2, h / 2)
    cr.new_sub_path()
    for cx, cy, a in ((x + w - r, y + r, -90), (x + w - r, y + h - r, 0), (x + r, y + h - r, 90), (x + r, y + r, 180)):
        cr.arc(cx, cy, r, math.radians(a), math.radians(a + 90))
    cr.close_path()


def rim(cr, x0, y0, x1, y1, stops, width=1.0):
    g = cairo.LinearGradient(x0, y0, x1, y1)
    for stop, a in stops:
        g.add_color_stop_rgba(stop, 1, 1, 1, a)
    cr.set_source(g)
    cr.set_line_width(width)
    cr.stroke()


def popup(name):
    w = Gtk.Window(type=Gtk.WindowType.POPUP)
    w.set_title(name)
    visual = w.get_screen().get_rgba_visual()
    if visual:
        w.set_visual(visual)
    w.set_app_paintable(True)
    return w


# ---------------------------------------------------------------- the dock
class Dock:
    def __init__(self):
        self.x = X()
        self.items, self.at, self.icons = [], {}, {}
        self.drag = self.press = self.hover = self.menu = None
        self.lift = 0.0
        self.inside, self.mouse_x, self.zoom = False, 0.0, 0.0
        self.recent = []                    # windows, most recently used first
        self.on_ac = None
        self.bounce = {}                    # launching app -> (start time, windows open then)
        self.strips, self.monitor = [], None
        self.shown, self.away_since = False, None
        self.anim, self.last = 0, 0.0
        self.width = 100
        try:
            self.order = json.loads(read(STATE))["order"]
        except (ValueError, KeyError, TypeError):
            self.order = []
        self.window = popup("Nival dock")
        self.window.set_type_hint(Gdk.WindowTypeHint.DOCK)
        self.window.add_events(Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.BUTTON_RELEASE_MASK |
                               Gdk.EventMask.POINTER_MOTION_MASK | Gdk.EventMask.LEAVE_NOTIFY_MASK |
                               Gdk.EventMask.ENTER_NOTIFY_MASK)
        self.window.connect("draw", self.draw)
        self.window.connect("button-press-event", self.pressed)
        self.window.connect("motion-notify-event", self.moved)
        self.window.connect("button-release-event", self.released)
        self.window.connect("leave-notify-event", self.left)
        self.window.connect("enter-notify-event", lambda *_: setattr(self, "away_since", None))
        self.aimed = {}                     # the dock spot each window was last told about
        self.prev = {}                      # where each icon was a frame ago, for the motion blur
        self.tag = popup("Nival label")     # the name that floats above what the mouse is on
        self.tag.connect("draw", self.draw_tag)
        self.tag_text, self.tag_on, self.tag_anim = "", False, 0
        self.tag_x = self.tag_goal = self.tag_alpha = self.tag_vx = self.tag_vy = 0.0
        self.preview = popup("Nival preview")
        self.preview.connect("draw", self.draw_preview)
        self.shot = None
        screen = self.window.get_screen()
        screen.connect("monitors-changed", lambda *_: GLib.timeout_add(600, self.screens))
        screen.connect("size-changed", lambda *_: GLib.timeout_add(600, self.screens))
        self.conf_time = 0
        self.load_conf()
        self.refresh()
        self.screens()
        self.menu_watch = Gio.File.new_for_path(RUN + "/nival-apps.open").monitor_file(Gio.FileMonitorFlags.NONE, None)
        self.menu_watch.connect("changed", self.menu_changed)
        self.app_menu = None                # the app menu lives here, made the first time it is asked for
        self.menu_ask = Gio.File.new_for_path(RUN + "/nival-apps.toggle").monitor_file(Gio.FileMonitorFlags.NONE, None)
        self.menu_ask.connect("changed", self.app_menu_asked)
        self.events = subprocess.Popen(["nival-events", "-w", "-t", "1000"], stdout=subprocess.PIPE)
        GLib.io_add_watch(self.events.stdout.fileno(), GLib.PRIORITY_DEFAULT, GLib.IOCondition.IN, self.event)

    # ------------------------------------------------ settings and contents
    def load_conf(self):
        try:
            self.conf_time = os.stat(CONF).st_mtime_ns
        except OSError:
            pass
        text = read(CONF)
        self.apps = [a.strip() for a in re.findall(r"^launcher_item_app\s*=\s*(.+)$", text, re.M)]
        size = re.search(r"^launcher_icon_size\s*=\s*(\d+)", text, re.M)
        self.conf_size = max(24, min(64, int(size.group(1)) if size else 36))
        self.scale = None
        self.fit(getattr(self, "monitor", None))
        fmt = re.search(r"^time1_format\s*=\s*(.+)$", text, re.M)
        self.time_format = fmt.group(1).strip() if fmt else "%I:%M %p"
        self.autohide = "HIDE=FALSE" not in read(MODERN + "/settings.env")
        self.icons = {}

    def fit(self, geometry):
        """Big on the laptop's small dense screen, smaller on a TV or monitor. True if the size changed."""
        global HEIGHT, LIFT, PAD
        display = Gdk.Display.get_default()
        primary = display.get_primary_monitor()
        home = primary.get_geometry() if primary else None
        big = not geometry or not home or (geometry.x, geometry.y) == (home.x, home.y)
        scale = 1.0 if big else SMALL[0] / 84
        if scale == self.scale:
            return False
        self.scale = scale
        HEIGHT, LIFT, PAD = (84, 32, 14) if big else SMALL
        self.size = self.conf_size if big else min(36, self.conf_size)
        self.icons, self.items, self.at, self.prev, self.outlined = {}, [], {}, {}, None
        return True

    def app_icon(self, path):
        m = re.search(r"^Icon=(.+)$", read(path), re.M)
        name = m.group(1).strip() if m else "application-x-executable"
        size = self.size + 8 if "/dock-icons/" in name else self.size - 8    # the bubbles carry their own ring
        size = round(size * BIG)
        return icon_from(name, size) or icon_from("application-x-executable", size)

    def refresh(self):
        """Work out what is in the dock and keep the saved order."""
        wins = self.x.windows()
        keys = ["app:" + a for a in self.apps if os.path.exists(a)] + ["win:%d" % w for w in wins] + ["clock"]
        order = [k for k in self.order if k in keys]
        for k in keys:
            if k in order:
                continue
            before_clock = order.index("clock") if "clock" in order and order[-1] == "clock" else len(order)
            order.insert(before_clock, k)
        changed = order != [i for i in self.items]
        self.order = order
        for k in order:
            if k not in self.icons and k != "clock":
                self.icons[k] = self.app_icon(k[4:]) if k.startswith("app:") else window_icon(self.x, int(k[4:]), round((self.size - 6) * BIG))
        for k in list(self.icons):
            if k not in order:
                del self.icons[k]
        for k, (start, before) in list(self.bounce.items()):
            if len(wins) > before or time.monotonic() - start > 9:
                del self.bounce[k]
        if changed and not self.drag:
            self.items = list(order)
            self.arrange()

    def item_width(self, key):
        return round(142 * self.scale) if key == "clock" else self.size + 14

    def positions(self, items):
        out, x, previous = {}, PAD, None
        for k in items:
            if {previous, k[:4]} == {"app:", "win:"}:
                x += GAP
            previous = k[:4]
            out[k] = x
            x += self.item_width(k)
        return out, x + PAD

    def arrange(self):
        _, self.width = self.positions(self.items)
        self.window.resize(self.width, HEIGHT + LIFT)
        self.place()
        self.animate()

    def save(self):
        with open(STATE, "w") as f:
            json.dump({"order": self.order}, f)

    # ------------------------------------------------ screens, showing and hiding
    def monitors(self):
        display = Gdk.Display.get_default()
        return [display.get_monitor(i).get_geometry() for i in range(display.get_n_monitors())]

    def screens(self):
        for s in self.strips:
            s.destroy()
        self.strips = []
        geometry = self.monitors()
        primary = Gdk.Display.get_default().get_primary_monitor()
        self.monitor = primary.get_geometry() if primary else geometry[0]
        if self.autohide:
            for g in geometry:
                strip = popup("Nival dock edge")
                strip.set_default_size(g.width, 2)
                strip.move(g.x, g.y + g.height - 2)
                strip.add_events(Gdk.EventMask.ENTER_NOTIFY_MASK)
                strip.connect("enter-notify-event", lambda _w, _e, g=g: self.show(g))
                strip.connect("draw", lambda _w, cr: (cr.set_operator(cairo.OPERATOR_SOURCE),
                                                      cr.set_source_rgba(0, 0, 0, 0.004), cr.paint()) and True)
                strip.resize(g.width, 2)
                strip.show_all()
                self.strips.append(strip)
            self.hide()
        else:
            self.show(self.monitor)
        return False

    def place(self):
        if self.monitor:
            g = self.monitor
            self.window.move(g.x + (g.width - self.width) // 2, g.y + g.height - HEIGHT - LIFT - 8)

    def show(self, geometry):
        self.monitor, self.away_since = geometry, None
        self.fit(geometry)
        self.refresh()
        self.place()
        self.window.show_all()
        self.window.get_window().raise_()
        self.shape()
        if not self.shown:
            self.shown = True
            GLib.timeout_add(150, self.watch)

    def hide(self):
        self.tag_on, self.tag_alpha = False, 0.0
        self.tag.hide()
        self.shown = False
        self.preview.hide()
        self.window.hide()

    def menu_open(self):
        """Is the app menu or the quick settings pop-up on screen?"""
        if os.path.exists(RUN + "/nival-apps.open"):
            return True
        for pid in os.listdir("/proc"):
            if pid.isdigit() and read("/proc/%s/comm" % pid).strip() == "rofi":
                return True
        return False

    def app_menu_asked(self, _monitor, _file, _other, what):
        if what != Gio.FileMonitorEvent.CHANGES_DONE_HINT:     # one per request (a new file also sends CREATED)
            return
        if self.app_menu is None:
            sys.path.insert(0, HOME + "/.local/lib/nival-glass")
            import appmenu
            self.app_menu = appmenu.setup()
        self.app_menu.toggle()

    def menu_changed(self, _monitor, _file, _other, what):
        """The app menu opened: bring the dock up under it."""
        if what == Gio.FileMonitorEvent.CREATED and self.autohide and not self.shown:
            _, px, py = Gdk.Display.get_default().get_default_seat().get_pointer().get_position()
            g = Gdk.Display.get_default().get_monitor_at_point(px, py).get_geometry()
            self.show(g)

    def watch(self):
        """Runs only while the dock is up: hide it once the mouse has been away for a moment."""
        if not self.shown or not self.autohide:
            return False
        if self.drag or self.menu or self.bounce:
            return True
        pointer = Gdk.Display.get_default().get_default_seat().get_pointer()
        _, px, py = pointer.get_position()
        g = self.monitor
        left = g.x + (g.width - self.width) // 2
        near = left - 30 <= px <= left + self.width + 30 and g.y + g.height - HEIGHT - 45 <= py <= g.y + g.height
        menu = self.menu_open()
        if menu and self.window.get_window():
            self.window.get_window().raise_()     # a focused window must not cover it
        if near or menu:
            self.away_since = None
        elif self.away_since is None:
            self.away_since = time.monotonic()
        elif time.monotonic() - self.away_since > 0.35:
            self.hide()
            return False
        return True

    def shape(self):
        """The room above the dock (for lifted icons) lets clicks through unless dragging."""
        gdk = self.window.get_window()
        if gdk:
            top = 0 if self.drag else LIFT
            gdk.input_shape_combine_region(cairo.Region(cairo.RectangleInt(0, top, self.width, HEIGHT + LIFT - top)), 0, 0)

    # ------------------------------------------------ events
    def aim(self):
        """Tell each window where its dock icon is, so minimizing flows into it."""
        gi.require_version("GdkX11", "3.0")
        from gi.repository import GdkX11
        display = Gdk.Display.get_default()
        places = self.positions(self.items)[0]
        for key, x in places.items():
            if not key.startswith("win:"):
                continue
            w = int(key[4:])
            try:
                foreign = GdkX11.X11Window.foreign_new_for_display(display, w)
            except TypeError:       # the window closed just now
                continue
            _, wx, wy = foreign.get_origin()
            g = display.get_monitor_at_point(wx + foreign.get_width() // 2, wy + foreign.get_height() // 2).get_geometry()
            spot = (g.x + (g.width - self.width) // 2 + int(x), g.y + g.height - HEIGHT - 8,
                    int(self.item_width(key)), HEIGHT)
            if self.aimed.get(w) != spot:
                self.aimed[w] = spot
                subprocess.Popen(["xprop", "-id", str(w), "-f", "_NET_WM_ICON_GEOMETRY", "32c",
                                  "-set", "_NET_WM_ICON_GEOMETRY", "%d, %d, %d, %d" % spot],
                                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    def event(self, fd, _condition):
        if not os.read(fd, 4096):
            return False
        try:
            self.on_window_event()
        except Exception:       # an error that escapes here would end window events for good
            with open(RUN + "/nival-dock.log", "a") as log:
                traceback.print_exc(file=log)
        return True

    def on_window_event(self):
        try:
            if os.stat(CONF).st_mtime_ns != self.conf_time:
                self.load_conf()
                self.items = []
                self.refresh()
                self.screens()
        except OSError:
            pass
        try:                                   # follow a changed time zone without a restart
            zone = os.path.realpath("/etc/localtime")
            if os.environ.get("TZ") != ":" + zone:
                os.environ["TZ"] = ":" + zone
                time.tzset()
        except OSError:
            pass
        self.refresh()
        self.aim()
        active = self.x.active()
        if active:
            self.recent = [active] + [w for w in self.recent if w != active][:30]
        ac = read("/sys/class/power_supply/ADP1/online").strip()
        if self.on_ac is not None and ac != self.on_ac and not os.path.exists(MODERN + "/no-sounds"):
            subprocess.Popen([HOME + "/.local/bin/nival-chime", "plug" if ac == "1" else "unplug"])
        self.on_ac = ac
        for strip in self.strips:        # other windows must not cover the screen edge
            if strip.get_window():
                strip.get_window().raise_()
        if self.shown:
            self.window.queue_draw()

    def item_at(self, x):
        for k, left in self.positions(self.items)[0].items():
            if left <= x < left + self.item_width(k):
                return k
        return None

    def pressed(self, _w, e):
        self.preview.hide()
        self.label_for(None)
        key = self.item_at(e.x)
        if e.button == 3:
            self.open_menu(key, e)
        elif e.button == 1 and key:
            self.press = (key, e.x, e.y, e.x - self.positions(self.items)[0][key])
        elif e.button == 2 and key and key.startswith("win:"):
            subprocess.Popen(["xdotool", "windowclose", key[4:]])
        return True

    def moved(self, _w, e):
        self.away_since = None
        self.inside, self.mouse_x = e.y >= LIFT, e.x
        self.animate()
        if self.press and not self.drag and abs(e.x - self.press[1]) + abs(e.y - self.press[2]) > 6:
            self.drag = {"key": self.press[0], "offset": self.press[3], "x": e.x, "items": list(self.items)}
            self.shape()
        if self.drag:
            self.drag["x"] = e.x
            key, width = self.drag["key"], self.item_width(self.drag["key"])
            middle = e.x - self.drag["offset"] + width / 2
            rest = [k for k in self.drag["items"] if k != key]
            # it goes in front of the first item whose middle is past the middle of the dragged one
            at, left = len(rest), PAD
            for i, k in enumerate(rest):
                if middle < left + (self.item_width(k) + width) / 2:
                    at = i
                    break
                left += self.item_width(k)
            self.items = rest[:at] + [key] + rest[at:]
            if self.positions(self.items)[1] != self.width:
                self.arrange()
                self.shape()
            self.animate()
        else:
            self.hovering(self.item_at(e.x) if e.y >= LIFT else None)
        return True

    def released(self, _w, e):
        if e.button != 1 or not self.press:
            return True
        key, self.press = self.press[0], None
        if self.drag:
            self.drag = None
            self.order = list(self.items)      # what is on screen is what gets kept
            self.save()
            self.shape()
            self.refresh()
            self.arrange()
        elif self.item_at(e.x) == key:
            self.clicked(key)
        return True

    def left(self, _w, _e):
        self.inside = False
        self.animate()
        self.hovering(None)

    def clicked(self, key):
        if key.startswith("win:"):
            w = int(key[4:])
            hidden = "_NET_WM_STATE_HIDDEN" in self.x.names(self.x.prop(w, "_NET_WM_STATE"))
            action = "windowminimize" if not hidden and self.x.active() == w else "windowactivate"
            subprocess.Popen(["xdotool", action, str(w)])
        elif key.startswith("app:"):
            app = Gio.DesktopAppInfo.new_from_filename(key[4:])
            if not app:
                return
            context = Gio.AppLaunchContext()
            if os.environ.get("NIVAL_LD_PRELOAD"):
                context.setenv("LD_PRELOAD", os.environ["NIVAL_LD_PRELOAD"])
            if not key.endswith(("quick.desktop", "apps.desktop")):
                self.bounce[key] = (time.monotonic(), len(self.x.windows()))
                self.animate()
            try:
                app.launch([], context)
            except GLib.Error:
                self.bounce.pop(key, None)

    # ------------------------------------------------ right-click menu
    def open_menu(self, key, event):
        menu = Gtk.Menu()

        def add(label, action, parent=menu):
            item = Gtk.MenuItem(label=label)
            item.connect("activate", lambda _i: action())
            parent.append(item)

        if key and key.startswith("win:"):
            w = int(key[4:])
            big = "_NET_WM_STATE_MAXIMIZED_VERT" in self.x.names(self.x.prop(w, "_NET_WM_STATE"))
            add("Minimize", lambda: subprocess.Popen(["xdotool", "windowminimize", str(w)]))
            add("Restore size" if big else "Maximize", lambda: self.maximize(w, not big))
            add("Close window", lambda: subprocess.Popen(["xdotool", "windowclose", str(w)]))
            add("Force quit (kill)", lambda: self.force_quit(w))
            menu.append(Gtk.SeparatorMenuItem())
        if key and key.startswith("app:"):
            add("Remove from dock", lambda: self.pin(key[4:], False))
        more = Gtk.Menu()
        apps = sorted((a for a in Gio.AppInfo.get_all() if a.should_show() and a.get_filename() not in self.apps),
                      key=lambda a: a.get_display_name().lower())
        for a in apps:
            add(a.get_display_name(), lambda f=a.get_filename(): self.pin(f, True), more)
        item = Gtk.MenuItem(label="Add an app")
        item.set_submenu(more)
        menu.append(item)
        add("Task Manager", lambda: subprocess.Popen(["mate-system-monitor"]))
        add("Dock settings", lambda: subprocess.Popen([HOME + "/.local/bin/nival-settings"]))
        menu.show_all()
        self.menu = menu
        menu.connect("deactivate", lambda _m: GLib.timeout_add(200, lambda: setattr(self, "menu", None)))
        menu.popup_at_pointer(event)

    def maximize(self, w, big):
        gi.require_version("GdkX11", "3.0")
        from gi.repository import GdkX11
        window = GdkX11.X11Window.foreign_new_for_display(Gdk.Display.get_default(), w)
        if window:
            subprocess.run(["xdotool", "windowactivate", str(w)])
            window.maximize() if big else window.unmaximize()
            Gdk.Display.get_default().flush()

    def force_quit(self, w):
        """End an app that will not close. Unsaved work in it is lost."""
        pid = window_pid(w)
        name = read("/proc/%d/comm" % pid).strip() if pid > 1 else ""
        if name and name not in ("Xorg", "X", "jwm", "lightdm") and pid != os.getpid():
            os.kill(pid, signal.SIGKILL)
        else:
            subprocess.Popen(["xdotool", "windowkill", str(w)])

    def pin(self, path, keep):
        lines = read(CONF).split("\n")
        if keep:
            at = max((i for i, l in enumerate(lines) if l.startswith("launcher_item_app")), default=len(lines) - 1)
            lines.insert(at + 1, "launcher_item_app = " + path)
        else:
            lines = [l for l in lines if not (l.startswith("launcher_item_app") and l.split("=", 1)[1].strip() == path)]
        with open(CONF, "w") as f:
            f.write("\n".join(lines))
        self.load_conf()
        self.refresh()

    # ------------------------------------------------ drawing and animation
    def animate(self):
        if not self.anim:
            self.last = time.monotonic()
            self.anim = GLib.timeout_add(16, self.step)

    def step(self):
        now = time.monotonic()
        ease = 1 - math.exp(-(now - self.last) * 18)
        self.last = now
        target = self.positions(self.items)[0]
        self.prev = dict(self.at)
        busy = bool(self.drag or self.bounce)
        for k, x in target.items():
            if k not in self.at:
                self.at[k] = x
            if self.drag and k == self.drag["key"]:
                goal = max(2, min(self.width - self.item_width(k) - 2, self.drag["x"] - self.drag["offset"]))
                self.at[k] += (goal - self.at[k]) * min(1, ease * 2.2)
                self.lifted = k
            else:
                self.at[k] += (x - self.at[k]) * ease
                busy = busy or abs(x - self.at[k]) > 0.5
        self.lift += ((1 if self.drag else 0) - self.lift) * ease
        wanted = 1 if self.inside and not self.drag else 0
        self.zoom += (wanted - self.zoom) * ease
        busy = busy or self.lift > 0.02 or abs(wanted - self.zoom) > 0.02
        self.window.queue_draw()
        if not busy:
            self.at, self.lift, self.anim = dict(target), 0.0, 0
            self.prev = {}
            self.window.queue_draw()
            return False
        return True

    def outline(self):
        """Cut the window to the glass and the icon bubbles, so only they get blurred."""
        circles = tuple(self.bubbles)
        key = (self.width, circles)
        if key == getattr(self, "outlined", None) or not self.window.get_window():
            return
        self.outlined = key
        region, r = cairo.Region(), HEIGHT / 2
        for row in range(HEIGHT):
            d = min(row + 0.5, HEIGHT - row - 0.5)
            inset = int(r - math.sqrt(max(0.0, r * r - (r - d) ** 2))) if d < r else 0
            region.union(cairo.RectangleInt(inset, LIFT + row, self.width - 2 * inset, 1))
        for cx, cy, radius in circles:
            for row in range(max(0, int(cy - radius)), min(LIFT, int(cy + radius) + 1)):
                half = math.sqrt(max(0.0, radius * radius - (row + 0.5 - cy) ** 2))
                if half >= 1:
                    region.union(cairo.RectangleInt(int(cx - half), row, int(2 * half), 1))
        self.window.get_window().shape_combine_region(region, 0, 0)

    def draw(self, _w, cr):
        self.bubbles = []
        cr.set_operator(cairo.OPERATOR_SOURCE)
        cr.set_source_rgba(0, 0, 0, 0)
        cr.paint()
        cr.set_operator(cairo.OPERATOR_OVER)
        w, top = self.width, LIFT
        rounded(cr, 0.5, top + 0.5, w - 1, HEIGHT - 1, HEIGHT / 2)
        cr.set_source_rgba(0, 0, 0, 0.62)
        cr.fill_preserve()
        rim(cr, 0, top, 0, top + HEIGHT, ((0, 0.55), (0.3, 0.14), (0.8, 0.08), (1, 0.34)))
        held = getattr(self, "lifted", None) if self.lift > 0.02 else None
        target = self.positions(self.items)[0]
        if held in target:      # the empty glass slot it will drop into
            rounded(cr, target[held] + 3, top + 7, self.item_width(held) - 6, HEIGHT - 14, 22)
            cr.set_source_rgba(1, 1, 1, 0.13 * self.lift)
            cr.fill()
        previous = None
        for k in self.items:
            if {previous, k[:4]} == {"app:", "win:"}:
                rounded(cr, target[k] - GAP / 2 - 1, top + 14, 2, HEIGHT - 28, 1)
                cr.set_source_rgba(1, 1, 1, 0.45)
                cr.fill()
            previous = k[:4]
        active = self.x.active()
        def item(k, lift):
            x = self.at.get(k, target[k])
            speed = x - self.prev.get(k, x)
            if abs(speed) > 1.5:                    # motion blur: fading copies trail behind
                for i in range(5, 0, -1):
                    cr.push_group()
                    self.draw_item(cr, k, x - speed * i * 0.55, top, lift, active)
                    cr.pop_group_to_source()
                    cr.paint_with_alpha(0.22 * (1 - i / 6))
            self.draw_item(cr, k, x, top, lift, active)

        for k in [k for k in self.items if k != held]:
            item(k, 0)
        if held in target:
            item(held, self.lift)
        self.outline()
        return True

    def draw_item(self, cr, key, x, top, lift, active):
        width = self.item_width(key)
        cx, cy = x + width / 2, top + HEIGHT / 2 - 14 * lift
        if key in self.bounce:
            cy -= abs(math.sin((time.monotonic() - self.bounce[key][0]) * 5)) * 14
        near = 0.0
        if self.zoom > 0.01 and not lift:
            away = cx - self.mouse_x
            if abs(away) < 150 * self.scale and key != "clock":
                near = self.zoom * math.cos(away / (150 * self.scale) * math.pi / 2) ** 2
            cx += self.zoom * 10 * self.scale * math.sin(max(-1, min(1, away / (120 * self.scale))) * math.pi / 2)    # neighbours make room
            cy -= 9 * near
        cr.save()
        cr.translate(cx, cy)
        cr.scale(1 + 0.22 * lift + 0.30 * near, 1 + 0.22 * lift + 0.30 * near)
        if key != "clock":
            reach = self.size / 2 + (15 if lift > 0.02 else 9)
            self.bubbles.append((round(cx), round(cy), round(reach * (1 + 0.22 * lift + 0.30 * near))))
        if lift > 0.02:
            glow = cairo.RadialGradient(0, 0, 10, 0, 0, 34)
            glow.add_color_stop_rgba(0, 1, 1, 1, 0.34 * lift)
            glow.add_color_stop_rgba(1, 1, 1, 1, 0)
            cr.set_source(glow)
            cr.arc(0, 0, 34, 0, 2 * math.pi)
            cr.fill()
        if key == "clock":
            for text, size, alpha, dy in ((time.strftime(self.time_format), "Inter Bold %.1f" % (14.5 * self.scale), 1.0, -12 * self.scale),
                                          (time.strftime("%m/%d/%Y"), "Inter %.1f" % (12 * self.scale), 0.78, 12 * self.scale)):
                layout = PangoCairo.create_layout(cr)
                layout.set_font_description(Pango.FontDescription(size))
                layout.set_text(text, -1)
                tw, th = layout.get_pixel_size()
                cr.move_to(-tw / 2, dy - th / 2)
                cr.set_source_rgba(1, 1, 1, alpha)
                PangoCairo.show_layout(cr, layout)
        else:
            window = key.startswith("win:")
            icon = self.icons.get(key)
            radius = self.size / 2 + 4
            if window:
                on = int(key[4:]) == active
                cr.arc(0, 0, radius, 0, 2 * math.pi)
                cr.set_source_rgba(1, 1, 1, 0.20 if on else 0.06)
                cr.fill_preserve()
                rim(cr, -radius, -radius, radius, radius, ((0, 0.85 if on else 0.45), (0.45, 0.10), (1, 0.55 if on else 0.25)), 1.2)
            if icon:
                cr.save()
                cr.scale(1 / BIG, 1 / BIG)
                cr.set_source_surface(icon, -icon.get_width() / 2, -icon.get_height() / 2)
                cr.paint()
                cr.restore()
            if window:      # a dot marks what is open
                rounded(cr, -(7 if int(key[4:]) == active else 2), radius + 1.5, 14 if int(key[4:]) == active else 4, 3.5, 2)
                cr.set_source_rgba(1, 1, 1, 0.9)
                cr.fill()
        cr.restore()

    # ------------------------------------------------ names above the dock
    def name_of(self, key):
        if key == "clock":
            return time.strftime("%A, %B %-d")
        if key.startswith("win:"):
            title = self.x.title(int(key[4:]))
            return title[:46] + ("…" if len(title) > 46 else "")
        path = key[4:]
        special = {"apps.desktop": "All apps", "quick.desktop": "Quick settings"}
        found = re.search(r"^Name=(.+)$", read(path), re.M)
        return special.get(os.path.basename(path)) or (found.group(1).strip() if found else "")

    def label_for(self, key):
        if not key or self.drag or self.menu or not self.shown or key not in self.items:
            self.tag_on = False
        else:
            wx, wy = self.window.get_position()
            goal = 130 + self.positions(self.items)[0][key] + self.item_width(key) / 2
            if self.tag_alpha < 0.05:
                self.tag_x, self.tag_alpha = goal, 0.0
                self.tag.resize(self.width + 260, 70)
                self.tag.move(wx - 130, wy - 40)
                self.tag.show_all()
                self.tag.get_window().input_shape_combine_region(cairo.Region(), 0, 0)    # clicks go through
            self.tag_text, self.tag_goal, self.tag_on = self.name_of(key), goal, True
            self.tag.get_window().raise_()
        if not self.tag_anim:
            self.tag_anim = GLib.timeout_add(16, self.tag_step)

    def tag_step(self):
        old_x, old_alpha = self.tag_x, self.tag_alpha
        self.tag_x += (self.tag_goal - self.tag_x) * 0.24
        self.tag_alpha += ((1.0 if self.tag_on else 0.0) - self.tag_alpha) * (0.20 if self.tag_on else 0.28)
        self.tag_vx, self.tag_vy = self.tag_x - old_x, (self.tag_alpha - old_alpha) * 12
        self.tag.queue_draw()
        if abs(self.tag_goal - self.tag_x) < 0.4 and abs(self.tag_alpha - (1 if self.tag_on else 0)) < 0.02:
            self.tag_x, self.tag_alpha = self.tag_goal, 1.0 if self.tag_on else 0.0
            self.tag_vx = self.tag_vy = 0.0
            self.tag_anim = 0
            if not self.tag_on:
                self.tag.hide()
            return False
        return True

    def draw_tag(self, window, cr):
        cr.set_operator(cairo.OPERATOR_SOURCE)
        cr.set_source_rgba(0, 0, 0, 0)
        cr.paint()
        cr.set_operator(cairo.OPERATOR_OVER)
        layout = PangoCairo.create_layout(cr)
        layout.set_font_description(Pango.FontDescription("Inter Bold %.1f" % (12.5 * self.scale)))
        layout.set_text(self.tag_text, -1)
        tw, th = layout.get_pixel_size()
        w, h, a = tw + 34, 36, self.tag_alpha
        y = 14 + (1 - a) * 14                       # rises into place
        moving = math.hypot(self.tag_vx, self.tag_vy) > 0.8
        ghosts = [(i, a * 0.16 * (1 - i / 8)) for i in range(7, 0, -1)] if moving else []
        for i, alpha in ghosts + [(0, a)]:          # motion blur: fading copies trail behind
            x = self.tag_x - self.tag_vx * i * 0.6 - w / 2
            top = y + self.tag_vy * i * 0.9
            cr.push_group()
            rounded(cr, x + 0.5, top + 0.5, w - 1, h - 1, h / 2)
            cr.set_source_rgba(0.02, 0.02, 0.03, 0.86)
            cr.fill_preserve()
            rim(cr, x, top, x, top + h, ((0, 0.62), (0.45, 0.14), (1, 0.34)))
            cr.move_to(x + 15, top + (h - th) / 2)
            cr.set_source_rgba(1, 1, 1, 0.96)
            PangoCairo.show_layout(cr, layout)
            cr.pop_group_to_source()
            cr.paint_with_alpha(alpha)
        return True

    # ------------------------------------------------ window previews
    def hovering(self, key):
        if key == self.hover:
            return
        self.hover = key
        self.preview.hide()
        self.label_for(key)
        if key and key.startswith("win:") and not os.path.exists(MODERN + "/no-preview"):
            GLib.timeout_add(450, self.show_preview, key)

    def show_preview(self, key):
        if self.hover != key or self.drag or self.menu or not self.shown:
            return False
        w = int(key[4:])
        path = "%s/nival-preview-%d.png" % (RUN, w)
        tmp = path + ".new.png"
        subprocess.run(["maim", "-u", "-i", str(w), tmp], capture_output=True, timeout=5)
        if os.path.exists(tmp):
            os.replace(tmp, path)           # minimized windows cannot be captured: the last picture is kept
        try:
            width = int(read(MODERN + "/preview-width").strip() or 280)
            picture = GdkPixbuf.Pixbuf.new_from_file_at_size(path, width, 240)
        except (GLib.Error, ValueError):
            return False
        self.shot = (picture, self.x.title(w)[:42])
        pw, ph = max(picture.get_width(), 180) + 16, picture.get_height() + 40
        g = self.monitor
        centre = g.x + (g.width - self.width) // 2 + self.positions(self.items)[0][key] + self.item_width(key) / 2
        self.label_for(None)                # the preview carries the title itself
        self.preview.resize(pw, ph)
        self.preview.move(int(max(g.x + 4, min(g.x + g.width - pw - 4, centre - pw / 2))), g.y + g.height - HEIGHT - 16 - ph)
        self.preview.show_all()
        self.preview.queue_draw()
        return False

    def draw_preview(self, window, cr):
        cr.set_operator(cairo.OPERATOR_SOURCE)
        cr.set_source_rgba(0, 0, 0, 0)
        cr.paint()
        cr.set_operator(cairo.OPERATOR_OVER)
        picture, title = self.shot
        w, h = window.get_allocated_width(), window.get_allocated_height()
        rounded(cr, 0.5, 0.5, w - 1, h - 1, 18)
        cr.set_source_rgba(0, 0, 0, 0.78)
        cr.fill_preserve()
        rim(cr, 0, 0, w, h, ((0, 0.6), (0.4, 0.1), (1, 0.3)))
        left = (w - picture.get_width()) / 2
        cr.save()
        rounded(cr, left, 8, picture.get_width(), picture.get_height(), 12)
        cr.clip()
        Gdk.cairo_set_source_pixbuf(cr, picture, left, 8)
        cr.paint()
        cr.restore()
        layout = PangoCairo.create_layout(cr)
        layout.set_font_description(Pango.FontDescription("Inter 9"))
        layout.set_width((w - 16) * Pango.SCALE)
        layout.set_ellipsize(Pango.EllipsizeMode.END)
        layout.set_alignment(Pango.Alignment.CENTER)
        layout.set_text(title, -1)
        cr.move_to(8, picture.get_height() + 15)
        cr.set_source_rgba(1, 1, 1, 0.9)
        PangoCairo.show_layout(cr, layout)
        return True


def retire_old_dock():
    """Stop the old dock and its helper scripts (the desktop starts them again after a reload)."""
    scripts = r"(/usr/lib/nival/bin/dock-(fit|hide|drag|preview)|\.local/bin/nival-drag-(watch|anim))$"
    for pid in subprocess.run(["pgrep", "-f", scripts], capture_output=True, text=True).stdout.split():
        family = [pid]
        for p in family:            # the script and everything it started, nothing else
            family += subprocess.run(["pgrep", "-P", p], capture_output=True, text=True).stdout.split()
        for p in family:
            try:
                os.kill(int(p), signal.SIGTERM)
            except (OSError, ValueError):
                pass
    subprocess.run(["pkill", "-x", "tint2"])
    if not os.path.exists(MODERN + "/old-notify"):
        subprocess.run(["pkill", "-x", "dunst"])      # the glass cards take its place
    return False


def main():
    GLib.set_prgname("nival-dock")
    Gdk.set_program_class("Nival-dock")
    style = Gtk.CssProvider()
    style.load_from_data(b"""
menu { background-color: rgba(0,0,0,0.86); border: 1px solid rgba(255,255,255,0.20); border-radius: 18px; padding: 6px; }
menuitem { border-radius: 12px; padding: 7px 14px; color: #ffffff; }
menuitem:hover { background-color: rgba(255,255,255,0.16); }
""")
    Gtk.StyleContext.add_provider_for_screen(Gdk.Screen.get_default(), style, Gtk.STYLE_PROVIDER_PRIORITY_APPLICATION)
    for number in (signal.SIGUSR1, signal.SIGUSR2):     # Alt+Tab must not end the dock while it starts
        signal.signal(number, signal.SIG_IGN)
    os.environ.pop("NIVAL_SETTINGS_SOCK", None)
    retire_old_dock()
    dock = Dock()
    try:
        dock.switcher = runpy.run_path(HOME + "/.local/lib/nival-glass/switcher.py")["Switcher"](dock)
        GLib.unix_signal_add(GLib.PRIORITY_HIGH, signal.SIGUSR1, lambda: dock.switcher.step(1) or True)
        GLib.unix_signal_add(GLib.PRIORITY_HIGH, signal.SIGUSR2, lambda: dock.switcher.step(-1) or True)
    except Exception as error:
        print("switcher:", error, flush=True)
    if not os.path.exists(MODERN + "/old-notify"):      # touch that file (and jwm -restart) to get dunst back
        try:
            dock.notifications = runpy.run_path(HOME + "/.local/lib/nival-glass/notify.py")["Notifications"]()
        except Exception as error:                      # the dock must still come up
            print("notifications:", error, flush=True)
    for delay in (2, 6, 15):        # the desktop starts some old helpers after this one
        GLib.timeout_add_seconds(delay, retire_old_dock)
    if not os.path.exists(MODERN + "/no-widgets"):
        try:
            widgets = runpy.run_path(HOME + "/.local/lib/nival-glass/widgets.py")
            dock.clock = widgets["Clock"]()
            dock.player = widgets["Player"]()
        except Exception as error:
            print("widgets:", error, flush=True)
    signal.signal(signal.SIGTERM, signal.SIG_DFL)
    Gtk.main()
    dock.events.terminate()


if __name__ == "__main__":
    main()
