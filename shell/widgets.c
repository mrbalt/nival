/* Glass desktop widgets: a clock and battery card, and a music card that shows while something is playing.
 * Touch ~/.config/modern/no-widgets to hide them. */
#include "glass.h"
#include "shell.h"
#include <gio/gio.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define CW 300
#define CH 168
#define PW 300
#define PH 120

static struct {
	GWin *clock, *player;
	char shown[256];
	GDBusConnection *bus;
	char *name, *title, *artist, *status, *art_url;
	cairo_surface_t *art;
	bool busy;
} K;

static Mon primary(void) {
	Mon ms[8];
	int n = monitors(ms, 8);
	for (int i = 0; i < n; i++)
		if (ms[i].primary) return ms[i];
	return ms[0];
}

static void lower(GWin *w) { XLowerWindow(G.d, w->id); }

/* ------------------------------------------------------------ clock and battery */
static void state(char *out, size_t n) {
	time_t t = time(NULL);
	struct tm lt;
	localtime_r(&t, &lt);
	char a[64];
	strftime(a, sizeof a, "%I:%M|%p|%A, %B %-d", &lt);
	char *cap = slurp("/sys/class/power_supply/BAT0/capacity"), *st = slurp("/sys/class/power_supply/BAT0/status");
	snprintf(out, n, "%s|%s|%s", a[0] == '0' ? a + 1 : a, g_strstrip(cap), g_strstrip(st));
	g_free(cap), g_free(st);
}

static int say(cairo_t *cr, const char *s, const char *font, double x, double y, double alpha) {
	PangoLayout *l = text(cr, font, s);
	int w, h;
	text_size(l, &w, &h);
	cairo_move_to(cr, x, y);
	cairo_set_source_rgba(cr, 1, 1, 1, alpha);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
	return w;
}

static void clock_draw(GWin *w, cairo_t *cr) {
	(void)w;
	glass_clear(cr);
	glass_panel(cr, CW, CH, false);
	state(K.shown, sizeof K.shown);
	char copy[256];
	snprintf(copy, sizeof copy, "%s", K.shown);
	char *parts[5] = {0};
	char *p = copy;
	for (int i = 0; i < 5; i++) parts[i] = strsep(&p, "|");
	int used = say(cr, parts[0], "Inter Bold 36", 24, 12, 1.0);
	say(cr, parts[1], "Inter Bold 12", 24 + used + 8, 52, 0.7);
	say(cr, parts[2], "Inter 11.5", 26, 84, 0.85);
	if (parts[3] && *parts[3]) {
		int percent = atoi(parts[3]);
		rounded(cr, 26, 137, CW - 52, 6, 3);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.16);
		cairo_fill(cr);
		rounded(cr, 26, 137, fmax(6, (CW - 52) * percent / 100.0), 6, 3);
		if (percent <= 15) cairo_set_source_rgba(cr, 1, 0.35, 0.4, 0.95);
		else cairo_set_source_rgba(cr, 1, 1, 1, 0.92);
		cairo_fill(cr);
		char line[64];
		snprintf(line, sizeof line, "Battery %d%%%s", percent, parts[4] && !strcmp(parts[4], "Charging") ? "  •  charging" : "");
		say(cr, line, "Inter 9.5", 26, 114, 0.75);
	}
}

static void place(void) {
	Mon g = primary();
	gwin_move_resize(K.clock, g.x + 34, g.y + 34, CW, CH);
	gwin_move_resize(K.player, g.x + 34, g.y + 34 + CH + 14, PW, PH);
}

static gboolean clock_tick(gpointer u) {
	(void)u;
	lower(K.clock);
	char now_state[256];
	state(now_state, sizeof now_state);
	if (strcmp(now_state, K.shown)) gwin_redraw(K.clock);
	return G_SOURCE_CONTINUE;
}

/* ------------------------------------------------------------ what is playing */
static void load_art(const char *url) {
	if (K.art_url && url && !strcmp(K.art_url, url)) return;
	g_free(K.art_url);
	K.art_url = g_strdup(url);
	if (K.art) cairo_surface_destroy(K.art);
	K.art = NULL;
	if (url && g_str_has_prefix(url, "file://")) {
		char *path = g_filename_from_uri(url, NULL, NULL);
		if (path && g_str_has_suffix(path, ".png")) K.art = png_fit(path, 64, 64);
		else if (path) {
			/* other picture kinds: ImageMagick makes a small PNG once */
			char cache[700];
			snprintf(cache, sizeof cache, "%s/nival-art.png", G.run);
			const char *argv[] = {"magick", path, "-resize", "64x64^", "-gravity", "center", "-extent", "64x64", cache, NULL};
			if (g_spawn_sync(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL |
			                 G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL, NULL, NULL))
				K.art = png_fit(cache, 64, 64);
		}
		g_free(path);
	}
}

static void player_draw(GWin *w, cairo_t *cr) {
	(void)w;
	glass_clear(cr);
	if (!K.title) return;
	glass_panel(cr, PW, PH, false);
	cairo_save(cr);
	rounded(cr, 20, 18, 56, 56, 14);
	cairo_clip(cr);
	if (K.art) {
		cairo_translate(cr, 20, 18);
		cairo_scale(cr, 56.0 / cairo_image_surface_get_width(K.art), 56.0 / cairo_image_surface_get_height(K.art));
		cairo_set_source_surface(cr, K.art, 0, 0);
		cairo_paint(cr);
	} else {
		cairo_set_source_rgba(cr, 1, 1, 1, 0.10);
		cairo_paint(cr);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.8);
		cairo_arc(cr, 42, 56, 7, 0, 2 * M_PI);
		cairo_fill(cr);
		cairo_rectangle(cr, 47, 32, 3, 24);
		cairo_rectangle(cr, 47, 32, 13, 4);
		cairo_fill(cr);
	}
	cairo_restore(cr);
	const char *texts[2] = {K.title, K.artist ? K.artist : ""};
	const char *fonts[2] = {"Inter Bold 10.5", "Inter 9.5"};
	double ys[2] = {24, 48}, alphas[2] = {1.0, 0.7};
	for (int i = 0; i < 2; i++) {
		PangoLayout *l = text(cr, fonts[i], texts[i]);
		pango_layout_set_width(l, (PW - 108) * PANGO_SCALE);
		pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
		cairo_move_to(cr, 88, ys[i]);
		cairo_set_source_rgba(cr, 1, 1, 1, alphas[i]);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
	}
	cairo_set_source_rgba(cr, 1, 1, 1, 0.95);
	double cx = PW / 2.0;
	double tri[6][2] = {{cx - 58, -1}, {cx - 68, -1}, {cx + 58, 1}, {cx + 68, 1}, {cx + 1, 1}, {0, 0}};
	int n = K.status && !strcmp(K.status, "Playing") ? 4 : 5;
	for (int i = 0; i < n; i++) {
		double x = tri[i][0], d = tri[i][1];
		cairo_move_to(cr, x - 6 * d, 90);
		cairo_line_to(cr, x + 6 * d, 97);
		cairo_line_to(cr, x - 6 * d, 104);
		cairo_close_path(cr);
		cairo_fill(cr);
	}
	if (n == 4) {
		cairo_rectangle(cr, cx - 6, 90, 4, 14);
		cairo_rectangle(cr, cx + 2, 90, 4, 14);
		cairo_fill(cr);
	}
}

typedef struct { char *name, *title, *artist, *status, *art; } Found;

static void found_free(Found *f) { g_free(f->name), g_free(f->title), g_free(f->artist), g_free(f->status), g_free(f->art); }

static bool same(const char *a, const char *b) { return (!a && !b) || (a && b && !strcmp(a, b)); }

static void apply(Found *f) {
	bool changed = !same(f->name, K.name) || !same(f->title, K.title) || !same(f->artist, K.artist) ||
	               !same(f->status, K.status) || !same(f->art, K.art_url);
	if (!changed) { found_free(f); return; }
	g_free(K.name), g_free(K.title), g_free(K.artist), g_free(K.status);
	K.name = f->name, K.title = f->title, K.artist = f->artist, K.status = f->status;
	if (!K.title) {
		gwin_hide(K.player);
	} else {
		load_art(f->art);
		place();
		gwin_show(K.player);
		lower(K.player);
		gwin_redraw(K.player);
	}
	g_free(f->art);
	XFlush(G.d);
}

/* ask every player in turn (without waiting on any): the one playing wins, else the first with a title */
typedef struct { char **names; int i; Found best; } Search;

static void ask_next(Search *s);

static void got_props(GObject *src, GAsyncResult *res, gpointer u) {
	Search *s = u;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL);
	bool playing = false;
	if (r) {
		GVariant *props;
		g_variant_get(r, "(@a{sv})", &props);
		GVariant *meta = g_variant_lookup_value(props, "Metadata", G_VARIANT_TYPE_VARDICT);
		const char *title = NULL, *status = "", *art = "";
		g_variant_lookup(props, "PlaybackStatus", "&s", &status);
		if (meta) {
			g_variant_lookup(meta, "xesam:title", "&s", &title);
			g_variant_lookup(meta, "mpris:artUrl", "&s", &art);
		}
		if (title && *title) {
			GString *artists = g_string_new(NULL);
			GVariant *a = meta ? g_variant_lookup_value(meta, "xesam:artist", G_VARIANT_TYPE_STRING_ARRAY) : NULL;
			if (a) {
				gsize n;
				const char **list = g_variant_get_strv(a, &n);
				for (gsize i = 0; i < n; i++) g_string_append_printf(artists, "%s%s", i ? ", " : "", list[i]);
				g_free(list);
				g_variant_unref(a);
			}
			playing = !strcmp(status, "Playing");
			if (playing || !s->best.title) {
				found_free(&s->best);
				s->best = (Found){g_strdup(s->names[s->i]), g_strdup(title), g_string_free(artists, FALSE), g_strdup(status),
				                  g_strdup(art)};
			} else {
				g_string_free(artists, TRUE);
			}
		}
		if (meta) g_variant_unref(meta);
		g_variant_unref(props);
		g_variant_unref(r);
	}
	if (playing) {
		apply(&s->best);
		g_strfreev(s->names);
		free(s);
		K.busy = false;
		return;
	}
	s->i++;
	ask_next(s);
}

static void ask_next(Search *s) {
	while (s->names[s->i] && !g_str_has_prefix(s->names[s->i], "org.mpris.MediaPlayer2.")) s->i++;
	if (!s->names[s->i]) {
		apply(&s->best);
		g_strfreev(s->names);
		free(s);
		K.busy = false;
		return;
	}
	g_dbus_connection_call(K.bus, s->names[s->i], "/org/mpris/MediaPlayer2", "org.freedesktop.DBus.Properties", "GetAll",
	                       g_variant_new("(s)", "org.mpris.MediaPlayer2.Player"), G_VARIANT_TYPE("(a{sv})"),
	                       G_DBUS_CALL_FLAGS_NONE, 400, NULL, got_props, s);
}

static void got_names(GObject *src, GAsyncResult *res, gpointer u) {
	(void)u;
	GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, NULL);
	Search *s = calloc(1, sizeof *s);
	if (r) {
		g_variant_get(r, "(^as)", &s->names);
		g_variant_unref(r);
	} else {
		s->names = g_new0(char *, 1);
	}
	ask_next(s);
}

static gboolean player_tick(gpointer u) {
	(void)u;
	if (K.title) lower(K.player);
	if (!K.bus || K.busy) return G_SOURCE_CONTINUE;
	K.busy = true;
	g_dbus_connection_call(K.bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "ListNames",
	                       NULL, G_VARIANT_TYPE("(as)"), G_DBUS_CALL_FLAGS_NONE, 400, NULL, got_names, NULL);
	return G_SOURCE_CONTINUE;
}

static gboolean tick_once(gpointer u) { player_tick(u); return G_SOURCE_REMOVE; }

static void player_event(GWin *w, XEvent *e) {
	(void)w;
	if (e->type != ButtonPress || !K.name || e->xbutton.y <= 78) return;
	double offset = e->xbutton.x - PW / 2.0;
	const char *method = offset < -30 ? "Previous" : offset > 30 ? "Next" : "PlayPause";
	g_dbus_connection_call(K.bus, K.name, "/org/mpris/MediaPlayer2", "org.mpris.MediaPlayer2.Player", method, NULL, NULL,
	                       G_DBUS_CALL_FLAGS_NONE, 400, NULL, NULL, NULL);
	g_timeout_add(250, tick_once, NULL);
}

void widgets_place(void) {
	if (K.clock) place();
}

void widgets_start(void) {
	K.clock = gwin_new("Nival clock", "nival-widget", "Nival-widget", "DESKTOP", true, 0);
	K.clock->draw = clock_draw;
	K.player = gwin_new("Nival player", "nival-widget", "Nival-widget", "DESKTOP", true, ButtonPressMask);
	K.player->draw = player_draw;
	K.player->event = player_event;
	place();
	gwin_show(K.clock);
	lower(K.clock);
	gwin_input_rects(K.clock, NULL, 0);    /* clicks go through to the desktop */
	gwin_redraw(K.clock);
	g_timeout_add_seconds(2, clock_tick, NULL);
	K.bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
	g_timeout_add(1500, player_tick, NULL);
}
