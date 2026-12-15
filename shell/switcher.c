/* Glass Alt+Tab: live previews in a row. SIGUSR1 steps forward, SIGUSR2 back (sent by the key binding). */
#include "glass.h"
#include "shell.h"
#include <X11/keysym.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#define TW 240
#define TH 150
#define PAD 22

static struct {
	GWin *win;
	GArray *windows;            /* Window */
	int index, columns, width, height;
	guint poll;
	GHashTable *shots;          /* Window -> surface */
	GHashTable *titles;         /* Window -> char* */
	GArray *rest;               /* still to capture */
	bool capturing;
} W;

static void tile(int i, int *x, int *y) {
	*x = PAD + (i % W.columns) * (TW + 14);
	*y = PAD + (i / W.columns) * (TH + 44);
}

static void load(Window w) {
	char path[700];
	snprintf(path, sizeof path, "%s/nival-preview-%lu.png", G.run, w);
	cairo_surface_t *s = png_fit(path, TW - 16, TH - 16);
	if (s) g_hash_table_insert(W.shots, GSIZE_TO_POINTER(w), s);
	if (W.win->mapped) gwin_redraw(W.win);
}

static void capture_next(void);

static void captured(GPid pid, gint status, gpointer u) {
	(void)status;
	g_spawn_close_pid(pid);
	Window w = (Window)GPOINTER_TO_SIZE(u);
	char path[700], tmp[720];
	snprintf(path, sizeof path, "%s/nival-preview-%lu.png", G.run, w);
	snprintf(tmp, sizeof tmp, "%s.new.png", path);
	struct stat st;
	if (stat(tmp, &st) == 0 && st.st_size > 0) rename(tmp, path);   /* a minimized window keeps its last picture */
	load(w);
	W.capturing = false;
	if (W.poll) capture_next();
}

/* one preview at a time in the background, so letting go of Alt is noticed at once */
static void capture_next(void) {
	if (W.capturing || !W.rest->len) return;
	Window w = g_array_index(W.rest, Window, 0);
	g_array_remove_index(W.rest, 0);
	char tmp[720], id[32];
	snprintf(tmp, sizeof tmp, "%s/nival-preview-%lu.png.new.png", G.run, w);
	snprintf(id, sizeof id, "%lu", w);
	const char *argv[] = {"maim", "-u", "-m", "1", "-i", id, tmp, NULL};
	GPid pid;
	if (g_spawn_async(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD |
	                  G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &pid, NULL)) {
		W.capturing = true;
		g_child_watch_add_full(G_PRIORITY_LOW, pid, captured, GSIZE_TO_POINTER(w), NULL);
	}
}

static void finish(bool switch_to) {
	if (W.poll) { g_source_remove(W.poll); W.poll = 0; }
	XUngrabKeyboard(G.d, CurrentTime);
	gwin_hide(W.win);
	if (switch_to && W.windows->len) {
		Window w = g_array_index(W.windows, Window, W.index);
		client_message(w, "_NET_ACTIVE_WINDOW", 2, CurrentTime, 0, 0, 0);
	}
	XFlush(G.d);
}

static gboolean held(gpointer u) {
	(void)u;
	Window r, c;
	int a, b, x, y;
	unsigned mask = 0;
	XQueryPointer(G.d, G.root, &r, &c, &a, &b, &x, &y, &mask);
	if (mask & Mod1Mask) return G_SOURCE_CONTINUE;
	W.poll = 0;
	finish(true);
	return G_SOURCE_REMOVE;
}

void switcher_step(int direction) {
	if (W.poll) {
		int n = (int)W.windows->len;
		if (n) W.index = ((W.index + direction) % n + n) % n;
		gwin_redraw(W.win);
		return;
	}
	GArray *open_now = dock_windows();
	int nrecent;
	const long *recent = dock_recent(&nrecent);
	g_array_set_size(W.windows, 0);
	unsigned long n;
	long *a = prop32(G.root, "_NET_ACTIVE_WINDOW", &n);
	Window active = a && n ? (Window)a[0] : 0;
	if (a) XFree(a);
	#define HAS(arr, v) ({ bool _f = false; for (unsigned _i = 0; _i < (arr)->len; _i++) if ((Window)g_array_index(arr, long, _i) == (Window)(v)) _f = true; _f; })
	if (active && HAS(open_now, active)) g_array_append_val(W.windows, active);
	for (int i = 0; i < nrecent; i++) {
		Window w = (Window)recent[i];
		bool dup = false;
		for (unsigned k = 0; k < W.windows->len; k++) dup |= g_array_index(W.windows, Window, k) == w;
		if (!dup && HAS(open_now, w)) g_array_append_val(W.windows, w);
	}
	for (unsigned i = 0; i < open_now->len; i++) {
		Window w = (Window)g_array_index(open_now, long, i);
		bool dup = false;
		for (unsigned k = 0; k < W.windows->len; k++) dup |= g_array_index(W.windows, Window, k) == w;
		if (!dup) g_array_append_val(W.windows, w);
	}
	g_array_free(open_now, TRUE);
	int count = (int)W.windows->len;
	if (!count) return;
	W.index = ((direction % count) + count) % count;
	g_hash_table_remove_all(W.titles);
	for (int i = 0; i < count; i++) {
		Window w = g_array_index(W.windows, Window, i);
		g_hash_table_insert(W.titles, GSIZE_TO_POINTER(w), window_title(w));
	}
	Mon s = monitor_of_mouse();
	W.columns = MAX(1, MIN(count, (s.w - 80) / (TW + 14)));
	int rows = (count + W.columns - 1) / W.columns;
	W.width = W.columns * (TW + 14) - 14 + 2 * PAD;
	W.height = rows * (TH + 44) - 8 + 2 * PAD;
	gwin_move_resize(W.win, s.x + (s.w - W.width) / 2, s.y + (s.h - W.height) / 2, W.width, W.height);
	gwin_show(W.win);
	gwin_raise(W.win);
	for (int i = 0; i < count; i++) load(g_array_index(W.windows, Window, i));
	gwin_redraw(W.win);
	for (int tries = 0; tries < 20; tries++) {
		if (XGrabKeyboard(G.d, W.win->id, True, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess) break;
		usleep(5000);
	}
	W.poll = g_timeout_add(40, held, NULL);
	g_array_set_size(W.rest, 0);
	g_array_append_vals(W.rest, W.windows->data, W.windows->len);
	capture_next();
}

static void event(GWin *w, XEvent *e) {
	(void)w;
	if (e->type == KeyPress) {
		KeySym k = XLookupKeysym(&e->xkey, 0);
		bool shift = e->xkey.state & ShiftMask;
		if (k == XK_Tab) switcher_step(shift ? -1 : 1);
		else if (k == XK_Right) switcher_step(1);
		else if (k == XK_ISO_Left_Tab || k == XK_Left) switcher_step(-1);
		else if (k == XK_Escape) finish(false);
	} else if (e->type == ButtonPress) {
		for (unsigned i = 0; i < W.windows->len; i++) {
			int x, y;
			tile((int)i, &x, &y);
			if (x <= e->xbutton.x && e->xbutton.x <= x + TW && y <= e->xbutton.y && e->xbutton.y <= y + TH + 30) {
				W.index = (int)i;
				finish(true);
				return;
			}
		}
	}
}

static void draw(GWin *w, cairo_t *cr) {
	(void)w;
	glass_clear(cr);
	glass_panel(cr, W.width, W.height, false);
	for (unsigned i = 0; i < W.windows->len; i++) {
		Window win = g_array_index(W.windows, Window, i);
		int x, y;
		tile((int)i, &x, &y);
		bool chosen = (int)i == W.index;
		rounded(cr, x, y, TW, TH, 18);
		cairo_set_source_rgba(cr, 1, 1, 1, chosen ? 0.18 : 0.05);
		cairo_fill_preserve(cr);
		cairo_set_source_rgba(cr, 1, 1, 1, chosen ? 0.85 : 0.14);
		cairo_set_line_width(cr, chosen ? 2 : 1);
		cairo_stroke(cr);
		cairo_surface_t *shot = g_hash_table_lookup(W.shots, GSIZE_TO_POINTER(win));
		if (!shot) shot = dock_icon(win);
		if (shot) {
			int sw = cairo_image_surface_get_width(shot), sh = cairo_image_surface_get_height(shot);
			cairo_set_source_surface(cr, shot, x + (TW - sw) / 2.0, y + (TH - sh) / 2.0);
			cairo_paint(cr);
		}
		const char *t = g_hash_table_lookup(W.titles, GSIZE_TO_POINTER(win));
		PangoLayout *l = text(cr, chosen ? "Inter Bold 9.5" : "Inter 9.5", t ? t : "");
		pango_layout_set_width(l, (TW - 8) * PANGO_SCALE);
		pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
		pango_layout_set_alignment(l, PANGO_ALIGN_CENTER);
		cairo_move_to(cr, x + 4, y + TH + 8);
		cairo_set_source_rgba(cr, 1, 1, 1, chosen ? 1.0 : 0.7);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
	}
}

void switcher_start(void) {
	W.windows = g_array_new(FALSE, FALSE, sizeof(Window));
	W.rest = g_array_new(FALSE, FALSE, sizeof(Window));
	W.shots = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, (GDestroyNotify)cairo_surface_destroy);
	W.titles = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
	/* same picom glass rule as notifications */
	W.win = gwin_new("Nival switcher", "nival-notify", "Nival-notify", NULL, true, KeyPressMask | ButtonPressMask);
	W.win->draw = draw;
	W.win->event = event;
}
