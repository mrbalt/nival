/* Nival Settings in dark liquid glass, in C. The older pages are still the shell functions in
 * /usr/lib/nival/bin/settings; their dialogs are shown inside this window.
 *
 * One program, several names: nival-settings, nival-sound, nival-battery, nival-monitors, and yad
 * (the stand-in the shell pages call). */
#include "monitors.h"
#include <X11/keysym.h>
#include <gio/gio.h>
#include <gio/gunixsocketaddress.h>
#include <locale.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/statvfs.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define CLASSIC "/usr/lib/nival/bin/settings"
#define REAL_YAD "/usr/bin/yad"

enum { HOME_, SOUND, BATTERY, SNAPSHOTS, MONITORS, NETPAGE, DISPLAYPAGE, QUIETPAGE, DEFAULTSPAGE, STORAGEPAGE, DIALOG };

typedef struct { const char *section, *name, *about, *icon; int page; const char *classic, *command; } Tile;

static const Tile TILES[] = {
    {"Look", "Appearance", "Wallpaper, accent, glass", "applications-graphics", 0, NULL,
     "PATH=\"$HOME/.local/lib/nival-glass:$PATH\" exec /usr/lib/nival/bin/settings-appearance"},
    {"Look", "Brightness", "And night light", "display-brightness", DISPLAYPAGE, NULL, NULL},
    {"Look", "Monitors", "Screens and scaling", "video-display", MONITORS, NULL, NULL},
    {"Look", "Dock", "Icons, previews, clock", "user-desktop", 0, "dock", NULL},
    {"Look", "Quick menu", "What it shows", "view-grid", 0, "quickmenu", NULL},
    {"Devices", "Notifications", "Do not disturb", "preferences-system-notifications", QUIETPAGE, NULL, NULL},
    {"Devices", "Sound", "Volume and devices", "audio-volume-high", SOUND, NULL, NULL},
    {"Devices", "Mouse and keyboard", "Speed, repeat, layout", "input-mouse", 0, "mouse", NULL},
    {"Devices", "Screen and lock", "Blanking and auto-lock", "system-lock-screen", 0, "power", NULL},
    {"Devices", "Battery", "Charge and status", "battery", BATTERY, NULL, NULL},
    {"Devices", "Printers", "Add and manage", "printer", 0, NULL,
     "doas -n /usr/sbin/nival-printing 2>/dev/null || doas /usr/sbin/nival-printing; system-config-printer"},
    {"Devices", "Network and Wi-Fi", "Networks, MAC address", "network-wireless", NETPAGE, NULL, NULL},
    {"Devices", "WARP", "Cloudflare tunnel", "network-vpn", 0, NULL, "exec \"$HOME/.local/bin/nival-warp\""},
    {"Devices", "Bluetooth", "Earbuds and devices", "bluetooth", 0, NULL, "exec blueman-manager"},
    {"Apps", "Install an app", "Browse the store", "system-software-install", 0, NULL, "exec /usr/lib/nival/bin/appstore"},
    {"Apps", "Software updates", "Upgrade everything", "view-refresh", 0, NULL,
     "exec kitty --title Updates sh -c \"doas apk update && doas apk upgrade -i; echo; echo 'Press Enter to close'; read x\""},
    {"Apps", "Default apps", "What opens what", "preferences-desktop-default-applications", DEFAULTSPAGE, NULL, NULL},
    {"Apps", "Startup apps", "Run at login", "system-run", 0, NULL,
     "S=\"$HOME/.config/modern/session.sh\"; \"$HOME/.local/lib/nival-glass/yad\" "
     "--title=\"Startup commands (one per line, end with &)\" --width=620 --height=440 --text-info --editable --filename=\"$S\" "
     "--button=Cancel:1 --button=Save:0 > \"$S.new\" && mv \"$S.new\" \"$S\" || rm -f \"$S.new\""},
    {"System", "Security", "Firewall, password, backup", "security-high", 0, "security", NULL},
    {"System", "Performance", "Boot time and speed", "utilities-system-monitor", 0, "perfpage", NULL},
    {"System", "Storage", "Space and cleanup", "drive-harddisk", STORAGEPAGE, NULL, NULL},
    {"System", "Date and time", "Set the clock online", "appointment-soon", 0, NULL,
     "exec kitty --title 'Date and time' sh -c \"doas ntpd -nq -p pool.ntp.org; date; echo; echo 'Press Enter to close'; read x\""},
    {"System", "Snapshots", "Roll back changes", "document-revert", SNAPSHOTS, NULL, NULL},
    {"System", "Time zone", "Where you are", "preferences-system-time", 0, NULL,
     "exec kitty --title 'Time zone' sh -c \"doas setup-timezone; echo; echo 'Press Enter to close'; read x\""},
    {"System", "Firmware updates", "Keep hardware current", "application-x-firmware", 0, NULL,
     "exec kitty --title 'Firmware updates' sh -c \"doas rc-service fwupd start >/dev/null 2>&1; doas fwupdmgr refresh; echo; "
     "doas fwupdmgr get-updates && doas fwupdmgr update; echo; echo 'Press Enter to close'; read x\""},
    {"System", "Keyboard shortcuts", "Every key combo", "input-keyboard", 0, "keys", NULL},
    {"System", "About", "This computer", "computer", 0, "about", NULL},
};
#define NTILES (int)G_N_ELEMENTS(TILES)

static struct {
	GWin *win;
	UI ui;
	int page, want_page;
	bool alone;                /* opened as just one panel (nival-sound and so on) or a dialog */
	GString *search;
	double scroll;
	char info[160];
	guint frame, tick;
	Dialog *dialog;
	GSocketConnection *asking;
	char sock[600];
	int exit_code;
} S;

/* ------------------------------------------------------------ window plumbing */
static gboolean frame(gpointer u) {
	S.frame = 0;
	gwin_redraw(S.win);
	return G_SOURCE_REMOVE;
}

void settings_redraw(void) {
	if (S.win && !S.frame) S.frame = g_timeout_add(frame_ms(), frame, NULL);
}

static void icons_ready(void) {
	ui_icons_forget();
	settings_redraw();
}

static void removed_socket(void) {
	if (*S.sock) unlink(S.sock);
}

static void answer(int code, const char *out) {
	if (!S.asking) return;
	GOutputStream *o = g_io_stream_get_output_stream(G_IO_STREAM(S.asking));
	char head[16];
	int n = snprintf(head, sizeof head, "%d", code);
	g_output_stream_write_all(o, head, (gsize)n + 1, NULL, NULL, NULL);
	g_output_stream_write_all(o, out, strlen(out), NULL, NULL, NULL);
	g_io_stream_close(G_IO_STREAM(S.asking), NULL, NULL);
	g_object_unref(S.asking);
	S.asking = NULL;
}

void settings_close(void) {
	monitors_leave();
	if (S.dialog) dialog_cancel(S.dialog);
	answer(252, "");
	removed_socket();
	exit(S.exit_code);
}

/* leaving a page */
static void leave(void) {
	if (S.page == DIALOG && S.dialog) {
		Dialog *d = S.dialog;
		dialog_cancel(d);
		S.dialog = NULL;
		dialog_free(d);
	}
	if (S.page == MONITORS) monitors_leave();
}

static void go(int page) {
	leave();
	S.page = page;
	S.scroll = 0;
	g_free(S.ui.focus);
	S.ui.focus = NULL;
	if (page == MONITORS) monitors_open();
	if (page == NETPAGE) net_open(0);
	if (page == DISPLAYPAGE) display_open();
	if (page == QUIETPAGE) quiet_open();
	if (page == DEFAULTSPAGE) defaults_open();
	settings_redraw();
}

static void status_line(void) {
	double total = 0, avail = 0;
	char *m = slurp("/proc/meminfo"), *p;
	if ((p = strstr(m, "MemTotal:"))) total = atof(p + 9);
	if ((p = strstr(m, "MemAvailable:"))) avail = atof(p + 13);
	g_free(m);
	struct statvfs v;
	double disk = statvfs("/", &v) == 0 ? (double)v.f_bavail * v.f_frsize / 1e9 : 0;
	int n = snprintf(S.info, sizeof S.info, "RAM %.1f of %.1f GB free   •   Disk %.0f GB free", avail / 1048576,
	                 total / 1048576, disk);
	char *cap = slurp(battery_file("capacity"));
	g_strstrip(cap);
	if (*cap) snprintf(S.info + n, sizeof S.info - (size_t)n, "   •   Battery %s%%", cap);
	g_free(cap);
}

/* ------------------------------------------------------------ home */
static bool matches(const Tile *t) {
	if (!S.search->len) return true;
	char *hay = g_strdup_printf("%s %s %s", t->name, t->about, t->section);
	char *a = g_utf8_casefold(hay, -1), *b = g_utf8_casefold(S.search->str, -1);
	bool ok = strstr(a, b) != NULL;
	g_free(hay), g_free(a), g_free(b);
	return ok;
}

static void open_tile(const Tile *t) {
	if (t->page) { S.want_page = t->page; return; }
	if (t->classic) {
		char *script = g_strdup_printf("PATH=\"$HOME/.local/lib/nival-glass:$PATH\"; f=$(mktemp); sed \"/^case \\$1 in battery)/,\\$d\" "
		                               "%s > \"$f\"; . \"$f\"; rm -f \"$f\"; %s", CLASSIC, t->classic);
		const char *argv[] = {"sh", "-c", script, NULL};
		spawn(argv);
		g_free(script);
	} else {
		const char *argv[] = {"sh", "-c", t->command, NULL};
		spawn(argv);
	}
}

static void tile_draw(UI *u, int i, Rect r) {
	const Tile *t = &TILES[i];
	char id[32];
	snprintf(id, sizeof id, "tile%d", i);
	if (ui_button(u, id, r, NULL, 0)) open_tile(t);
	Rect bubble = {r.x + 14, r.y + 16, 44, 44};
	ui_glass_surface(u, bubble, 22, ui_inside(u, r) ? 0.6 : 0, false, 0, false);
	ui_icon(u, ui_symbolic(t->icon, 22), bubble.x + 22, bubble.y + 22, 22);
	ui_text(u, t->name, "Inter Bold 10", r.x + 14, r.y + 68, 1, (int)r.w - 28, true);
	ui_text(u, t->about, "Inter 8.5", r.x + 14, r.y + 87, 0.72, (int)r.w - 28, true);
}

static void home_draw(UI *u, Rect view) {
	ui_scroll_begin(u, (Rect){view.x - 6, view.y, view.w + 12, view.h}, &S.scroll);
	double y = view.y, gap = 14;
	int cols = 4;
	double tw = (view.w - 8 - (cols - 1) * gap) / cols, th = 110;
	const char *section = "";
	int col = 0;
	bool any = false;
	for (int i = 0; i < NTILES; i++) {
		const Tile *t = &TILES[i];
		if (!matches(t)) continue;
		any = true;
		if (strcmp(section, t->section)) {
			if (col) y += th + gap;
			section = t->section;
			col = 0;
			char *up = g_utf8_strup(section, -1);
			ui_text(u, up, "Inter Bold 9", view.x + 2, y + 8, 0.72, 0, true);
			g_free(up);
			y += 32;
		} else if (col == cols) {
			y += th + gap;
			col = 0;
		}
		tile_draw(u, i, (Rect){view.x + col * (tw + gap), y, tw, th});
		col++;
	}
	if (col) y += th + gap;
	if (!any) ui_text(u, "Nothing matches", "Inter 11", view.x + 4, view.y + 20, 0.6, 0, true);
	ui_scroll_end(u, (Rect){view.x - 6, view.y, view.w + 12, view.h}, y - view.y + 8, &S.scroll);
}

/* ------------------------------------------------------------ sound */
typedef struct { char *name, *label; bool mute; int volume; } Device;
typedef struct {
	GPtrArray *devs;
	char *current;
	double volume;
	bool muted, sliding;
	double sent_at;
	int pending;                 /* -1: none */
} Side;
static Side sides[2];            /* 0 output, 1 input */
static const char *KIND[2][3] = {{"sinks", "sink", "sink-inputs"}, {"sources", "source", "source-outputs"}};
static bool eq_on;
static double sound_read_at;

static char *run_out(const char *const argv[]) {
	char *out = NULL;
	char **env = g_environ_setenv(g_get_environ(), "LC_ALL", "C.UTF-8", TRUE);
	g_spawn_sync(NULL, (char **)argv, env, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, NULL,
	             NULL);
	g_strfreev(env);
	return out ? out : g_strdup("");
}

static char *pactl(const char *a, const char *b, const char *c) {
	const char *argv[] = {"pactl", a, b, c, NULL};
	return run_out(argv);
}

static void free_device(gpointer p) {
	Device *d = p;
	g_free(d->name), g_free(d->label);
	g_free(d);
}

static const char *friendly(const char *name, const char *description) {
	if (!strcmp(name, "nival_tv_hdmi")) return "TV / Monitor (HDMI)";
	if (g_str_has_prefix(name, "alsa_output.pci")) return "Laptop speakers and headphone jack";
	if (g_str_has_prefix(name, "alsa_input.pci")) return "Laptop microphone";
	return description;
}

static void add_device(GPtrArray *out, const char *name, const char *desc, bool mute, int volume) {
	if (!name || g_str_has_prefix(name, "effect_") || g_str_has_prefix(name, "filter") || g_str_has_suffix(name, ".monitor"))
		return;
	Device *d = g_new0(Device, 1);
	d->name = g_strdup(name);
	d->label = g_strdup(friendly(name, desc ? desc : name));
	d->mute = mute, d->volume = volume;
	g_ptr_array_add(out, d);
}

/* real devices only: no monitors and none of the invisible filters */
static GPtrArray *devices(int kind) {
	GPtrArray *out = g_ptr_array_new_with_free_func(free_device);
	char *text = pactl("list", KIND[kind][0], NULL);
	char **lines = g_strsplit(text, "\n", -1);
	const char *name = NULL, *desc = NULL;
	bool mute = false;
	int volume = 0;
	for (int i = 0; lines[i]; i++) {
		char *l = lines[i];
		if (*l && *l != '\t') {          /* "Sink #12" starts the next device */
			add_device(out, name, desc, mute, volume);
			name = desc = NULL, mute = false, volume = 0;
			continue;
		}
		if (g_str_has_prefix(l, "\tName: ")) name = l + 7;
		else if (g_str_has_prefix(l, "\tDescription: ")) desc = l + 14;
		else if (g_str_has_prefix(l, "\tMute: ")) mute = !strcmp(l + 7, "yes");
		else if (g_str_has_prefix(l, "\tVolume: ")) {
			for (char *p = strchr(l, '%'); p; p = strchr(p + 1, '%')) {
				char *s = p;
				while (s > l && g_ascii_isdigit(s[-1])) s--;
				if (atoi(s) > volume) volume = atoi(s);
			}
		}
	}
	add_device(out, name, desc, mute, volume);
	g_strfreev(lines);
	g_free(text);
	return out;
}

static void sound_read(void) {
	for (int k = 0; k < 2; k++) {
		Side *s = &sides[k];
		if (s->devs) g_ptr_array_unref(s->devs);
		s->devs = devices(k);
		char get[32];
		snprintf(get, sizeof get, "get-default-%s", KIND[k][1]);
		char *cur = pactl(get, NULL, NULL);
		g_strstrip(cur);
		g_free(s->current);
		s->current = NULL;
		for (unsigned i = 0; i < s->devs->len; i++) {
			Device *d = s->devs->pdata[i];
			if (!strcmp(d->name, cur) || (!s->current && i == s->devs->len - 1)) {
				Device *pick = !strcmp(d->name, cur) ? d : s->devs->pdata[0];
				s->current = g_strdup(pick->name);
				s->muted = pick->mute;
				if (!s->sliding && s->pending < 0) s->volume = pick->volume;
				break;
			}
		}
		g_free(cur);
	}
	const char *pg[] = {"pgrep", "-f", "^pipewire -c filter-chain.conf", NULL};
	char *o = run_out(pg);
	eq_on = *o != 0;
	g_free(o);
	sound_read_at = now();
}

/* make a device the default and move whatever is already playing or recording to it */
static void choose(int i, void *p) {
	int kind = GPOINTER_TO_INT(p);
	Side *s = &sides[kind];
	if (i >= (int)s->devs->len) return;
	Device *d = s->devs->pdata[i];
	char cmd[40];
	snprintf(cmd, sizeof cmd, "set-default-%s", KIND[kind][1]);
	g_free(pactl(cmd, d->name, NULL));
	char *text = pactl("list", KIND[kind][2], NULL);
	char **lines = g_strsplit(text, "\n", -1);
	int index = -1;
	bool filter = false;
	for (int n = 0;; n++) {
		char *l = lines[n];
		if (!l || (*l && *l != '\t')) {
			if (index >= 0 && !filter) {
				char num[16];
				snprintf(num, sizeof num, "%d", index);
				g_free(pactl(kind ? "move-source-output" : "move-sink-input", num, d->name));
			}
			if (!l) break;
			char *hash = strchr(l, '#');
			index = hash ? atoi(hash + 1) : -1;
			filter = false;
			continue;
		}
		char *node = strstr(l, "node.name = \"");
		if (node) {
			node += 13;
			filter = g_str_has_prefix(node, "effect_") || g_str_has_prefix(node, "filter");
		}
	}
	g_strfreev(lines);
	g_free(text);
	sound_read();
	settings_redraw();
}

static gboolean send_volume(gpointer p) {
	int kind = GPOINTER_TO_INT(p);
	Side *s = &sides[kind];
	if (s->current && s->pending >= 0) {
		char cmd[40], v[16];
		snprintf(cmd, sizeof cmd, "set-%s-volume", KIND[kind][1]);
		snprintf(v, sizeof v, "%d%%", s->pending);
		g_free(pactl(cmd, s->current, v));
	}
	s->pending = -1;
	return G_SOURCE_REMOVE;
}

static void sound_draw(UI *u, Rect r) {
	if (now() - sound_read_at > 3 && !u->down) sound_read();
	double y = r.y;
	for (int k = 0; k < 2; k++) {
		Side *s = &sides[k];
		ui_text(u, k ? "INPUT" : "OUTPUT", "Inter Bold 9", r.x + 2, y, 0.72, 0, true);
		y += 26;
		char *labels[32];
		int n = MIN((int)s->devs->len, 32);
		const char *shown = "No device";
		for (int i = 0; i < n; i++) {
			Device *d = s->devs->pdata[i];
			labels[i] = d->label;
			if (s->current && !strcmp(d->name, s->current)) shown = d->label;
		}
		char id[24];
		snprintf(id, sizeof id, "dev%d", k);
		ui_combo(u, id, (Rect){r.x, y, r.w, 40}, shown, labels, n, choose, GINT_TO_POINTER(k));
		y += 54;
		snprintf(id, sizeof id, "mute%d", k);
		if (ui_button(u, id, (Rect){r.x, y, 92, 36}, s->muted ? "Muted" : "Mute", UI_ROUND | (s->muted ? UI_ON : 0)) && s->current) {
			char cmd[40];
			snprintf(cmd, sizeof cmd, "set-%s-mute", KIND[k][1]);
			g_free(pactl(cmd, s->current, "toggle"));
			sound_read();
			u->again = true;
		}
		snprintf(id, sizeof id, "vol%d", k);
		s->sliding = u->down && u->active && !strcmp(u->active, id);
		if (ui_slider(u, id, (Rect){r.x + 116, y + 6, r.w - 180, 24}, &s->volume, 0, 100)) {
			if (s->pending < 0) g_timeout_add(80, send_volume, GINT_TO_POINTER(k));
			s->pending = (int)s->volume;
		}
		char num[16];
		snprintf(num, sizeof num, "%d", (int)s->volume);
		ui_text(u, num, "Inter Bold 11", r.x + r.w - 40, y + 8, 1, 40, true);
		y += 46;
		if (k) {
			ui_text(u, "The laptop mic distorts above about 40.", "Inter 8.5", r.x + 2, y, 0.72, 0, true);
			y += 22;
		}
		y += 12;
	}
	double x = r.x;
	char eq[600];
	snprintf(eq, sizeof eq, "%s/.local/bin/eq", G.home);
	if (access(eq, F_OK) == 0) {
		if (ui_button(u, "eq", (Rect){x, y, 150, 36}, eq_on ? "Speaker EQ  on" : "Speaker EQ  off", UI_ROUND | (eq_on ? UI_ON : 0))) {
			const char *argv[] = {eq, NULL};
			g_free(run_out(argv));
			sound_read_at = now() - 2.5;           /* look again in half a second */
		}
		x += 160;
	}
	if (ui_button(u, "test", (Rect){x, y, 120, 36}, "Test sound", UI_ROUND) && sides[0].current) {
		const char *argv[] = {"paplay", "-d", sides[0].current, "/usr/share/sounds/freedesktop/stereo/audio-channel-front-center.oga", NULL};
		spawn(argv);
	}
	if (ui_button(u, "advanced", (Rect){r.x + r.w - 120, y, 120, 36}, "Advanced", UI_ROUND)) {
		const char *argv[] = {"/usr/bin/pavucontrol", NULL};
		spawn(argv);
	}
}

/* ------------------------------------------------------------ battery */
static char *line_of(const char *path, const char *fallback) {
	char *s = slurp(path);
	g_strstrip(s);
	if (!*s) { g_free(s); return g_strdup(fallback); }
	return s;
}

static char picked_mode[16];
static double picked_at;

static void battery_draw(UI *u, Rect r, bool heading) {
	double y = r.y;
	char *cap = line_of(battery_file("capacity"), "?");
	char title[48];
	snprintf(title, sizeof title, "Battery %s%%", cap);
	g_free(cap);
	ui_text(u, title, heading ? "Inter Ultra-Bold 20" : "Inter Ultra-Bold 28", r.x, y, 1, 0, true);
	y += heading ? 40 : 56;
	char *status = line_of("/run/nival-power.status", "");
	char **w = g_strsplit(status, " ", -1);
	bool ready = g_strv_length(w) == 4;
	char state[120];
	if (!ready) {
		snprintf(state, sizeof state, "Power modes are not set up yet.");
	} else {
		char *st = line_of(battery_file("status"), "");
		snprintf(state, sizeof state, "%s  •  %s", st, !strcmp(w[2], "1") ? "plugged in" : "on battery");
		g_free(st);
	}
	ui_text(u, state, "Inter 8.5", r.x, y, 0.72, 0, true);
	y += 28;
	const char *modes[3][2] = {{"saver", "Power saving"}, {"balanced", "Balanced"}, {"performance", "Performance"}};
	const char *current = now() - picked_at < 5 ? picked_mode : ready ? w[0] : "";   /* give the service a moment */
	double bw = (r.w - 20) / 3;
	for (int i = 0; i < 3; i++) {
		int flags = UI_ROUND | (ready && !strcmp(current, modes[i][0]) ? UI_ON : 0) | (ready ? 0 : UI_DISABLED);
		if (ui_button(u, modes[i][0], (Rect){r.x + i * (bw + 10), y, bw, 40}, modes[i][1], flags)) {
			char dir[600], path[640], body[64];
			snprintf(dir, sizeof dir, "%s/.config/nival-power", G.home);
			g_mkdir_with_parents(dir, 0700);
			snprintf(path, sizeof path, "%s/request", dir);
			snprintf(body, sizeof body, "%s %" G_GINT64_FORMAT "\n", modes[i][0], g_get_real_time() * 1000);
			g_file_set_contents(path, body, -1, NULL);
			snprintf(picked_mode, sizeof picked_mode, "%s", modes[i][0]);
			picked_at = now();
			u->again = true;
		}
	}
	y += 56;
	ui_text(u, "Plugging in switches to Performance. Unplugging goes back to your battery mode.", "Inter 8.5", r.x, y, 0.72,
	        (int)r.w, true);
	ui_text(u, "At 15% it switches to Power saving.", "Inter 8.5", r.x, y + 18, 0.72, (int)r.w, true);
	g_strfreev(w);
	g_free(status);
}

/* ------------------------------------------------------------ snapshots */
static void snapshots_draw(UI *u, Rect r) {
	const char *names[3] = {"Take a snapshot now", "Restore a snapshot", "List snapshots"};
	const char *cmds[3] = {"doas nival-snapshot && echo Done", "doas nival-restore", "ls /var/snapshots; echo; df -h /"};
	const char *titles[3] = {"Snapshot", "Restore", "Snapshots"};
	for (int i = 0; i < 3; i++) {
		if (ui_button(u, names[i], (Rect){r.x, r.y + i * 54, 260, 40}, names[i], UI_ROUND)) {
			char *script = g_strdup_printf("%s; echo; echo 'Press Enter to close'; read x", cmds[i]);
			const char *argv[] = {"kitty", "--title", titles[i], "sh", "-c", script, NULL};
			spawn(argv);
			g_free(script);
		}
	}
}

/* ------------------------------------------------------------ drawing the window */
static const char *page_title(void) {
	switch (S.page) {
	case SOUND: return "Sound";
	case BATTERY: return "Battery";
	case SNAPSHOTS: return "Snapshots";
	case MONITORS: return "Monitors";
	case NETPAGE: return "Network and Wi-Fi";
	case DISPLAYPAGE: return "Brightness";
	case QUIETPAGE: return "Notifications";
	case DEFAULTSPAGE: return "Default apps";
	case STORAGEPAGE: return "Storage";
	case DIALOG:                    /* the Appearance form calls itself "Settings" */
		return S.dialog && strcmp(dialog_title(S.dialog), "Settings") ? dialog_title(S.dialog) : "Appearance";
	}
	return "Settings";
}

static void paint_backdrop(UI *u, cairo_t *cr, double w, double h) {
	glass_clear(cr);
	rounded(cr, 1, 1, w - 2, h - 2, 38);
	cairo_set_source_rgba(cr, 0, 0, 0, 0.62);
	cairo_fill_preserve(cr);
	const double glows[3][7] = {{0, 0, 0.55, 1, 1, 1, 0.09}, {w, h, 0.65, u->accent[0], u->accent[1], u->accent[2], 0.10},
	                            {w * 0.85, 0, 0.35, 1, 1, 1, 0.07}};
	for (int i = 0; i < 3; i++) {
		const double *g = glows[i];
		cairo_pattern_t *p = cairo_pattern_create_radial(g[0], g[1], 0, g[0], g[1], fmax(w, h) * g[2]);
		cairo_pattern_add_color_stop_rgba(p, 0, g[3], g[4], g[5], g[6]);
		cairo_pattern_add_color_stop_rgba(p, 1, g[3], g[4], g[5], 0);
		cairo_set_source(cr, p);
		cairo_fill_preserve(cr);
		cairo_pattern_destroy(p);
	}
	cairo_new_path(cr);
	cairo_pattern_t *rimg = cairo_pattern_create_linear(0, 0, w, h);
	const double st[5][2] = {{0, 0.85}, {0.2, 0.22}, {0.55, 0.08}, {0.82, 0.18}, {1, 0.60}};
	for (int i = 0; i < 5; i++) cairo_pattern_add_color_stop_rgba(rimg, st[i][0], 1, 1, 1, st[i][1]);
	cairo_set_source(cr, rimg);
	rounded(cr, 1, 1, w - 2, h - 2, 38);
	cairo_set_line_width(cr, 1.6);
	cairo_stroke(cr);
	rounded(cr, 4, 4, w - 8, h - 8, 35);
	cairo_set_line_width(cr, 0.6);
	cairo_stroke(cr);
	cairo_pattern_destroy(rimg);
}

static void paint_window(UI *u, cairo_t *cr, double w, double h) {
	static cairo_surface_t *back;
	static int bw, bh;
	if (!back || bw != (int)w || bh != (int)h) {
		if (back) cairo_surface_destroy(back);
		bw = (int)w, bh = (int)h;
		back = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, bw, bh);
		cairo_t *b = cairo_create(back);
		paint_backdrop(u, b, w, h);
		cairo_destroy(b);
	}
	cairo_save(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_surface(cr, back, 0, 0);
	cairo_paint(cr);
	cairo_restore(cr);
}

static void draw(GWin *win, cairo_t *cr) {
	UI *u = &S.ui;
	double W = win->w, H = win->h;
	S.want_page = -1;
	ui_begin(u, cr);
	paint_window(u, cr, W, H);
	if (S.alone && S.page == DIALOG) {
		if (S.dialog) dialog_draw(S.dialog, u, (Rect){24, 24, W - 48, H - 48}, true);
	} else {
		double x = 24;
		if (ui_button(u, "close", (Rect){W - 24 - 36, 26, 36, 36}, "✕", UI_ROUND)) settings_close();
		if (S.page != HOME_ && !S.alone) {
			if (ui_button(u, "back", (Rect){x, 26, 92, 36}, "‹  Back", UI_ROUND)) S.want_page = HOME_;
			x += 108;
		}
		bool own_title = S.alone && S.page == BATTERY;
		if (!own_title) ui_text(u, page_title(), "Inter Ultra-Bold 20", x, 20, 1, (int)(W - x - 90), true);
		if (!S.alone) ui_text(u, S.info, "Inter 8.5", x, 56, 0.72, 0, true);
		Rect body = {24, 94, W - 48, H - 94 - 24};
		if (S.alone) body.y = own_title ? 24 : 78, body.h = H - body.y - 24;
		switch (S.page) {
		case HOME_: {
			bool enter;
			ui_entry(u, "search", (Rect){W - 24 - 36 - 16 - 250, 26, 250, 36}, S.search, "Search settings", &enter);
			if (!u->focus) u->focus = g_strdup("search");
			if (enter && S.search->len)
				for (int i = 0; i < NTILES; i++)
					if (matches(&TILES[i])) { open_tile(&TILES[i]); break; }
			home_draw(u, body);
			break;
		}
		case SOUND: sound_draw(u, body); break;
		case BATTERY: battery_draw(u, body, S.alone); break;
		case SNAPSHOTS: snapshots_draw(u, body); break;
		case MONITORS: monitors_draw(u, body); break;
		case NETPAGE: net_draw(u, body); break;
		case DISPLAYPAGE: display_draw(u, body); break;
		case QUIETPAGE: quiet_draw(u, body); break;
		case DEFAULTSPAGE: defaults_draw(u, body); break;
		case STORAGEPAGE: storage_draw(u, body); break;
		case DIALOG:
			if (S.dialog) dialog_draw(S.dialog, u, body, false);
			break;
		}
	}
	if (u->key == XK_Escape && S.page != DIALOG) {
		if (S.page != HOME_ && !S.alone) S.want_page = HOME_;
		else if (S.search->len) g_string_truncate(S.search, 0), u->again = true;
		else settings_close();
	}
	ui_end(u);
	if (S.want_page >= 0) go(S.want_page);
	if (u->again) settings_redraw();
}

static void event(GWin *w, XEvent *e) {
	UI *u = &S.ui;
	if (e->type == ClientMessage) {
		if ((Atom)e->xclient.data.l[0] == A("WM_DELETE_WINDOW")) settings_close();
		return;
	}
	if (e->type == ConfigureNotify) return;
	if (!ui_event(u, e)) return;
	if (e->type == MotionNotify || e->type == LeaveNotify) { settings_redraw(); return; }
	gwin_redraw(w);                    /* clicks and keys act at once */
	if (e->type == ButtonPress && e->xbutton.button == 1 && !u->hit_any && !gmenu_open()) {
		ui_start_move(u, e);
		g_free(u->active);
		u->active = NULL;
	}
}

/* redraw for the blinking caret, live numbers and countdowns */
static gboolean tick(gpointer p) {
	static int n;
	n++;
	if (n % 10 == 0) status_line();
	if (S.page == MONITORS || (S.ui.focus && S.page != SOUND) || (S.dialog && dialog_wants_frames(S.dialog)) || n % 2 == 0)
		if (!S.ui.down) settings_redraw();
	return G_SOURCE_CONTINUE;
}

static void dialog_done(int code, const char *out, void *data);

static void open_window(int width, int height, const char *title, const char *res_class) {
	Mon m = monitor_of_mouse();
	height = MIN(height, m.h - 60);
	width = MIN(width, m.w - 40);
	S.win = gwin_new(title, res_class, res_class, "NORMAL", false,
	                 KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask | StructureNotifyMask);
	S.win->draw = draw;
	S.win->event = event;
	struct { unsigned long flags, functions, decorations; long input_mode; unsigned long status; } hints = {2, 0, 0, 0, 0};
	XChangeProperty(G.d, S.win->id, A("_MOTIF_WM_HINTS"), A("_MOTIF_WM_HINTS"), 32, PropModeReplace,
	                (unsigned char *)&hints, 5);
	Atom del = A("WM_DELETE_WINDOW");
	XSetWMProtocols(G.d, S.win->id, &del, 1);
	XWMHints wm = {.flags = InputHint, .input = True};
	XSetWMHints(G.d, S.win->id, &wm);
	int x = m.x + (m.w - width) / 2, y = m.y + (m.h - height) / 2;
	XSizeHints sh = {.flags = USPosition | USSize | PPosition | PSize, .x = x, .y = y, .width = width, .height = height};
	XSetWMNormalHints(G.d, S.win->id, &sh);
	gwin_move_resize(S.win, x, y, width, height);
	ui_init(&S.ui, S.win);
	gwin_show(S.win);
	gwin_redraw(S.win);
	S.tick = g_timeout_add(500, tick, NULL);
}

/* ------------------------------------------------------------ dialogs asked for by the shell pages */
static gboolean back_home(gpointer p) {
	if (!S.asking && S.page == DIALOG) go(HOME_);
	return G_SOURCE_REMOVE;
}

static void dialog_done(int code, const char *out, void *data) {
	if (S.alone) {
		fputs(out, stdout);
		fflush(stdout);
		S.exit_code = code;
		exit(code);
	}
	answer(code, out);
	g_timeout_add(700, back_home, NULL);
	settings_redraw();
}

static gboolean incoming(GSocketService *svc, GSocketConnection *c, GObject *src, gpointer p) {
	GInputStream *in = g_io_stream_get_input_stream(G_IO_STREAM(c));
	GByteArray *data = g_byte_array_new();
	g_socket_set_timeout(g_socket_connection_get_socket(c), 3);
	for (;;) {
		guint8 buf[4096];
		gssize n = g_input_stream_read(in, buf, sizeof buf, NULL, NULL);
		if (n <= 0 || data->len > (1 << 22)) break;
		g_byte_array_append(data, buf, (guint)n);
	}
	/* <argc> \0 <arg> \0 ... <stdin> */
	g_byte_array_append(data, (const guint8 *)"", 1);
	char *at = (char *)data->data, *end = (char *)data->data + data->len - 1;
	int argc = atoi(at);
	at += strlen(at) + 1;
	if (argc > 0 && argc < 4096) {
		char **argv = g_new0(char *, argc + 1);
		for (int i = 0; i < argc && at <= end; i++) {
			argv[i] = at;
			at += strlen(at) + 1;
		}
		if (argv[argc - 1]) {
			if (S.page == DIALOG) leave();
			answer(252, "");
			S.asking = g_object_ref(c);
			Dialog *d = dialog_new(argc, argv, at <= end ? at : "", dialog_done, NULL);
			S.dialog = d;
			g_free(S.ui.focus);
			S.ui.focus = NULL;
			S.page = DIALOG;
			client_message(S.win->id, "_NET_ACTIVE_WINDOW", 2, CurrentTime, 0, 0, 0);
			settings_redraw();
		}
		g_free(argv);
	}
	g_byte_array_free(data, TRUE);
	return TRUE;
}

static void serve(void) {
	snprintf(S.sock, sizeof S.sock, "%s/nival-settings-%d.sock", G.run, getpid());
	unlink(S.sock);
	GSocketService *svc = g_socket_service_new();
	GSocketAddress *addr = g_unix_socket_address_new(S.sock);
	if (g_socket_listener_add_address(G_SOCKET_LISTENER(svc), addr, G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_DEFAULT, NULL,
	                                  NULL, NULL)) {
		g_signal_connect(svc, "incoming", G_CALLBACK(incoming), NULL);
		setenv("NIVAL_SETTINGS_SOCK", S.sock, 1);
	}
	g_object_unref(addr);
}

/* ------------------------------------------------------------ the yad stand-in */
static void write_all(int fd, const void *p, size_t n) {
	const char *c = p;
	while (n) {
		ssize_t w = write(fd, c, n);
		if (w <= 0) return;
		c += w, n -= (size_t)w;
	}
}

static char *read_all(int fd, gsize *len) {
	GString *s = g_string_new(NULL);
	char buf[4096];
	ssize_t n;
	while ((n = read(fd, buf, sizeof buf)) > 0 && s->len < (1 << 22)) g_string_append_len(s, buf, n);
	*len = s->len;
	return g_string_free(s, FALSE);
}

static bool wants_input(int argc, char **argv) {
	bool list = false, info = false, file = false, rest = false;
	for (int i = 0; i < argc; i++) {
		if (!strcmp(argv[i], "--list")) list = true;
		else if (!strcmp(argv[i], "--text-info")) info = true;
		else if (g_str_has_prefix(argv[i], "--filename=")) file = true;
		else if (argv[i][0] != '-') rest = true;
	}
	return (list && !rest) || (info && !file);
}

/* ask the open Settings window to show this as one of its pages; returns only if there is none */
static void forward(int argc, char **argv, char **input) {
	if (g_getenv("NIVAL_OWN_WINDOW")) return;      /* Notes keeps its own window */
	const char *path = getenv("NIVAL_SETTINGS_SOCK");
	if (!path) return;
	int fd = socket(AF_UNIX, SOCK_STREAM, 0);
	struct sockaddr_un a = {.sun_family = AF_UNIX};
	snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
	if (fd < 0 || connect(fd, (struct sockaddr *)&a, sizeof a) < 0) {
		if (fd >= 0) close(fd);
		return;
	}
	gsize n = 0;
	char *data = !isatty(0) && wants_input(argc, argv) ? read_all(0, &n) : g_strdup("");
	char head[16];
	write_all(fd, head, (size_t)snprintf(head, sizeof head, "%d", argc) + 1);
	for (int i = 0; i < argc; i++) write_all(fd, argv[i], strlen(argv[i]) + 1);
	write_all(fd, data, n);
	shutdown(fd, SHUT_WR);
	gsize got = 0;
	char *reply = read_all(fd, &got);
	close(fd);
	if (!got) exit(252);
	size_t h = strlen(reply) + 1;
	if (got > h) fwrite(reply + h, 1, got - h, stdout);
	exit(atoi(reply));
}

/* ------------------------------------------------------------ start */
int main(int argc, char **argv) {
	const char *name = strrchr(argv[0], '/') ? strrchr(argv[0], '/') + 1 : argv[0];
	bool as_yad = !strcmp(name, "yad");
	char *input = NULL;
	if (as_yad) {
		if (!dialog_supported(argc - 1, argv + 1)) {      /* something this stand-in does not do */
			argv[0] = REAL_YAD;
			execv(REAL_YAD, argv);
			return 127;
		}
		forward(argc - 1, argv + 1, &input);
		if (!isatty(0) && wants_input(argc - 1, argv + 1)) {
			gsize n;
			input = read_all(0, &n);
		}
	}
	setlocale(LC_ALL, "");
	if (!strcmp(name, "nival-monitors") && argc > 1 && !strcmp(argv[1], "apply")) {
		glass_init();
		return monitors_apply_saved();
	}
	XSetLocaleModifiers("");
	signal(SIGPIPE, SIG_IGN);
	glass_init();
	if (!strcmp(name, "nival-quick") || (argc > 1 && !strcmp(argv[1], "quick"))) return quick_main();
	glass_icons_changed = icons_ready;
	S.search = g_string_new(NULL);
	sides[0].pending = sides[1].pending = -1;
	status_line();
	const char *which = argc > 1 && !as_yad ? argv[1] : NULL;
	if (as_yad) {
		S.alone = true;
		S.page = DIALOG;
		S.dialog = dialog_new(argc - 1, argv + 1, input, dialog_done, NULL);
		S.exit_code = 252;
		int w, h;
		dialog_size(S.dialog, &w, &h);
		open_window(w, h, dialog_title(S.dialog), "Nival-dialog");
	} else if (!strcmp(name, "nival-sound") || (which && !strcmp(which, "sound"))) {
		S.alone = true, S.page = SOUND;
		sound_read();
		open_window(560, 470, "Sound", "Nival-sound");
	} else if (!strcmp(name, "nival-battery") || (which && !strcmp(which, "battery"))) {
		S.alone = true, S.page = BATTERY;
		open_window(500, 250, "Battery", "Nival-dialog");
	} else if (!strcmp(name, "nival-monitors") || (which && !strcmp(which, "monitors"))) {
		S.alone = true, S.page = MONITORS;
		monitors_open();
		open_window(660, 700, "Monitors", "Nival-monitors");
	} else if (which && (!strcmp(which, "mac") || !strcmp(which, "network"))) {
		S.alone = true, S.page = NETPAGE;
		net_open(!strcmp(which, "mac"));
		open_window(660, 560, "Network and Wi-Fi", "Nival-dialog");
	} else {
		serve();
		open_window(900, 720, "Settings", "Nival-settings");
	}
	glass_run();
	return 0;
}
