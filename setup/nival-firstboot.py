#!/usr/bin/python3 -I
"""Nival first-boot setup: keyboard, Wi-Fi, time zone, account, look, apps.
Runs fullscreen as root before the login screen on the first boot after installing.
  nival-firstboot --test    windowed, changes nothing (prints what it would do)"""
import json, os, re, subprocess, sys, threading, urllib.request
import gi
gi.require_version("Gtk", "3.0"); gi.require_version("Gdk", "3.0")
from gi.repository import Gtk, Gdk, GLib, GdkPixbuf

TEST = "--test" in sys.argv
SHARE = "/usr/share/nival"
BG = "/usr/share/backgrounds/nival-login.png"
DONE_FLAG = "/etc/nival/firstboot"
def preset():
    try: return json.load(open("/etc/nival/preset.json"))
    except (OSError, ValueError): return {}
ACCENTS = [("Mono", "#000000"), ("Glacier", "#5b6cc9"), ("Ice", "#3a9bd9"), ("Pine", "#2f9e6e"),
           ("Aurora", "#8e5bd9"), ("Ember", "#d9653a"), ("Rose", "#d94f7c"), ("Gold", "#c9a23a")]
APPS = [("Steam", "com.valvesoftware.Steam", "Games"), ("Discord", "com.discordapp.Discord", "Chat"),
        ("Spotify", "com.spotify.Client", "Music"), ("VLC", "org.videolan.VLC", "Videos"),
        ("OBS Studio", "com.obsproject.Studio", "Recording and streaming"),
        ("LibreOffice", "org.libreoffice.LibreOffice", "Documents and spreadsheets"),
        ("GIMP", "org.gimp.GIMP", "Photo editing"), ("Sober", "org.vinegarhq.Sober", "Roblox")]
GROUPS = "wheel audio input video netdev seat lpadmin plugdev"

CSS = b"""
* { font-family: Inter, sans-serif; }
window { background-color: #0b0d16; }
.card { background-color: rgba(16,19,32,0.86); border-radius: 28px; border: 1px solid rgba(255,255,255,0.10);
        padding: 36px 44px; box-shadow: 0 18px 60px rgba(0,0,0,0.55); }
.title { font-size: 30px; font-weight: 700; color: #ffffff; }
.sub { font-size: 14px; color: #9aa3b8; }
.step { font-size: 12px; color: #6d7590; letter-spacing: 2px; }
label { color: #e6e9f2; }
entry, combobox button, .list { background-color: rgba(255,255,255,0.06); color: #ffffff; border-radius: 12px;
        border: 1px solid rgba(255,255,255,0.12); padding: 10px 12px; min-height: 22px; }
entry:focus { border-color: rgba(255,255,255,0.45); }
button.primary { background-image: none; background-color: #e9ecf5; color: #0b0d16; font-weight: 700;
        border-radius: 14px; padding: 10px 26px; border: none; }
button.primary label { color: #0b0d16; }
button.primary:disabled { background-color: rgba(233,236,245,0.25); }
button.primary:disabled label { color: rgba(11,13,22,0.55); }
button.flat-btn label { color: #9aa3b8; }
button.flat-btn { background-image: none; background-color: transparent; color: #9aa3b8; border: none; padding: 10px 18px; }
button.swatch { border-radius: 999px; min-width: 40px; min-height: 40px; padding: 0; border: 3px solid transparent; }
button.swatch.chosen { border-color: #ffffff; }
.error { color: #ff8a8a; font-size: 13px; }
.ok { color: #8ae0a8; font-size: 13px; }
list, row { background-color: transparent; color: #e6e9f2; }
row { padding: 8px 6px; border-radius: 10px; }
row:selected { background-color: rgba(255,255,255,0.12); }
checkbutton label { font-size: 15px; }
.tip { font-family: monospace; color: #e6e9f2; font-size: 14px; }

/* liquid glass, matching Nival Settings */
.card { background-color: rgba(0,0,0,0.66); border-radius: 38px; border: 1.5px solid rgba(255,255,255,0.22);
        background-image: radial-gradient(circle at 0% 0%, rgba(255,255,255,0.10), transparent 55%),
                          radial-gradient(circle at 85% 0%, rgba(255,255,255,0.07), transparent 35%);
        box-shadow: inset 2px 2px 1px rgba(255,255,255,0.35), inset -2px -2px 1px rgba(255,255,255,0.22),
                    0 24px 70px rgba(0,0,0,0.6); }
.title { font-weight: 800; text-shadow: 0 1px 3px rgba(0,0,0,0.6); }
entry, combobox button, spinbutton { border-radius: 999px; background-image: none; color: #ffffff;
        background-color: rgba(255,255,255,0.07); border: 1px solid rgba(255,255,255,0.18);
        box-shadow: inset 1px 1px 0 rgba(255,255,255,0.22); }
button.primary, button.flat-btn { border-radius: 999px; }
button.flat-btn { background-color: rgba(255,255,255,0.07); border: 1px solid rgba(255,255,255,0.16);
        box-shadow: inset 1px 1px 0 rgba(255,255,255,0.28); }
button.flat-btn:hover { background-color: rgba(255,255,255,0.15); }
button.flat-btn label { color: #ffffff; }
row { border-radius: 18px; }
scrolledwindow, viewport, stack { background-color: transparent; }
button.primary, button.primary:hover, button.primary:backdrop { background-image: none; background-color: #e9ecf5;
        box-shadow: none; text-shadow: none; }
button.primary label, button.primary:backdrop label { color: #0b0d16; text-shadow: none; }
button.primary:hover { background-color: #ffffff; }
menu, combobox window menu { background-color: #14161f; border: 1px solid rgba(255,255,255,0.18); }
menuitem, menuitem label, cellview { color: #ffffff; }
menuitem:hover { background-color: rgba(255,255,255,0.16); }
"""

def run(cmd, **kw):
    """Run a command as root (or only print it in test mode)."""
    if TEST:
        print("WOULD RUN:", cmd if isinstance(cmd, str) else " ".join(cmd)); return 0
    return subprocess.run(cmd, shell=isinstance(cmd, str), **kw).returncode

def online():
    try: urllib.request.urlopen("https://flathub.org", timeout=4); return True
    except Exception: return False

def show_pointer(win):
    d = Gdk.Display.get_default()
    c = Gdk.Cursor.new_from_name(d, "left_ptr") or Gdk.Cursor.new_from_name(d, "default") or Gdk.Cursor.new_for_display(d, Gdk.CursorType.LEFT_PTR)
    for w in (Gdk.Screen.get_default().get_root_window(), win):
        if w and c: w.set_cursor(c)
    d.flush()

# small screens (a Pi's 800x480 display, old netbooks): the card fills the screen, pages scroll, the buttons always stay in view
SMALL_CSS = b""".card { padding: 12px 20px; border-radius: 18px; } .title { font-size: 21px; } row { padding: 5px 6px; }
button.primary, button.flat-btn { padding: 6px 20px; }"""
def small_screen():
    s = Gdk.Screen.get_default(); return s.get_width() < 1024 or s.get_height() < 768

def fit_small(card, stack):
    prov = Gtk.CssProvider(); prov.load_from_data(SMALL_CSS)
    Gtk.StyleContext.add_provider_for_screen(Gdk.Screen.get_default(), prov, Gtk.STYLE_PROVIDER_PRIORITY_USER + 2)
    card.set_size_request(-1, -1); card.set_halign(Gtk.Align.FILL); card.set_valign(Gtk.Align.FILL)
    for m in (card.set_margin_top, card.set_margin_bottom, card.set_margin_start, card.set_margin_end): m(8)
    stack.set_vhomogeneous(False); stack.set_hhomogeneous(False); stack.set_margin_end(10)
    s = Gtk.ScrolledWindow(); s.set_policy(Gtk.PolicyType.AUTOMATIC, Gtk.PolicyType.AUTOMATIC); s.set_overlay_scrolling(False); s.add(stack)
    stack.connect("notify::visible-child", lambda *a: s.get_vadjustment().set_value(0))      # every page starts at its top
    return s

class Background(Gtk.DrawingArea):
    """The picture behind everything. It never asks for a size of its own: a picture as big as the screen would not let the window
    shrink to what is left beside the title bar, and then nothing is drawn at all."""
    def __init__(self): super().__init__(); self.pb = None; self.connect("draw", self.paint)
    def set_from_pixbuf(self, pb): self.pb = pb; self.queue_draw()
    def paint(self, w, cr):
        if self.pb: Gdk.cairo_set_source_pixbuf(cr, self.pb, 0, 0); cr.paint()
        return False

class Setup(Gtk.Window):
    def __init__(self):
        super().__init__(title="Welcome to Nival")
        prov = Gtk.CssProvider(); prov.load_from_data(CSS)
        Gtk.StyleContext.add_provider_for_screen(Gdk.Screen.get_default(), prov, Gtk.STYLE_PROVIDER_PRIORITY_USER + 1)
        self.data = {"accent": "#000000", "apps": set(), "autologin": False}
        if TEST and not small_screen(): self.set_default_size(1280, 760)
        else: s = Gdk.Screen.get_default(); self.set_size_request(s.get_width(), s.get_height()); self.move(0, 0); self.fullscreen()  # no window manager here
        self.connect("destroy", Gtk.main_quit)
        # nothing else runs here, and X hides the pointer until some program asks for one
        self.connect("realize", lambda w: show_pointer(w.get_window()))

        overlay = Gtk.Overlay(); self.add(overlay)
        self.bg = Background(); overlay.add(self.bg)
        self.connect("size-allocate", self.paint_bg)
        self.stack = Gtk.Stack(transition_type=Gtk.StackTransitionType.SLIDE_LEFT_RIGHT, transition_duration=220)
        card = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=0); card.get_style_context().add_class("card")
        card.set_halign(Gtk.Align.CENTER); card.set_valign(Gtk.Align.CENTER); card.set_size_request(640, 520)
        card.pack_start(fit_small(card, self.stack) if small_screen() else self.stack, True, True, 0)
        nav = Gtk.Box(spacing=8); nav.set_margin_top(8 if small_screen() else 18)
        self.back = Gtk.Button(label="Back"); self.back.get_style_context().add_class("flat-btn"); self.back.connect("clicked", self.go_back)
        self.next = Gtk.Button(label="Continue"); self.next.get_style_context().add_class("primary"); self.next.connect("clicked", self.go_next)
        nav.pack_start(self.back, False, False, 0); nav.pack_end(self.next, False, False, 0)
        card.pack_end(nav, False, False, 0)
        overlay.add_overlay(card)

        self.pages = [self.page_welcome(), self.page_wifi(), self.page_time(), self.page_account(),
                      self.page_look(), self.page_apps(), self.page_finish()]
        for name, box, _ in self.pages: self.stack.add_named(box, name)
        self.i = 0
        for a in sys.argv:   # --page=N (testing: open a given page)
            if a.startswith("--page="): self.i = int(a[7:])
        self.wifi_skip = False
        p = preset()
        if p.get("layout") in self.layouts: self.kb.set_active(self.layouts.index(p["layout"]))
        if p.get("zone") in self.zones: self.zentry.set_text(p["zone"])
        if p.get("accent"): self.pick_accent(None, p["accent"])
        for cb, app in self.app_boxes: cb.set_active(app in p.get("apps", []))
        if self.pages[self.i][0] == "wifi": self.scan_wifi()
        self.show_page()

    # ---------- helpers
    def paint_bg(self, w, alloc):
        if getattr(self, "_bgsize", None) == (alloc.width, alloc.height): return
        self._bgsize = (alloc.width, alloc.height)
        try:
            pb = GdkPixbuf.Pixbuf.new_from_file_at_scale(BG, alloc.width, alloc.height, False)
            self.bg.set_from_pixbuf(pb)
        except GLib.Error: pass

    def frame(self, step, title, sub):
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=10)
        s = Gtk.Label(label=step.upper(), xalign=0); s.get_style_context().add_class("step")
        t = Gtk.Label(label=title, xalign=0); t.get_style_context().add_class("title")
        u = Gtk.Label(label=sub, xalign=0, wrap=True); u.get_style_context().add_class("sub")
        for w in (s, t, u): box.pack_start(w, False, False, 0)
        box.pack_start(Gtk.Box(), False, False, 6)
        return box

    def note(self, cls="error"):
        l = Gtk.Label(xalign=0, wrap=True); l.get_style_context().add_class(cls); return l

    def show_page(self):
        name, box, check = self.pages[self.i]
        self.stack.set_visible_child_name(name)
        self.back.set_visible(0 < self.i < len(self.pages) - 1)
        self.next.set_label("Start using Nival" if self.i == len(self.pages) - 1 else "Continue")
        self.refresh()

    def refresh(self, *a):
        check = self.pages[self.i][2]
        self.next.set_sensitive(check() if check else True)

    def go_back(self, *a):
        self.i = max(0, self.i - 1)
        if self.pages[self.i][0] == "wifi" and self.wifi_skip: self.i -= 1
        self.show_page()

    def go_next(self, *a):
        if self.i == len(self.pages) - 1: return self.apply()
        self.i += 1
        if self.pages[self.i][0] == "wifi":
            self.wifi_skip = online()
            if self.wifi_skip: self.i += 1
            else: self.scan_wifi()
        if self.pages[self.i][0] == "time": self.guess_zone()
        self.show_page()

    # ---------- 1. welcome + keyboard
    def page_welcome(self):
        box = Gtk.Box(orientation=Gtk.Orientation.VERTICAL, spacing=12)
        try:
            logo = Gtk.Image.new_from_pixbuf(GdkPixbuf.Pixbuf.new_from_file_at_scale(f"{SHARE}/logo-white.png", *((56, 56) if small_screen() else (96, 96)), True))
            box.pack_start(logo, False, False, 6)
        except GLib.Error: pass
        t = Gtk.Label(label="Welcome to Nival"); t.get_style_context().add_class("title")
        u = Gtk.Label(label="Let's get your PC ready. It takes about a minute."); u.get_style_context().add_class("sub")
        box.pack_start(t, False, False, 0); box.pack_start(u, False, False, 0)
        box.pack_start(Gtk.Box(), False, False, 10)
        lab = Gtk.Label(label="Keyboard layout", xalign=0)
        self.kb = Gtk.ComboBoxText(); self.layouts = []
        try:
            sec = False
            for line in open("/usr/share/X11/xkb/rules/base.lst"):
                if line.startswith("! layout"): sec = True; continue
                if line.startswith("!"): sec = False
                if sec and line.strip():
                    code, desc = line.split(None, 1); self.layouts.append(code); self.kb.append_text(desc.strip())
        except OSError: self.layouts = ["us"]; self.kb.append_text("English (US)")
        self.kb.set_active(self.layouts.index("us") if "us" in self.layouts else 0)
        self.kb.connect("changed", lambda c: (not TEST) and subprocess.run(["setxkbmap", self.layouts[c.get_active()]]))
        box.pack_start(lab, False, False, 0); box.pack_start(self.kb, False, False, 0)
        return ("welcome", box, None)

    # ---------- 2. wifi (skipped when already online)
    def page_wifi(self):
        box = self.frame("Step 1", "Connect to the internet", "Pick your Wi-Fi network. You can skip this and connect later.")
        sc = Gtk.ScrolledWindow(); sc.set_min_content_height(190)
        self.wlist = Gtk.ListBox(); sc.add(self.wlist); box.pack_start(sc, True, True, 0)
        self.wpass = Gtk.Entry(placeholder_text="Wi-Fi password", visibility=False); box.pack_start(self.wpass, False, False, 0)
        row = Gtk.Box(spacing=8)
        c = Gtk.Button(label="Connect"); c.get_style_context().add_class("primary"); c.connect("clicked", self.connect_wifi)
        r = Gtk.Button(label="Search again"); r.get_style_context().add_class("flat-btn"); r.connect("clicked", lambda *a: self.scan_wifi())
        row.pack_start(c, False, False, 0); row.pack_start(r, False, False, 0)
        box.pack_start(row, False, False, 0)
        self.wmsg = self.note(); box.pack_start(self.wmsg, False, False, 0)
        self.wifi_skip = False
        return ("wifi", box, None)

    def scan_wifi(self):
        for ch in self.wlist.get_children(): self.wlist.remove(ch)
        out = subprocess.run(["nmcli", "-t", "-f", "SSID,SIGNAL,SECURITY", "dev", "wifi", "list", "--rescan", "yes"],
                             capture_output=True, text=True).stdout if not TEST else "Home Wi-Fi:82:WPA2\nCafe:40:\n"
        seen = set()
        for line in out.splitlines():
            parts = re.split(r"(?<!\\):", line)
            if len(parts) < 3 or not parts[0] or parts[0] in seen: continue
            seen.add(parts[0])
            l = Gtk.Label(label=f"{parts[0].replace(chr(92) + ':', ':')}    {parts[1]}%{'  🔒' if parts[2] else ''}", xalign=0)
            l.ssid = parts[0].replace("\\:", ":"); self.wlist.add(l)
        if not seen: self.wlist.add(Gtk.Label(label="No Wi-Fi networks found", xalign=0))
        self.wlist.show_all()

    def connect_wifi(self, *a):
        row = self.wlist.get_selected_row()
        if not row or not hasattr(row.get_child(), "ssid"): self.wmsg.set_text("Pick a network first."); return
        cmd = ["nmcli", "dev", "wifi", "connect", row.get_child().ssid]
        if self.wpass.get_text(): cmd += ["password", self.wpass.get_text()]
        self.wmsg.get_style_context().remove_class("ok"); self.wmsg.set_text("Connecting…")
        def work():
            ok = run(cmd, capture_output=True) == 0
            GLib.idle_add(lambda: (self.wmsg.set_text("Connected." if ok else "Could not connect. Check the password."),
                                   ok and self.wmsg.get_style_context().add_class("ok")))
        threading.Thread(target=work, daemon=True).start()

    # ---------- 3. time zone
    def page_time(self):
        box = self.frame("Step 2", "Your time zone", "Nival guessed it from your internet connection. Change it if it's wrong.")
        self.zones = sorted(z for z in self.all_zones())
        self.zentry = Gtk.Entry(placeholder_text="Search, e.g. Phoenix or London")
        comp = Gtk.EntryCompletion(); store = Gtk.ListStore(str)
        for z in self.zones: store.append([z])
        comp.set_model(store); comp.set_text_column(0); comp.set_minimum_key_length(2)
        comp.set_match_func(lambda c, key, it, d: key.lower() in store[it][0].lower(), None)
        self.zentry.set_completion(comp); self.zentry.connect("changed", self.refresh)
        box.pack_start(self.zentry, False, False, 0)
        self.zmsg = self.note("sub"); box.pack_start(self.zmsg, False, False, 0)
        return ("time", box, lambda: self.zentry.get_text() in self.zones)

    def all_zones(self):
        base = "/usr/share/zoneinfo"
        for region in ("Africa", "America", "Antarctica", "Asia", "Atlantic", "Australia", "Europe", "Indian", "Pacific"):
            for dp, _, fs in os.walk(f"{base}/{region}"):
                for f in fs: yield os.path.relpath(os.path.join(dp, f), base)
        yield "UTC"

    def guess_zone(self):
        if self.zentry.get_text(): return
        self.zentry.set_text("UTC")
        def work():
            try:
                z = urllib.request.urlopen("https://ipapi.co/timezone", timeout=5).read().decode().strip()
                if z in self.zones: GLib.idle_add(self.zentry.set_text, z)
            except Exception: pass
        threading.Thread(target=work, daemon=True).start()

    # ---------- 4. account
    def page_account(self):
        box = self.frame("Step 3", "Create your account", "This is who you'll log in as. You'll be the admin of this PC.")
        self.fname = Gtk.Entry(placeholder_text="Your name")
        self.uname = Gtk.Entry(placeholder_text="Username (lowercase, no spaces)")
        self.pw1 = Gtk.Entry(placeholder_text="Password", visibility=False)
        self.pw2 = Gtk.Entry(placeholder_text="Type the password again", visibility=False)
        self.auto = Gtk.CheckButton(label="Log in automatically (no password at startup)")
        self.amsg = self.note()
        self._utouched = False
        self.uname.connect("changed", lambda e: setattr(self, "_utouched", e.has_focus()) or self.refresh())
        self.fname.connect("changed", self.name_typed)
        for w in (self.pw1, self.pw2): w.connect("changed", self.refresh)
        for w in (self.fname, self.uname, self.pw1, self.pw2, self.auto, self.amsg): box.pack_start(w, False, False, 0)
        return ("account", box, self.account_ok)

    def name_typed(self, e):
        if not self._utouched:
            u = re.sub(r"[^a-z0-9]", "", e.get_text().lower().split(" ")[0])[:24]
            self.uname.set_text(u)
        self.refresh()

    def account_ok(self):
        u, p1, p2 = self.uname.get_text(), self.pw1.get_text(), self.pw2.get_text()
        msg = ""
        if u and not re.fullmatch(r"[a-z_][a-z0-9_-]{0,30}", u): msg = "Usernames use lowercase letters and numbers, starting with a letter."
        elif u in ("root", "nival", "daemon", "bin", "nobody", "lightdm") or (u and self.user_exists(u)): msg = "That username is taken."
        elif p1 and p2 and p1 != p2: msg = "The passwords don't match."
        self.amsg.set_text(msg)
        return bool(self.fname.get_text().strip() and u and p1 and p1 == p2 and not msg)

    def user_exists(self, u):
        return subprocess.run(["getent", "passwd", u], capture_output=True).returncode == 0 and not TEST

    # ---------- 5. look
    def page_look(self):
        box = self.frame("Step 4", "Pick your accent colour", "It's used for highlights, the dock and menus. Change it any time in Settings.")
        grid = Gtk.Box(spacing=14); grid.set_halign(Gtk.Align.START)
        self.swatches = []
        for name, hexv in ACCENTS:
            b = Gtk.Button(); b.set_tooltip_text(name); b.get_style_context().add_class("swatch")
            prov = Gtk.CssProvider(); prov.load_from_data(f"button {{ background-image:none; background-color: {hexv if hexv != '#000000' else '#1b1e2b'}; }}".encode())
            b.get_style_context().add_provider(prov, Gtk.STYLE_PROVIDER_PRIORITY_USER + 2)
            b.set_size_request(44, 44); b.set_valign(Gtk.Align.CENTER)
            b.connect("clicked", self.pick_accent, hexv); grid.pack_start(b, False, False, 0); self.swatches.append((b, hexv))
        box.pack_start(grid, False, False, 0)
        self.pick_accent(None, "#000000")
        return ("look", box, None)

    def pick_accent(self, btn, hexv):
        self.data["accent"] = hexv
        for b, h in self.swatches:
            (b.get_style_context().add_class if h == hexv else b.get_style_context().remove_class)("chosen")

    # ---------- 6. apps
    def page_apps(self):
        box = self.frame("Step 5", "Add some apps", "They install in the background after you log in. You can always get more from the App Store.")
        grid = Gtk.Grid(column_spacing=24, row_spacing=10)
        self.app_boxes = []
        for n, (name, app, what) in enumerate(APPS):
            cb = Gtk.CheckButton(label=f"{name}  ·  {what}")
            cb.connect("toggled", lambda c, a=app: self.data["apps"].add(a) if c.get_active() else self.data["apps"].discard(a))
            grid.attach(cb, n % 2, n // 2, 1, 1); self.app_boxes.append((cb, app))
        box.pack_start(grid, False, False, 0)
        return ("apps", box, None)

    # ---------- 7. finish
    def page_finish(self):
        box = self.frame("All set", "You're ready to go", "A few keys worth knowing:")
        for k, v in (("Super", "open your apps"), ("Super + E", "files"), ("Super + B", "the web browser"),
                     ("Super + P", "second screen"), ("Super + .", "emoji"), ("Super + L", "lock")):
            l = Gtk.Label(label=f"{k:<12} {v}", xalign=0); l.get_style_context().add_class("tip"); box.pack_start(l, False, False, 0)
        self.fmsg = self.note("sub"); box.pack_start(self.fmsg, False, False, 8)
        return ("finish", box, None)

    # ---------- apply everything
    def apply(self):
        self.next.set_sensitive(False); self.back.set_sensitive(False); self.fmsg.set_text("Setting things up…")
        threading.Thread(target=self.apply_work, daemon=True).start()

    def apply_work(self):
        u = self.uname.get_text(); full = self.fname.get_text().strip().replace(":", "")
        layout = self.layouts[self.kb.get_active()]; zone = self.zentry.get_text()
        # account (home folder filled from /etc/skel)
        run(["adduser", "-D", "-s", "/bin/sh", "-g", full, u])
        run(f"echo '{u}:'\"$NIVAL_PW\" | chpasswd", env=dict(os.environ, NIVAL_PW=self.pw1.get_text()))
        for g in GROUPS.split(): run(["addgroup", u, g], capture_output=True)
        # time zone and keyboard
        run(["setup-timezone", "-i", zone], capture_output=True) == 0 or run(f"ln -sf /usr/share/zoneinfo/{zone} /etc/localtime")
        os.makedirs("/etc/X11/xorg.conf.d", exist_ok=True) if not TEST else None
        kbconf = f'Section "InputClass"\n    Identifier "keyboard"\n    MatchIsKeyboard "on"\n    Option "XkbLayout" "{layout}"\nEndSection\n'
        if TEST: print("WOULD WRITE 00-keyboard.conf:", layout)
        else: open("/etc/X11/xorg.conf.d/00-keyboard.conf", "w").write(kbconf)
        # look, chosen apps (installed at first login), auto-login
        home = f"/home/{u}"
        run(["su", u, "-s", "/bin/sh", "-c", f"HOME={home} /usr/lib/nival/bin/apply-accent '{self.data['accent']}' >/dev/null 2>&1"])
        # the desktop files were made for the live user; point them at this one, then apply the chosen style
        run(f"grep -rIl /home/nival {home}/.jwmrc {home}/.config {home}/.local 2>/dev/null | xargs -r sed -i 's#/home/nival#{home}#g'")
        run(f"sed -i 's#/home/nival#{home}#g' /etc/init.d/nival-powerd")
        style = preset().get("style", {})
        envf = f"{home}/.config/modern/settings.env"
        for key, val in style.items():
            run(["sed", "-i", f"/^{key}=/d", envf]); run(f"echo '{key}={val}' >> {envf}")
        if self.data["apps"]:
            if TEST: print("WOULD QUEUE APPS:", self.data["apps"])
            else:
                open(f"{home}/.config/modern/install-on-login", "w").write("\n".join(sorted(self.data["apps"])) + "\n")
                subprocess.run(["chown", f"{u}:{u}", f"{home}/.config/modern/install-on-login"])
        if self.auto.get_active(): run(["/usr/sbin/nival-autologin", "on", u])
        # never run again
        run(["rm", "-f", DONE_FLAG])
        GLib.idle_add(Gtk.main_quit)

if __name__ == "__main__":
    if not TEST and os.geteuid() != 0: sys.exit("nival-firstboot must run as root")
    w = Setup(); w.show_all(); w.show_page()
    Gtk.main()
