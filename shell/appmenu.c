/* The app grid in dark liquid glass. Type to search, Enter opens the first one (or the chosen one),
 * arrows move, right-click pins to the dock. Appears just above the dock on the screen the mouse is on. */
#include "glass.h"
#include "shell.h"
#include <X11/keysym.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SIZE 56
#define BORDER 28
#define CELL_W 112
#define CELL_H 104
#define ROW_GAP 10
#define SEARCH_W 340
#define SEARCH_H 40

typedef struct {
	char *name, *lower, *path, *icon_name;
	cairo_surface_t *icon;
	bool pinned;
} App;

static struct {
	GWin *win;
	GPtrArray *apps;            /* App*, pinned first then by name */
	GPtrArray *shown;           /* App* matching the search */
	GString *query;
	int columns, hover, chosen;
	double scroll, scroll_goal;
	char stamp[512];
	double shown_at;
	bool open, menu_up;
	XIC ic;
	double accent[3];
	guint anim;
	double caret_t;
	guint caret;
	char run_file[600];
} M;

/* ------------------------------------------------------------ the app list */
static char *pins_text(void) {
	char p[600];
	snprintf(p, sizeof p, "%s/.config/modern/plasma.tint2rc", G.home);
	return slurp(p);
}

static bool is_pinned(const char *text, const char *path) {
	const char *base = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
	char *copy = g_strdup(text);
	bool found = false;
	for (char *line = strtok(copy, "\n"); line && !found; line = strtok(NULL, "\n")) {
		if (!g_str_has_prefix(line, "launcher_item_app")) continue;
		char *v = strchr(line, '=');
		if (!v) continue;
		char *val = g_strstrip(g_strdup(v + 1));
		const char *vb = strrchr(val, '/') ? strrchr(val, '/') + 1 : val;
		found = !strcmp(vb, base);
		g_free(val);
	}
	g_free(copy);
	return found;
}

static void free_app(gpointer p) {
	App *a = p;
	g_free(a->name), g_free(a->lower), g_free(a->path), g_free(a->icon_name);
	if (a->icon) cairo_surface_destroy(a->icon);
	free(a);
}

static gint by_pin_then_name(gconstpointer x, gconstpointer y) {
	const App *a = *(App **)x, *b = *(App **)y;
	if (a->pinned != b->pinned) return a->pinned ? -1 : 1;
	return g_utf8_collate(a->lower, b->lower);
}

static bool shows(const char *path) {
	char *nd = desktop_get(path, "NoDisplay"), *hid = desktop_get(path, "Hidden"), *type = desktop_get(path, "Type");
	char *only = desktop_get(path, "OnlyShowIn"), *tryexec = desktop_get(path, "TryExec");
	bool ok = (!nd || strcmp(nd, "true")) && (!hid || strcmp(hid, "true")) && (!type || !strcmp(type, "Application")) &&
	          !only;
	if (ok && tryexec && *tryexec) {
		char *found = tryexec[0] == '/' ? (access(tryexec, X_OK) == 0 ? g_strdup(tryexec) : NULL)
		                                : g_find_program_in_path(tryexec);
		ok = found != NULL;
		g_free(found);
	}
	g_free(nd), g_free(hid), g_free(type), g_free(only), g_free(tryexec);
	return ok;
}

/* the dock keeps its own white bubbles; here each app shows its normal icon */
static char *icon_for(const char *path) {
	char *icon = desktop_get(path, "Icon");
	if (icon && strstr(icon, "/dock-icons/")) {
		const char *base = strrchr(path, '/') + 1;
		char original[600];
		snprintf(original, sizeof original, "/usr/share/applications/%s", base);
		if (access(original, F_OK) == 0) {
			char *other = desktop_get(original, "Icon");
			if (other) { g_free(icon); icon = other; }
		}
	}
	return icon ? icon : g_strdup("application-x-executable");
}

static void fill(void);

/* read the app list again only when something was installed, removed or pinned */
static void load(void) {
	char dirs[5][600];
	snprintf(dirs[0], 600, "%s/.config/modern/plasma.tint2rc", G.home);
	snprintf(dirs[1], 600, "/usr/share/applications");
	snprintf(dirs[2], 600, "%s/.local/share/applications", G.home);
	snprintf(dirs[3], 600, "%s/.local/share/flatpak/exports/share/applications", G.home);
	snprintf(dirs[4], 600, "/var/lib/flatpak/exports/share/applications");
	char stamp[512] = "";
	for (int i = 0; i < 5; i++) {
		struct stat st;
		if (stat(dirs[i], &st) == 0) {
			size_t n = strlen(stamp);
			snprintf(stamp + n, sizeof stamp - n, "%ld.%ld,", (long)st.st_mtim.tv_sec, st.st_mtim.tv_nsec);
		}
	}
	if (!strcmp(stamp, M.stamp) && M.apps) return;
	snprintf(M.stamp, sizeof M.stamp, "%s", stamp);
	if (M.apps) g_ptr_array_unref(M.apps);
	M.apps = g_ptr_array_new_with_free_func(free_app);
	char *pins = pins_text();
	GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	/* the user's own files win over the system's, like the menu always did */
	const int order[] = {2, 3, 4, 1};
	for (int k = 0; k < 4; k++) {
		GDir *dir = g_dir_open(dirs[order[k]], 0, NULL);
		const char *f;
		while (dir && (f = g_dir_read_name(dir))) {
			if (!g_str_has_suffix(f, ".desktop") || g_hash_table_contains(seen, f)) continue;
			g_hash_table_add(seen, g_strdup(f));
			char *path = g_build_filename(dirs[order[k]], f, NULL);
			char *name = desktop_get(path, "Name");
			if (name && shows(path)) {
				App *a = calloc(1, sizeof *a);
				a->name = name, a->path = path;
				a->lower = g_utf8_casefold(name, -1);
				a->icon_name = icon_for(path);
				a->pinned = is_pinned(pins, path);
				g_ptr_array_add(M.apps, a);
			} else {
				g_free(name), g_free(path);
			}
		}
		if (dir) g_dir_close(dir);
	}
	g_hash_table_destroy(seen);
	g_free(pins);
	g_ptr_array_sort(M.apps, by_pin_then_name);
}

static void fill(void) {
	if (!M.shown) M.shown = g_ptr_array_new();
	g_ptr_array_set_size(M.shown, 0);
	char *wanted = g_utf8_casefold(M.query->str, -1);
	for (unsigned i = 0; M.apps && i < M.apps->len; i++) {
		App *a = g_ptr_array_index(M.apps, i);
		if (strstr(a->lower, wanted)) g_ptr_array_add(M.shown, a);
	}
	g_free(wanted);
	M.chosen = M.shown->len ? 0 : -1;
	M.hover = -1;
	M.scroll = M.scroll_goal = 0;
}

/* ------------------------------------------------------------ layout */
static int grid_top(void) { return BORDER + SEARCH_H + 18; }
static int grid_h(void) { return M.win->h - grid_top() - BORDER; }
static int grid_left(void) { return (M.win->w - M.columns * CELL_W) / 2; }
static int content_h(void) {
	int rows = M.shown ? ((int)M.shown->len + M.columns - 1) / M.columns : 0;
	return rows * (CELL_H + ROW_GAP);
}

static void cell(int i, double *x, double *y) {
	*x = grid_left() + (i % M.columns) * CELL_W;
	*y = grid_top() + (i / M.columns) * (CELL_H + ROW_GAP) - M.scroll;
}

static int item_at(int x, int y) {
	if (y < grid_top() || y > grid_top() + grid_h()) return -1;
	for (unsigned i = 0; M.shown && i < M.shown->len; i++) {
		double cx, cy;
		cell((int)i, &cx, &cy);
		if (x >= cx && x < cx + CELL_W && y >= cy && y < cy + CELL_H) return (int)i;
	}
	return -1;
}

/* ------------------------------------------------------------ drawing */
static void paint_glass(cairo_t *cr, double w, double h) {
	glass_clear(cr);
	rounded(cr, 1, 1, w - 2, h - 2, 38);
	cairo_set_source_rgba(cr, 0, 0, 0, 0.62);
	cairo_fill_preserve(cr);
	const double glows[3][7] = {{0, 0, 0.55, 1, 1, 1, 0.09},
	                            {w, h, 0.65, M.accent[0], M.accent[1], M.accent[2], 0.10},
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
	cairo_pattern_t *r = cairo_pattern_create_linear(0, 0, w, h);
	const double st[5][2] = {{0, 0.85}, {0.2, 0.22}, {0.55, 0.08}, {0.82, 0.18}, {1, 0.60}};
	for (int i = 0; i < 5; i++) cairo_pattern_add_color_stop_rgba(r, st[i][0], 1, 1, 1, st[i][1]);
	cairo_set_source(cr, r);
	rounded(cr, 1, 1, w - 2, h - 2, 38);
	cairo_set_line_width(cr, 1.6);
	cairo_stroke(cr);
	rounded(cr, 4, 4, w - 8, h - 8, 35);
	cairo_set_line_width(cr, 0.6);
	cairo_stroke(cr);
	cairo_pattern_destroy(r);
}

/* a glass pill like the Settings text boxes: faint fill, light caught on the top-left and bottom-right */
static void glass_pill(cairo_t *cr, double x, double y, double w, double h) {
	rounded(cr, x, y, w, h, h / 2);
	cairo_set_source_rgba(cr, 0, 0, 0, 0.34);
	cairo_fill_preserve(cr);
	cairo_pattern_t *g = cairo_pattern_create_linear(x, y, x + w * 0.5, y + h * 1.6);
	cairo_pattern_add_color_stop_rgba(g, 0, 1, 1, 1, 0.11);
	cairo_pattern_add_color_stop_rgba(g, 0.38, 1, 1, 1, 0.015);
	cairo_pattern_add_color_stop_rgba(g, 0.7, 1, 1, 1, 0);
	cairo_pattern_add_color_stop_rgba(g, 1, 1, 1, 1, 0.07);
	cairo_set_source(cr, g);
	cairo_fill(cr);
	cairo_pattern_destroy(g);
	double st[] = {0, 0.30, 0.5, 0.06, 1, 0.14};
	rounded(cr, x + 0.5, y + 0.5, w - 1, h - 1, h / 2);
	rim(cr, x, y, x + w, y + h, st, 3, 1.0);
}

static void draw(GWin *w, cairo_t *cr) {
	paint_glass(cr, w->w, w->h);
	/* search box */
	double sx = (w->w - SEARCH_W) / 2.0, sy = BORDER;
	glass_pill(cr, sx, sy, SEARCH_W, SEARCH_H);
	cairo_set_source_rgba(cr, 1, 1, 1, 0.75);          /* magnifier */
	cairo_set_line_width(cr, 1.8);
	cairo_arc(cr, sx + 24, sy + 18.5, 6, 0, 2 * M_PI);
	cairo_stroke(cr);
	cairo_move_to(cr, sx + 28.5, sy + 23);
	cairo_line_to(cr, sx + 33, sy + 27.5);
	cairo_stroke(cr);
	bool empty = !M.query->len;
	PangoLayout *l = text(cr, "Inter 11", empty ? "Search apps" : M.query->str);
	pango_layout_set_width(l, (SEARCH_W - 60) * PANGO_SCALE);
	pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_START);
	int tw, th;
	text_size(l, &tw, &th);
	cairo_move_to(cr, sx + 44, sy + (SEARCH_H - th) / 2.0);
	cairo_set_source_rgba(cr, 1, 1, 1, empty ? 0.5 : 1);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
	if (fmod(now() - M.caret_t, 1.1) < 0.6) {          /* blinking caret */
		double cx = sx + 44 + (empty ? 0 : MIN(tw, SEARCH_W - 60)) + 1;
		cairo_rectangle(cr, cx, sy + 11, 1.5, SEARCH_H - 22);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.95);
		cairo_fill(cr);
	}
	/* the grid */
	cairo_save(cr);
	cairo_rectangle(cr, 0, grid_top(), w->w, grid_h());
	cairo_clip(cr);
	for (unsigned i = 0; M.shown && i < M.shown->len; i++) {
		double x, y;
		cell((int)i, &x, &y);
		if (y + CELL_H < grid_top() || y > grid_top() + grid_h()) continue;
		App *a = g_ptr_array_index(M.shown, i);
		if ((int)i == M.hover || (int)i == M.chosen) {
			rounded(cr, x + 4, y, CELL_W - 8, CELL_H, 22);
			cairo_set_source_rgba(cr, 1, 1, 1, (int)i == M.hover ? 0.16 : 0.10);
			cairo_fill(cr);
		}
		if (!a->icon) a->icon = icon_load(a->icon_name, SIZE);
		cairo_surface_t *ic = a->icon;
		if (ic) {
			int iw = cairo_image_surface_get_width(ic), ih = cairo_image_surface_get_height(ic);
			cairo_set_source_surface(cr, ic, x + (CELL_W - iw) / 2.0, y + 10 + (SIZE - ih) / 2.0);
			cairo_paint(cr);
		}
		PangoLayout *nl = text(cr, "Inter 10", a->name);
		pango_layout_set_width(nl, (CELL_W - 14) * PANGO_SCALE);
		pango_layout_set_ellipsize(nl, PANGO_ELLIPSIZE_END);
		pango_layout_set_alignment(nl, PANGO_ALIGN_CENTER);
		cairo_move_to(cr, x + 7, y + SIZE + 18);
		cairo_set_source_rgba(cr, 1, 1, 1, 1);
		pango_cairo_show_layout(cr, nl);
		g_object_unref(nl);
	}
	cairo_restore(cr);
	/* a slim scroll bar when it does not all fit */
	int total = content_h(), view = grid_h();
	if (total > view) {
		double bar = fmax(30, view * (double)view / total), at = grid_top() + (view - bar) * M.scroll / (total - view);
		rounded(cr, w->w - 14, at, 4, bar, 2);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.25);
		cairo_fill(cr);
	}
	if (M.shown && !M.shown->len) {
		PangoLayout *nl = text(cr, "Inter 11", "No apps match");
		text_size(nl, &tw, &th);
		cairo_move_to(cr, (w->w - tw) / 2.0, grid_top() + 40);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.6);
		pango_cairo_show_layout(cr, nl);
		g_object_unref(nl);
	}
}

/* ------------------------------------------------------------ smooth scrolling */
static gboolean scroll_step(gpointer u) {
	(void)u;
	M.scroll += (M.scroll_goal - M.scroll) * (1 - pow(1 - 0.3, frame_ms() / 16.0));
	if (fabs(M.scroll_goal - M.scroll) < 0.5) {
		M.scroll = M.scroll_goal;
		M.anim = 0;
		gwin_redraw(M.win);
		return G_SOURCE_REMOVE;
	}
	gwin_redraw(M.win);
	return G_SOURCE_CONTINUE;
}

static void scroll_to(double goal) {
	double most = fmax(0, content_h() - grid_h());
	M.scroll_goal = fmax(0, fmin(most, goal));
	if (!M.anim) M.anim = g_timeout_add(frame_ms(), scroll_step, NULL);
}

static void keep_in_view(int i) {
	if (i < 0) return;
	double top = (i / M.columns) * (CELL_H + ROW_GAP);
	if (top < M.scroll_goal) scroll_to(top);
	else if (top + CELL_H > M.scroll_goal + grid_h()) scroll_to(top + CELL_H - grid_h());
}

/* ------------------------------------------------------------ open and close */
static gboolean blink(gpointer u) {
	(void)u;
	if (!M.open) { M.caret = 0; return G_SOURCE_REMOVE; }
	gwin_redraw(M.win);
	return G_SOURCE_CONTINUE;
}

void appmenu_close(void) {
	if (!M.open) return;
	M.open = false;
	gwin_hide(M.win);
	unlink(M.run_file);
	XFlush(G.d);
}

static void launch(App *a) {
	launch_desktop(a->path);
	appmenu_close();
}

static void read_accent(void) {
	char p[600];
	snprintf(p, sizeof p, "%s/.config/modern/settings.env", G.home);
	char *env = slurp(p);
	M.accent[0] = 0x5b / 255.0, M.accent[1] = 0x6c / 255.0, M.accent[2] = 0xc9 / 255.0;
	char *at = strstr(env, "ACCENT=");
	if (at) {
		at += 7;
		while (*at == '\'' || *at == '"') at++;
		unsigned r, g, b;
		if (*at == '#' && sscanf(at + 1, "%2x%2x%2x", &r, &g, &b) == 3)
			M.accent[0] = r / 255.0, M.accent[1] = g / 255.0, M.accent[2] = b / 255.0;
	}
	g_free(env);
}

/* appear just above the dock, on the screen the mouse is on */
void appmenu_open(void) {
	int px, py;
	mouse_at(&px, &py);
	Mon g = monitor_at(px, py);
	Mon ms[8];
	int n = monitors(ms, 8);
	bool on_primary = true;
	for (int i = 0; i < n; i++)
		if (ms[i].primary) on_primary = ms[i].x == g.x && ms[i].y == g.y;
	int dock = on_primary ? 84 : 60;
	int width = 820, height = MIN(600, g.h - dock - 60);
	read_accent();
	load();
	g_string_truncate(M.query, 0);
	M.columns = MAX(1, (width - 2 * BORDER) / CELL_W);
	fill();
	gwin_move_resize(M.win, g.x + (g.w - width) / 2, g.y + g.h - dock - 20 - height, width, height);
	M.shown_at = now();
	M.caret_t = now();
	char where[64];
	snprintf(where, sizeof where, "%d %d", px, py);
	g_file_set_contents(M.run_file, where, -1, NULL);
	M.open = true;
	XSizeHints sh = {.flags = USPosition | USSize | PPosition | PSize, .x = M.win->x, .y = M.win->y, .width = width, .height = height};
	XSetWMNormalHints(G.d, M.win->id, &sh);
	XMoveResizeWindow(G.d, M.win->id, M.win->x, M.win->y, (unsigned)width, (unsigned)height);
	gwin_show(M.win);
	gwin_redraw(M.win);
	client_message(M.win->id, "_NET_ACTIVE_WINDOW", 2, CurrentTime, 0, 0, 0);
	if (!M.caret) M.caret = g_timeout_add(550, blink, NULL);
}

void appmenu_toggle(void) {
	if (M.open) appmenu_close();
	else appmenu_open();
}

bool appmenu_is_open(void) { return M.open; }

/* ------------------------------------------------------------ pin from the menu */
static void pin(void *p) {
	App *a = p;
	char conf[600];
	snprintf(conf, sizeof conf, "%s/.config/modern/plasma.tint2rc", G.home);
	char *text = slurp(conf);
	char **lines = g_strsplit(text, "\n", -1);
	GString *out = g_string_new(NULL);
	int n = (int)g_strv_length(lines), last = -1;
	for (int i = 0; i < n; i++)
		if (g_str_has_prefix(lines[i], "launcher_item_app")) last = i;
	if (last < 0) last = n - 1;
	bool kept = a->pinned;
	const char *base = strrchr(a->path, '/') + 1;
	for (int i = 0; i < n; i++) {
		bool drop = false;
		if (kept && g_str_has_prefix(lines[i], "launcher_item_app")) {
			char *v = strchr(lines[i], '=');
			if (v) {
				char *val = g_strstrip(g_strdup(v + 1));
				const char *vb = strrchr(val, '/') ? strrchr(val, '/') + 1 : val;
				drop = !strcmp(vb, base);
				g_free(val);
			}
		}
		if (!drop) {
			g_string_append(out, lines[i]);
			if (i < n - 1) g_string_append_c(out, '\n');
		}
		if (!kept && i == last)
			g_string_append_printf(out, "%slauncher_item_app = %s%s", i < n - 1 ? "" : "\n", a->path, i < n - 1 ? "\n" : "");
	}
	g_file_set_contents(conf, out->str, -1, NULL);
	g_string_free(out, TRUE);
	g_strfreev(lines);
	g_free(text);
	a->pinned = !kept;
}

static void menu_closed(void *u) { (void)u; M.menu_up = false; }

/* ------------------------------------------------------------ input */
static void typed(const char *s) {
	g_string_append(M.query, s);
	fill();
	M.caret_t = now();
	gwin_redraw(M.win);
}

static void event(GWin *w, XEvent *e) {
	switch (e->type) {
	case KeyPress: {
		char buf[64] = "";
		KeySym k = NoSymbol;
		Status st;
		int len = M.ic ? Xutf8LookupString(M.ic, &e->xkey, buf, sizeof buf - 1, &k, &st)
		               : XLookupString(&e->xkey, buf, sizeof buf - 1, &k, NULL);
		buf[len > 0 ? len : 0] = 0;
		int count = M.shown ? (int)M.shown->len : 0;
		if (k == XK_Escape) appmenu_close();
		else if (k == XK_Return || k == XK_KP_Enter) {
			if (M.chosen >= 0 && M.chosen < count) launch(g_ptr_array_index(M.shown, M.chosen));
		} else if (k == XK_BackSpace) {
			if (M.query->len) {
				const char *end = M.query->str + M.query->len;
				const char *prev = g_utf8_find_prev_char(M.query->str, end);
				g_string_truncate(M.query, prev ? (gsize)(prev - M.query->str) : 0);
				if (e->xkey.state & ControlMask) g_string_truncate(M.query, 0);
				fill();
				M.caret_t = now();
				gwin_redraw(w);
			}
		} else if (k == XK_Left || k == XK_Right || k == XK_Up || k == XK_Down || k == XK_Tab || k == XK_ISO_Left_Tab) {
			if (!count) break;
			int step = k == XK_Left || k == XK_ISO_Left_Tab ? -1 : k == XK_Right || k == XK_Tab ? 1
			         : k == XK_Up ? -M.columns : M.columns;
			int c = M.chosen < 0 ? 0 : M.chosen + step;
			if (c < 0 || c >= count) {
				if (k == XK_Up || k == XK_Down) break;      /* no row there: stay */
				c = CLAMP(c, 0, count - 1);
			}
			M.chosen = c;
			keep_in_view(M.chosen);
			gwin_redraw(w);
		} else if (k == XK_Page_Down || k == XK_Page_Up) {
			scroll_to(M.scroll_goal + (k == XK_Page_Down ? 1 : -1) * grid_h() * 0.9);
		} else if ((unsigned char)buf[0] >= 32 && buf[0] != 127 && !(e->xkey.state & (ControlMask | Mod1Mask))) {
			typed(buf);
		}
		break;
	}
	case MotionNotify: {
		int i = item_at(e->xmotion.x, e->xmotion.y);
		if (i != M.hover) { M.hover = i; gwin_redraw(w); }
		break;
	}
	case LeaveNotify:
		if (M.hover != -1) { M.hover = -1; gwin_redraw(w); }
		break;
	case ButtonPress:
		if (e->xbutton.button == 4 || e->xbutton.button == 5) {
			scroll_to(M.scroll_goal + (e->xbutton.button == 5 ? 1 : -1) * (CELL_H + ROW_GAP));
		} else if (e->xbutton.button == 3) {
			int i = item_at(e->xbutton.x, e->xbutton.y);
			if (i < 0) break;
			App *a = g_ptr_array_index(M.shown, i);
			GlassMenu *m = gmenu_new();
			gmenu_add(m, a->pinned ? "Unpin from dock" : "Pin to dock", pin, a, NULL);
			M.menu_up = true;
			gmenu_popup(m, e->xbutton.x_root, e->xbutton.y_root, menu_closed, NULL);
		}
		break;
	case ButtonRelease:
		if (e->xbutton.button == 1) {
			int i = item_at(e->xbutton.x, e->xbutton.y);
			if (i >= 0) launch(g_ptr_array_index(M.shown, i));
		}
		break;
	case FocusOut:
		/* focus settles after opening; a pin menu of our own does not count as leaving */
		if (e->xfocus.mode == NotifyNormal && now() - M.shown_at > 0.4 && !M.menu_up && !gmenu_open()) appmenu_close();
		break;
	case ClientMessage:
		if ((Atom)e->xclient.data.l[0] == A("WM_DELETE_WINDOW")) appmenu_close();
		break;
	}
}

void appmenu_start(void) {
	snprintf(M.run_file, sizeof M.run_file, "%s/nival-apps.open", G.run);
	unlink(M.run_file);
	M.query = g_string_new(NULL);
	/* a real window, so the effects give it the Nival-apps opening; no frame, on top, not in the dock */
	M.win = gwin_new("Apps", "nival-apps", "Nival-apps", "UTILITY", false,
	                 KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask |
	                 FocusChangeMask);
	M.win->draw = draw;
	M.win->event = event;
	struct { unsigned long flags, functions, decorations; long input_mode; unsigned long status; } hints = {2, 0, 0, 0, 0};
	XChangeProperty(G.d, M.win->id, A("_MOTIF_WM_HINTS"), A("_MOTIF_WM_HINTS"), 32, PropModeReplace,
	                (unsigned char *)&hints, 5);
	Atom states[] = {A("_NET_WM_STATE_ABOVE"), A("_NET_WM_STATE_SKIP_TASKBAR"), A("_NET_WM_STATE_SKIP_PAGER")};
	XChangeProperty(G.d, M.win->id, A("_NET_WM_STATE"), XA_ATOM, 32, PropModeReplace, (unsigned char *)states, 3);
	Atom del = A("WM_DELETE_WINDOW");
	XSetWMProtocols(G.d, M.win->id, &del, 1);
	XWMHints wm = {.flags = InputHint, .input = True};
	XSetWMHints(G.d, M.win->id, &wm);
	XIM im = XOpenIM(G.d, NULL, NULL, NULL);
	if (im) M.ic = XCreateIC(im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing, XNClientWindow, M.win->id,
	                         XNFocusWindow, M.win->id, NULL);
}

void appmenu_icons_changed(void) {
	if (M.open) gwin_redraw(M.win);
}
