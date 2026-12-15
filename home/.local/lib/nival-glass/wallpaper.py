"""Draws the wallpaper: black liquid glass, no colour. usage: wallpaper.py OUT [WIDTH HEIGHT]"""
import sys

import cairo

out = sys.argv[1]
w, h = (int(sys.argv[2]), int(sys.argv[3])) if len(sys.argv) > 3 else (2560, 1600)
img = cairo.ImageSurface(cairo.FORMAT_RGB24, w, h)
cr = cairo.Context(img)
base = cairo.LinearGradient(0, 0, w, h)
for stop, v in ((0, 0.045), (0.5, 0.008), (1, 0.030)):
    base.add_color_stop_rgb(stop, v, v, v * 1.06)
cr.set_source(base)
cr.paint()


def gradient(x0, y0, x1, y1, stops):
    g = cairo.LinearGradient(x0 * w, y0 * h, x1 * w, y1 * h)
    for stop, value, alpha in stops:
        g.add_color_stop_rgba(stop, value, value, value, alpha)
    return g


def curve(points):
    cr.move_to(points[0][0] * w, points[0][1] * h)
    for i in range(1, len(points), 3):
        cr.curve_to(*[v for x, y in points[i:i + 3] for v in (x * w, y * h)])


def fold(top, bottom, light, shine):
    """One thick fold of liquid glass: a smoky body with a lit upper edge and a faint lower one."""
    curve(top)
    cr.line_to(bottom[0][0] * w, bottom[0][1] * h)
    for i in range(1, len(bottom), 3):
        cr.curve_to(*[v for x, y in bottom[i:i + 3] for v in (x * w, y * h)])
    cr.close_path()
    ys = [p[1] for p in top + bottom]
    cr.set_source(gradient(0.35, min(ys), 0.55, max(ys), ((0, light, 0.95), (0.3, light * 0.35, 0.92),
                                                          (0.75, 0.0, 0.94), (1, light * 0.45, 0.90))))
    cr.fill()
    for points, strength, width in ((top, shine, 1.0), (top, shine * 0.16, 9.0), (bottom[::-1], shine * 0.30, 0.7)):
        curve(points)
        cr.set_source(gradient(0, 0.5, 1, 0.5, ((0, 1, 0.0), (0.22, 1, strength * 0.35), (0.52, 1, strength),
                                                (0.78, 1, strength * 0.25), (1, 1, 0.0))))
        cr.set_line_width(width * w / 1100)
        cr.stroke()


# each bottom edge is listed from right to left, so the shape closes properly
fold([(-0.05, 0.30), (0.18, 0.02), (0.38, 0.46), (0.62, 0.30), (0.82, 0.17), (0.92, 0.02), (1.05, 0.08)],
     [(1.05, 0.34), (0.90, 0.30), (0.80, 0.50), (0.60, 0.56), (0.34, 0.63), (0.20, 0.30), (-0.05, 0.58)], 0.13, 0.55)
fold([(-0.05, 0.72), (0.16, 0.48), (0.36, 0.86), (0.58, 0.66), (0.76, 0.50), (0.90, 0.46), (1.05, 0.54)],
     [(1.05, 0.88), (0.88, 0.76), (0.76, 0.94), (0.56, 0.98), (0.34, 1.02), (0.18, 0.76), (-0.05, 1.00)], 0.17, 0.80)
fold([(-0.05, 0.96), (0.24, 0.84), (0.46, 1.10), (0.70, 0.90), (0.84, 0.78), (0.94, 0.80), (1.05, 0.84)],
     [(1.05, 1.10), (0.9, 1.10), (0.8, 1.10), (0.6, 1.10), (0.4, 1.10), (0.2, 1.10), (-0.05, 1.10)], 0.11, 0.45)
img.write_to_png(out)
