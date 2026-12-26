/* Nival's dock in dark liquid glass, in C. Same behaviour and look as the Python dock it replaces:
 * pinned apps, open windows and a clock; every icon can be dragged; icons zoom under the mouse;
 * a name label slides above them; it hides at the screen edge and comes back when the mouse touches it.
 *
 * Pinned apps are the launcher_item_app lines of ~/.config/modern/plasma.tint2rc; the left-to-right order
 * is kept in ~/.config/modern/nival-dock.json. */
#include "glass.h"
#include "shell.h"
#include <X11/extensions/Xrandr.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <xcb/res.h>
#include <glib-unix.h>
#include <X11/Xlib-xcb.h>

#define GAP 15          /* room for the line between pinned and open */
#define POP 0.24
#define BIG 1.3         /* icons are loaded this much larger, for the zoom */
static int HEIGHT = 84, LIFT = 32, PAD = 14;

typedef struct {
	char *key;
	cairo_surface_t *icon;
	bool tried;          /* icon looked for already (NULL then means none, or still being made) */
	double at, prev;
	bool placed;
	bool stand_in;       /* showing a general icon while its own is being made */
	int tries;
	double born;         /* when it appeared: a new icon pops in */
} Entry;

typedef struct { double start; int before; } Bounce;

static struct {
	char conf[600], state[600], modern[600];
	GPtrArray *apps;                    /* pinned .desktop paths */
	GPtrArray *items;                   /* keys as shown, left to right */
	GPtrArray *order;                   /* keys as saved */
	GHashTable *entries;                /* key -> Entry */
	GHashTable *groups;                 /* key -> GArray of its windows */
	GHashTable *bounce;                 /* key -> Bounce */
	GHashTable *aimed;                  /* window -> last dock spot told */
	int conf_size, size;
	double scale;
	char time_format[64];
	bool autohide;
	long conf_time;
	GWin *win, *tag, *preview;
	GPtrArray *strips;
	Mon monitor;
	bool has_monitor, shown;
	double away_since;                  /* < 0: mouse is near */
	int width;
	/* animation */
	guint anim, watch, tag_anim;
	double last, lift, zoom, mouse_x;
	bool inside;
	char *lifted;
	/* drag */
	bool pressing;
	char *press_key;
	double press_x, press_y, press_offset;
	bool dragging;
	char *drag_key;
	double drag_offset, drag_x;
	GPtrArray *drag_items;
	/* labels and previews */
	char *hover;
	char tag_text[256];
	bool tag_on;
	double tag_x, tag_goal, tag_alpha, tag_vx, tag_vy;
	cairo_surface_t *shot;
	char shot_title[128];
	char *preview_key;
	guint preview_timer;
	/* bubbles to keep visible */
	XRectangle *bubbles;
	int nbubbles;
	char outlined[4096];
	/* menus and the rest */
	bool menu;
	long recent[32];
	int nrecent;
	char on_ac[4];
	int last_minute;
} D;

/* ------------------------------------------------------------ settings */
static bool key_is(const char *k, const char *kind) { return strncmp(k, kind, 4) == 0; }

static Entry *entry(const char *key) {
	Entry *e = g_hash_table_lookup(D.entries, key);
	if (!e) {
		e = calloc(1, sizeof *e);
		e->key = g_strdup(key);
		if (D.items->len) e->born = now();
		g_hash_table_insert(D.entries, e->key, e);
	}
	return e;
}

static void free_entry(gpointer p) {
	Entry *e = p;
	if (e->icon) cairo_surface_destroy(e->icon);
	g_free(e->key);
	free(e);
}

static void forget_icons(void) {
	GHashTableIter it;
	gpointer k, v;
	g_hash_table_iter_init(&it, D.entries);
	while (g_hash_table_iter_next(&it, &k, &v)) {
		Entry *e = v;
		if (e->icon) cairo_surface_destroy(e->icon);
		e->icon = NULL, e->tried = false;
	}
}

static bool fit(const Mon *m);

static void load_conf(void) {
	struct stat st;
	if (stat(D.conf, &st) == 0) D.conf_time = st.st_mtime;
	char *text = slurp(D.conf);
	g_ptr_array_set_size(D.apps, 0);
	D.conf_size = 36;
	snprintf(D.time_format, sizeof D.time_format, "%%I:%%M %%p");
	for (char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n")) {
		char *eq = strchr(line, '=');
		if (!eq) continue;
		char *k = g_strstrip(g_strndup(line, (gsize)(eq - line))), *v = g_strstrip(g_strdup(eq + 1));
		if (!strcmp(k, "launcher_item_app")) g_ptr_array_add(D.apps, g_strdup(v));
		else if (!strcmp(k, "launcher_icon_size")) D.conf_size = CLAMP(atoi(v), 24, 64);
		else if (!strcmp(k, "time1_format")) snprintf(D.time_format, sizeof D.time_format, "%s", v);
		g_free(k);
		g_free(v);
	}
	g_free(text);
	char path[700];
	snprintf(path, sizeof path, "%s/settings.env", D.modern);
	char *env = slurp(path);
	D.autohide = !strstr(env, "HIDE=FALSE");
	g_free(env);
	D.scale = 0;
	fit(D.has_monitor ? &D.monitor : NULL);
	forget_icons();
}

static void load_order(void) {
	char *s = slurp(D.state);
	g_ptr_array_set_size(D.order, 0);
	char *p = strstr(s, "\"order\"");
	if (p && (p = strchr(p, '['))) {
		for (p++; *p && *p != ']';) {
			char *q = strchr(p, '"');
			if (!q) break;
			GString *k = g_string_new(NULL);
			for (q++; *q && *q != '"'; q++) {
				if (*q == '\\' && q[1]) q++;
				g_string_append_c(k, *q);
			}
			g_ptr_array_add(D.order, g_string_free(k, FALSE));
			p = *q ? q + 1 : q;
		}
	}
	g_free(s);
}

static void save_order(void) {
	GString *s = g_string_new("{\"order\": [");
	for (unsigned i = 0; i < D.order->len; i++) {
		g_string_append(s, i ? ", \"" : "\"");
		for (const char *c = g_ptr_array_index(D.order, i); *c; c++) {
			if (*c == '"' || *c == '\\') g_string_append_c(s, '\\');
			g_string_append_c(s, *c);
		}
		g_string_append_c(s, '"');
	}
	g_string_append(s, "]}");
	g_file_set_contents(D.state, s->str, -1, NULL);
	g_string_free(s, TRUE);
}

/* big on the laptop's small dense screen, smaller on a TV or monitor */
static bool fit(const Mon *m) {
	Mon ms[8];
	int n = monitors(ms, 8);
	Mon *home = NULL;
	for (int i = 0; i < n; i++)
		if (ms[i].primary) home = &ms[i];
	bool big = !m || !home || (m->x == home->x && m->y == home->y);
	double scale = big ? 1.0 : 60.0 / 84;
	if (scale == D.scale) return false;
	D.scale = scale;
	if (big) HEIGHT = 84, LIFT = 32, PAD = 14;
	else HEIGHT = 60, LIFT = 22, PAD = 10;
	D.size = big ? D.conf_size : MIN(36, D.conf_size);
	forget_icons();
	g_ptr_array_set_size(D.items, 0);
	D.outlined[0] = 0;
	return true;
}

/* ------------------------------------------------------------ what is in the dock */
static GArray *windows(void) {
	GArray *out = g_array_new(FALSE, FALSE, sizeof(long));
	unsigned long n;
	long *list = prop32(G.root, "_NET_CLIENT_LIST", &n);
	for (unsigned long i = 0; list && i < n; i++) {
		Window w = (Window)list[i];
		if (window_has(w, "_NET_WM_WINDOW_TYPE", "_NET_WM_WINDOW_TYPE_DOCK") ||
		    window_has(w, "_NET_WM_WINDOW_TYPE", "_NET_WM_WINDOW_TYPE_DESKTOP") ||
		    window_has(w, "_NET_WM_STATE", "_NET_WM_STATE_SKIP_TASKBAR"))
			continue;
		char *cls = window_class(w);
		bool skip = strstr(cls, "dockpreview") != NULL;
		g_free(cls);
		if (!skip) g_array_append_val(out, list[i]);
	}
	if (list) XFree(list);
	return out;
}

static int item_width(const char *key) {
	return !strcmp(key, "clock") ? (int)lround(142 * D.scale) : D.size + 14;
}

/* where each item starts; returns the dock's width */
static int positions(GPtrArray *items, double *out) {
	int x = PAD;
	const char *previous = "";
	for (unsigned i = 0; i < items->len; i++) {
		const char *k = g_ptr_array_index(items, i);
		if ((key_is(previous, "app:") && key_is(k, "win:")) || (key_is(previous, "win:") && key_is(k, "app:"))) x += GAP;
		previous = k;
		if (out) out[i] = x;
		x += item_width(k);
	}
	return x + PAD;
}

static double position_of(const char *key) {
	double xs[256];
	positions(D.items, xs);
	for (unsigned i = 0; i < D.items->len && i < 256; i++)
		if (!strcmp(g_ptr_array_index(D.items, i), key)) return xs[i];
	return -1;
}

/* ------------------------------------------------------------ one icon per app
 * Keys: "app:<path>" a pinned app (with its open windows, if any), "win:<name>" an app that is only open. */
static GArray *group(const char *key) { return key ? g_hash_table_lookup(D.groups, key) : NULL; }
static int open_count(const char *key) { GArray *g = group(key); return g ? (int)g->len : 0; }

static bool holds(const char *key, Window w) {
	GArray *g = group(key);
	for (unsigned i = 0; g && i < g->len; i++)
		if ((Window)g_array_index(g, long, i) == w) return true;
	return false;
}

/* the window of this app that was used last; 0: none open */
static Window front_window(const char *key) {
	GArray *g = group(key);
	if (!g || !g->len) return 0;
	for (int i = 0; i < D.nrecent; i++)
		if (holds(key, (Window)D.recent[i])) return (Window)D.recent[i];
	return (Window)g_array_index(g, long, g->len - 1);
}

typedef struct { char *id, *wm, *exec; } Names;       /* what the windows of a pinned app may call themselves */
static void free_names(gpointer p) { Names *n = p; g_free(n->id), g_free(n->wm), g_free(n->exec); free(n); }

static Names *names_of(const char *path) {
	static GHashTable *known;
	if (!known) known = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, free_names);
	Names *n = g_hash_table_lookup(known, path);
	if (n) return n;
	n = calloc(1, sizeof *n);
	char *base = g_path_get_basename(path), *dot = g_strrstr(base, ".desktop");
	if (dot) *dot = 0;
	n->id = g_ascii_strdown(base, -1);
	g_free(base);
	char *wm = desktop_get(path, "StartupWMClass"), *exec = desktop_get(path, "Exec");
	n->wm = g_ascii_strdown(wm ? wm : "", -1);
	char **argv = NULL;
	if (exec && g_shell_parse_argv(exec, NULL, &argv, NULL) && argv[0]) {
		char *prog = g_path_get_basename(argv[0]);
		/* helpers that start all sorts of programs say nothing about the window */
		static const char *any[] = {"sh", "bash", "env", "flatpak", "python3", "doas", "nival-term", "nival-apps", "nival-quick", NULL};
		if (!g_strv_contains(any, prog)) n->exec = g_ascii_strdown(prog, -1);
		if (!strcmp(prog, "nival-term") && !argv[1]) n->exec = g_strdup("alacritty");
		g_free(prog);
	}
	if (!n->exec) n->exec = g_strdup("");
	g_strfreev(argv);
	g_free(wm), g_free(exec);
	g_hash_table_insert(known, g_strdup(path), n);
	return n;
}

static bool same_app(const Names *n, const char *name) {
	if (!*name) return false;
	const char *last = strrchr(n->id, '.');            /* com.valvesoftware.steam -> steam */
	return !strcmp(name, n->wm) || !strcmp(name, n->id) || !strcmp(name, n->exec) || (last && !strcmp(name, last + 1));
}

static char *key_for(Window w) {
	XClassHint ch = {0};
	char *cls = NULL, *res = NULL;
	if (XGetClassHint(G.d, w, &ch)) {
		cls = g_ascii_strdown(ch.res_class ? ch.res_class : "", -1);
		res = g_ascii_strdown(ch.res_name ? ch.res_name : "", -1);
		if (ch.res_name) XFree(ch.res_name);
		if (ch.res_class) XFree(ch.res_class);
		if (!strcmp(cls, "nival-dialog") && *res) { g_free(cls); cls = g_strdup(res); }     /* Calculator, Calendar...: one icon each */
	}
	char *key = NULL;
	for (int round = 0; cls && round < 2 && !key; round++)       /* the class first: it is the more reliable name */
		for (unsigned i = 0; i < D.apps->len && !key; i++) {
			const char *a = g_ptr_array_index(D.apps, i);
			if (access(a, F_OK) == 0 && same_app(names_of(a), round ? res : cls)) key = g_strdup_printf("app:%s", a);
		}
	if (!key) key = cls && *cls ? g_strdup_printf("win:%s", cls) : g_strdup_printf("win:#%lu", w);
	g_free(cls), g_free(res);
	return key;
}

static void free_group(gpointer p) { g_array_free(p, TRUE); }

static cairo_surface_t *app_icon(const char *path) {
	char *name = desktop_get(path, "Icon");
	if (!name) name = g_strdup("application-x-executable");
	int size = strstr(name, "/dock-icons/") ? D.size + 8 : D.size - 8;   /* the bubbles carry their own ring */
	size = (int)lround(size * BIG);
	cairo_surface_t *s = icon_load(name, size);
	if (!s) s = icon_load("application-x-executable", size);
	g_free(name);
	return s;
}

/* the icon of the app's own menu entry, for windows that have no pinned icon */
static cairo_surface_t *entry_icon(const char *name, int size) {
	if (!*name || strchr(name, '/')) return NULL;
	static const char *own[][2] = {{"nival-monitors", "video-display"}, {"nival-sound", "audio-card"}, {"nival-battery", "battery"},
	                               {"nival-settings", "preferences-system"}, {"nival-calendar", "office-calendar"}, {"nival-timer", "alarm-clock"}};
	for (unsigned i = 0; i < G_N_ELEMENTS(own); i++)
		if (!strcmp(name, own[i][0])) return icon_load(own[i][1], size);
	const char *dirs[] = {G.home, "/var/lib/flatpak/exports", "/usr"};
	for (int i = 0; i < 3; i++) {
		char path[700];
		snprintf(path, sizeof path, "%s/%sshare/applications/%.200s.desktop", dirs[i], i ? "" : ".local/", name);
		if (access(path, F_OK)) continue;
		char *icon = desktop_get(path, "Icon");
		cairo_surface_t *s = icon ? icon_load(icon, size) : NULL;
		g_free(icon);
		if (s) return s;
	}
	return NULL;
}

static cairo_surface_t *window_icon(Window w, int size) {
	char *cls = window_class(w);
	cairo_surface_t *s = NULL;
	char globe[700];
	snprintf(globe, sizeof globe, "%s/dock-icons/globe.png", D.modern);
	char *lower = g_ascii_strdown(cls, -1);
	if (strstr(lower, "obscurant")) s = icon_load(globe, size);
	XClassHint ch = {0};
	if (!s && XGetClassHint(G.d, w, &ch)) {
		char *res = g_ascii_strdown(ch.res_name ? ch.res_name : "", -1);
		s = entry_icon(res, size);
		g_free(res);
		if (ch.res_name) XFree(ch.res_name);
		if (ch.res_class) XFree(ch.res_class);
	}
	if (!s) s = entry_icon(lower, size);
	if (!s && *cls) s = icon_load(cls, size);
	if (!s && *lower) s = icon_load(lower, size);
	g_free(lower);
	g_free(cls);
	if (s) return s;
	unsigned long n;
	long *data = prop32(w, "_NET_WM_ICON", &n);
	unsigned long best = 0, bw = 0, bh = 0, i = 0;
	while (data && i + 2 <= n) {
		unsigned long width = (unsigned long)data[i], height = (unsigned long)data[i + 1];
		if (!width || !height || i + 2 + width * height > n) break;
		if (!best || (width >= (unsigned long)size && (bw < (unsigned long)size || width < bw)) ||
		    (bw < (unsigned long)size && width > bw))
			best = i + 2, bw = width, bh = height;
		i += 2 + width * height;
	}
	if (best) s = icon_from_argb((unsigned long *)data + best, (int)bw, (int)bh, size);
	if (data) XFree(data);
	return s ? s : icon_load("application-x-executable", size);
}

static void arrange(void);

static bool contains(GPtrArray *a, const char *k) {
	for (unsigned i = 0; i < a->len; i++)
		if (!strcmp(g_ptr_array_index(a, i), k)) return true;
	return false;
}

static void refresh(void) {
	GArray *wins = windows();
	GPtrArray *keys = g_ptr_array_new_with_free_func(g_free);
	for (unsigned i = 0; i < D.apps->len; i++) {
		const char *a = g_ptr_array_index(D.apps, i);
		if (access(a, F_OK) == 0) g_ptr_array_add(keys, g_strdup_printf("app:%s", a));
	}
	g_hash_table_remove_all(D.groups);
	for (unsigned i = 0; i < wins->len; i++) {
		long w = g_array_index(wins, long, i);
		char *k = key_for((Window)w);
		GArray *g = group(k);
		if (!g) g_hash_table_insert(D.groups, g_strdup(k), g = g_array_new(FALSE, FALSE, sizeof(long)));
		g_array_append_val(g, w);
		if (!contains(keys, k)) g_ptr_array_add(keys, k);
		else g_free(k);
	}
	g_ptr_array_add(keys, g_strdup("clock"));

	GPtrArray *order = g_ptr_array_new_with_free_func(g_free);
	for (unsigned i = 0; i < D.order->len; i++)
		if (contains(keys, g_ptr_array_index(D.order, i)) && !contains(order, g_ptr_array_index(D.order, i)))
			g_ptr_array_add(order, g_strdup(g_ptr_array_index(D.order, i)));
	for (unsigned i = 0; i < keys->len; i++) {
		const char *k = g_ptr_array_index(keys, i);
		if (contains(order, k)) continue;
		bool clock_last = order->len && !strcmp(g_ptr_array_index(order, order->len - 1), "clock");
		g_ptr_array_insert(order, clock_last ? (int)order->len - 1 : -1, g_strdup(k));
	}
	bool changed = order->len != D.items->len;
	for (unsigned i = 0; !changed && i < order->len; i++)
		changed = strcmp(g_ptr_array_index(order, i), g_ptr_array_index(D.items, i)) != 0;
	g_ptr_array_unref(D.order);
	D.order = order;

	for (unsigned i = 0; i < order->len; i++) {
		const char *k = g_ptr_array_index(order, i);
		if (!strcmp(k, "clock")) continue;
		Entry *e = entry(k);
		if (!e->tried) {
			e->tried = true;
			icon_waiting = false;
			e->icon = key_is(k, "app:") ? app_icon(k + 4) : window_icon(front_window(k), (int)lround((D.size - 6) * BIG));
			e->stand_in = icon_waiting && ++e->tries < 4;
		}
	}
	GHashTableIter it;
	gpointer hk, hv;
	g_hash_table_iter_init(&it, D.entries);
	while (g_hash_table_iter_next(&it, &hk, &hv))
		if (!contains(order, hk)) g_hash_table_iter_remove(&it);
	g_hash_table_iter_init(&it, D.bounce);
	while (g_hash_table_iter_next(&it, &hk, &hv)) {
		Bounce *b = hv;
		if ((int)wins->len > b->before || now() - b->start > 9) g_hash_table_iter_remove(&it);
	}
	if (changed && !D.dragging) {
		g_ptr_array_set_size(D.items, 0);
		for (unsigned i = 0; i < order->len; i++) g_ptr_array_add(D.items, g_strdup(g_ptr_array_index(order, i)));
		arrange();
	}
	g_ptr_array_unref(keys);
	g_array_free(wins, TRUE);
}

/* ------------------------------------------------------------ showing and hiding */
static void animate(void);
static void outline(void);
static void label_for(const char *key);
static gboolean watch(gpointer u);

#define SLIDE 0.22
#define SINK 0.14
static double slide_from;           /* when the dock started sliding up; 0: not sliding */
static double sink_from;            /* the same for sliding away */
static guint sinking;

/* how far below its resting place the dock still is, easing out */
static int slide_left(void) {
	if (sink_from) {
		double s = MIN((now() - sink_from) / SINK, 1);
		return (int)(s * s * (HEIGHT + LIFT + 8));
	}
	if (!slide_from) return 0;
	double t = 1 - MIN((now() - slide_from) / SLIDE, 1);
	return (int)(t * t * t * (HEIGHT + 8));
}

static void place(void) {
	if (!D.has_monitor) return;
	Mon *g = &D.monitor;
	gwin_move_resize(D.win, g->x + (g->w - D.width) / 2, g->y + g->h - HEIGHT - LIFT - 8 + slide_left(), D.width, HEIGHT + LIFT);
}

static gboolean slide_step(gpointer u) {
	(void)u;
	if (slide_from && now() - slide_from >= SLIDE) slide_from = 0;
	if (D.shown) place();
	return slide_from && D.shown ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
}

static void input_shape(void) {
	int top = D.dragging ? 0 : LIFT;     /* the room above lets clicks through unless dragging */
	XRectangle r = {0, (short)top, (unsigned short)D.width, (unsigned short)(HEIGHT + LIFT - top)};
	gwin_input_rects(D.win, &r, 1);
}

static void arrange(void) {
	D.width = positions(D.items, NULL);
	place();
	D.outlined[0] = 0;
	input_shape();
	animate();
}

static void show(const Mon *m) {
	if (sinking) g_source_remove(sinking), sinking = 0, sink_from = 0;
	D.monitor = *m;
	D.has_monitor = true;
	D.away_since = -1;
	fit(m);
	refresh();
	if (!D.items->len) refresh();
	if (!D.shown && D.autohide && !slide_from) {
		slide_from = now();
		g_timeout_add(frame_ms(), slide_step, NULL);
	}
	place();
	gwin_show(D.win);
	gwin_raise(D.win);
	input_shape();
	gwin_redraw(D.win);
	if (!D.shown) {
		D.shown = true;
		if (!D.watch) D.watch = g_timeout_add(50, watch, NULL);
	}
}

static void hide(void) {
	D.tag_on = false, D.tag_alpha = 0;
	gwin_hide(D.tag);
	gwin_hide(D.preview);
	D.shown = false;
	slide_from = 0;
	gwin_hide(D.win);
}

static gboolean sink_step(gpointer u) {
	(void)u;
	if (now() - sink_from < SINK) { place(); return G_SOURCE_CONTINUE; }
	sinking = 0, sink_from = 0;
	gwin_hide(D.win);
	return G_SOURCE_REMOVE;
}

/* hide, but slide out of the screen first */
static void sink(void) {
	D.tag_on = false, D.tag_alpha = 0;
	gwin_hide(D.tag);
	gwin_hide(D.preview);
	D.shown = false;
	slide_from = 0;
	sink_from = now();
	if (!sinking) sinking = g_timeout_add(frame_ms(), sink_step, NULL);
}

static void strip_draw(GWin *w, cairo_t *cr) {
	(void)w;
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, 0, 0, 0, 0.004);
	cairo_paint(cr);
}

/* a game or video filling the screen: the dock must stay completely out of its way */
static bool fullscreen(void) {
	unsigned long n;
	long *a = prop32(G.root, "_NET_ACTIVE_WINDOW", &n);
	bool yes = a && n && a[0] && window_has((Window)a[0], "_NET_WM_STATE", "_NET_WM_STATE_FULLSCREEN");
	if (a) XFree(a);
	return yes;
}

static void strip_event(GWin *w, XEvent *e) {
	if (e->type == EnterNotify && !fullscreen()) show((Mon *)w->data);
}

static gboolean screens(gpointer u) {
	(void)u;
	for (unsigned i = 0; i < D.strips->len; i++) {
		GWin *s = g_ptr_array_index(D.strips, i);
		free(s->data);
		gwin_destroy(s);
	}
	g_ptr_array_set_size(D.strips, 0);
	Mon ms[8];
	int n = monitors(ms, 8);
	Mon *primary = &ms[0];
	for (int i = 0; i < n; i++)
		if (ms[i].primary) primary = &ms[i];
	D.monitor = *primary;
	D.has_monitor = true;
	if (D.autohide) {
		for (int i = 0; i < n; i++) {
			GWin *s = gwin_new("Nival dock edge", "nival-dock", "Nival-dock", "DOCK", true, EnterWindowMask);
			s->draw = strip_draw;
			s->event = strip_event;
			s->data = malloc(sizeof(Mon));
			*(Mon *)s->data = ms[i];
			gwin_move_resize(s, ms[i].x, ms[i].y + ms[i].h - 2, ms[i].w, 2);
			gwin_show(s);
			gwin_redraw(s);
			g_ptr_array_add(D.strips, s);
		}
		hide();
	} else {
		show(&D.monitor);
	}
	return G_SOURCE_REMOVE;
}

static bool exists_file(const char *p) { return access(p, F_OK) == 0; }

/* is the app menu or the quick settings pop-up on screen? */
static bool menu_open(void) {
	char p[700];
	snprintf(p, sizeof p, "%s/nival-apps.open", G.run);
	if (exists_file(p)) return true;
	snprintf(p, sizeof p, "%s/nival-quick.open", G.run);
	if (exists_file(p)) {                   /* holds its process number, in case it died */
		char *pid = slurp(p);
		int n = atoi(pid);
		g_free(pid);
		if (n > 1 && kill(n, 0) == 0) return true;
		unlink(p);
	}
	return false;
}

/* runs only while the dock is up: hide it once the mouse has been away for a moment */
static gboolean watch(gpointer u) {
	(void)u;
	if (!D.shown || !D.autohide) { D.watch = 0; return G_SOURCE_REMOVE; }
	if (D.dragging || D.menu || g_hash_table_size(D.bounce)) return G_SOURCE_CONTINUE;
	int px, py;
	mouse_at(&px, &py);
	Mon *g = &D.monitor;
	int left = g->x + (g->w - D.width) / 2;
	bool near = left - 30 <= px && px <= left + D.width + 30 && g->y + g->h - HEIGHT - 45 <= py && py <= g->y + g->h;
	bool menu = menu_open();
	if (menu) gwin_raise(D.win);             /* a focused window must not cover it */
	if (near || menu) D.away_since = -1;
	else if (D.away_since < 0) D.away_since = now();
	else if (now() - D.away_since > 0.08) {
		sink();
		D.watch = 0;
		return G_SOURCE_REMOVE;
	}
	return G_SOURCE_CONTINUE;
}

/* ------------------------------------------------------------ minimizing flows into the icon */
static void aim(void) {
	double xs[256];
	positions(D.items, xs);
	for (unsigned i = 0; i < D.items->len && i < 256; i++) {
		const char *k = g_ptr_array_index(D.items, i);
		GArray *wins = group(k);
		for (unsigned j = 0; wins && j < wins->len; j++) {
		Window w = (Window)g_array_index(wins, long, j);
		XWindowAttributes a;
		Window child;
		int wx, wy;
		if (!XGetWindowAttributes(G.d, w, &a) || !XTranslateCoordinates(G.d, w, G.root, 0, 0, &wx, &wy, &child)) continue;
		int cx = wx + a.width / 2, cy = wy + a.height / 2;
		Mon m = monitor_at(cx, cy), *g = &m;
		long spot[4] = {g->x + (g->w - D.width) / 2 + (long)xs[i], g->y + g->h - HEIGHT - 8, item_width(k), HEIGHT};
		long *old = g_hash_table_lookup(D.aimed, GINT_TO_POINTER(w));
		if (old && !memcmp(old, spot, sizeof spot)) continue;
		long *keep = g_memdup2(spot, sizeof spot);
		g_hash_table_insert(D.aimed, GINT_TO_POINTER(w), keep);
		XChangeProperty(G.d, w, A("_NET_WM_ICON_GEOMETRY"), XA_CARDINAL, 32, PropModeReplace, (unsigned char *)spot, 4);
		}
	}
}

/* ------------------------------------------------------------ things that change */
static void follow_time_zone(void) {
	char *zone = realpath("/etc/localtime", NULL);
	if (!zone) return;
	char want[600];
	snprintf(want, sizeof want, ":%s", zone);
	const char *have = getenv("TZ");
	if (!have || strcmp(have, want)) {
		setenv("TZ", want, 1);
		tzset();
	}
	free(zone);
}

static void on_change(void) {
	struct stat st;
	if (stat(D.conf, &st) == 0 && st.st_mtime != D.conf_time) {
		load_conf();
		g_ptr_array_set_size(D.items, 0);
		refresh();
		screens(NULL);
	}
	refresh();
	aim();
	unsigned long n;
	long *a = prop32(G.root, "_NET_ACTIVE_WINDOW", &n);
	if (a && n && a[0]) {
		int k = 0;
		long keep[32];
		keep[k++] = a[0];
		for (int i = 0; i < D.nrecent && k < 31; i++)
			if (D.recent[i] != a[0]) keep[k++] = D.recent[i];
		memcpy(D.recent, keep, sizeof(long) * (size_t)k);
		D.nrecent = k;
	}
	if (a) XFree(a);
	if (D.shown) gwin_redraw(D.win);
}

/* the charger is called ADP1, AC, ACAD... depending on the laptop */
static const char *charger(void) {
	static char path[300];
	if (*path) return path;
	GDir *dir = g_dir_open("/sys/class/power_supply", 0, NULL);
	const char *name;
	while (dir && !*path && (name = g_dir_read_name(dir))) {
		char t[300];
		snprintf(t, sizeof t, "/sys/class/power_supply/%.200s/type", name);
		char *type = slurp(t);
		if (g_str_has_prefix(type, "Mains")) snprintf(path, sizeof path, "/sys/class/power_supply/%.200s/online", name);
		g_free(type);
	}
	if (dir) g_dir_close(dir);
	if (!*path) snprintf(path, sizeof path, "/nowhere");
	return path;
}

static gboolean tick(gpointer u) {
	(void)u;
	follow_time_zone();
	struct stat st;
	if (stat(D.conf, &st) == 0 && st.st_mtime != D.conf_time) on_change();
	char *ac = slurp(charger());
	g_strstrip(ac);
	char quiet[700];
	snprintf(quiet, sizeof quiet, "%s/no-sounds", D.modern);
	if (D.on_ac[0] && strcmp(ac, D.on_ac) && !exists_file(quiet)) {
		char chime[700];
		snprintf(chime, sizeof chime, "%s/.local/bin/nival-chime", G.home);
		const char *argv[] = {chime, !strcmp(ac, "1") ? "plug" : "unplug", NULL};
		spawn(argv);
	}
	snprintf(D.on_ac, sizeof D.on_ac, "%s", ac);
	g_free(ac);
	static bool covered = false;
	bool full = D.autohide && fullscreen();
	for (unsigned i = 0; i < D.strips->len; i++) {
		GWin *s = g_ptr_array_index(D.strips, i);
		if (full) { gwin_hide(s); continue; }                 /* nothing drawn over the game */
		if (covered) { gwin_show(s); gwin_redraw(s); }
		gwin_raise(s);                                        /* keep the edge free */
	}
	covered = full;
	if (full && D.shown) hide();
	time_t t = time(NULL);
	struct tm lt;
	localtime_r(&t, &lt);
	if (lt.tm_min != D.last_minute) {
		D.last_minute = lt.tm_min;
		if (D.shown) gwin_redraw(D.win);
	}
	return G_SOURCE_CONTINUE;
}

/* ------------------------------------------------------------ clicks */
static const char *item_at(double x) {
	double xs[256];
	positions(D.items, xs);
	for (unsigned i = 0; i < D.items->len && i < 256; i++) {
		const char *k = g_ptr_array_index(D.items, i);
		if (xs[i] <= x && x < xs[i] + item_width(k)) return k;
	}
	return NULL;
}

static void activate(Window w) { client_message(w, "_NET_ACTIVE_WINDOW", 2, CurrentTime, 0, 0, 0); }

static void launch(const char *key) {
	if (!g_str_has_suffix(key, "quick.desktop") && !g_str_has_suffix(key, "apps.desktop")) {
		GArray *wins = windows();
		Bounce *b = malloc(sizeof *b);
		b->start = now(), b->before = (int)wins->len;
		g_array_free(wins, TRUE);
		g_hash_table_insert(D.bounce, g_strdup(key), b);
		animate();
	}
	launch_desktop(key + 4);
}

static void choose_window(const char *key);

/* nothing open: start it. Open: bring it to the front. In front already: one window goes away, several give a list */
static void clicked(const char *key) {
	Window w = front_window(key);
	if (!w) {
		if (key_is(key, "app:")) launch(key);
		return;
	}
	unsigned long n;
	long *a = prop32(G.root, "_NET_ACTIVE_WINDOW", &n);
	bool front = a && n && holds(key, (Window)a[0]);
	if (a) XFree(a);
	bool hidden = window_has(w, "_NET_WM_STATE", "_NET_WM_STATE_HIDDEN");
	if (hidden || !front) activate(w);
	else if (open_count(key) > 1) choose_window(key);
	else XIconifyWindow(G.d, w, G.screen);
	XFlush(G.d);
}

static void close_window(Window w) { client_message(w, "_NET_CLOSE_WINDOW", CurrentTime, 2, 0, 0, 0); }

/* the real process behind a window, asked from the X server: sandboxed apps do not tell the truth */
static pid_t window_pid(Window w) {
	xcb_connection_t *c = XGetXCBConnection(G.d);
	xcb_res_client_id_spec_t spec = {(uint32_t)w, XCB_RES_CLIENT_ID_MASK_LOCAL_CLIENT_PID};
	xcb_res_query_client_ids_reply_t *r =
	    xcb_res_query_client_ids_reply(c, xcb_res_query_client_ids(c, 1, &spec), NULL);
	pid_t pid = 0;
	if (r) {
		xcb_res_client_id_value_iterator_t it = xcb_res_query_client_ids_ids_iterator(r);
		if (it.rem && xcb_res_client_id_value_value_length(it.data) >= 1)
			pid = (pid_t)*xcb_res_client_id_value_value(it.data);
		free(r);
	}
	return pid;
}

/* ------------------------------------------------------------ right-click menu */
static void act_min(void *w) { XIconifyWindow(G.d, (Window)(long)w, G.screen); XFlush(G.d); }
static void act_close(void *w) { close_window((Window)(long)w); }
static void act_max(void *w) {
	activate((Window)(long)w);
	client_message((Window)(long)w, "_NET_WM_STATE", 1, A("_NET_WM_STATE_MAXIMIZED_VERT"), A("_NET_WM_STATE_MAXIMIZED_HORZ"), 2, 0);
}
static void act_unmax(void *w) {
	client_message((Window)(long)w, "_NET_WM_STATE", 0, A("_NET_WM_STATE_MAXIMIZED_VERT"), A("_NET_WM_STATE_MAXIMIZED_HORZ"), 2, 0);
}
static void act_kill(void *wp) {      /* an app that will not close; unsaved work in it is lost */
	Window w = (Window)(long)wp;
	pid_t pid = window_pid(w);
	char p[64];
	snprintf(p, sizeof p, "/proc/%d/comm", pid);
	char *name = pid > 1 ? slurp(p) : g_strdup("");
	g_strstrip(name);
	if (*name && strcmp(name, "Xorg") && strcmp(name, "X") && strcmp(name, "jwm") && strcmp(name, "lightdm") &&
	    pid != getpid())
		kill(pid, SIGKILL);
	else
		XKillClient(G.d, w);
	XFlush(G.d);
	g_free(name);
}

static void pin(const char *path, bool keep) {
	char *text = slurp(D.conf);
	char **lines = g_strsplit(text, "\n", -1);
	GString *out = g_string_new(NULL);
	int n = (int)g_strv_length(lines), last = -1;
	for (int i = 0; i < n; i++)
		if (g_str_has_prefix(lines[i], "launcher_item_app")) last = i;
	if (last < 0) last = n - 1;
	for (int i = 0; i < n; i++) {
		bool drop = false;
		if (!keep && g_str_has_prefix(lines[i], "launcher_item_app")) {
			char *v = strchr(lines[i], '=');
			if (v) {
				char *val = g_strstrip(g_strdup(v + 1));
				drop = !strcmp(val, path);
				g_free(val);
			}
		}
		if (!drop) {
			g_string_append(out, lines[i]);
			if (i < n - 1) g_string_append_c(out, '\n');
		}
		if (keep && i == last) g_string_append_printf(out, "%slauncher_item_app = %s%s", i < n - 1 ? "" : "\n", path, i < n - 1 ? "\n" : "");
	}
	g_file_set_contents(D.conf, out->str, -1, NULL);
	g_string_free(out, TRUE);
	g_strfreev(lines);
	g_free(text);
	load_conf();
	refresh();
}

static void act_pin(void *p) { pin(p, true); }
static void act_unpin(void *p) { pin(p, false); }
static void act_run(void *cmd) {
	const char *argv[] = {"sh", "-c", cmd, NULL};
	spawn(argv);
}
static gboolean menu_gone(gpointer u) { (void)u; D.menu = false; return G_SOURCE_REMOVE; }
static void menu_closed(void *u) { (void)u; g_timeout_add(200, menu_gone, NULL); }

typedef struct { char *name, *path; } App;
static gint by_name(gconstpointer a, gconstpointer b) {
	char *x = g_utf8_casefold((*(App **)a)->name, -1), *y = g_utf8_casefold((*(App **)b)->name, -1);
	int r = g_utf8_collate(x, y);
	g_free(x), g_free(y);
	return r;
}

/* every app with a menu entry that is not pinned already */
static GPtrArray *unpinned_apps(void) {
	GPtrArray *out = g_ptr_array_new();
	GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	char dirs[5][600];
	snprintf(dirs[0], 600, "%s/.local/share/applications", G.home);
	snprintf(dirs[1], 600, "%s/.local/share/flatpak/exports/share/applications", G.home);
	snprintf(dirs[2], 600, "/var/lib/flatpak/exports/share/applications");
	snprintf(dirs[3], 600, "/usr/local/share/applications");
	snprintf(dirs[4], 600, "/usr/share/applications");
	for (int d = 0; d < 5; d++) {
		GDir *dir = g_dir_open(dirs[d], 0, NULL);
		const char *f;
		while (dir && (f = g_dir_read_name(dir))) {
			if (!g_str_has_suffix(f, ".desktop") || g_hash_table_contains(seen, f)) continue;
			g_hash_table_add(seen, g_strdup(f));
			char *path = g_build_filename(dirs[d], f, NULL);
			char *nd = desktop_get(path, "NoDisplay"), *hid = desktop_get(path, "Hidden"), *name = desktop_get(path, "Name");
			char *type = desktop_get(path, "Type");
			bool show_it = name && (!nd || strcmp(nd, "true")) && (!hid || strcmp(hid, "true")) && (!type || !strcmp(type, "Application"));
			for (unsigned i = 0; show_it && i < D.apps->len; i++)
				if (!strcmp(g_ptr_array_index(D.apps, i), path)) show_it = false;
			if (show_it) {
				App *a = malloc(sizeof *a);
				a->name = name, a->path = path;
				name = NULL, path = NULL;
				g_ptr_array_add(out, a);
			}
			g_free(nd), g_free(hid), g_free(name), g_free(path), g_free(type);
		}
		if (dir) g_dir_close(dir);
	}
	g_hash_table_destroy(seen);
	g_ptr_array_sort(out, by_name);
	return out;
}

static void act_front(void *w) { activate((Window)(long)w); XFlush(G.d); }
static void act_new(void *key) { launch(key); }
static void act_close_all(void *key) {
	GArray *g = group(key);
	for (unsigned i = 0; g && i < g->len; i++) close_window((Window)g_array_index(g, long, i));
	XFlush(G.d);
}

/* the open windows of an app, by title */
static void list_windows(GlassMenu *m, const char *key) {
	GArray *g = group(key);
	for (unsigned i = 0; g && i < g->len && i < 20; i++) {
		long w = g_array_index(g, long, i);
		char *t = window_title((Window)w), *cut = g_utf8_strlen(t, -1) > 46 ? g_utf8_substring(t, 0, 45) : NULL;
		char *label = cut ? g_strdup_printf("%s…", cut) : g_strdup(*t ? t : "Window");
		gmenu_add(m, label, act_front, (void *)w, NULL);
		g_free(label), g_free(cut), g_free(t);
	}
}

static void choose_window(const char *key) {
	GlassMenu *m = gmenu_new();
	list_windows(m, key);
	D.menu = true;
	Mon *g = &D.monitor;
	gmenu_popup(m, g->x + (g->w - D.width) / 2 + (int)position_of(key), g->y + g->h - HEIGHT - 12, menu_closed, NULL);
}

static void open_menu(const char *key, int x, int y) {
	GlassMenu *m = gmenu_new();
	int n = open_count(key);
	if (n > 1) {
		list_windows(m, key);
		gmenu_separator(m);
	}
	if (n && key_is(key, "app:")) gmenu_add(m, "New window", act_new, g_strdup(key), g_free);
	if (n > 1) gmenu_add(m, "Close all windows", act_close_all, g_strdup(key), g_free);
	if (n) {
		long w = (long)front_window(key);
		bool big = window_has((Window)w, "_NET_WM_STATE", "_NET_WM_STATE_MAXIMIZED_VERT");
		if (n == 1) gmenu_add(m, "Minimize", act_min, (void *)w, NULL);
		if (n == 1) gmenu_add(m, big ? "Restore size" : "Maximize", big ? act_unmax : act_max, (void *)w, NULL);
		if (n == 1) gmenu_add(m, "Close window", act_close, (void *)w, NULL);
		gmenu_add(m, "Force quit (kill)", act_kill, (void *)w, NULL);
		if (key_is(key, "win:")) gmenu_separator(m);
	}
	if (key && key_is(key, "app:")) gmenu_add(m, "Remove from dock", act_unpin, g_strdup(key + 4), g_free);
	GlassMenu *more = gmenu_submenu(m, "Add an app");
	GPtrArray *apps = unpinned_apps();
	for (unsigned i = 0; i < apps->len; i++) {
		App *a = g_ptr_array_index(apps, i);
		gmenu_add(more, a->name, act_pin, a->path, g_free);
		g_free(a->name);
		free(a);
	}
	g_ptr_array_free(apps, TRUE);
	gmenu_add(m, "Task Manager", act_run, "mate-system-monitor", NULL);
	char *settings = g_strdup_printf("'%s/.local/bin/nival-settings'", G.home);
	gmenu_add(m, "Dock settings", act_run, settings, g_free);
	D.menu = true;
	gmenu_popup(m, x, y, menu_closed, NULL);
}

static gboolean on_run_dir(gint fd, GIOCondition c, gpointer u) {
	(void)c, (void)u;
	char buf[4096] __attribute__((aligned(8)));
	ssize_t n = read(fd, buf, sizeof buf);
	for (char *p = buf; n > 0 && p < buf + n;) {
		struct inotify_event *ev = (struct inotify_event *)p;
		if (ev->len) {
			if (!strcmp(ev->name, "nival-apps.toggle") && (ev->mask & IN_CLOSE_WRITE)) appmenu_toggle();
			if (!strcmp(ev->name, "nival-apps.open") && (ev->mask & (IN_CREATE | IN_MOVED_TO)) && D.autohide && !D.shown) {
				Mon m = monitor_of_mouse();
				show(&m);
			}
		}
		p += sizeof *ev + ev->len;
	}
	return G_SOURCE_CONTINUE;
}

/* ------------------------------------------------------------ animation */
static gboolean step(gpointer u);

static void animate(void) {
	if (!D.anim) {
		D.last = now();
		D.anim = g_timeout_add(frame_ms(), step, NULL);
	}
}

static gboolean step(gpointer u) {
	(void)u;
	double t = now(), ease = 1 - exp(-(t - D.last) * 18);
	D.last = t;
	double xs[256];
	positions(D.items, xs);
	bool busy = D.dragging || g_hash_table_size(D.bounce);
	for (unsigned i = 0; i < D.items->len && i < 256; i++) {
		const char *k = g_ptr_array_index(D.items, i);
		if (!strcmp(k, "clock")) {        /* the clock has no entry; keep its place in one anyway */
		}
		Entry *e = entry(k);
		if (!e->placed) e->at = xs[i], e->placed = true;
		e->prev = e->at;
		if (e->born && t - e->born < POP) busy = true;
		if (D.dragging && !strcmp(k, D.drag_key)) {
			double goal = fmax(2, fmin(D.width - item_width(k) - 2, D.drag_x - D.drag_offset));
			e->at += (goal - e->at) * fmin(1, ease * 2.2);
			g_free(D.lifted);
			D.lifted = g_strdup(k);
		} else {
			e->at += (xs[i] - e->at) * ease;
			busy = busy || fabs(xs[i] - e->at) > 0.5;
		}
	}
	D.lift += ((D.dragging ? 1 : 0) - D.lift) * ease;
	double wanted = D.inside && !D.dragging ? 1 : 0;
	D.zoom += (wanted - D.zoom) * ease;
	busy = busy || D.lift > 0.02 || fabs(wanted - D.zoom) > 0.02;
	if (!busy) {
		for (unsigned i = 0; i < D.items->len && i < 256; i++) {
			Entry *e = entry(g_ptr_array_index(D.items, i));
			e->at = e->prev = xs[i];
		}
		D.lift = 0;
		D.anim = 0;
		gwin_redraw(D.win);
		return G_SOURCE_REMOVE;
	}
	gwin_redraw(D.win);
	return G_SOURCE_CONTINUE;
}

/* ------------------------------------------------------------ drawing */
static void add_bubble(int cx, int cy, int r) {
	D.bubbles = realloc(D.bubbles, sizeof(XRectangle) * (size_t)(D.nbubbles + 1) * 3);
	/* kept as circles here (x, y, r) and turned into rows in outline() */
	XRectangle *b = &D.bubbles[D.nbubbles++];
	b->x = (short)cx, b->y = (short)cy, b->width = (unsigned short)r, b->height = 0;
}

/* cut the window to the glass and the icon bubbles, so only they get blurred */
static void outline(void) {
	char key[4096];
	int len = snprintf(key, sizeof key, "%d", D.width);
	for (int i = 0; i < D.nbubbles && len < (int)sizeof key - 40; i++)
		len += snprintf(key + len, sizeof key - (size_t)len, ",%d:%d:%d", D.bubbles[i].x, D.bubbles[i].y, D.bubbles[i].width);
	if (!strcmp(key, D.outlined)) return;
	snprintf(D.outlined, sizeof D.outlined, "%s", key);
	GArray *rows = g_array_new(FALSE, FALSE, sizeof(XRectangle));
	double r = HEIGHT / 2.0;
	for (int row = 0; row < HEIGHT; row++) {
		double d = fmin(row + 0.5, HEIGHT - row - 0.5);
		int inset = d < r ? (int)(r - sqrt(fmax(0.0, r * r - (r - d) * (r - d)))) : 0;
		XRectangle x = {(short)inset, (short)(LIFT + row), (unsigned short)MAX(1, D.width - 2 * inset), 1};
		g_array_append_val(rows, x);
	}
	for (int i = 0; i < D.nbubbles; i++) {
		double cx = D.bubbles[i].x, cy = D.bubbles[i].y, radius = D.bubbles[i].width;
		for (int row = MAX(0, (int)(cy - radius)); row < MIN(LIFT, (int)(cy + radius) + 1); row++) {
			double half = sqrt(fmax(0.0, radius * radius - (row + 0.5 - cy) * (row + 0.5 - cy)));
			if (half >= 1) {
				XRectangle x = {(short)(cx - half), (short)row, (unsigned short)(2 * half), 1};
				g_array_append_val(rows, x);
			}
		}
	}
	gwin_shape_rects(D.win, (XRectangle *)rows->data, (int)rows->len);
	g_array_free(rows, TRUE);
	input_shape();
}

static void draw_text_centered(cairo_t *cr, const char *font, const char *s, double alpha, double dy) {
	PangoLayout *l = text(cr, font, s);
	int tw, th;
	text_size(l, &tw, &th);
	cairo_move_to(cr, -tw / 2.0, dy - th / 2.0);
	cairo_set_source_rgba(cr, 1, 1, 1, alpha);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
}

/* 0.4 to 1 with a small overshoot, in POP seconds */
static double pop_in(double t) {
	double p = fmin(t / POP, 1) - 1;
	return 0.4 + 0.6 * (1 + 2.2 * p * p * p + 1.2 * p * p);
}

static void draw_item(cairo_t *cr, const char *key, double x, double top, double lift, Window active, bool record) {
	int width = item_width(key);
	double cx = x + width / 2.0, cy = top + HEIGHT / 2.0 - 14 * lift;
	Bounce *b = g_hash_table_lookup(D.bounce, key);
	if (b) cy -= fabs(sin((now() - b->start) * 5)) * 14;
	double near = 0;
	if (D.zoom > 0.01 && lift == 0) {
		double away = cx - D.mouse_x;
		if (fabs(away) < 150 * D.scale && strcmp(key, "clock")) {
			double c = cos(away / (150 * D.scale) * M_PI / 2);
			near = D.zoom * c * c;
		}
		cx += D.zoom * 10 * D.scale * sin(fmax(-1, fmin(1, away / (120 * D.scale))) * M_PI / 2);   /* neighbours make room */
		cy -= 9 * near;
	}
	double grow = 1 + 0.22 * lift + 0.30 * near;
	Entry *self = g_hash_table_lookup(D.entries, key);
	if (self && self->born) grow *= pop_in(now() - self->born);
	cairo_save(cr);
	cairo_translate(cr, cx, cy);
	cairo_scale(cr, grow, grow);
	if (strcmp(key, "clock") && record) {
		double reach = D.size / 2.0 + (lift > 0.02 ? 15 : 9);
		add_bubble((int)lround(cx), (int)lround(cy), (int)lround(reach * grow));
	}
	if (lift > 0.02) {
		cairo_pattern_t *glow = cairo_pattern_create_radial(0, 0, 10, 0, 0, 34);
		cairo_pattern_add_color_stop_rgba(glow, 0, 1, 1, 1, 0.34 * lift);
		cairo_pattern_add_color_stop_rgba(glow, 1, 1, 1, 1, 0);
		cairo_set_source(cr, glow);
		cairo_arc(cr, 0, 0, 34, 0, 2 * M_PI);
		cairo_fill(cr);
		cairo_pattern_destroy(glow);
	}
	if (!strcmp(key, "clock")) {
		char a[64], d[64], f[64];
		time_t t = time(NULL);
		struct tm lt;
		localtime_r(&t, &lt);
		strftime(a, sizeof a, D.time_format, &lt);
		if (a[0] == '0' && g_str_has_prefix(D.time_format, "%I")) memmove(a, a + 1, strlen(a));       /* 2:15, not 02:15 */
		strftime(d, sizeof d, "%m/%d/%Y", &lt);
		snprintf(f, sizeof f, "Inter Bold %.1f", 14.5 * D.scale);
		draw_text_centered(cr, f, a, 1.0, -12 * D.scale);
		snprintf(f, sizeof f, "Inter %.1f", 12 * D.scale);
		draw_text_centered(cr, f, d, 0.78, 12 * D.scale);
	} else {
		bool window = key_is(key, "win:");
		int count = open_count(key);
		Entry *e = g_hash_table_lookup(D.entries, key);
		double radius = D.size / 2.0 + 4;
		bool on = count && active && holds(key, active);
		if (window) {
			cairo_arc(cr, 0, 0, radius, 0, 2 * M_PI);
			cairo_set_source_rgba(cr, 1, 1, 1, on ? 0.20 : 0.06);
			cairo_fill_preserve(cr);
			double st[] = {0, on ? 0.85 : 0.45, 0.45, 0.10, 1, on ? 0.55 : 0.25};
			rim(cr, -radius, -radius, radius, radius, st, 3, 1.2);
		}
		if (e && e->icon) {
			cairo_save(cr);
			cairo_scale(cr, 1 / BIG, 1 / BIG);
			cairo_set_source_surface(cr, e->icon, -cairo_image_surface_get_width(e->icon) / 2.0,
			                         -cairo_image_surface_get_height(e->icon) / 2.0);
			cairo_paint(cr);
			cairo_restore(cr);
		}
		int dots = MIN(count, 4);       /* a dot for every open window, the first one long while the app is in front */
		double wide = dots * 4 + (dots - 1) * 4 + (on ? 8 : 0), at = -wide / 2;
		for (int i = 0; i < dots; i++) {
			double len = on && !i ? 12 : 4;
			rounded(cr, at, radius + 1.5, len, 3.5, 1.75);
			at += len + 4;
		}
		if (dots) {
			cairo_set_source_rgba(cr, 1, 1, 1, 0.9);
			cairo_fill(cr);
		}
	}
	cairo_restore(cr);
}

static void draw_one(cairo_t *cr, const char *k, double tx, double top, double lift, Window active) {
	Entry *e = g_hash_table_lookup(D.entries, k);
	double x = e && e->placed ? e->at : tx;
	double speed = e && e->placed ? x - e->prev : 0;
	if (fabs(speed) > 1.5) {          /* motion blur: fading copies trail behind */
		for (int i = 5; i > 0; i--) {
			cairo_push_group(cr);
			draw_item(cr, k, x - speed * i * 0.55, top, lift, active, false);
			cairo_pop_group_to_source(cr);
			cairo_paint_with_alpha(cr, 0.22 * (1 - i / 6.0));
		}
	}
	draw_item(cr, k, x, top, lift, active, true);
}

static void draw(GWin *w, cairo_t *cr) {
	(void)w;
	D.nbubbles = 0;
	glass_clear(cr);
	double top = LIFT;
	rounded(cr, 0.5, top + 0.5, D.width - 1, HEIGHT - 1, HEIGHT / 2.0);
	cairo_set_source_rgba(cr, 0, 0, 0, 0.62);
	cairo_fill_preserve(cr);
	double st[] = {0, 0.55, 0.3, 0.14, 0.8, 0.08, 1, 0.34};
	rim(cr, 0, top, 0, top + HEIGHT, st, 4, 1.0);
	double xs[256];
	positions(D.items, xs);
	const char *held = D.lift > 0.02 ? D.lifted : NULL;
	int held_i = -1;
	for (unsigned i = 0; held && i < D.items->len; i++)
		if (!strcmp(g_ptr_array_index(D.items, i), held)) held_i = (int)i;
	if (held_i >= 0) {        /* the empty glass slot it will drop into */
		rounded(cr, xs[held_i] + 3, top + 7, item_width(held) - 6, HEIGHT - 14, 22);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.13 * D.lift);
		cairo_fill(cr);
	}
	const char *previous = "";
	for (unsigned i = 0; i < D.items->len && i < 256; i++) {
		const char *k = g_ptr_array_index(D.items, i);
		if ((key_is(previous, "app:") && key_is(k, "win:")) || (key_is(previous, "win:") && key_is(k, "app:"))) {
			rounded(cr, xs[i] - GAP / 2.0 - 1, top + 14, 2, HEIGHT - 28, 1);
			cairo_set_source_rgba(cr, 1, 1, 1, 0.45);
			cairo_fill(cr);
		}
		previous = k;
	}
	unsigned long n;
	long *a = prop32(G.root, "_NET_ACTIVE_WINDOW", &n);
	Window active = a && n ? (Window)a[0] : 0;
	if (a) XFree(a);
	for (unsigned i = 0; i < D.items->len && i < 256; i++)
		if ((int)i != held_i) draw_one(cr, g_ptr_array_index(D.items, i), xs[i], top, 0, active);
	if (held_i >= 0) draw_one(cr, held, xs[held_i], top, D.lift, active);
	outline();
}

/* ------------------------------------------------------------ names above the dock */
static void name_of(const char *key, char *out, size_t n) {
	if (!strcmp(key, "clock")) {
		time_t t = time(NULL);
		struct tm lt;
		localtime_r(&t, &lt);
		strftime(out, n, "%A, %B %-d", &lt);
	} else if (key_is(key, "win:")) {
		char *t = window_title(front_window(key));
		if (open_count(key) > 1) {
			char *c = window_class(front_window(key));
			g_free(t);
			t = g_strdup_printf("%s  ·  %d windows", c, open_count(key));
			g_free(c);
		}
		if (g_utf8_strlen(t, -1) > 46) {
			char *cut = g_utf8_substring(t, 0, 46);
			snprintf(out, n, "%s…", cut);
			g_free(cut);
		} else {
			snprintf(out, n, "%s", t);
		}
		g_free(t);
	} else {
		const char *base = strrchr(key, '/') ? strrchr(key, '/') + 1 : key;
		if (!strcmp(base, "apps.desktop")) snprintf(out, n, "All apps");
		else if (!strcmp(base, "quick.desktop")) snprintf(out, n, "Quick settings");
		else {
			char *name = desktop_get(key + 4, "Name");
			if (open_count(key) > 1) snprintf(out, n, "%s  ·  %d windows", name ? name : "", open_count(key));
			else snprintf(out, n, "%s", name ? name : "");
			g_free(name);
		}
	}
}

static gboolean tag_step(gpointer u) {
	(void)u;
	double old_x = D.tag_x, old_a = D.tag_alpha;
	double f = frame_ms() / 16.0;        /* same speed on every screen: the numbers below are for 60 Hz */
	D.tag_x += (D.tag_goal - D.tag_x) * (1 - pow(1 - 0.24, f));
	D.tag_alpha += ((D.tag_on ? 1.0 : 0.0) - D.tag_alpha) * (1 - pow(1 - (D.tag_on ? 0.20 : 0.28), f));
	D.tag_vx = (D.tag_x - old_x) / f, D.tag_vy = (D.tag_alpha - old_a) * 12 / f;
	gwin_redraw(D.tag);
	if (fabs(D.tag_goal - D.tag_x) < 0.4 && fabs(D.tag_alpha - (D.tag_on ? 1 : 0)) < 0.02) {
		D.tag_x = D.tag_goal, D.tag_alpha = D.tag_on ? 1 : 0;
		D.tag_vx = D.tag_vy = 0;
		D.tag_anim = 0;
		if (!D.tag_on) gwin_hide(D.tag);
		else gwin_redraw(D.tag);
		return G_SOURCE_REMOVE;
	}
	return G_SOURCE_CONTINUE;
}

static void label_for(const char *key) {
	if (!key || D.dragging || D.menu || !D.shown || !contains(D.items, key)) {
		D.tag_on = false;
	} else {
		double goal = 130 + position_of(key) + item_width(key) / 2.0;
		if (D.tag_alpha < 0.05) {
			D.tag_x = goal, D.tag_alpha = 0;
			/* just above the grown icon, where the dock comes to rest: it may still be sliding up */
			gwin_move_resize(D.tag, D.win->x - 130, D.monitor.y + D.monitor.h - HEIGHT - 8 - (int)(11 * D.scale) - 50, D.width + 260, 70);
			gwin_show(D.tag);
			gwin_input_rects(D.tag, NULL, 0);     /* clicks go through */
		}
		name_of(key, D.tag_text, sizeof D.tag_text);
		D.tag_goal = goal, D.tag_on = true;
		gwin_raise(D.tag);
	}
	if (!D.tag_anim) D.tag_anim = g_timeout_add(frame_ms(), tag_step, NULL);
}

static void draw_tag(GWin *w, cairo_t *cr) {
	(void)w;
	glass_clear(cr);
	char font[64];
	snprintf(font, sizeof font, "Inter Bold %.1f", 12.5 * D.scale);
	PangoLayout *l = text(cr, font, D.tag_text);
	int tw, th;
	text_size(l, &tw, &th);
	double width = tw + 34, h = 36, a = D.tag_alpha;
	double y = 14 + (1 - a) * 14;                     /* rises into place */
	bool moving = hypot(D.tag_vx, D.tag_vy) > 0.8;
	for (int i = moving ? 7 : 0; i >= 0; i--) {       /* motion blur: fading copies trail behind */
		double alpha = i ? a * 0.16 * (1 - i / 8.0) : a;
		double x = D.tag_x - D.tag_vx * i * 0.6 - width / 2, top = y + D.tag_vy * i * 0.9;
		cairo_push_group(cr);
		rounded(cr, x + 0.5, top + 0.5, width - 1, h - 1, h / 2);
		cairo_set_source_rgba(cr, 0.02, 0.02, 0.03, 0.86);
		cairo_fill_preserve(cr);
		double st[] = {0, 0.62, 0.45, 0.14, 1, 0.34};
		rim(cr, x, top, x, top + h, st, 3, 1.0);
		cairo_move_to(cr, x + 15, top + (h - th) / 2);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.96);
		pango_cairo_show_layout(cr, l);
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, alpha);
	}
	g_object_unref(l);
}

/* ------------------------------------------------------------ window previews */
static void preview_ready(GPid pid, gint status, gpointer u) {
	char *key = u;
	g_spawn_close_pid(pid);
	(void)status;
	if (!D.hover || strcmp(D.hover, key) || D.dragging || D.menu || !D.shown) { g_free(key); return; }
	Window w = front_window(key);
	if (!w) { g_free(key); return; }
	char path[700], tmp[720];
	snprintf(path, sizeof path, "%s/nival-preview-%lu.png", G.run, w);
	snprintf(tmp, sizeof tmp, "%s.new.png", path);
	if (exists_file(tmp)) rename(tmp, path);    /* minimized windows cannot be captured: the last picture is kept */
	cairo_surface_t *raw = cairo_image_surface_create_from_png(path);
	if (cairo_surface_status(raw) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(raw); g_free(key); return; }
	char wp[700];
	snprintf(wp, sizeof wp, "%s/preview-width", D.modern);
	char *ws = slurp(wp);
	int maxw = atoi(ws) > 0 ? atoi(ws) : 280;
	g_free(ws);
	int sw = cairo_image_surface_get_width(raw), sh = cairo_image_surface_get_height(raw);
	double k = fmin((double)maxw / sw, 240.0 / sh);
	int pw0 = MAX(1, (int)(sw * k)), ph0 = MAX(1, (int)(sh * k));
	if (D.shot) cairo_surface_destroy(D.shot);
	D.shot = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, pw0, ph0);
	cairo_t *cr = cairo_create(D.shot);
	cairo_scale(cr, k, k);
	cairo_set_source_surface(cr, raw, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_destroy(raw);
	char *t = window_title(w);
	char *cut = g_utf8_substring(t, 0, MIN(42, g_utf8_strlen(t, -1)));
	if (open_count(key) > 1) snprintf(D.shot_title, sizeof D.shot_title, "%.90s  (%d open)", cut, open_count(key));
	else snprintf(D.shot_title, sizeof D.shot_title, "%s", cut);
	g_free(cut), g_free(t);
	int pw = MAX(pw0, 180) + 16, ph = ph0 + 40;
	Mon *g = &D.monitor;
	double centre = g->x + (g->w - D.width) / 2 + position_of(key) + item_width(key) / 2.0;
	label_for(NULL);                 /* the preview carries the title itself */
	int px = (int)fmax(g->x + 4, fmin(g->x + g->w - pw - 4, centre - pw / 2.0));
	gwin_move_resize(D.preview, px, g->y + g->h - HEIGHT - 16 - ph, pw, ph);
	gwin_show(D.preview);
	gwin_input_rects(D.preview, NULL, 0);
	gwin_redraw(D.preview);
	g_free(key);
}

static gboolean show_preview(gpointer u) {
	char *key = u;
	D.preview_timer = 0;
	if (!D.hover || strcmp(D.hover, key) || D.dragging || D.menu || !D.shown) { g_free(key); return G_SOURCE_REMOVE; }
	char tmp[720], id[32];
	snprintf(tmp, sizeof tmp, "%s/nival-preview-%lu.png.new.png", G.run, front_window(key));
	snprintf(id, sizeof id, "%lu", front_window(key));
	const char *argv[] = {"maim", "-u", "-i", id, tmp, NULL};
	GPid pid;
	if (g_spawn_async(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD |
	                  G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &pid, NULL))
		g_child_watch_add(pid, preview_ready, key);
	else
		g_free(key);
	return G_SOURCE_REMOVE;
}

static void draw_preview(GWin *w, cairo_t *cr) {
	glass_clear(cr);
	if (!D.shot) return;
	rounded(cr, 0.5, 0.5, w->w - 1, w->h - 1, 18);
	cairo_set_source_rgba(cr, 0, 0, 0, 0.78);
	cairo_fill_preserve(cr);
	double st[] = {0, 0.6, 0.4, 0.1, 1, 0.3};
	rim(cr, 0, 0, w->w, w->h, st, 3, 1.0);
	int pw = cairo_image_surface_get_width(D.shot), ph = cairo_image_surface_get_height(D.shot);
	double left = (w->w - pw) / 2.0;
	cairo_save(cr);
	rounded(cr, left, 8, pw, ph, 12);
	cairo_clip(cr);
	cairo_set_source_surface(cr, D.shot, left, 8);
	cairo_paint(cr);
	cairo_restore(cr);
	PangoLayout *l = text(cr, "Inter 9", D.shot_title);
	pango_layout_set_width(l, (w->w - 16) * PANGO_SCALE);
	pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
	pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
	cairo_move_to(cr, 8, ph + 15);
	cairo_set_source_rgba(cr, 1, 1, 1, 0.9);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
}

static void hovering(const char *key) {
	if ((!key && !D.hover) || (key && D.hover && !strcmp(key, D.hover))) return;
	g_free(D.hover);
	D.hover = key ? g_strdup(key) : NULL;
	gwin_hide(D.preview);
	label_for(key);
	char np[700];
	snprintf(np, sizeof np, "%s/no-preview", D.modern);
	if (D.preview_timer) { g_source_remove(D.preview_timer); D.preview_timer = 0; }
	if (open_count(key) && !exists_file(np)) D.preview_timer = g_timeout_add(450, show_preview, g_strdup(key));
}

/* ------------------------------------------------------------ mouse on the dock */
static void dock_event(GWin *w, XEvent *e) {
	(void)w;
	switch (e->type) {
	case ButtonPress: {
		gwin_hide(D.preview);
		label_for(NULL);
		const char *key = item_at(e->xbutton.x);
		if (e->xbutton.button == 3) open_menu(key, e->xbutton.x_root, e->xbutton.y_root);
		else if (e->xbutton.button == 1 && key) {
			D.pressing = true;
			g_free(D.press_key);
			D.press_key = g_strdup(key);
			D.press_x = e->xbutton.x, D.press_y = e->xbutton.y;
			D.press_offset = e->xbutton.x - position_of(key);
		} else if (e->xbutton.button == 2 && key) {        /* middle click: another window of a pinned app; closes the others */
			if (key_is(key, "app:")) launch(key);
			else close_window(front_window(key));
		}
		break;
	}
	case MotionNotify: {
		D.away_since = -1;
		D.inside = e->xmotion.y >= LIFT, D.mouse_x = e->xmotion.x;
		animate();
		if (D.pressing && !D.dragging && fabs(e->xmotion.x - D.press_x) + fabs(e->xmotion.y - D.press_y) > 6) {
			D.dragging = true;
			g_free(D.drag_key);
			D.drag_key = g_strdup(D.press_key);
			D.drag_offset = D.press_offset;
			if (D.drag_items) g_ptr_array_unref(D.drag_items);
			D.drag_items = g_ptr_array_new_with_free_func(g_free);
			for (unsigned i = 0; i < D.items->len; i++) g_ptr_array_add(D.drag_items, g_strdup(g_ptr_array_index(D.items, i)));
			input_shape();
		}
		if (D.dragging) {
			D.drag_x = e->xmotion.x;
			int width = item_width(D.drag_key);
			double middle = e->xmotion.x - D.drag_offset + width / 2.0;
			GPtrArray *rest = g_ptr_array_new_with_free_func(g_free);
			for (unsigned i = 0; i < D.drag_items->len; i++)
				if (strcmp(g_ptr_array_index(D.drag_items, i), D.drag_key))
					g_ptr_array_add(rest, g_strdup(g_ptr_array_index(D.drag_items, i)));
			/* it goes in front of the first item whose middle is past the middle of the dragged one */
			unsigned at = rest->len;
			double left = PAD;
			for (unsigned i = 0; i < rest->len; i++) {
				int iw = item_width(g_ptr_array_index(rest, i));
				if (middle < left + (iw + width) / 2.0) { at = i; break; }
				left += iw;
			}
			g_ptr_array_insert(rest, (int)at, g_strdup(D.drag_key));
			g_ptr_array_unref(D.items);
			D.items = rest;
			if (positions(D.items, NULL) != D.width) arrange();
			animate();
		} else {
			hovering(e->xmotion.y >= LIFT ? item_at(e->xmotion.x) : NULL);
		}
		break;
	}
	case ButtonRelease: {
		if (e->xbutton.button != 1 || !D.pressing) break;
		D.pressing = false;
		if (D.dragging) {
			D.dragging = false;
			g_ptr_array_set_size(D.order, 0);    /* what is on screen is what gets kept */
			for (unsigned i = 0; i < D.items->len; i++) g_ptr_array_add(D.order, g_strdup(g_ptr_array_index(D.items, i)));
			save_order();
			input_shape();
			refresh();
			arrange();
		} else {
			const char *k = item_at(e->xbutton.x);
			if (k && !strcmp(k, D.press_key)) clicked(D.press_key);
		}
		break;
	}
	case LeaveNotify:
		if (e->xcrossing.mode != NotifyNormal) break;
		D.inside = false;
		animate();
		hovering(NULL);
		break;
	case EnterNotify:
		D.away_since = -1;
		break;
	}
}

/* ------------------------------------------------------------ X events on the whole screen */
static int rr_event;

void dock_root_event(XEvent *e) {
	if (e->type == PropertyNotify) {
		Atom a = e->xproperty.atom;
		if (a == A("_NET_CLIENT_LIST") || a == A("_NET_ACTIVE_WINDOW")) on_change();
	} else if (e->type == rr_event + RRScreenChangeNotify) {
		XRRUpdateConfiguration(e);
		g_timeout_add(600, screens, NULL);
		widgets_place();
	}
}

static void icons_changed(void) {
	GHashTableIter it;
	gpointer k, v;
	g_hash_table_iter_init(&it, D.entries);
	while (g_hash_table_iter_next(&it, &k, &v)) {
		Entry *e = v;
		if (e->stand_in && e->icon) { cairo_surface_destroy(e->icon); e->icon = NULL; }
		if (!e->icon) e->tried = false;
	}
	refresh();
	if (D.shown) gwin_redraw(D.win);
	notify_icons_changed();
	appmenu_icons_changed();
}

void dock_start(void) {
	snprintf(D.modern, sizeof D.modern, "%s/.config/modern", G.home);
	snprintf(D.conf, sizeof D.conf, "%s/plasma.tint2rc", D.modern);
	snprintf(D.state, sizeof D.state, "%s/nival-dock.json", D.modern);
	D.apps = g_ptr_array_new_with_free_func(g_free);
	D.items = g_ptr_array_new_with_free_func(g_free);
	D.order = g_ptr_array_new_with_free_func(g_free);
	D.entries = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, free_entry);
	D.groups = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, free_group);
	D.bounce = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, free);
	D.aimed = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
	D.strips = g_ptr_array_new();
	D.away_since = -1;
	D.last_minute = -1;
	D.width = 100;
	D.win = gwin_new("Nival dock", "nival-dock", "Nival-dock", "DOCK", true,
	                 ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask | EnterWindowMask);
	D.win->draw = draw;
	D.win->event = dock_event;
	D.tag = gwin_new("Nival label", "nival-dock", "Nival-dock", "DOCK", true, 0);
	D.tag->draw = draw_tag;
	D.preview = gwin_new("Nival preview", "nival-dock", "Nival-dock", "DOCK", true, 0);
	D.preview->draw = draw_preview;
	glass_icons_changed = icons_changed;
	load_order();
	load_conf();
	follow_time_zone();
	refresh();
	screens(NULL);
	XSelectInput(G.d, G.root, PropertyChangeMask);
	int rr_error;
	if (XRRQueryExtension(G.d, &rr_event, &rr_error)) XRRSelectInput(G.d, G.root, RRScreenChangeNotifyMask);
	int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (fd >= 0 && inotify_add_watch(fd, G.run, IN_CLOSE_WRITE | IN_CREATE | IN_MOVED_TO) >= 0)
		g_unix_fd_add(fd, G_IO_IN, on_run_dir, NULL);
	g_timeout_add(1000, tick, NULL);
}

const long *dock_recent(int *n) { *n = D.nrecent; return D.recent; }

GArray *dock_windows(void) { return windows(); }

cairo_surface_t *dock_icon(Window w) {
	for (unsigned i = 0; i < D.items->len; i++) {
		const char *k = g_ptr_array_index(D.items, i);
		if (!holds(k, w)) continue;
		Entry *e = g_hash_table_lookup(D.entries, k);
		return e ? e->icon : NULL;
	}
	return NULL;
}
