#!/usr/bin/env python3
"""Draw the liquid-glass title bar buttons. Edit the colours and run again."""
import math, os, cairo
D = os.path.dirname(os.path.abspath(__file__))
S = 40
# tint of each glass bead: minimize gray, maximize white, close black
COLORS = {"min": (0.56, 0.58, 0.63), "max": (0.96, 0.97, 1.00), "maxactive": (0.96, 0.97, 1.00), "close": (0.02, 0.02, 0.03)}

def squircle(cr, x, y, w, r):
    cr.new_sub_path()
    for cx, cy, a in ((x+w-r, y+r, -90), (x+w-r, y+w-r, 0), (x+r, y+w-r, 90), (x+r, y+r, 180)):
        cr.arc(cx, cy, r, math.radians(a), math.radians(a + 90))
    cr.close_path()

def draw(kind, focus):
    """A clear bead of glass: see-through body, bright rim, a lens highlight and a white symbol."""
    img = cairo.ImageSurface(cairo.FORMAT_ARGB32, S, S)
    cr = cairo.Context(img)
    r, g, b = COLORS[kind]
    k = 1.0 if focus else 0.45
    def circle(radius, cy=20):
        cr.new_sub_path(); cr.arc(20, cy, radius, 0, 2 * math.pi)
    shadow = cairo.RadialGradient(20, 23, 11, 20, 23, 19)
    shadow.add_color_stop_rgba(0, 0, 0, 0, 0.40 * k); shadow.add_color_stop_rgba(1, 0, 0, 0, 0)
    cr.set_source(shadow); circle(19, 22); cr.fill()
    circle(14)
    body = cairo.LinearGradient(0, 6, 0, 34)     # solid enough to read as its colour, lighter below
    lift = 0.10 if kind == "close" else 0.0
    body.add_color_stop_rgba(0, r, g, b, 0.92 * k)
    body.add_color_stop_rgba(0.6, r, g, b, 0.80 * k)
    body.add_color_stop_rgba(1, r + lift, g + lift, b + lift, 0.95 * k)
    cr.set_source(body); cr.fill_preserve()
    rim = cairo.LinearGradient(9, 7, 31, 33)
    for stop, alpha in ((0, 0.95), (0.3, 0.28), (0.6, 0.10), (1, 0.75)):
        rim.add_color_stop_rgba(stop, 1, 1, 1, alpha * k)
    cr.set_source(rim); cr.set_line_width(1.4); cr.stroke()
    cr.save(); cr.translate(20, 12.5); cr.scale(1.0, 0.52); cr.new_sub_path(); cr.arc(0, 0, 9.5, 0, 2 * math.pi); cr.restore()
    shine = cairo.LinearGradient(0, 7, 0, 18)
    shine.add_color_stop_rgba(0, 1, 1, 1, (0.28 if kind == "close" else 0.55) * k); shine.add_color_stop_rgba(1, 1, 1, 1, 0.02)
    cr.set_source(shine); cr.fill()
    dark = kind.startswith("max")          # black symbol on the white bead, white on the others
    cr.set_source_rgba(0.04, 0.04, 0.06, 0.92 if focus else 0.70) if dark else cr.set_source_rgba(1, 1, 1, 0.96 if focus else 0.55)
    cr.set_line_width(2.0); cr.set_line_cap(cairo.LINE_CAP_ROUND); cr.set_line_join(cairo.LINE_JOIN_ROUND)
    if kind == "close":
        cr.move_to(15, 15); cr.line_to(25, 25); cr.move_to(25, 15); cr.line_to(15, 25)
    elif kind == "min":
        cr.move_to(14, 18); cr.line_to(20, 23); cr.line_to(26, 18)
    elif kind == "max":
        cr.move_to(18, 14); cr.line_to(26, 14); cr.line_to(26, 22); cr.move_to(22, 26); cr.line_to(14, 26); cr.line_to(14, 18)
    else:                                       # restore
        squircle(cr, 14, 17, 9, 2); cr.move_to(18, 14); cr.line_to(26, 14); cr.line_to(26, 22)
    cr.stroke()
    img.write_to_png(os.path.join(D, kind + ("-on" if focus else "-off") + ".png"))

for k in COLORS:
    draw(k, True); draw(k, False)
