/* Quick settings: the panel behind the arrow in the dock. Sliders and switches act at once.
 * The state is read by one background script, so the panel opens without waiting for anything. */
#include "settings.h"
#include <gio/gio.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define W 400
#define PAD 18
#define SINKS 12

static struct {
	GWin *win;
	UI ui;
	guint frame;
	char wifi[80], bt[80], battery[48], mode[16], cache[600], open_file[600], shut[600];
	bool wifi_on, wifi_card, bt_on, bt_card, dnd, mic_off, mic_card, muted, night, light;
	int fans;                                /* -1: this PC has no fan choices */
	double vol, bright;
	char *sinks[SINKS], *names[SINKS], *sink;
	int nsinks;
	double touched;                          /* what was just changed wins over an older reading */
	bool reading, vol_pending, bright_pending, menu;
	double vol_sent, bright_sent, opened;
} Q;

static const char READ[] =
    "e() { printf '%s=%s\\n' \"$1\" \"$2\"; }\n"
    "{ v=$(wpctl get-volume @DEFAULT_AUDIO_SINK@ 2>/dev/null); e vol \"$v\"; e mic \"$(wpctl get-volume @DEFAULT_AUDIO_SOURCE@ 2>/dev/null)\"; } &\n"
    "{ ls -d /sys/class/net/*/wireless >/dev/null 2>&1 && e wificard 1; e wifi \"$(nmcli radio wifi 2>/dev/null)\";\n"
    "  e ssid \"$(nmcli -t -f TYPE,STATE,CONNECTION dev 2>/dev/null | sed -n 's/^wifi:connected:\\(.*\\)/\\1/p' | head -1)\"; } &\n"
    "{ if ls -d /sys/class/bluetooth/hci* >/dev/null 2>&1; then e btcard 1; timeout 2 bluetoothctl show 2>/dev/null | grep -q 'Powered: yes' && e bt 1 || e bt 0;\n"
    "  e btdev \"$(timeout 2 bluetoothctl devices Connected 2>/dev/null | cut -d' ' -f3- | head -1)\"; fi; } &\n"
    "{ e dnd \"$(dunstctl is-paused 2>/dev/null)\"; } &\n"
    "{ for b in /sys/class/backlight/*; do [ -r \"$b/brightness\" ] && { read -r c < \"$b/brightness\"; read -r m < \"$b/max_brightness\"; e bright \"$c $m\"; break; }; done; } &\n"
    "{ e night \"$(xrandr --verbose 2>/dev/null | awk '/Gamma:/ { split($2, g, \":\"); print (g[1] - g[3] > 0.05 || g[3] - g[1] > 0.05) ? 1 : 0; exit }')\"; } &\n"
    /* sound outputs; HDMI ones only while a screen is plugged in there */
    "{ hdmi=0; for s in /sys/class/drm/card*-HDMI*/status /sys/class/drm/card*-DP*/status; do [ -r \"$s\" ] && read -r x < \"$s\" && [ \"$x\" = connected ] && hdmi=1; done\n"
    "  e sink \"$(pactl get-default-sink 2>/dev/null)\"\n"
    "  pactl list sinks 2>/dev/null | awk -v hdmi=$hdmi '/^\\tName: /{n=$2} /^\\tDescription: /{d=$0; sub(/^\\tDescription: /, \"\", d);\n"
    "    if (n ~ /^effect_input/) next; if (!hdmi && (n \" \" d) ~ /[Hh][Dd][Mm][Ii]/) next; print \"out=\" n \"\\t\" d}'; } &\n"
    "e fans \"$(cut -d' ' -f1 /run/nival-fans/status 2>/dev/null)\"\n"
    "e mode \"$(cut -d' ' -f1 /run/nival-power.status 2>/dev/null)\"\n"
    "wait\n";

static void redraw(void);

static void sh(const char *script) {
	const char *argv[] = {"sh", "-c", script, NULL};
	spawn(argv);
	Q.touched = now();
}

static void leave(void) {
	if (getenv("QUICK_DEBUG")) fprintf(stderr, "closed itself at %.1f s\n", now() - Q.opened);
	unlink(Q.open_file);
	exit(0);
}

static void leave_to(const char *script) { sh(script); leave(); }

/* ------------------------------------------------------------ state */
static char *friendly(const char *id, const char *name) {
	if (strstr(id, "Headphone") || strstr(name, "Headphone")) return g_strdup("Headphones");
	if (strstr(id, "Speaker") || strstr(name, "Speaker") || (strstr(id, "pci-") && strstr(id, "analog"))) return g_strdup("Laptop speakers");
	return g_strdup(name);
}

static void take(const char *text, bool cached) {
	char **l = g_strsplit(text, "\n", -1);
	int old = Q.nsinks;
	for (int i = 0; i < old; i++) {
		g_clear_pointer(&Q.sinks[i], g_free);
		g_clear_pointer(&Q.names[i], g_free);
	}
	Q.nsinks = 0;
	char ssid[80] = "", dev[80] = "";
	for (int i = 0; l[i]; i++) {
		char *v = strchr(l[i], '=');
		if (!v) continue;
		*v++ = 0;
		const char *k = l[i];
		if (!strcmp(k, "vol")) {
			double x;
			if (sscanf(v, "Volume: %lf", &x) == 1 && !Q.ui.down) Q.vol = round(x * 100);
			Q.muted = strstr(v, "MUTED") != NULL;
		} else if (!strcmp(k, "mic")) Q.mic_card = *v != 0, Q.mic_off = strstr(v, "MUTED") != NULL;
		else if (!strcmp(k, "wificard")) Q.wifi_card = true;
		else if (!strcmp(k, "wifi")) Q.wifi_on = !strcmp(v, "enabled");
		else if (!strcmp(k, "ssid")) g_strlcpy(ssid, v, sizeof ssid);
		else if (!strcmp(k, "btcard")) Q.bt_card = true;
		else if (!strcmp(k, "bt")) Q.bt_on = *v == '1';
		else if (!strcmp(k, "btdev")) g_strlcpy(dev, v, sizeof dev);
		else if (!strcmp(k, "dnd")) Q.dnd = !strcmp(v, "true");
		else if (!strcmp(k, "night")) Q.night = *v == '1';
		else if (!strcmp(k, "bright")) {
			double c, m;
			if (sscanf(v, "%lf %lf", &c, &m) == 2 && m > 0) { Q.light = true; if (!Q.ui.down) Q.bright = round(100 * c / m); }
		} else if (!strcmp(k, "fans"))
			Q.fans = !strcmp(v, "quiet") ? 0 : !strcmp(v, "balanced") ? 1 : !strcmp(v, "cool") ? 2 : !strcmp(v, "full") ? 3 : -1;
		else if (!strcmp(k, "mode")) g_strlcpy(Q.mode, v, sizeof Q.mode);
		else if (!strcmp(k, "sink")) g_free(Q.sink), Q.sink = g_strdup(v);
		else if (!strcmp(k, "out") && Q.nsinks < SINKS) {
			char *t = strchr(v, '\t');
			if (!t) continue;
			*t = 0;
			Q.sinks[Q.nsinks] = g_strdup(v), Q.names[Q.nsinks++] = friendly(v, t + 1);
		}
	}
	g_strfreev(l);
	g_strlcpy(Q.wifi, !Q.wifi_card ? "No adapter" : !Q.wifi_on ? "Off" : *ssid ? ssid : "Not connected", sizeof Q.wifi);
	g_strlcpy(Q.bt, !Q.bt_card ? "No adapter" : !Q.bt_on ? "Off" : *dev ? dev : "On", sizeof Q.bt);
}

static double asked;
static void got(GObject *o, GAsyncResult *r, gpointer p) {
	char *out = NULL;
	Q.reading = false;
	if (g_subprocess_communicate_utf8_finish(G_SUBPROCESS(o), r, &out, NULL, NULL) && out && asked > Q.touched) {
		g_file_set_contents(Q.cache, out, -1, NULL);
		take(out, false);
		redraw();
	}
	g_free(out);
	g_object_unref(o);
}

static void read_state(void) {
	if (Q.reading) return;
	GSubprocess *p = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL, "sh", "-c", READ, NULL);
	if (!p) return;
	Q.reading = true, asked = now();
	g_subprocess_communicate_utf8_async(p, NULL, NULL, got, NULL);
}

static void read_battery(void) {
	char *c = slurp(battery_file("capacity")), *s = slurp(battery_file("status"));
	g_strstrip(c), g_strstrip(s);
	if (*c) snprintf(Q.battery, sizeof Q.battery, "%s%%%s", c, !strcmp(s, "Charging") ? "  charging" : !strcmp(s, "Discharging") ? "" : "  plugged in");
	g_free(c), g_free(s);
}

/* ------------------------------------------------------------ drawing */
static void fill(UI *u, Rect r, double radius, double white) {
	rounded(u->cr, r.x, r.y, r.w, r.h, radius);
	cairo_set_source_rgba(u->cr, 1, 1, 1, white);
	cairo_fill(u->cr);
}

/* an icon in a circle: white with a dark icon when lit */
static void badge(UI *u, const char *icon, double cx, double cy, double rad, double lit, double hover, double alpha) {
	cairo_surface_t *s = ui_symbolic(icon, 18);
	cairo_arc(u->cr, cx, cy, rad, 0, 2 * M_PI);
	cairo_set_source_rgba(u->cr, 1, 1, 1, (0.12 + 0.08 * hover + (0.82 - 0.08 * hover) * lit) * alpha);
	cairo_fill(u->cr);
	if (!s) return;
	double c = 1 - 0.93 * lit;
	cairo_set_source_rgba(u->cr, c, c, c, alpha);
	cairo_mask_surface(u->cr, s, round(cx - 9), round(cy - 9));
}

static bool tile(UI *u, const char *id, Rect r, const char *icon, const char *name, const char *state, bool on, bool usable, bool *more) {
	Rect hit = r, arrow = {r.x + r.w - 36, r.y, 36, r.h};
	if (more) hit.w -= arrow.w;
	char key[64];
	bool in = usable && ui_inside(u, hit);
	snprintf(key, sizeof key, "%s-hover", id);
	double hover = ui_ease(u, key, in ? 1 : 0, 16);
	snprintf(key, sizeof key, "%s-press", id);
	double press = ui_ease(u, key, in && u->down ? 1 : 0, 30);
	snprintf(key, sizeof key, "%s-lit", id);
	double lit = ui_ease(u, key, on && usable ? 1 : 0, 16), a = usable ? 1 : 0.45;
	fill(u, r, 18, 0.07 + 0.04 * hover + 0.05 * press + 0.04 * lit);
	badge(u, icon, r.x + 29, r.y + r.h / 2, 17, lit, hover, a);
	int tw = (int)(r.w - 56 - (more ? 30 : 8));
	ui_text(u, name, "Inter Semi-Bold 10", r.x + 55, r.y + 13, a, tw, false);
	ui_text(u, state, "Inter 8.5", r.x + 55, r.y + 32, 0.62 * a, tw, false);
	if (more) {
		snprintf(key, sizeof key, "%s-more", id);
		double h2 = ui_ease(u, key, ui_inside(u, arrow) ? 1 : 0, 16), cx = r.x + r.w - 19, cy = r.y + r.h / 2;
		cairo_arc(u->cr, cx, cy, 13, 0, 2 * M_PI);
		cairo_set_source_rgba(u->cr, 1, 1, 1, 0.14 * h2);
		cairo_fill(u->cr);
		cairo_move_to(u->cr, cx - 2, cy - 4.5), cairo_line_to(u->cr, cx + 2.5, cy), cairo_line_to(u->cr, cx - 2, cy + 4.5);
		cairo_set_source_rgba(u->cr, 1, 1, 1, 0.5 + 0.5 * h2);
		cairo_set_line_width(u->cr, 1.7);
		cairo_stroke(u->cr);
		*more = ui_hit(u, key, arrow);
	}
	return ui_hit(u, id, hit) && usable;
}

static bool bar(UI *u, const char *id, Rect r, double *value, double lo, bool dim) {
	bool hot = ui_inside(u, (Rect){r.x - 6, r.y - 8, r.w + 12, r.h + 16}), changed = false;
	ui_hit(u, id, (Rect){r.x - 6, r.y - 8, r.w + 12, r.h + 16});
	bool dragging = u->down && u->active && !strcmp(u->active, id);
	if (dragging) {
		double v = round(lo + (100 - lo) * fmax(0, fmin(1, (u->mx - r.x) / r.w)));
		if (v != *value) *value = v, changed = true;
	}
	if (hot && u->wheel) *value = fmax(lo, fmin(100, *value - u->wheel * 5)), changed = true;
	double hover = ui_ease(u, id, dragging ? 1 : hot ? 0.5 : 0, 18), share = fmax(0, fmin(1, *value / 100));
	fill(u, r, r.h / 2, 0.11 + 0.03 * hover);
	if (share > 0) fill(u, (Rect){r.x, r.y, fmax(r.h, r.w * share), r.h}, r.h / 2, dim ? 0.35 : 0.86 + 0.14 * hover);
	return changed;
}

static void pick_sink(int i, void *p) {
	if (i >= Q.nsinks) return;
	g_free(Q.sink);
	Q.sink = g_strdup(Q.sinks[i]);
	const char *argv[] = {"sh", "-c", "pactl set-default-sink \"$1\"; pactl list short sink-inputs | while read -r id s c d; do "
	                      "case $(pactl list sink-inputs | grep -A25 \"Sink Input #$id$\") in *'speaker EQ'*) ;; *) pactl move-sink-input \"$id\" \"$1\" ;; esac; done",
	                      "sink", Q.sink, NULL};
	spawn(argv);
	Q.touched = now();
	redraw();
}

static void power(void *p) { leave_to(p); }
static void menu_closed(void *p) { Q.menu = false; }

static void set_mode(void) {
	const char *next = !strcmp(Q.mode, "saver") ? "balanced" : !strcmp(Q.mode, "balanced") ? "performance" : "saver";
	char *dir = g_strdup_printf("%s/.config/nival-power", G.home), *path = g_strdup_printf("%s/request", dir);
	char body[64];
	g_mkdir_with_parents(dir, 0700);
	snprintf(body, sizeof body, "%s %" G_GINT64_FORMAT "\n", next, g_get_real_time() * 1000);
	g_file_set_contents(path, body, -1, NULL);
	/* GameMode can crash and leave "a game is running" behind, which would hold Performance for ever */
	sh("gamemoded -s 2>/dev/null | grep -q 'is active' || rm -f \"$HOME/.config/nival-power/game\"");
	g_strlcpy(Q.mode, next, sizeof Q.mode);
	Q.touched = now() + 3;                  /* the service needs a moment */
	g_free(dir), g_free(path);
}

static int height(void) { return PAD * 2 + 34 + 14 + 3 * 60 + 2 * 8 + 18 + 34 + 12 + 34 + (Q.nsinks > 1 ? 48 : 0); }

static gboolean fit(gpointer p) {            /* the bottom edge stays where it is */
	int h = height();
	if (h != Q.win->h) gwin_move_resize(Q.win, Q.win->x, Q.win->y + Q.win->h - h, W, h), redraw();
	return G_SOURCE_REMOVE;
}

static void draw(GWin *w, cairo_t *cr) {
	UI *u = &Q.ui;
	glass_clear(cr);
	glass_panel(cr, w->w, w->h, false);
	ui_begin(u, cr);
	double x = PAD, y = PAD, cw = W - 2 * PAD, tw = (cw - 8) / 2, th = 60;
	/* top row: battery on the left, small buttons on the right */
	static const struct { const char *id, *icon, *run; } B[] = {
	    {"shot", "applets-screenshooter", "sleep 0.4; exec /usr/lib/nival/bin/shot area"},
	    {"rec", "media-record", "exec /usr/lib/nival/bin/record"},
	    {"more", "view-more", "exec \"$HOME/.local/bin/nival-quick-more\""},
	    {"lock", "system-lock-screen", "exec \"$HOME/.local/bin/nival-lock\""},
	    {"set", "preferences-system", "exec \"$HOME/.local/bin/nival-settings\""},
	    {"power", "system-shutdown", NULL}};
	ui_text(u, *Q.battery ? Q.battery : "Quick settings", "Inter Semi-Bold 10.5", x + 4, y + 9, 0.9, (int)cw - 230, false);
	for (int i = 0; i < 6; i++) {
		Rect r = {x + cw - (6 - i) * 34 - (5 - i) * 4, y, 34, 34};
		double hover = ui_ease(u, B[i].icon, ui_inside(u, r) ? 1 : 0, 16);
		badge(u, B[i].icon, r.x + 17, r.y + 17, 17, 0, hover * 1.5 - 0.6, 1);
		if (!ui_hit(u, B[i].id, r)) continue;
		if (B[i].run) leave_to(B[i].run);
		GlassMenu *m = gmenu_new();
		gmenu_add(m, "Log out", power, "jwm -exit", NULL);
		gmenu_add(m, "Restart", power, "exec kitty --title Restart sh -c 'doas reboot || read x'", NULL);
		gmenu_add(m, "Shut down", power, "exec kitty --title 'Shut down' sh -c 'doas poweroff || read x'", NULL);
		Q.menu = true, u->down = false;
		gmenu_popup(m, w->x + (int)r.x - 80, w->y + (int)y + 40, menu_closed, NULL);
	}
	y += 34 + 14;
	bool more = false;
	if (tile(u, "wifi", (Rect){x, y, tw, th}, "network-wireless", "Wi-Fi", Q.wifi, Q.wifi_on, Q.wifi_card, &more)) {
		Q.wifi_on = !Q.wifi_on;
		g_strlcpy(Q.wifi, Q.wifi_on ? "Connecting…" : "Off", sizeof Q.wifi);
		sh(Q.wifi_on ? "nmcli radio wifi on" : "nmcli radio wifi off");
	}
	if (more) leave_to("exec \"$HOME/.local/bin/nival-settings\" network");
	more = false;
	if (tile(u, "bt", (Rect){x + tw + 8, y, tw, th}, "bluetooth", "Bluetooth", Q.bt, Q.bt_on, Q.bt_card, &more)) {
		Q.bt_on = !Q.bt_on;
		g_strlcpy(Q.bt, Q.bt_on ? "On" : "Off", sizeof Q.bt);
		sh(Q.bt_on ? "rfkill unblock bluetooth; timeout 5 bluetoothctl power on" : "timeout 5 bluetoothctl power off");
	}
	if (more) leave_to("exec blueman-manager");
	y += th + 8;
	if (tile(u, "dnd", (Rect){x, y, tw, th}, "preferences-system-notifications", "Do not disturb", Q.dnd ? "On" : "Off", Q.dnd, true, NULL)) {
		Q.dnd = !Q.dnd;
		sh(Q.dnd ? "dunstctl set-paused true" : "dunstctl set-paused false");
	}
	if (tile(u, "mic", (Rect){x + tw + 8, y, tw, th}, Q.mic_off ? "microphone-sensitivity-muted" : "audio-input-microphone", "Microphone",
	         !Q.mic_card ? "None" : Q.mic_off ? "Muted" : "On", Q.mic_card && !Q.mic_off, Q.mic_card, NULL)) {
		Q.mic_off = !Q.mic_off;
		sh(Q.mic_off ? "wpctl set-mute @DEFAULT_AUDIO_SOURCE@ 1" : "wpctl set-mute @DEFAULT_AUDIO_SOURCE@ 0");
	}
	y += th + 8;
	const char *mode = !strcmp(Q.mode, "saver") ? "Power saving" : !strcmp(Q.mode, "performance") ? "Performance" : !strcmp(Q.mode, "balanced") ? "Balanced" : "Not set up";
	if (tile(u, "mode", (Rect){x, y, tw, th}, "battery", "Power mode", mode, !strcmp(Q.mode, "performance"), *Q.mode, NULL)) set_mode();
	if (Q.fans >= 0) {
		static const char *FANS[] = {"Quiet", "Balanced", "Cool", "Full speed"};
		if (tile(u, "fans", (Rect){x + tw + 8, y, tw, th}, "weather-windy", "Fans", FANS[Q.fans], Q.fans >= 2, true, NULL)) {
			Q.fans = (Q.fans + 1) % 4;
			char c[90];
			snprintf(c, sizeof c, "doas -n /usr/local/bin/nival-boost set fans %d", Q.fans);
			sh(c);
			Q.touched = now() + 3;
		}
	} else if (tile(u, "night", (Rect){x + tw + 8, y, tw, th}, "weather-clear-night", "Night light", Q.night ? "On" : "Off", Q.night, true, NULL)) {
		Q.night = !Q.night;
		char c[200];
		snprintf(c, sizeof c, "xrandr | awk '/ connected/{print $1}' | while read o; do xrandr --output \"$o\" --gamma %s; done", Q.night ? "1:0.85:0.65" : "1:1:1");
		sh(c);
	}
	y += th + 18;
	/* volume and brightness */
	char t[16];
	Rect mute = {x, y, 34, 34}, line = {x + 46, y + 7, cw - 46 - 50, 20};
	badge(u, Q.muted ? "audio-volume-muted" : "audio-volume-high", x + 17, y + 17, 17, 0, ui_ease(u, "mute-hover", ui_inside(u, mute) ? 1 : 0, 16), 1);
	if (ui_hit(u, "mute", mute)) {
		Q.muted = !Q.muted;
		sh(Q.muted ? "wpctl set-mute @DEFAULT_AUDIO_SINK@ 1" : "wpctl set-mute @DEFAULT_AUDIO_SINK@ 0");
	}
	if (bar(u, "vol", line, &Q.vol, 0, Q.muted)) Q.muted = false, Q.vol_pending = true;
	snprintf(t, sizeof t, Q.muted ? "Muted" : "%d%%", (int)Q.vol);
	ui_text(u, t, "Inter Semi-Bold 9.5", x + cw - 4 - ui_text_width(u, t, "Inter Semi-Bold 9.5"), y + 10, 0.85, 0, false);
	y += 34 + 12, line.y = y + 7;
	badge(u, "display-brightness", x + 17, y + 17, 17, 0, 0, Q.light ? 1 : 0.45);
	if (Q.light) {
		if (bar(u, "bright", line, &Q.bright, 2, false)) Q.bright_pending = true;
		snprintf(t, sizeof t, "%d%%", (int)Q.bright);
		ui_text(u, t, "Inter Semi-Bold 9.5", x + cw - 4 - ui_text_width(u, t, "Inter Semi-Bold 9.5"), y + 10, 0.85, 0, false);
	} else ui_text(u, "Use the buttons on your screen", "Inter 9.5", x + 48, y + 9, 0.6, 0, false);
	if (Q.vol_pending && now() - Q.vol_sent > 0.04) {
		char c[140];
		snprintf(c, sizeof c, "wpctl set-mute @DEFAULT_AUDIO_SINK@ 0; wpctl set-volume @DEFAULT_AUDIO_SINK@ %d%%", (int)Q.vol);
		sh(c);
		Q.vol_pending = false, Q.vol_sent = now();
	}
	if (Q.bright_pending && now() - Q.bright_sent > 0.04) {
		char c[170];
		snprintf(c, sizeof c, "for b in /sys/class/backlight/*; do brightnessctl -q -c backlight -d \"${b##*/}\" set %d%%; done", (int)Q.bright);
		sh(c);
		Q.bright_pending = false, Q.bright_sent = now();
	}
	if (Q.vol_pending || Q.bright_pending) u->again = true;
	y += 34 + 14;
	if (Q.nsinks > 1) {                      /* only when there is something to choose */
		const char *out = "Choose where sound plays";
		for (int i = 0; i < Q.nsinks; i++) if (Q.sink && !strcmp(Q.sink, Q.sinks[i])) out = Q.names[i];
		ui_combo(u, "out", (Rect){x, y, cw, 34}, out, Q.names, Q.nsinks, pick_sink, NULL);
	}
	if (u->key == XK_Escape) leave();
	ui_end(u);
	if (height() != w->h) g_idle_add(fit, NULL);
	if (u->again) redraw();
}

static gboolean frame(gpointer p) { Q.frame = 0; gwin_redraw(Q.win); return G_SOURCE_REMOVE; }
static void redraw(void) { if (Q.win && !Q.frame) Q.frame = g_timeout_add(frame_ms(), frame, NULL); }

static void event(GWin *w, XEvent *e) {
	if (e->type == ConfigureNotify) { w->x = e->xconfigure.x, w->y = e->xconfigure.y; return; }
	if (e->type == ClientMessage) { if ((Atom)e->xclient.data.l[0] == A("WM_DELETE_WINDOW")) leave(); return; }
	if (!ui_event(&Q.ui, e)) return;
	if (e->type == MotionNotify || e->type == LeaveNotify) redraw();
	else gwin_redraw(w);
}

static gboolean tick(gpointer p) {
	read_battery();
	if (!Q.ui.down && now() > Q.touched + 0.6) read_state();
	return G_SOURCE_CONTINUE;
}

/* Only a click outside closes the panel. Losing the focus does not: it moves with the mouse, and with every
 * window or notification that opens. */
static gboolean outside(gpointer p) {
	static bool was = true;                  /* the press that opened it does not count */
	static double menu_at;
	Window root, child;
	int rx, ry, wx, wy;
	unsigned mask = 0;
	XQueryPointer(G.d, DefaultRootWindow(G.d), &root, &child, &rx, &ry, &wx, &wy, &mask);
	bool down = mask & (Button1Mask | Button2Mask | Button3Mask);
	if (gmenu_open() || Q.menu) menu_at = now();      /* the click that closes a list is not a click outside */
	GWin *w = Q.win;
	int ox = 0, oy = 0;                      /* where the panel really is, whatever the window manager reported */
	XTranslateCoordinates(G.d, w->id, G.root, 0, 0, &ox, &oy, &child);
	if (w->x != ox || w->y != oy) {
		if (getenv("QUICK_DEBUG")) fprintf(stderr, "position corrected: %d,%d -> %d,%d\n", w->x, w->y, ox, oy);
		w->x = ox, w->y = oy;
	}
	bool in = rx >= w->x && ry >= w->y && rx < w->x + w->w && ry < w->y + w->h;
	if (down && !was && !in && now() - menu_at > 0.3) {
		g_file_set_contents(Q.shut, "", 0, NULL);
		leave();
	}
	was = down;
	return G_SOURCE_CONTINUE;
}

static void icons_ready(void) { ui_icons_forget(); redraw(); }

int quick_main(void) {
	snprintf(Q.open_file, sizeof Q.open_file, "%s/nival-quick.open", G.run);
	snprintf(Q.cache, sizeof Q.cache, "%s/nival-quick.state", G.run);
	/* a click on the arrow is also a click outside: it has just closed the panel, so do not open it again */
	snprintf(Q.shut, sizeof Q.shut, "%s/nival-quick.shut", G.run);
	struct stat st0;
	if (stat(Q.shut, &st0) == 0) {
		double age = g_get_real_time() / 1e6 - (st0.st_mtim.tv_sec + st0.st_mtim.tv_nsec / 1e9);
		unlink(Q.shut);
		int px, py;
		mouse_at(&px, &py);
		Mon pm = monitor_of_mouse();
		if (age >= 0 && age < 0.8 && py > pm.y + pm.h - 100) return 0;
	}
	/* a second press on the arrow closes it */
	char *pid = slurp(Q.open_file), comm[64];
	if (atoi(pid) > 1) {
		snprintf(comm, sizeof comm, "/proc/%d/cmdline", atoi(pid));
		char *c = NULL;                  /* program, zero byte, "quick" when started from the update package */
		gsize len = 0;
		g_file_get_contents(comm, &c, &len, NULL);
		for (gsize k = 0; k + 1 < len; k++) if (!c[k]) c[k] = ' ';
		bool ours = c && (strstr(c, "nival-quick") || strstr(c, "nival-settings quick"));
		g_free(c);
		if (ours && kill(atoi(pid), SIGTERM) == 0) { unlink(Q.open_file); return 0; }
	}
	g_free(pid);
	char me[16];
	snprintf(me, sizeof me, "%d", getpid());
	g_file_set_contents(Q.open_file, me, -1, NULL);
	glass_icons_changed = icons_ready;
	Q.fans = -1;
	char *old = slurp(Q.cache);
	take(old, true);
	g_free(old);
	read_battery();
	Mon m = monitor_of_mouse();
	int h = height(), mx, my;
	mouse_at(&mx, &my);
	int x = (int)fmax(m.x + 10, fmin(m.x + m.w - W - 10, mx - W / 2)), y = m.y + m.h - h - 96;
	Q.win = gwin_new("Quick settings", "nival-quick", "Nival-quick", "UTILITY", false,
	                 KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask | StructureNotifyMask);
	Q.win->draw = draw, Q.win->event = event;
	struct { unsigned long flags, functions, decorations; long input_mode; unsigned long status; } hints = {2, 0, 0, 0, 0};
	XChangeProperty(G.d, Q.win->id, A("_MOTIF_WM_HINTS"), A("_MOTIF_WM_HINTS"), 32, PropModeReplace, (unsigned char *)&hints, 5);
	Atom st[3] = {A("_NET_WM_STATE_SKIP_TASKBAR"), A("_NET_WM_STATE_SKIP_PAGER"), A("_NET_WM_STATE_ABOVE")};
	XChangeProperty(G.d, Q.win->id, A("_NET_WM_STATE"), XA_ATOM, 32, PropModeReplace, (unsigned char *)st, 3);
	Atom del = A("WM_DELETE_WINDOW");
	XSetWMProtocols(G.d, Q.win->id, &del, 1);
	XWMHints wm = {.flags = InputHint, .input = True};
	XSetWMHints(G.d, Q.win->id, &wm);
	XSizeHints s = {.flags = USPosition | USSize | PPosition | PSize, .x = x, .y = y, .width = W, .height = h};
	XSetWMNormalHints(G.d, Q.win->id, &s);
	gwin_move_resize(Q.win, x, y, W, h);
	ui_init(&Q.ui, Q.win);
	read_state();
	gwin_show(Q.win);
	gwin_redraw(Q.win);
	client_message(Q.win->id, "_NET_ACTIVE_WINDOW", 2, CurrentTime, 0, 0, 0);
	Q.opened = now();
	g_timeout_add(1500, tick, NULL);
	g_timeout_add(25, outside, NULL);
	glass_run();
	unlink(Q.open_file);
	return 0;
}
