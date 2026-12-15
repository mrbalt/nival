"""App grid in dark liquid glass. Type to search, Enter opens the first one, right-click pins to the dock.
Lives inside the dock (which already has the toolkit loaded), or runs on its own through nival-apps."""
import os
import runpy

import gi

gi.require_version("Gtk", "3.0")
gi.require_version("Gdk", "3.0")
from gi.repository import Gdk, GdkPixbuf, Gio, GLib, Gtk, Pango

RUN = os.environ.get("XDG_RUNTIME_DIR", "/tmp")
SHOWN = RUN + "/nival-apps.open"
HOME = os.path.expanduser("~")
GLASS = runpy.run_path(HOME + "/.local/lib/nival-glass/glass_ui.py", run_name="glass")
CONF = HOME + "/.config/modern/plasma.tint2rc"
SIZE = 56
CSS = """
iconview { background: transparent; color: #ffffff; }
iconview:selected, iconview:hover { background-color: rgba(255,255,255,0.16); border-radius: 22px; }
"""


def pinned():
    with open(CONF) as f:
        return [l.split("=", 1)[1].strip() for l in f if l.startswith("launcher_item_app")]


def apps():
    found = {}
    for a in Gio.AppInfo.get_all():
        if a.should_show() and a.get_filename():
            found[os.path.basename(a.get_filename())] = a
    pins = {os.path.basename(p) for p in pinned()}
    return sorted(found.values(), key=lambda a: (os.path.basename(a.get_filename()) not in pins,
                                                 a.get_display_name().lower()))


theme = Gtk.IconTheme.new()
theme.set_custom_theme("Nival-Glass")


def picture(app):
    icon = app.get_icon()
    # the dock keeps its own white bubbles; here each app shows its normal icon
    text = icon.to_string() if icon else ""
    if "/dock-icons/" in text:
        name = os.path.basename(app.get_filename())
        original = "/usr/share/applications/" + name
        if os.path.exists(original):
            icon = Gio.DesktopAppInfo.new_from_filename(original).get_icon()
    try:
        info = theme.lookup_by_gicon(icon, SIZE, Gtk.IconLookupFlags.FORCE_SIZE) if icon else None
        if info:
            return info.load_icon()
        return theme.load_icon("application-x-executable", SIZE, Gtk.IconLookupFlags.FORCE_SIZE)
    except GLib.Error:
        return None


class Apps(Gtk.Window):
    def __init__(self):
        super().__init__(title="Apps")
        self.set_wmclass("nival-apps", "Nival-apps")     # the effects give this class its own opening
        self.set_default_size(820, 600)
        self.set_type_hint(Gdk.WindowTypeHint.UTILITY)      # no jelly or crumble on a menu
        self.set_keep_above(True)
        self.set_skip_taskbar_hint(True)
        visual = self.get_screen().get_rgba_visual()
        if visual:
            self.set_visual(visual)
        self.set_app_paintable(True)
        self.set_decorated(False)
        self.connect("draw", GLASS["paint_glass"])
        self.connect("key-press-event", self.key)
        self.connect("delete-event", lambda *_: self.put_away() or True)
        self.shown_at, self.leaving = 0, 0
        self.menu = None
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=18, border_width=28)
        self.add(box)
        self.search = Gtk.SearchEntry(placeholder_text="Search apps", halign=Gtk.Align.CENTER, width_chars=36)
        self.search.connect("changed", lambda _e: self.fill())
        self.search.connect("activate", lambda _e: len(self.store) and self.launch(self.store[0][2]))
        box.pack_start(self.search, False, False, 0)
        self.store = Gtk.ListStore(GdkPixbuf.Pixbuf, str, str)
        self.view = Gtk.IconView(model=self.store)
        self.view.set_pixbuf_column(0)
        self.view.set_text_column(1)
        self.view.set_item_width(104)
        self.view.set_columns(-1)
        self.view.set_activate_on_single_click(True)
        self.view.set_row_spacing(10)
        self.view.get_cells()[-1].set_property("ellipsize", Pango.EllipsizeMode.END)
        self.view.connect("item-activated", lambda _v, p: self.launch(self.store[p][2]))
        self.view.connect("button-press-event", self.click)
        area = Gtk.ScrolledWindow(hscrollbar_policy=Gtk.PolicyType.NEVER)
        area.add(self.view)
        box.pack_start(area, True, True, 0)
        self.area = area
        self.apps, self.stamp = [], None
        self.load()
        self.connect("focus-out-event", self.away)
        box.show_all()

    def load(self):
        """Read the app list again only when something was installed, removed or pinned."""
        places = [CONF, "/usr/share/applications", HOME + "/.local/share/applications",
                  HOME + "/.local/share/flatpak/exports/share/applications",
                  "/var/lib/flatpak/exports/share/applications"]
        stamp = [os.stat(p).st_mtime_ns for p in places if os.path.exists(p)]
        if stamp != self.stamp:
            self.stamp = stamp
            self.apps = [(a, picture(a)) for a in apps()]
            self.fill()

    def toggle(self):
        if self.get_visible():
            self.put_away()
        else:
            self.open()
        return True

    def open(self):
        """Appear just above the dock, on the screen the mouse is on."""
        if self.leaving:
            GLib.source_remove(self.leaving)
            self.leaving = 0
        display = Gdk.Display.get_default()
        _, px, py = display.get_default_seat().get_pointer().get_position()
        monitor = display.get_monitor_at_point(px, py)
        g, primary = monitor.get_geometry(), display.get_primary_monitor()
        dock = 84 if not primary or primary.get_geometry().x == g.x else 60
        width, height = 820, min(600, g.height - dock - 60)
        self.load()
        self.search.set_text("")
        self.area.get_vadjustment().set_value(0)
        self.resize(width, height)
        self.move(g.x + (g.width - width) // 2, g.y + g.height - dock - 20 - height)
        self.shown_at = GLib.get_monotonic_time()
        with open(SHOWN, "w") as f:
            f.write("%d %d" % (px, py))
        self.show()
        gi.require_version("GdkX11", "3.0")
        from gi.repository import GdkX11
        stamp = Gtk.get_current_event_time() or GdkX11.x11_get_server_time(self.get_window())
        self.present_with_time(stamp)
        self.search.grab_focus()

    def put_away(self):
        if self.menu:
            self.menu.popdown()
        self.hide()
        try:
            os.remove(SHOWN)
        except OSError:
            pass

    def fill(self):
        wanted = self.search.get_text().lower()
        self.store.clear()
        for app, icon in self.apps:
            if wanted in app.get_display_name().lower():
                self.store.append([icon, app.get_display_name(), app.get_filename()])

    def launch(self, path):
        app = Gio.DesktopAppInfo.new_from_filename(path)
        context = Gio.AppLaunchContext()
        if os.environ.get("NIVAL_LD_PRELOAD"):
            context.setenv("LD_PRELOAD", os.environ["NIVAL_LD_PRELOAD"])
        app.launch([], context)
        self.put_away()

    def click(self, view, event):
        at = view.get_path_at_pos(int(event.x), int(event.y))
        if event.button != 3 or not at:
            return False
        path = self.store[at][2]
        kept = [p for p in pinned() if os.path.basename(p) == os.path.basename(path)]
        self.menu = Gtk.Menu()
        item = Gtk.MenuItem(label="Unpin from dock" if kept else "Pin to dock")
        item.connect("activate", lambda _i: self.pin(path, kept))
        self.menu.append(item)
        self.menu.show_all()
        self.menu.popup_at_pointer(event)
        return True

    def pin(self, path, kept):
        with open(CONF) as f:
            lines = f.read().split("\n")
        if kept:
            lines = [l for l in lines if not (l.startswith("launcher_item_app") and l.split("=", 1)[1].strip() in kept)]
        else:
            at = max((i for i, l in enumerate(lines) if l.startswith("launcher_item_app")), default=len(lines) - 1)
            lines.insert(at + 1, "launcher_item_app = " + path)
        with open(CONF, "w") as f:
            f.write("\n".join(lines))

    def away(self, *_):
        fresh = GLib.get_monotonic_time() - self.shown_at < 400000     # focus settles after opening
        if not fresh and not (self.menu and self.menu.get_visible()):
            self.put_away()
        return False

    def key(self, _w, event):
        if event.keyval == Gdk.KEY_Escape:
            self.put_away()
            return True
        if not self.search.is_focus() and Gdk.keyval_to_unicode(event.keyval) > 32:
            self.search.grab_focus_without_selecting()
        return False




def setup():
    """Style once per process and give back the menu window, hidden."""
    style = Gtk.CssProvider()
    style.load_from_data((GLASS["css"]() + CSS).encode())
    Gtk.StyleContext.add_provider_for_screen(Gdk.Screen.get_default(), style, Gtk.STYLE_PROVIDER_PRIORITY_USER + 1)
    try:
        os.remove(SHOWN)
    except OSError:
        pass
    return Apps()
