"""Makes the soft click sounds and the white cursor. Run again after editing."""
import math
import os
import random
import struct
import wave

import cairo

HOME = os.path.expanduser("~")
SOUNDS = HOME + "/.local/share/nival-sounds"
os.makedirs(SOUNDS, exist_ok=True)


RATE = 44100


def key(body, snap=0.5, decay=70.0, level=0.55, seed=1):
    """One mechanical-key sound: a sharp high snap on top of a short, woody thump."""
    noise = random.Random(seed)
    out, low, last = [], 0.0, 0.0
    for i in range(int(RATE * 0.14)):
        t = i / RATE
        white = noise.uniform(-1, 1)
        low += 0.42 * (white - low)                       # takes the hiss off
        click = (low - last * 0.6) * math.exp(-t * 520) * snap * 1.6
        last = low
        thump = math.sin(2 * math.pi * body * t) * math.exp(-t * decay)
        ring = 0.35 * math.sin(2 * math.pi * body * 2.76 * t) * math.exp(-t * decay * 1.8)
        out.append((click + thump + ring) * level * min(1.0, t * 3000))
    return out


def sound(name, *strokes):
    """strokes: (start in seconds, samples)"""
    total = [0.0] * max(int(at * RATE) + len(x) for at, x in strokes)
    for at, x in strokes:
        for i, v in enumerate(x):
            total[int(at * RATE) + i] += v
    # as loud as it goes: full peak, with the body pushed up under it (soft limit, drive)
    peak = max(abs(v) for v in total)
    drive, top = (1.0, 0.45) if name == "tick" else (3.2, 0.98)
    total = [math.tanh(drive * v / peak) / math.tanh(drive) * top for v in total]
    if name != "tick":      # lead-in: a barely-there hiss so a TV has woken its sound before the click
        wake = random.Random(0)
        total = [wake.uniform(-0.0006, 0.0006) for _ in range(int(RATE * 0.45))] + total + [0.0] * int(RATE * 0.15)
    with wave.open("%s/%s.wav" % (SOUNDS, name), "wb") as f:
        f.setnchannels(1)
        f.setsampwidth(2)
        f.setframerate(RATE)
        f.writeframes(b"".join(struct.pack("<h", int(max(-1, min(1, v)) * 32000)) for v in total))


sound("notify", (0, key(210)))                                                   # one deep "thock"
sound("message", (0, key(520, 0.35, 90, seed=2)), (0.09, key(780, 0.35, 90, seed=3)))        # two bubbly taps, rising
sound("update", (0, key(300, 0.8, seed=4)), (0.075, key(270, 0.7, seed=5)), (0.15, key(360, 0.9, seed=6)))  # typing
sound("success", (0, key(330, 0.6, seed=7)), (0.11, key(660, 0.6, 45, seed=8)))             # tap, then a brighter one
sound("warning", (0, key(466, 0.9, 22, 0.6, 9)), (0.20, key(349, 0.9, 16, 0.65, 10)))  # two ringing knocks, falling
sound("capture", (0, key(900, 1.0, 180, seed=11)), (0.06, key(600, 1.0, 140, seed=12)))     # camera shutter
sound("tick", (0, key(1100, 0.5, 220, 0.30, 13)))                                          # volume and brightness
sound("plug", (0, key(240, 0.9, seed=14)), (0.085, key(480, 0.6, 50, seed=15)))            # switch on
sound("unplug", (0, key(420, 0.9, seed=16)), (0.085, key(190, 0.6, 50, seed=17)))          # switch off


def picture(size, kind):
    img = cairo.ImageSurface(cairo.FORMAT_ARGB32, size, size)
    cr = cairo.Context(img)
    cr.scale(size / 32, size / 32)
    if kind == "arrow":
        points = [(4, 2), (4, 25), (10, 19.5), (14, 28), (19, 26), (15, 17.5), (23, 17.5)]
        cr.move_to(*points[0])
        for p in points[1:]:
            cr.line_to(*p)
        cr.close_path()
        hot = (4, 2)
    elif kind == "hand":
        for x, y, w, h in ((11, 3, 5, 17), (16, 11, 4.5, 9), (20.5, 12.5, 4.5, 8), (6, 15, 5, 8), (9, 17, 16, 11)):
            r = min(w, h) / 2.2
            cr.new_sub_path()
            for cx, cy, a in ((x + w - r, y + r, -90), (x + w - r, y + h - r, 0), (x + r, y + h - r, 90), (x + r, y + r, 180)):
                cr.arc(cx, cy, r, math.radians(a), math.radians(a + 90))
            cr.close_path()
        hot = (13, 4)
    else:       # the text bar
        for x, y, w, h in ((14.5, 5, 3, 22), (10, 4, 12, 3), (10, 25, 12, 3)):
            cr.rectangle(x, y, w, h)
        hot = (16, 16)
    cr.set_source_rgba(0, 0, 0, 0.75)
    cr.set_line_width(3.2)
    cr.set_line_join(cairo.LINE_JOIN_ROUND)
    cr.stroke_preserve()
    fill = cairo.LinearGradient(4, 2, 24, 28)
    fill.add_color_stop_rgb(0, 1, 1, 1)
    fill.add_color_stop_rgb(1, 0.82, 0.85, 0.90)
    cr.set_source(fill)
    cr.fill()
    img.flush()
    return bytes(img.get_data()), (round(hot[0] * size / 32), round(hot[1] * size / 32))


def xcursor(path, kind):
    sizes = (24, 32, 42, 48)
    images = []
    for size in sizes:
        pixels, (hx, hy) = picture(size, kind)
        images.append(struct.pack("<9I", 36, 0xfffd0002, size, 1, size, size, hx, hy, 0) + pixels)
    head = struct.pack("<4s3I", b"Xcur", 16, 0x10000, len(sizes))
    at = 16 + 12 * len(sizes)
    toc = b""
    for size, image in zip(sizes, images):
        toc += struct.pack("<3I", 0xfffd0002, size, at)
        at += len(image)
    with open(path, "wb") as f:
        f.write(head + toc + b"".join(images))


theme = HOME + "/.local/share/icons/Nival-cursor"
os.makedirs(theme + "/cursors", exist_ok=True)
with open(theme + "/index.theme", "w") as f:
    f.write("[Icon Theme]\nName=Nival-cursor\nInherits=Adwaita\n")
for kind, names in (("arrow", ("left_ptr", "default", "arrow", "top_left_arrow")),
                    ("hand", ("pointer", "hand1", "hand2", "pointing_hand")),
                    ("text", ("text", "xterm", "ibeam"))):
    first = theme + "/cursors/" + names[0]
    xcursor(first, kind)
    for other in names[1:]:
        link = theme + "/cursors/" + other
        if not os.path.lexists(link):
            os.symlink(names[0], link)
