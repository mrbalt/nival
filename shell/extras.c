/* The smaller Settings pages: Display, Notifications, Default apps, Storage. */
#include "settings.h"
#include <gio/gio.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>

static struct {
	double bright, sent_at, read_at;
	bool night, quiet, pending;
	GList *apps[5];
} E;

static char *run_text(const char *cmd) {
	char *out = NULL;
	g_spawn_command_line_sync(cmd, &out, NULL, NULL, NULL);
	return out ? out : g_strdup("");
}

static void sh(const char *script) {
	const char *argv[] = {"sh", "-c", script, NULL};
	spawn(argv);
}

static void terminal(const char *title, const char *cmd) {
	char *script = g_strdup_printf("%s; echo; echo 'Press Enter to close'; read x", cmd);
	const char *argv[] = {"kitty", "--title", title, "sh", "-c", script, NULL};
	spawn(argv);
	g_free(script);
}

void display_open(void) {
	char *t = run_text("brightnessctl -m");          /* name,class,current,NN%,max */
	char **f = g_strsplit(t, ",", -1);
	E.bright = g_strv_length(f) > 3 ? atof(f[3]) : 100;
	g_strfreev(f), g_free(t);
	t = run_text("xrandr --verbose");
	char *g = strstr(t, "Gamma:");
	double r = 1, gr = 1, b = 1;
	if (g) sscanf(g, "Gamma: %lf:%lf:%lf", &r, &gr, &b);
	E.night = fabs(r - b) > 0.05;                    /* xrandr reports the inverse, so either way they differ */
	g_free(t);
}

void display_draw(UI *u, Rect r) {
	ui_text(u, "BRIGHTNESS", "Inter Bold 9", r.x, r.y, 0.72, 0, true);
	double v = E.bright;
	if (ui_slider(u, "bright", (Rect){r.x + 8, r.y + 26, r.w - 90, 24}, &v, 2, 100)) E.bright = round(v), E.pending = true;
	if (E.pending && now() - E.sent_at > 0.05) {
		char cmd[160];                /* two graphics chips can mean two backlights: only one is real, set both */
		snprintf(cmd, sizeof cmd, "for b in /sys/class/backlight/*; do brightnessctl -q -c backlight -d \"${b##*/}\" set %d%%; done", (int)E.bright);
		sh(cmd);
		E.pending = false, E.sent_at = now();
	}
	char t[8];
	snprintf(t, sizeof t, "%d%%", (int)E.bright);
	ui_text(u, t, "Inter Bold 11", r.x + r.w - 56, r.y + 28, 1, 56, true);
	ui_text(u, "Night light (warmer colours)", "Inter 11", r.x, r.y + 84, 1, 0, true);
	if (ui_switch(u, "night", r.x + r.w - 46, r.y + 82, &E.night)) {
		char cmd[200];
		snprintf(cmd, sizeof cmd, "xrandr | awk '/ connected/{print $1}' | while read o; do xrandr --output \"$o\" --gamma %s; done",
		         E.night ? "1:0.85:0.65" : "1:1:1");
		sh(cmd);
		u->again = true;
	}
	ui_text(u, "Night light turns off when you restart.", "Inter 8.5", r.x, r.y + 118, 0.72, 0, true);
}

void quiet_open(void) {
	char *t = run_text("dunstctl is-paused");
	E.quiet = g_str_has_prefix(t, "true");
	g_free(t);
}

void quiet_draw(UI *u, Rect r) {
	ui_text(u, "Do not disturb", "Inter 11", r.x, r.y + 2, 1, 0, true);
	if (ui_switch(u, "quiet", r.x + r.w - 46, r.y, &E.quiet)) {
		sh(E.quiet ? "dunstctl set-paused true" : "dunstctl set-paused false");
		u->again = true;
	}
	ui_text(u, "Notifications wait, and appear when you turn this off.", "Inter 8.5", r.x, r.y + 36, 0.72, (int)r.w, true);
	if (ui_button(u, "test", (Rect){r.x, r.y + 70, 220, 40}, "Send a test", UI_ROUND)) sh("notify-send Test 'This is a notification'");
}

static const char *KINDS[5][2] = {{"Web browser", "x-scheme-handler/https"}, {"Text files", "text/plain"},
                                  {"Pictures", "image/png"}, {"Videos", "video/mp4"}, {"Folders", "inode/directory"}};

void defaults_open(void) {
	for (int i = 0; i < 5; i++) {
		g_list_free_full(E.apps[i], g_object_unref);
		E.apps[i] = g_app_info_get_all_for_type(KINDS[i][1]);
	}
}

static void picked(int i, void *p) {
	int k = GPOINTER_TO_INT(p);
	GAppInfo *a = g_list_nth_data(E.apps[k], (guint)i);
	if (!a) return;
	g_app_info_set_as_default_for_type(a, KINDS[k][1], NULL);
	if (k == 0) g_app_info_set_as_default_for_type(a, "x-scheme-handler/http", NULL);
	settings_redraw();
}

void defaults_draw(UI *u, Rect r) {
	for (int k = 0; k < 5; k++) {
		double y = r.y + k * 52;
		ui_text(u, KINDS[k][0], "Inter 11", r.x, y + 9, 1, 180, true);
		char *names[32];
		int n = 0;
		for (GList *l = E.apps[k]; l && n < 32; l = l->next) names[n++] = (char *)g_app_info_get_name(l->data);
		GAppInfo *now_ = g_app_info_get_default_for_type(KINDS[k][1], FALSE);
		char id[16];
		snprintf(id, sizeof id, "def%d", k);
		ui_combo(u, id, (Rect){r.x + 200, y + 2, r.w - 200, 36},
		         now_ ? g_app_info_get_name(now_) : n ? "Not set" : "Nothing installed", names, n, picked, GINT_TO_POINTER(k));
		if (now_) g_object_unref(now_);
	}
}

void storage_draw(UI *u, Rect r) {
	struct statvfs v;
	double all = 0, free_ = 0;
	if (statvfs("/", &v) == 0) all = (double)v.f_blocks * v.f_frsize / 1e9, free_ = (double)v.f_bavail * v.f_frsize / 1e9;
	char t[80];
	snprintf(t, sizeof t, "%.1f GB free of %.1f GB", free_, all);
	ui_text(u, t, "Inter Ultra-Bold 20", r.x, r.y, 1, (int)r.w, true);
	const char *rows[4][3] = {
	    {"Show what is using space", "Storage", "du -xhd1 \"$HOME\" 2>/dev/null | sort -rh | head -15"},
	    {"Clear thumbnails", "Clean up", "rm -rf \"$HOME/.cache/thumbnails\" && echo Cleared."},
	    {"Clear downloaded packages", "Clean up", "doas apk cache clean && echo Cleared."},
	    {"Remove unused Flatpak parts", "Clean up", "flatpak uninstall --unused"}};
	for (int i = 0; i < 4; i++)
		if (ui_button(u, rows[i][0], (Rect){r.x, r.y + 56 + i * 52, 300, 40}, rows[i][0], UI_ROUND)) terminal(rows[i][1], rows[i][2]);
}
