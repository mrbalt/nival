"""A glass clock and battery card on the desktop. Loaded by nival-dock; touch ~/.config/modern/no-widgets to hide."""
import runpy
import os
import time

import cairo
import gi

gi.require_version("Gtk", "3.0")
gi.require_version("Gdk", "3.0")
gi.require_version("PangoCairo", "1.0")
from gi.repository import Gdk, GLib, Gtk, Pango, PangoCairo

NOTIFY = runpy.run_path(os.path.join(os.path.dirname(os.path.abspath(__file__)), "notify.py"))
W, H = 300, 168


def read(path):
    try:
        with open(path) as f:
            return f.read().strip()
    except OSError:
        return ""


class Clock:
    def __init__(self):
        w = self.window = Gtk.Window(type=Gtk.WindowType.POPUP)
        w.set_wmclass("nival-widget", "Nival-widget")
        w.set_type_hint(Gdk.WindowTypeHint.DESKTOP)
        visual = w.get_screen().get_rgba_visual()
        if visual:
            w.set_visual(visual)
        w.set_app_paintable(True)
        w.set_default_size(W, H)
        w.connect("draw", self.draw)
        w.get_screen().connect("monitors-changed", lambda *_: GLib.timeout_add(900, self.place))
        self.shown = None
        self.place()
        w.show_all()
        w.get_window().lower()
        w.input_shape_combine_region(cairo.Region())       # clicks go through to the desktop
        GLib.timeout_add_seconds(2, self.tick)

    def place(self):
        display = Gdk.Display.get_default()
        monitor = display.get_primary_monitor() or display.get_monitor(0)
        g = monitor.get_geometry()
        self.window.move(g.x + 34, g.y + 34)
        return False

    def state(self):
        supply = "/sys/class/power_supply/"
        return (time.strftime("%I:%M").lstrip("0"), time.strftime("%p"), time.strftime("%A, %B %-d"),
                read(supply + "BAT0/capacity"), read(supply + "BAT0/status"))

    def tick(self):
        if self.window.get_window():
            self.window.get_window().lower()
        if self.state() != self.shown:
            self.window.queue_draw()
        return True

    def draw(self, _w, cr):
        cr.set_operator(cairo.OPERATOR_SOURCE)
        cr.set_source_rgba(0, 0, 0, 0)
        cr.paint()
        cr.set_operator(cairo.OPERATOR_OVER)
        NOTIFY["glass"](cr, W, H, False)
        clock, half, date, charge, status = self.shown = self.state()

        def text(s, font, x, y, alpha=1.0):
            layout = PangoCairo.create_layout(cr)
            layout.set_font_description(Pango.FontDescription(font))
            layout.set_text(s, -1)
            cr.move_to(x, y)
            cr.set_source_rgba(1, 1, 1, alpha)
            PangoCairo.show_layout(cr, layout)
            return layout.get_pixel_size()[0]

        used = text(clock, "Inter Bold 36", 24, 12)
        text(half, "Inter Bold 12", 24 + used + 8, 52, 0.7)
        text(date, "Inter 11.5", 26, 84, 0.85)
        if charge:
            percent = int(charge)
            NOTIFY["rounded"](cr, 26, 137, W - 52, 6, 3)
            cr.set_source_rgba(1, 1, 1, 0.16)
            cr.fill()
            NOTIFY["rounded"](cr, 26, 137, max(6, (W - 52) * percent / 100), 6, 3)
            cr.set_source_rgba(*((1, 0.35, 0.4, 0.95) if percent <= 15 else (1, 1, 1, 0.92)))
            cr.fill()
            text("Battery %d%%%s" % (percent, "  •  charging" if status == "Charging" else ""), "Inter 9.5", 26, 114, 0.75)
        return True


class Player:
    """What is playing, with previous / pause / next. Shows only while a player has a title."""
    WIDTH, HEIGHT = 300, 120

    def __init__(self):
        from gi.repository import Gio
        self.Gio = Gio
        self.bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
        w = self.window = Gtk.Window(type=Gtk.WindowType.POPUP)
        w.set_wmclass("nival-widget", "Nival-widget")
        w.set_type_hint(Gdk.WindowTypeHint.DESKTOP)
        visual = w.get_screen().get_rgba_visual()
        if visual:
            w.set_visual(visual)
        w.set_app_paintable(True)
        w.set_default_size(self.WIDTH, self.HEIGHT)
        w.add_events(Gdk.EventMask.BUTTON_PRESS_MASK)
        w.connect("draw", self.draw)
        w.connect("button-press-event", self.click)
        self.info, self.art, self.art_url = None, None, None
        GLib.timeout_add(1500, self.tick)

    def call(self, name, interface, method, args=None):
        return self.bus.call_sync(name, "/org/mpris/MediaPlayer2", interface, method, args, None,
                                  self.Gio.DBusCallFlags.NONE, 400, None)

    def find(self):
        names = self.bus.call_sync("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "ListNames",
                                   None, None, self.Gio.DBusCallFlags.NONE, 400, None).unpack()[0]
        best = None
        for name in names:
            if not name.startswith("org.mpris.MediaPlayer2."):
                continue
            try:
                p = self.call(name, "org.freedesktop.DBus.Properties", "GetAll",
                              GLib.Variant("(s)", ("org.mpris.MediaPlayer2.Player",))).unpack()[0]
            except GLib.Error:
                continue
            meta = p.get("Metadata", {})
            title = meta.get("xesam:title")
            if not title:
                continue
            found = (name, title, ", ".join(meta.get("xesam:artist", [])), p.get("PlaybackStatus", ""),
                     meta.get("mpris:artUrl", ""))
            if found[3] == "Playing":
                return found
            best = best or found
        return best

    def tick(self):
        try:
            info = self.find()
        except GLib.Error:
            info = None
        if info != self.info:
            self.info = info
            if not info:
                self.window.hide()
            else:
                self.load_art(info[4])
                display = Gdk.Display.get_default()
                g = (display.get_primary_monitor() or display.get_monitor(0)).get_geometry()
                self.window.move(g.x + 34, g.y + 34 + H + 14)
                self.window.show_all()
                self.window.queue_draw()
        if info:
            self.window.get_window().lower()
        return True

    def load_art(self, url):
        if url == self.art_url:
            return
        self.art_url, self.art = url, None
        if url.startswith("file://"):
            from gi.repository import GdkPixbuf
            try:
                path = self.Gio.File.new_for_uri(url).get_path()
                self.art = GdkPixbuf.Pixbuf.new_from_file_at_scale(path, 64, 64, False)
            except GLib.Error:
                pass

    def draw(self, _w, cr):
        if not self.info:
            return True
        _, title, artist, status, _ = self.info
        cr.set_operator(cairo.OPERATOR_SOURCE)
        cr.set_source_rgba(0, 0, 0, 0)
        cr.paint()
        cr.set_operator(cairo.OPERATOR_OVER)
        NOTIFY["glass"](cr, self.WIDTH, self.HEIGHT, False)
        cr.save()
        NOTIFY["rounded"](cr, 20, 18, 56, 56, 14)
        cr.clip()
        if self.art:
            cr.translate(20, 18)
            cr.scale(56 / 64, 56 / 64)
            Gdk.cairo_set_source_pixbuf(cr, self.art, 0, 0)
            cr.paint()
        else:
            cr.set_source_rgba(1, 1, 1, 0.10)
            cr.paint()
            cr.set_source_rgba(1, 1, 1, 0.8)
            cr.arc(42, 56, 7, 0, 6.2832)
            cr.fill()
            cr.rectangle(47, 32, 3, 24)
            cr.rectangle(47, 32, 13, 4)
            cr.fill()
        cr.restore()
        for text, font, y, alpha in ((title, "Inter Bold 10.5", 24, 1.0), (artist, "Inter 9.5", 48, 0.7)):
            layout = PangoCairo.create_layout(cr)
            layout.set_font_description(Pango.FontDescription(font))
            layout.set_width((self.WIDTH - 108) * Pango.SCALE)
            layout.set_ellipsize(Pango.EllipsizeMode.END)
            layout.set_text(text, -1)
            cr.move_to(88, y)
            cr.set_source_rgba(1, 1, 1, alpha)
            PangoCairo.show_layout(cr, layout)
        cr.set_source_rgba(1, 1, 1, 0.95)

        def triangle(x, direction):
            cr.move_to(x - 6 * direction, 90)
            cr.line_to(x + 6 * direction, 97)
            cr.line_to(x - 6 * direction, 104)
            cr.close_path()
            cr.fill()

        cx = self.WIDTH / 2
        triangle(cx - 58, -1)
        triangle(cx - 68, -1)
        if status == "Playing":
            cr.rectangle(cx - 6, 90, 4, 14)
            cr.rectangle(cx + 2, 90, 4, 14)
            cr.fill()
        else:
            triangle(cx + 1, 1)
        triangle(cx + 58, 1)
        triangle(cx + 68, 1)
        return True

    def click(self, _w, event):
        if self.info and event.y > 78:
            offset = event.x - self.WIDTH / 2
            method = "Previous" if offset < -30 else "Next" if offset > 30 else "PlayPause"
            try:
                self.call(self.info[0], "org.mpris.MediaPlayer2.Player", method)
            except GLib.Error:
                pass
            GLib.timeout_add(250, lambda: self.tick() and False)
        return True
