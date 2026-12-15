"""Notifications as dark liquid glass cards, the same look as Settings. Loaded by nival-dock.

Every card goes away after 15 seconds (it waits while the mouse rests on it); urgent ones too.
Left-click opens or closes one, right-click closes them all.
"""
import math
import os
import time

import cairo
import gi

gi.require_version("Gtk", "3.0")
gi.require_version("Gdk", "3.0")
gi.require_version("PangoCairo", "1.0")
from gi.repository import Gdk, GdkPixbuf, Gio, GLib, Gtk, Pango, PangoCairo

STAY = 15.0                     # seconds
WIDTH, ICON, GAP, MOST = 372, 36, 10, 5
XML = """<node>
 <interface name="org.freedesktop.Notifications">
  <method name="Notify"><arg type="s" direction="in"/><arg type="u" direction="in"/><arg type="s" direction="in"/>
   <arg type="s" direction="in"/><arg type="s" direction="in"/><arg type="as" direction="in"/>
   <arg type="a{sv}" direction="in"/><arg type="i" direction="in"/><arg type="u" direction="out"/></method>
  <method name="CloseNotification"><arg type="u" direction="in"/></method>
  <method name="GetCapabilities"><arg type="as" direction="out"/></method>
  <method name="GetServerInformation"><arg type="s" direction="out"/><arg type="s" direction="out"/>
   <arg type="s" direction="out"/><arg type="s" direction="out"/></method>
  <signal name="NotificationClosed"><arg type="u"/><arg type="u"/></signal>
  <signal name="ActionInvoked"><arg type="u"/><arg type="s"/></signal>
 </interface>
 <interface name="org.dunstproject.cmd0">
  <property name="paused" type="b" access="readwrite"/>
 </interface>
</node>"""


def rounded(cr, x, y, w, h, r):
    r = min(r, w / 2, h / 2)
    cr.new_sub_path()
    for cx, cy, a in ((x + w - r, y + r, -90), (x + w - r, y + h - r, 0), (x + r, y + h - r, 90), (x + r, y + r, 180)):
        cr.arc(cx, cy, r, math.radians(a), math.radians(a + 90))
    cr.close_path()


def glass(cr, w, h, urgent):
    """The Settings recipe: smoked body, soft glints, and a rim lit from the top left."""
    rounded(cr, 1, 1, w - 2, h - 2, 28)
    cr.set_source_rgba(*((0.22, 0.02, 0.05, 0.70) if urgent else (0, 0, 0, 0.62)))
    cr.fill_preserve()
    for cx, cy, radius, color in ((0, 0, 0.55, (1, 1, 1, 0.11)), (w, h, 0.65, (0.45, 0.5, 0.8, 0.10)),
                                  (w * 0.85, 0, 0.35, (1, 1, 1, 0.08))):
        glow = cairo.RadialGradient(cx, cy, 0, cx, cy, max(w, h) * radius)
        glow.add_color_stop_rgba(0, *color)
        glow.add_color_stop_rgba(1, *color[:3], 0)
        cr.set_source(glow)
        cr.fill_preserve()
    cr.new_path()
    rim = cairo.LinearGradient(0, 0, w, h)
    for stop, alpha in ((0, 0.85), (0.2, 0.22), (0.55, 0.08), (0.82, 0.18), (1, 0.60)):
        rim.add_color_stop_rgba(stop, 1, 1, 1, alpha)
    cr.set_source(rim)
    for inset, width in ((1, 1.6), (4, 0.6)):
        rounded(cr, inset, inset, w - 2 * inset, h - 2 * inset, 29 - inset)
        cr.set_line_width(width)
        cr.stroke()


def sound_for(icon, title, urgency):
    """Which sound a notification gets, judged by its icon and title."""
    words = (os.path.basename(icon) + " " + title).lower()
    for name, keys in (("warning", ("warning", "error", "battery-low", "battery-caution", "could not", "failed", "offline")),
                       ("message", ("mail", "message", "chat")),
                       ("update", ("software", "install", "update", "download", "setting up")),
                       ("success", ("connected", "online", "ready", "complete", "done", "network")),
                       ("capture", ("screenshot", "record", "camera"))):
        if any(k in words for k in keys):
            return name
    return "warning" if urgency == 2 else "notify"


def picture(app_icon, hints):
    data = hints.get("image-data") or hints.get("image_data")
    try:
        if data:
            w, h, stride, alpha, bits, _, pixels = data
            full = GdkPixbuf.Pixbuf.new_from_bytes(GLib.Bytes.new(bytes(pixels)), GdkPixbuf.Colorspace.RGB,
                                                   alpha, bits, w, h, stride)
            return full.scale_simple(ICON, ICON, GdkPixbuf.InterpType.BILINEAR)
        name = hints.get("image-path") or app_icon
        if not name:
            return None
        if name.startswith("file://"):
            name = Gio.File.new_for_uri(name).get_path()
        if name.startswith("/"):
            return GdkPixbuf.Pixbuf.new_from_file_at_size(name, ICON, ICON)
        theme = Gtk.IconTheme.new()
        theme.set_custom_theme("Papirus-Dark")
        info = theme.choose_icon([name + "-symbolic", name], ICON, Gtk.IconLookupFlags.FORCE_SIZE)
        if not info:
            return None
        if name + "-symbolic" in (info.get_filename() or ""):
            white = Gdk.RGBA(1, 1, 1, 1)
            return info.load_symbolic(white, white, white, white)[0]
        return info.load_icon()
    except (GLib.Error, TypeError, ValueError):
        return None


class Card:
    osd = False

    def __init__(self, owner, number):
        self.owner, self.number = owner, number
        self.hovered = False
        self.y, self.slide = None, 1.0
        w = self.window = Gtk.Window(type=Gtk.WindowType.POPUP)
        w.set_wmclass("nival-notify", "Nival-notify")
        w.set_type_hint(Gdk.WindowTypeHint.NOTIFICATION)
        visual = w.get_screen().get_rgba_visual()
        if visual:
            w.set_visual(visual)
        w.set_app_paintable(True)
        w.add_events(Gdk.EventMask.BUTTON_PRESS_MASK | Gdk.EventMask.ENTER_NOTIFY_MASK |
                     Gdk.EventMask.LEAVE_NOTIFY_MASK)
        w.connect("draw", self.draw)
        w.connect("button-press-event", self.clicked)
        w.connect("enter-notify-event", lambda *_: setattr(self, "hovered", True))
        w.connect("leave-notify-event", lambda *_: setattr(self, "hovered", False))

    def fill(self, app_icon, summary, body, actions, hints):
        self.icon = picture(app_icon, hints)
        self.urgent = hints.get("urgency", 1) == 2
        value = hints.get("value")
        self.value = None if value is None else max(0, min(100, int(value)))
        self.default = "default" in actions[::2]
        self.left = STAY
        if self.osd:            # volume and brightness: just the symbol, a slider and the number
            self.left, self.height, self.width = 1.6, 58, 320
            self.number_text = "%d" % self.value
            self.window.resize(self.width, self.height)
            self.window.queue_draw()
            return
        self.text_x = 22 + (ICON + 14 if self.icon else 0)
        room = WIDTH - self.text_x - 22
        self.title = self.layout(summary, "Inter Bold 10.5", room, 2, False)
        self.body = self.layout(body, "Inter 10", room, 4, True) if body else None
        height = self.title.get_pixel_size()[1]
        if self.body:
            height += 3 + self.body.get_pixel_size()[1]
        if self.value is not None:
            height += 16
        self.text_height = height
        self.height = max(height, ICON) + 34
        self.window.resize(WIDTH, self.height)
        self.window.queue_draw()

    def layout(self, text, font, width, lines, markup):
        layout = self.window.create_pango_layout("")
        layout.set_font_description(Pango.FontDescription(font))
        layout.set_width(width * Pango.SCALE)
        layout.set_wrap(Pango.WrapMode.WORD_CHAR)
        layout.set_height(-lines)
        layout.set_ellipsize(Pango.EllipsizeMode.END)
        if markup:
            try:
                Pango.parse_markup(text, -1, "\0")
                layout.set_markup(text, -1)
                return layout
            except GLib.Error:
                pass
        layout.set_text(text, -1)
        return layout

    def draw(self, _w, cr):
        cr.set_operator(cairo.OPERATOR_SOURCE)
        cr.set_source_rgba(0, 0, 0, 0)
        cr.paint()
        cr.set_operator(cairo.OPERATOR_OVER)
        if self.osd:
            glass(cr, self.width, self.height, False)
            if self.icon:
                cr.save()
                cr.translate(22, 16)
                cr.scale(26 / self.icon.get_width(), 26 / self.icon.get_height())
                Gdk.cairo_set_source_pixbuf(cr, self.icon, 0, 0)
                cr.paint()
                cr.restore()
            for share, alpha in ((1, 0.18), (self.value / 100, 0.96)):
                if share > 0:
                    rounded(cr, 62, 25, max(8, 196 * share), 8, 4)
                    cr.set_source_rgba(1, 1, 1, alpha)
                    cr.fill()
            layout = self.window.create_pango_layout(self.number_text)
            layout.set_font_description(Pango.FontDescription("Inter Bold 11"))
            tw, th = layout.get_pixel_size()
            cr.move_to(self.width - 22 - tw, (self.height - th) / 2)
            cr.set_source_rgba(1, 1, 1, 0.95)
            PangoCairo.show_layout(cr, layout)
            return True
        glass(cr, WIDTH, self.height, self.urgent)
        if self.icon:
            Gdk.cairo_set_source_pixbuf(cr, self.icon, 22 + (ICON - self.icon.get_width()) / 2,
                                        (self.height - self.icon.get_height()) / 2)
            cr.paint()
        y = (self.height - self.text_height) / 2
        for layout, alpha in ((self.title, 1.0), (self.body, 0.76)):
            if layout:
                cr.move_to(self.text_x, y)
                cr.set_source_rgba(1, 1, 1, alpha)
                PangoCairo.show_layout(cr, layout)
                y += layout.get_pixel_size()[1] + 3
        if self.value is not None:
            room = WIDTH - self.text_x - 24
            for share, alpha in ((1, 0.16), (self.value / 100, 0.95)):
                if share > 0:
                    rounded(cr, self.text_x, y + 5, max(6, room * share), 6, 3)
                    cr.set_source_rgba(1, 1, 1, alpha)
                    cr.fill()
        return True

    def clicked(self, _w, event):
        if event.button == 3:
            self.owner.close_all()
        else:
            if self.default:
                self.owner.signal("ActionInvoked", "(us)", self.number, "default")
            self.owner.close(self.number, 2)
        return True


class Notifications:
    def __init__(self):
        self.cards, self.waiting, self.next, self.paused = {}, [], 1, False
        self.rang, self.ticked = set(), 0.0
        self.bus, self.timer, self.last = None, 0, 0.0
        self.info = Gio.DBusNodeInfo.new_for_xml(XML)
        # no "do not queue" flag: if another notification program holds the name, take over when it stops
        Gio.bus_own_name(Gio.BusType.SESSION, "org.freedesktop.Notifications", Gio.BusNameOwnerFlags.NONE,
                         self.connected, None, None)

    def connected(self, bus, _name):
        self.bus = bus
        for interface in self.info.interfaces:
            bus.register_object("/org/freedesktop/Notifications", interface, self.call, self.get, self.set)

    def signal(self, name, kind, *values):
        self.bus.emit_signal(None, "/org/freedesktop/Notifications", "org.freedesktop.Notifications", name,
                             GLib.Variant(kind, values))

    def get(self, *_):
        return GLib.Variant("b", self.paused)

    def set(self, _bus, _sender, _path, _interface, _name, value):
        self.paused = value.get_boolean()         # "Do Not Disturb" in the arrow menu
        if not self.paused:
            waiting, self.waiting = self.waiting, []
            for arguments in waiting[-MOST:]:
                self.show(*arguments)
        return True

    def call(self, _bus, _sender, _path, _interface, method, parameters, invocation):
        if method == "Notify":
            _app, replaces, app_icon, summary, body, actions, hints, _expire = parameters.unpack()
            tag = hints.get("x-dunst-stack-tag") or hints.get("x-canonical-private-synchronous")
            number = replaces or next((n for n, c in self.cards.items() if tag and c.tag == tag), 0)
            if not number:
                number, self.next = self.next, self.next + 1
            arguments = (number, tag, app_icon, summary, body, actions, hints)
            if _app == "osd" and "value" in hints:
                self.osd(*arguments)
                invocation.return_value(GLib.Variant("(u)", (number,)))
                return
            if self.paused and hints.get("urgency", 1) != 2:
                self.waiting.append(arguments)
            else:
                self.show(*arguments)
            invocation.return_value(GLib.Variant("(u)", (number,)))
        elif method == "CloseNotification":
            self.close(parameters.unpack()[0], 3)
            invocation.return_value(None)
        elif method == "GetCapabilities":
            invocation.return_value(GLib.Variant("(as)", (["body", "body-markup", "actions", "icon-static"],)))
        else:
            invocation.return_value(GLib.Variant("(ssss)", ("Nival glass", "Nival", "1", "1.2")))

    def play(self, name):
        GLib.spawn_async([os.path.expanduser("~/.local/bin/nival-chime"), name])

    def osd(self, number, tag, app_icon, summary, body, actions, hints):
        card = self.cards.get(number)
        if not card:
            card = self.cards[number] = Card(self, number)
            card.osd = True
        self.show(number, tag, app_icon, summary, body, actions, hints)

    def show(self, number, tag, app_icon, summary, body, actions, hints):
        card = self.cards.get(number)
        if not card:
            while len(self.cards) >= MOST:
                self.close(next(iter(self.cards)), 4)
            card = self.cards[number] = Card(self, number)
        card.tag = tag
        if card.osd:
            if time.monotonic() - self.ticked > 0.07:          # one tick per volume or brightness step
                self.ticked = time.monotonic()
                self.play("tick")
        elif card.number not in self.rang:
            self.rang.add(card.number)
            self.play(sound_for(app_icon or hints.get("image-path", ""), summary, hints.get("urgency", 1)))
        card.fill(app_icon, summary, body, actions, hints)
        if not self.timer:
            self.last = time.monotonic()
            self.timer = GLib.timeout_add(30, self.step)
        self.step_once(0)
        card.window.show_all()

    def close(self, number, reason):
        card = self.cards.pop(number, None)
        if card:
            card.window.destroy()
            self.signal("NotificationClosed", "(uu)", number, reason)

    def close_all(self):
        for number in list(self.cards):
            self.close(number, 2)

    def step_once(self, passed):
        """Stack the cards at the top right of the screen the mouse is on, easing into place."""
        display = Gdk.Display.get_default()
        _, px, py = display.get_default_seat().get_pointer().get_position()
        screen = display.get_monitor_at_point(px, py).get_geometry()
        ease = 1 - math.exp(-passed * 14)
        top = screen.y + 40
        for card in self.cards.values():
            if card.osd:
                card.slide += (0 - card.slide) * ease
                card.window.move(screen.x + (screen.width - card.width) // 2,
                                 int(screen.y + screen.height - 160 + card.slide * 30))
                card.window.set_opacity(max(0.05, 1 - card.slide) * min(1.0, card.left / 0.35))
                continue
            if card.y is None:
                card.y = top
            card.y += (top - card.y) * ease
            card.slide += (0 - card.slide) * ease
            card.window.move(int(screen.x + screen.width - WIDTH - 20 + card.slide * 60), int(card.y))
            card.window.set_opacity(max(0.05, 1 - card.slide) * min(1.0, card.left / 0.35))
            top += card.height + GAP

    def step(self):
        now = time.monotonic()
        passed, self.last = now - self.last, now
        for number, card in list(self.cards.items()):
            if not card.hovered:
                card.left -= passed
            if card.left <= 0:
                self.close(number, 1)
        self.step_once(passed)
        if not self.cards:
            self.timer = 0
            return False
        return True
