#!/usr/bin/env python3
"""Dock icons to match Settings: a white symbol in a round glass bubble. Run again after editing."""
import math, os, cairo, gi
gi.require_version("Gtk", "3.0"); gi.require_version("Gdk", "3.0")
from gi.repository import Gdk, GdkPixbuf, Gtk
D = os.path.dirname(os.path.abspath(__file__)); N = 96
ICONS = {"apps": "view-app-grid-symbolic", "obscurant": "web-browser-symbolic", "pcmanfm": "folder-symbolic",
         "kitty": "utilities-terminal-symbolic", "settings": "preferences-system-symbolic", "quick": "pan-up-symbolic"}


def globe(cr, size, line):
    """The browser: a white globe with rings through it."""
    cr.save()
    cr.set_source_rgba(1, 1, 1, 1)
    cr.set_line_width(line)
    c, r = size / 2, size / 2 - line
    cr.new_path(); cr.arc(c, c, r, 0, 2 * math.pi); cr.stroke()
    cr.save(); cr.translate(c, c); cr.scale(0.45, 1); cr.arc(0, 0, r, 0, 2 * math.pi); cr.restore(); cr.stroke()
    cr.move_to(c, c - r); cr.line_to(c, c + r); cr.stroke()
    for dy in (-0.45, 0.0, 0.45):
        half = r * math.sqrt(1 - dy * dy)
        cr.move_to(c - half, c + dy * r); cr.line_to(c + half, c + dy * r); cr.stroke()
    cr.restore()


plain = cairo.ImageSurface(cairo.FORMAT_ARGB32, N, N)
globe(cairo.Context(plain), N, 6)
plain.write_to_png(os.path.join(D, "globe.png"))
theme = Gtk.IconTheme.new(); theme.set_custom_theme("Papirus-Dark")
white = Gdk.RGBA(1, 1, 1, 1)
for name, symbol in ICONS.items():
    img = cairo.ImageSurface(cairo.FORMAT_ARGB32, N, N); cr = cairo.Context(img)
    cr.arc(N/2, N/2, N/2 - 2, 0, 2 * math.pi)
    fill = cairo.LinearGradient(0, 0, N, N)
    for stop, a in ((0, 0.20), (0.45, 0.06), (0.75, 0.04), (1, 0.14)):
        fill.add_color_stop_rgba(stop, 1, 1, 1, a)
    cr.set_source(fill); cr.fill_preserve()
    rim = cairo.LinearGradient(12, 12, N - 12, N - 12)
    for stop, a in ((0, 0.90), (0.35, 0.16), (0.65, 0.10), (1, 0.60)):
        rim.add_color_stop_rgba(stop, 1, 1, 1, a)
    cr.set_source(rim); cr.set_line_width(2.4); cr.stroke()
    if name == "obscurant":
        cr.translate((N - 58) / 2, (N - 58) / 2)
        globe(cr, 58, 4)
        img.write_to_png(os.path.join(D, name + ".png"))
        continue
    else:
        info = theme.lookup_icon(symbol, 48, Gtk.IconLookupFlags.FORCE_SIZE)
        pix = info.load_symbolic(white, white, white, white)[0]
    Gdk.cairo_set_source_pixbuf(cr, pix, (N - pix.get_width()) / 2, (N - pix.get_height()) / 2); cr.paint()
    img.write_to_png(os.path.join(D, name + ".png"))
