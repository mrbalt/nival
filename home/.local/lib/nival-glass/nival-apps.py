#!/usr/bin/env python3
"""Show or hide the app menu. The dock hosts it, so this only pokes the dock; without a dock it runs here."""
import os
import sys

RUN = os.environ.get("XDG_RUNTIME_DIR", "/tmp")
HOME = os.path.expanduser("~")


def dock_running():
    for p in os.listdir("/proc"):
        if p.isdigit():
            try:
                words = open("/proc/%s/cmdline" % p, "rb").read().split(b"\0")
            except OSError:
                continue
            if len(words) > 1 and words[1].endswith(b"/.local/bin/nival-dock"):
                return True
    return False


if "--here" not in sys.argv and dock_running():
    with open(RUN + "/nival-apps.toggle", "w") as f:       # the dock watches this file
        f.write(str(os.getpid()))
    sys.exit()

import signal
sys.path.insert(0, HOME + "/.local/lib/nival-glass")
import appmenu
from gi.repository import GLib, Gtk

GLib.set_prgname("nival-apps")
window = appmenu.setup()
window.connect("hide", lambda _w: Gtk.main_quit())
signal.signal(signal.SIGTERM, signal.SIG_DFL)
window.open()
Gtk.main()
