/* Camera (nival-camera) and Voice recorder (nival-recorder) in Nival's glass.
 * ffmpeg reads the camera; parecord and paplay handle the sound. */
#include "ui.h"
#include <X11/keysym.h>
#include <glib-unix.h>
#include <glib/gstdio.h>
#include <math.h>
#include <signal.h>
#include <string.h>
#include <sys/prctl.h>
#include <time.h>
#include <unistd.h>

#define FW 1280
#define FH 720
#define FRAME (FW * FH * 4)

static GWin *win;
static UI ui;
enum { CAMERA, RECORDER, CALC, CALENDAR, TIMER, WARP, MODES };
static const char *MODE[MODES] = {"camera", "recorder", "calculator", "calendar", "timer", "warp"};
static const char *TITLE[MODES] = {"Camera", "Voice recorder", "Calculator", "Calendar", "Timer", "WARP"};
static int mode;
static char dir[600], note[700], playing_name[256], doomed[256];
static GPid child, player;          /* ffmpeg or parecord; paplay */
static unsigned char *incoming, *shown;
static size_t got;
static bool have_frame, ended;
static double started, scroll;

static void redraw(void) { gwin_redraw(win); }

static void die_with_us(gpointer p) { prctl(PR_SET_PDEATHSIG, SIGTERM); }

static void gone(GPid pid, gint status, gpointer p) {
	g_spawn_close_pid(pid);
	if (pid == child) child = 0, ended = true;
	if (pid == player) player = 0, playing_name[0] = 0;
	redraw();
}

static GPid run(const char *const argv[], int *out) {
	GPid pid = 0;
	if (!g_spawn_async_with_pipes(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD, die_with_us,
	                              NULL, &pid, NULL, out, NULL, NULL))
		return 0;
	g_child_watch_add(pid, gone, NULL);
	return pid;
}

static void stamp(char *path, size_t n, const char *what, const char *ext) {
	time_t t = time(NULL);
	char when[40];
	strftime(when, sizeof when, "%Y-%m-%d %H-%M-%S", localtime(&t));
	snprintf(path, n, "%s/%s %s.%s", dir, what, when, ext);
}

static void open_folder(void) {
	const char *argv[] = {"pcmanfm", dir, NULL};
	spawn(argv);
}

static void quit(void) {
	if (child) kill(child, SIGTERM);        /* parecord finishes the file properly */
	if (player) kill(player, SIGTERM);
	XCloseDisplay(G.d);
	exit(0);
}

/* ------------------------------------------------------------ camera */
static gboolean read_frame(int fd, GIOCondition c, gpointer p) {
	ssize_t n = read(fd, incoming + got, FRAME - got);
	if (n <= 0) { close(fd); return G_SOURCE_REMOVE; }
	got += (size_t)n;
	if (got == FRAME) {
		unsigned char *t = shown;
		shown = incoming, incoming = t;
		got = 0, have_frame = true;
		redraw();
	}
	return G_SOURCE_CONTINUE;
}

static void camera_start(void) {
	const char *argv[] = {"ffmpeg", "-loglevel", "quiet", "-nostdin", "-f", "v4l2", "-input_format", "mjpeg",
	                      "-video_size", "1280x720", "-framerate", "30", "-i", "/dev/video0",
	                      "-vf", "fps=15", "-f", "rawvideo", "-pix_fmt", "bgra", "-", NULL};
	int out = -1;
	ended = have_frame = false, got = 0;
	child = run(argv, &out);
	if (child) g_unix_fd_add(out, G_IO_IN | G_IO_HUP, read_frame, NULL);
	else ended = true;
}

static void camera_draw(UI *u, Rect r) {
	cairo_t *cr = u->cr;
	Rect v = {r.x, r.y, r.w, r.w * FH / FW};
	cairo_save(cr);
	rounded(cr, v.x, v.y, v.w, v.h, 22);
	cairo_clip(cr);
	cairo_set_source_rgba(cr, 0, 0, 0, 1);
	cairo_paint(cr);
	if (have_frame && !ended) {
		cairo_surface_t *s = cairo_image_surface_create_for_data(shown, CAIRO_FORMAT_RGB24, FW, FH, FW * 4);
		cairo_translate(cr, v.x + v.w, v.y);        /* mirrored, like a mirror */
		cairo_scale(cr, -v.w / FW, v.h / FH);
		cairo_set_source_surface(cr, s, 0, 0);
		cairo_paint(cr);
		cairo_surface_destroy(s);
	}
	cairo_restore(cr);
	if (ended) ui_text(u, "The camera could not be opened. Another app may be using it.", "Inter 11", v.x + 24,
	                   v.y + v.h / 2 - 10, 1, (int)v.w - 48, true);
	else if (!have_frame) ui_text(u, "Starting the camera…", "Inter 11", v.x + 24, v.y + v.h / 2 - 10, 0.8, 0, true);

	double y = v.y + v.h + 16;
	bool take = ui_button(u, "take", (Rect){r.x, y, 160, 40}, "Take photo",
	                      UI_ROUND | UI_ON | (have_frame && !ended ? 0 : UI_DISABLED));
	if ((take || u->key == XK_space) && have_frame && !ended) {
		char path[700];
		stamp(path, sizeof path, "Photo", "png");
		cairo_surface_t *s = cairo_image_surface_create_for_data(shown, CAIRO_FORMAT_RGB24, FW, FH, FW * 4);
		bool ok = cairo_surface_write_to_png(s, path) == CAIRO_STATUS_SUCCESS;
		cairo_surface_destroy(s);
		snprintf(note, sizeof note, "%s", ok ? "Saved to Pictures/Camera" : "Could not save the photo");
		u->again = true;
	}
	if (ui_button(u, "folder", (Rect){r.x + 172, y, 150, 40}, "Open folder", UI_ROUND)) open_folder();
	ui_text(u, note, "Inter 9.5", r.x + 340, y + 12, 0.72, (int)r.w - 340, true);
}

/* ------------------------------------------------------------ voice recorder */
static void record_toggle(void) {
	if (child) { kill(child, SIGTERM); return; }
	char path[700];
	stamp(path, sizeof path, "Recording", "wav");
	const char *argv[] = {"parecord", "--file-format=wav", path, NULL};
	child = run(argv, NULL);
	started = now();
}

static int newest_first(gconstpointer a, gconstpointer b) { return strcmp(*(char *const *)b, *(char *const *)a); }

static void recorder_draw(UI *u, Rect r) {
	bool on = child != 0;
	if (ui_button(u, "rec", (Rect){r.x, r.y, 180, 44}, on ? "Stop" : "Record", UI_ROUND | UI_ON) || u->key == XK_space) {
		record_toggle();
		u->again = true;
	}
	if (child) {
		char t[40];
		int s = (int)(now() - started);
		snprintf(t, sizeof t, "Recording  %d:%02d", s / 60, s % 60);
		ui_text(u, t, "Inter Bold 12", r.x + 200, r.y + 12, 1, 0, true);
	}
	if (ui_button(u, "folder", (Rect){r.x + r.w - 130, r.y + 4, 130, 36}, "Open folder", UI_ROUND)) open_folder();

	GPtrArray *files = g_ptr_array_new_with_free_func(g_free);
	GDir *d = g_dir_open(dir, 0, NULL);
	const char *name;
	while (d && (name = g_dir_read_name(d)))
		if (g_str_has_suffix(name, ".wav")) g_ptr_array_add(files, g_strdup(name));
	if (d) g_dir_close(d);
	g_ptr_array_sort(files, newest_first);

	Rect view = {r.x - 6, r.y + 60, r.w + 12, r.h - 60};
	ui_scroll_begin(u, view, &scroll);
	double y = view.y;
	for (guint i = 0; i < files->len; i++, y += 48) {
		const char *f = files->pdata[i];
		char *path = g_build_filename(dir, f, NULL), id[32];
		ui_text(u, f, "Inter 10", r.x + 4, y + 10, 1, (int)r.w - 220, true);
		bool mine = !strcmp(playing_name, f);
		snprintf(id, sizeof id, "play%u", i);
		if (ui_button(u, id, (Rect){r.x + r.w - 190, y + 2, 92, 36}, mine ? "Stop" : "Play", UI_ROUND | (mine ? UI_ON : 0))) {
			if (player) kill(player, SIGTERM), player = 0;
			playing_name[0] = 0;
			if (!mine) {
				const char *argv[] = {"paplay", path, NULL};
				player = run(argv, NULL);
				snprintf(playing_name, sizeof playing_name, "%s", f);
			}
			u->again = true;
		}
		bool sure = !strcmp(doomed, f);
		snprintf(id, sizeof id, "del%u", i);
		if (ui_button(u, id, (Rect){r.x + r.w - 92, y + 2, 92, 36}, sure ? "Sure?" : "Delete", UI_ROUND)) {
			if (sure) g_unlink(path), doomed[0] = 0;
			else snprintf(doomed, sizeof doomed, "%s", f);
			u->again = true;
		}
		g_free(path);
	}
	if (!files->len) ui_text(u, "No recordings yet.", "Inter 10", r.x, y + 8, 0.72, 0, true);
	ui_scroll_end(u, view, y - view.y + 8, &scroll);
	g_ptr_array_free(files, TRUE);
}

/* ------------------------------------------------------------ calculator */
static GString *sum;
static char result[64];
static const char *at;
static bool bad;

static double expr(void);
static double factor(void) {
	while (*at == ' ') at++;
	if (*at == '-') { at++; return -factor(); }
	if (*at == '+') { at++; return factor(); }
	double v = 0;
	if (*at == '(') {
		at++;
		v = expr();
		if (*at == ')') at++;
	} else {
		char *end;
		v = g_ascii_strtod(at, &end);
		if (end == at) bad = true;
		at = end;
	}
	while (*at == '%') at++, v /= 100;
	return v;
}
static double power(void) {
	double v = factor();
	if (*at == '^') at++, v = pow(v, power());
	return v;
}
static double term(void) {
	double v = power();
	while (*at == '*' || *at == '/') {
		char op = *at++;
		double b = power();
		v = op == '*' ? v * b : v / b;
	}
	return v;
}
static double expr(void) {
	double v = term();
	while (*at == '+' || *at == '-') {
		char op = *at++;
		double b = term();
		v = op == '+' ? v + b : v - b;
	}
	return v;
}

static void key_in(const char *k) {
	if (!strcmp(k, "C")) g_string_truncate(sum, 0);
	else if (!strcmp(k, "⌫")) { if (sum->len) g_string_truncate(sum, sum->len - 1); }
	else if (!strcmp(k, "=")) { if (*result && strcmp(result, "Error")) g_string_assign(sum, result); }
	else if (sum->len < 60) g_string_append(sum, k);
}

static void calc_draw(UI *u, Rect r) {
	static const char *KEYS[20] = {"C", "(", ")", "⌫", "7", "8", "9", "/", "4", "5", "6", "*",
	                               "1", "2", "3", "-", "0", ".", "=", "+"};
	if (u->typed[0] && strchr("0123456789.+-*/()^%", u->typed[0])) { char k[2] = {u->typed[0], 0}; key_in(k); }
	else if (u->key == XK_BackSpace) key_in("⌫");
	else if (u->key == XK_Return || u->key == XK_KP_Enter || u->typed[0] == '=') key_in("=");
	double bw = (r.w - 30) / 4, bh = (r.h - 90 - 40) / 5;
	for (int i = 0; i < 20; i++)
		if (ui_button(u, KEYS[i], (Rect){r.x + i % 4 * (bw + 10), r.y + 90 + i / 4 * (bh + 10), bw, bh}, KEYS[i],
		              UI_ROUND | UI_BOLD | (i == 18 ? UI_ON : 0)))
			key_in(KEYS[i]), u->again = true;
	result[0] = 0;
	if (sum->len) {
		at = sum->str, bad = false;
		double v = expr();
		if (bad || *at || !isfinite(v)) snprintf(result, sizeof result, "Error");
		else snprintf(result, sizeof result, "%.12g", v);
	}
	ui_text(u, sum->len ? sum->str : "0", "Inter 14", r.x, r.y, 0.8, (int)r.w, true);
	if (strcmp(result, "Error")) ui_text(u, result, "Inter Ultra-Bold 26", r.x, r.y + 32, 1, (int)r.w, true);
}

/* ------------------------------------------------------------ calendar */
static int month_off;

static void calendar_draw(UI *u, Rect r) {
	GDateTime *today = g_date_time_new_now_local();
	GDateTime *first = g_date_time_new_local(g_date_time_get_year(today), g_date_time_get_month(today), 1, 12, 0, 0);
	GDateTime *m = g_date_time_add_months(first, month_off);
	if (ui_button(u, "prev", (Rect){r.x, r.y, 44, 36}, "‹", UI_ROUND) || u->key == XK_Left) month_off--, u->again = true;
	if (ui_button(u, "next", (Rect){r.x + r.w - 44, r.y, 44, 36}, "›", UI_ROUND) || u->key == XK_Right) month_off++, u->again = true;
	char *name = g_date_time_format(m, "%B %Y");
	if (ui_button(u, "today", (Rect){r.x + 60, r.y, r.w - 120, 36}, name, UI_BOLD)) month_off = 0, u->again = true;
	g_free(name);
	double cw = r.w / 7;
	const char *days[7] = {"Su", "Mo", "Tu", "We", "Th", "Fr", "Sa"};
	for (int i = 0; i < 7; i++) ui_text(u, days[i], "Inter Bold 9", r.x + i * cw + 14, r.y + 52, 0.6, 0, true);
	int start = g_date_time_get_day_of_week(m) % 7;
	int n = g_date_get_days_in_month((GDateMonth)g_date_time_get_month(m), (GDateYear)g_date_time_get_year(m));
	for (int d = 1; d <= n; d++) {
		int cell = start + d - 1;
		Rect c = {r.x + cell % 7 * cw + 4, r.y + 78 + cell / 7 * 44, cw - 8, 38};
		bool now_day = !month_off && d == g_date_time_get_day_of_month(today);
		if (now_day) ui_glass_surface(u, c, 19, 0.6, true, 0, false);
		char t[4];
		snprintf(t, sizeof t, "%d", d);
		ui_text(u, t, now_day ? "Inter Bold 11" : "Inter 11", c.x + (c.w - ui_text_width(u, t, "Inter 11")) / 2, c.y + 9, 1, 0,
		        !now_day);
	}
	g_date_time_unref(today), g_date_time_unref(first), g_date_time_unref(m);
}

/* ------------------------------------------------------------ timer and stopwatch */
static double left = 300, ends, sw_from, sw_kept;
static bool counting, sw_on;

static void clock_text(char *o, size_t n, double s) {
	int t = (int)s;
	snprintf(o, n, "%d:%02d:%02d", t / 3600, t / 60 % 60, t % 60);
}

static void timer_check(void) {
	if (!counting || now() < ends) return;
	counting = false, left = 0;
	const char *argv[] = {"sh", "-c", "notify-send -u critical Timer \"Time is up\"; "
	                      "for i in 1 2 3; do paplay /usr/share/sounds/freedesktop/stereo/complete.oga; done", NULL};
	spawn(argv);
}

static void timer_draw(UI *u, Rect r) {
	char t[24];
	ui_text(u, "TIMER", "Inter Bold 9", r.x, r.y, 0.6, 0, true);
	clock_text(t, sizeof t, counting ? ceil(MAX(ends - now(), 0)) : left);
	ui_text(u, t, "Inter Ultra-Bold 30", r.x, r.y + 18, 1, 0, true);
	const int add[4] = {60, 300, 900, 3600};
	const char *names[4] = {"+1 min", "+5 min", "+15 min", "+1 hour"};
	for (int i = 0; i < 4; i++)
		if (ui_button(u, names[i], (Rect){r.x + i * 98, r.y + 84, 90, 36}, names[i], UI_ROUND)) {
			if (counting) ends += add[i];
			else left += add[i];
			u->again = true;
		}
	if (ui_button(u, "tgo", (Rect){r.x, r.y + 130, 140, 40}, counting ? "Pause" : "Start", UI_ROUND | UI_ON)) {
		if (counting) left = MAX(ends - now(), 0), counting = false;
		else if (left > 0) ends = now() + left, counting = true;
		u->again = true;
	}
	if (ui_button(u, "tclear", (Rect){r.x + 150, r.y + 130, 110, 40}, "Clear", UI_ROUND)) counting = false, left = 0, u->again = true;

	double y = r.y + 200;
	ui_text(u, "STOPWATCH", "Inter Bold 9", r.x, y, 0.6, 0, true);
	double s = sw_kept + (sw_on ? now() - sw_from : 0);
	clock_text(t, sizeof t, s);
	ui_text(u, t, "Inter Ultra-Bold 30", r.x, y + 18, 1, 0, true);
	if (ui_button(u, "sgo", (Rect){r.x, y + 84, 140, 40}, sw_on ? "Stop" : "Start", UI_ROUND | UI_ON)) {
		if (sw_on) sw_kept = s;
		else sw_from = now();
		sw_on = !sw_on, u->again = true;
	}
	if (ui_button(u, "sreset", (Rect){r.x + 150, y + 84, 110, 40}, "Reset", UI_ROUND)) sw_on = false, sw_kept = 0, u->again = true;
}

/* ------------------------------------------------------------ WARP */
/* Cloudflare's own client in a Docker container, carrying the whole system.
 * /usr/local/bin/nival-warpctl does the root part and refuses on school Wi-Fi. */
#define TRACE "curl -s -m 4 https://www.cloudflare.com/cdn-cgi/trace"

static void warp_sh(const char *script) {
	const char *argv[] = {"sh", "-c", script, NULL};
	spawn(argv);
}

static void warp_switch(bool on) {
	warp_sh(on ?
	    "s=\"$XDG_RUNTIME_DIR/nival-warp\"; echo wait > \"$s\"\n"
	    "doas -n /usr/local/bin/nival-warpctl on; c=$?\n"
	    "case $c in\n"
	    "0) t=$(" TRACE "); echo \"$t\" > \"$s.info\"; : > \"$s\" ;;\n"
	    "2) echo nocontainer > \"$s\" ;;\n"
	    "3) echo school > \"$s\" ;;\n"
	    "*) echo fail > \"$s\" ;;\n"
	    "esac" :
	    "s=\"$XDG_RUNTIME_DIR/nival-warp\"; echo stop > \"$s\"\n"
	    "if doas -n /usr/local/bin/nival-warpctl off; then : > \"$s.info\"; : > \"$s\"; else echo fail > \"$s\"; fi");
}

/* the value of "key=" in Cloudflare's trace reply, or "" */
static void trace_value(const char *trace, const char *key, char *out, size_t n) {
	out[0] = 0;
	size_t len = strlen(key);
	for (const char *p = trace; p && *p; p = strchr(p, '\n'), p = p ? p + 1 : NULL)
		if (!strncmp(p, key, len) && p[len] == '=') {
			snprintf(out, n, "%.*s", (int)strcspn(p + len + 1, "\r\n"), p + len + 1);
			return;
		}
}

static void warp_draw(UI *u, Rect r) {
	static double read_at, checked_at, pressed_at;
	static char state[16], ip[64], colo[8], loc[8], kind[8];
	if (now() - checked_at > 5) {        /* in the background, so the window never stalls */
		checked_at = now();
		warp_sh("s=\"$XDG_RUNTIME_DIR/nival-warp\"\n"
		        "if [ -e /sys/class/net/CloudflareWARP ] && nmcli -t -f NAME connection show --active | grep -Eqi '^(124214124124|1241324124)'; then\n"
		        "  doas -n /usr/local/bin/nival-warpctl off && { echo school > \"$s\"; : > \"$s.info\"; }\n"
		        "else " TRACE " > \"$s.info.new\"; mv \"$s.info.new\" \"$s.info\"; fi");
	}
	if (now() - read_at > 0.6) {
		read_at = now();
		char *p = g_strdup_printf("%s/nival-warp", g_get_user_runtime_dir());
		char *q = g_strdup_printf("%s.info", p);
		char *s = slurp(p), *t = slurp(q);
		snprintf(state, sizeof state, "%s", s ? g_strstrip(s) : "");
		trace_value(t, "warp", kind, sizeof kind);
		trace_value(t, "ip", ip, sizeof ip);
		trace_value(t, "colo", colo, sizeof colo);
		trace_value(t, "loc", loc, sizeof loc);
		g_free(p), g_free(q), g_free(s), g_free(t);
	}
	bool up = !strcmp(kind, "on") || !strcmp(kind, "plus");
	bool busy = (!strcmp(state, "wait") || !strcmp(state, "stop")) && now() - pressed_at < 90;
	bool on = busy ? !strcmp(state, "wait") : up;
	const char *head = busy ? (on ? "Connecting…" : "Turning off…") : up ? "Connected" : "Off";
	ui_text(u, head, "Inter Ultra-Bold 26", r.x + (r.w - ui_text_width(u, head, "Inter Ultra-Bold 26")) / 2, r.y + 10, 1, 0, true);
	if (ui_button(u, "warp", (Rect){r.x + r.w / 2 - 65, r.y + 76, 130, 130}, on ? "ON" : "OFF",
	              UI_ROUND | UI_BOLD | (on ? UI_ON : 0) | (busy ? UI_DISABLED : 0))) {
		warp_switch(!up);
		snprintf(state, sizeof state, "%s", up ? "stop" : "wait");
		pressed_at = read_at = now();
		u->again = true;
	}
	const char *line = busy ? (on ? "Starting WARP and checking traffic…" : "Stopping WARP…")
	                 : !strcmp(state, "fail") ? "Could not connect. Try: doas nival-warpctl on"
	                 : up ? "Your whole system is going through WARP."
	                 : !strcmp(state, "school") ? "You're on school Wi-Fi, so WARP stays off."
	                 : !strcmp(state, "nocontainer") ? "The \"warp\" container is missing."
	                 : "Press the button to connect.";
	ui_text(u, line, "Inter 9.5", r.x, r.y + 228, 0.75, (int)r.w, true);
	if (up && !busy) {
		const char *names[5] = {"Covers", "WARP IP", "Server", "Country", "Plan"};
		const char *values[5] = {"Whole system", ip, colo, loc, !strcmp(kind, "plus") ? "WARP+" : "WARP"};
		for (int i = 0; i < 5; i++) {
			ui_text(u, names[i], "Inter Bold 9", r.x, r.y + 272 + i * 26, 0.6, 0, true);
			ui_text(u, values[i], "Inter 10", r.x + 106, r.y + 271 + i * 26, 1, (int)r.w - 106, true);
		}
	}
	ui_text(u, "Uses Cloudflare's service. This app is Nival's own, not Cloudflare's.", "Inter 8.5", r.x, r.y + 420, 0.55,
	        (int)r.w, true);
}

/* ------------------------------------------------------------ window */
static void draw(GWin *w, cairo_t *cr) {
	UI *u = &ui;
	ui_begin(u, cr);
	glass_clear(cr);                    /* or the last frame shines through */
	glass_panel(cr, w->w, w->h, false);
	ui_text(u, TITLE[mode], "Inter Ultra-Bold 18", 24, 22, 1, 0, true);
	if (ui_button(u, "close", (Rect){w->w - 60, 22, 36, 36}, "✕", UI_ROUND) || u->key == XK_Escape) quit();
	Rect body = {24, 76, w->w - 48, w->h - 100};
	void (*const page[MODES])(UI *, Rect) = {camera_draw, recorder_draw, calc_draw, calendar_draw, timer_draw, warp_draw};
	page[mode](u, body);
	ui_end(u);
	if (u->again) g_idle_add_once((GSourceOnceFunc)redraw, NULL);
}

static void event(GWin *w, XEvent *e) {
	if (e->type == ClientMessage) {
		if ((Atom)e->xclient.data.l[0] == A("WM_DELETE_WINDOW")) quit();
		return;
	}
	if (e->type == ConfigureNotify || !ui_event(&ui, e)) return;
	gwin_redraw(w);
	if (e->type == ButtonPress && e->xbutton.button == 1 && !ui.hit_any) {
		ui_start_move(&ui, e);
		g_free(ui.active);
		ui.active = NULL;
	}
}

static gboolean tick(gpointer p) {
	timer_check();
	if (!ui.down) redraw();
	return G_SOURCE_CONTINUE;
}

int main(int argc, char **argv) {
	char *me = g_path_get_basename(argv[0]);
	for (int i = 0; i < MODES; i++)
		if ((g_str_has_prefix(me, "nival-") && !strcmp(me + 6, MODE[i])) || (argc > 1 && !strcmp(argv[1], MODE[i]))) mode = i;
	XSetLocaleModifiers("");
	glass_init();
	sum = g_string_new(NULL);
	snprintf(dir, sizeof dir, "%s/%s", g_get_home_dir(), mode == CAMERA ? "Pictures/Camera" : "Recordings");
	if (mode <= RECORDER) g_mkdir_with_parents(dir, 0700);
	const int sizes[MODES][2] = {{690, 76 + 642 * 9 / 16 + 80}, {690, 500}, {360, 540}, {420, 440}, {440, 540}, {420, 580}};
	int width = sizes[mode][0], height = sizes[mode][1];
	const char *title = TITLE[mode];
	Mon m = monitor_of_mouse();
	char *id = g_strdup_printf("nival-%s", MODE[mode]);          /* its own name, so the dock gives each tool its own icon */
	win = gwin_new(title, id, "Nival-dialog", "NORMAL", false,
	               KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask | StructureNotifyMask);
	win->draw = draw, win->event = event;
	struct { unsigned long flags, functions, decorations; long input_mode; unsigned long status; } hints = {2, 0, 0, 0, 0};
	XChangeProperty(G.d, win->id, A("_MOTIF_WM_HINTS"), A("_MOTIF_WM_HINTS"), 32, PropModeReplace, (unsigned char *)&hints, 5);
	Atom del = A("WM_DELETE_WINDOW");
	XSetWMProtocols(G.d, win->id, &del, 1);
	XWMHints wm = {.flags = InputHint, .input = True};
	XSetWMHints(G.d, win->id, &wm);
	int x = m.x + (m.w - width) / 2, y = m.y + (m.h - height) / 2;
	XSizeHints sh = {.flags = USPosition | USSize | PPosition | PSize, .x = x, .y = y, .width = width, .height = height};
	XSetWMNormalHints(G.d, win->id, &sh);
	gwin_move_resize(win, x, y, width, height);
	ui_init(&ui, win);
	if (mode == CAMERA) incoming = g_malloc(FRAME), shown = g_malloc(FRAME), camera_start();
	gwin_show(win);
	redraw();
	g_timeout_add(500, tick, NULL);
	glass_run();
	return 0;
}
