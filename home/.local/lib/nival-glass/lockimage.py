"""Makes (once) the picture behind the lock screen for the screens as they are now, and prints its path."""
import hashlib
import math
import os
import runpy

import cairo
import gi

gi.require_version("Gtk", "3.0")
gi.require_version("Gdk", "3.0")
gi.require_version("PangoCairo", "1.0")
from gi.repository import Gdk, GdkPixbuf, Pango, PangoCairo

HOME = os.path.expanduser("~")
NOTIFY = runpy.run_path(os.path.join(os.path.dirname(os.path.abspath(__file__)), "notify.py"))
CARD = (480, 440)
wall = HOME + "/Pictures/Wallpapers/current"
if not os.path.isfile(wall):
    wall = "/usr/share/backgrounds/nival/glass.png"
display = Gdk.Display.get_default()
screens = [display.get_monitor(i).get_geometry() for i in range(display.get_n_monitors())]
key = repr([(g.x, g.y, g.width, g.height) for g in screens]) + str(os.path.getmtime(wall)) + str(os.path.getmtime(__file__))
cache = HOME + "/.cache/nival-lock"
path = "%s/%s.png" % (cache, hashlib.sha1(key.encode()).hexdigest()[:16])
if not os.path.exists(path):
    os.makedirs(cache, exist_ok=True)
    root = Gdk.Screen.get_default()
    img = cairo.ImageSurface(cairo.FORMAT_RGB24, root.get_width(), root.get_height())
    cr = cairo.Context(img)
    source = GdkPixbuf.Pixbuf.new_from_file(wall)
    # the card goes on the laptop's own screen; any other screen stays black
    names = [display.get_monitor(i).get_model() or "" for i in range(display.get_n_monitors())]
    own = [i for i, n in enumerate(names) if n.startswith(("eDP", "LVDS", "DSI"))] or list(range(len(screens)))
    cr.set_source_rgb(0, 0, 0)
    cr.paint()
    for i, g in enumerate(screens):
        if i not in own:
            continue
        # full resolution, no blur: scaled once with the good filter
        scale = max(g.width / source.get_width(), g.height / source.get_height())
        full = source.scale_simple(math.ceil(source.get_width() * scale), math.ceil(source.get_height() * scale),
                                   GdkPixbuf.InterpType.HYPER)
        cr.save()
        cr.rectangle(g.x, g.y, g.width, g.height)
        cr.clip()
        Gdk.cairo_set_source_pixbuf(cr, full, g.x - (full.get_width() - g.width) // 2,
                                    g.y - (full.get_height() - g.height) // 2)
        cr.paint()
        # the same glass card Settings is made of; the clock and ring are drawn on it by the lock program
        cr.translate(g.x + (g.width - CARD[0]) / 2, g.y + (g.height - CARD[1]) / 2)
        NOTIFY["glass"](cr, CARD[0], CARD[1], False)
        cr.restore()
    for old in os.listdir(cache):
        os.remove(os.path.join(cache, old))
    img.write_to_png(path)
print(path)
