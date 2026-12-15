"""Glass Alt+Tab: live previews in a row. Lives inside nival-dock, so it opens instantly."""
import math
import os
import subprocess

import cairo
import gi

gi.require_version("Gtk", "3.0")
gi.require_version("Gdk", "3.0")
gi.require_version("PangoCairo", "1.0")
from gi.repository import Gdk, GdkPixbuf, GLib, Gtk, Pango, PangoCairo

import runpy

NOTIFY = runpy.run_path(os.path.join(os.path.dirname(os.path.abspath(__file__)), "notify.py"))
RUN = os.environ.get("XDG_RUNTIME_DIR", "/tmp")
TW, TH, PAD = 240, 150, 22


class Switcher:
    def __init__(self, dock):
        self.dock = dock
        self.windows, self.index, self.shots, self.titles, self.poll = [], 0, {}, {}, 0
        w = self.window = Gtk.Window(type=Gtk.WindowType.POPUP)
        w.set_wmclass("nival-notify", "Nival-notify")           # same picom glass rule as notifications
        visual = w.get_screen().get_rgba_visual()
        if visual:
            w.set_visual(visual)
        w.set_app_paintable(True)
        w.add_events(Gdk.EventMask.KEY_PRESS_MASK | Gdk.EventMask.BUTTON_PRESS_MASK)
        w.connect("draw", self.draw)
        w.connect("key-press-event", self.key)
        w.connect("button-press-event", self.click)

    def step(self, direction):
        if self.poll:
            self.index = (self.index + direction) % len(self.windows)
            self.window.queue_draw()
            return
        x = self.dock.x
        open_now = x.windows()
        recent = [w for w in self.dock.recent if w in open_now]
        active = x.active()
        if active in open_now:
            recent = [active] + [w for w in recent if w != active]
        self.windows = recent + [w for w in open_now if w not in recent]
        if not self.windows:
            return
        self.index = direction % len(self.windows)
        self.titles = {w: x.title(w) for w in self.windows}
        display = Gdk.Display.get_default()
        _, px, py = display.get_default_seat().get_pointer().get_position()
        screen = display.get_monitor_at_point(px, py).get_geometry()
        self.columns = max(1, min(len(self.windows), (screen.width - 80) // (TW + 14)))
        rows = math.ceil(len(self.windows) / self.columns)
        self.width = self.columns * (TW + 14) - 14 + 2 * PAD
        self.height = rows * (TH + 44) - 8 + 2 * PAD
        self.window.resize(self.width, self.height)
        self.window.move(screen.x + (screen.width - self.width) // 2, screen.y + (screen.height - self.height) // 2)
        self.window.show_all()
        self.window.get_window().raise_()
        display.get_default_seat().grab(self.window.get_window(), Gdk.SeatCapabilities.KEYBOARD, False, None, None, None)
        self.poll = GLib.timeout_add(40, self.held)
        GLib.idle_add(self.capture, list(self.windows))

    def capture(self, rest):
        """One preview at a time in the background, so letting go of Alt is noticed at once."""
        self.load(rest.copy())
        while rest:
            w = rest.pop(0)
            path = "%s/nival-preview-%d.png" % (RUN, w)
            job = subprocess.Popen(["maim", "-u", "-m", "1", "-i", str(w), path + ".new.png"],
                                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            GLib.child_watch_add(GLib.PRIORITY_LOW, job.pid, self.captured, (w, rest))
            break
        return False

    def captured(self, _pid, _status, data):
        w, rest = data
        path = "%s/nival-preview-%d.png" % (RUN, w)
        if os.path.exists(path + ".new.png") and os.path.getsize(path + ".new.png"):
            os.replace(path + ".new.png", path)          # a minimized window keeps its last picture
        self.load([w])
        if self.poll and rest:
            self.capture(rest)

    def load(self, windows):
        for w in windows:
            try:
                self.shots[w] = GdkPixbuf.Pixbuf.new_from_file_at_size("%s/nival-preview-%d.png" % (RUN, w), TW - 16, TH - 16)
            except GLib.Error:
                pass
        self.window.queue_draw()

    def held(self):
        root = self.window.get_screen().get_root_window()
        pointer = Gdk.Display.get_default().get_default_seat().get_pointer()
        mask = root.get_device_position(pointer)[3]
        if mask & Gdk.ModifierType.MOD1_MASK:
            return True
        self.finish(True)
        return False

    def finish(self, switch):
        if self.poll:
            GLib.source_remove(self.poll) if switch is not True else None
            self.poll = 0
        Gdk.Display.get_default().get_default_seat().ungrab()
        self.window.hide()
        if switch and self.windows:        # True: Alt was let go; "click": a preview was clicked
            subprocess.Popen(["xdotool", "windowactivate", str(self.windows[self.index])])

    def key(self, _w, event):
        if event.keyval in (Gdk.KEY_Tab, Gdk.KEY_Right):
            self.step(-1 if event.state & Gdk.ModifierType.SHIFT_MASK and event.keyval == Gdk.KEY_Tab else 1)
        elif event.keyval in (Gdk.KEY_ISO_Left_Tab, Gdk.KEY_Left):
            self.step(-1)
        elif event.keyval == Gdk.KEY_Escape:
            self.finish(False)
        return True

    def tile(self, i):
        return PAD + (i % self.columns) * (TW + 14), PAD + (i // self.columns) * (TH + 44)

    def click(self, _w, event):
        for i in range(len(self.windows)):
            x, y = self.tile(i)
            if x <= event.x <= x + TW and y <= event.y <= y + TH + 30:
                self.index = i
                self.finish("click")
        return True

    def draw(self, _w, cr):
        cr.set_operator(cairo.OPERATOR_SOURCE)
        cr.set_source_rgba(0, 0, 0, 0)
        cr.paint()
        cr.set_operator(cairo.OPERATOR_OVER)
        NOTIFY["glass"](cr, self.width, self.height, False)
        for i, w in enumerate(self.windows):
            x, y = self.tile(i)
            chosen = i == self.index
            NOTIFY["rounded"](cr, x, y, TW, TH, 18)
            cr.set_source_rgba(1, 1, 1, 0.18 if chosen else 0.05)
            cr.fill_preserve()
            cr.set_source_rgba(1, 1, 1, 0.85 if chosen else 0.14)
            cr.set_line_width(2 if chosen else 1)
            cr.stroke()
            shot = self.shots.get(w)
            if shot:
                Gdk.cairo_set_source_pixbuf(cr, shot, x + (TW - shot.get_width()) / 2, y + (TH - shot.get_height()) / 2)
                cr.paint()
            else:
                icon = self.dock.icons.get("win:%d" % w)
                if icon:
                    cr.set_source_surface(icon, x + (TW - icon.get_width()) / 2, y + (TH - icon.get_height()) / 2)
                    cr.paint()
            layout = self.window.create_pango_layout(self.titles.get(w, ""))
            layout.set_font_description(Pango.FontDescription("Inter Bold 9.5" if chosen else "Inter 9.5"))
            layout.set_width((TW - 8) * Pango.SCALE)
            layout.set_ellipsize(Pango.EllipsizeMode.END)
            layout.set_alignment(Pango.Alignment.CENTER)
            cr.move_to(x + 4, y + TH + 8)
            cr.set_source_rgba(1, 1, 1, 1.0 if chosen else 0.7)
            PangoCairo.show_layout(cr, layout)
        return True
