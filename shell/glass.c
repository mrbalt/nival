/* Nival glass kit. See glass.h. */
#include "glass.h"
#include <X11/extensions/shape.h>
#include <X11/extensions/Xrandr.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <signal.h>

Glass G;
static GWin *all;
void (*glass_icons_changed)(void);

static int ignore_errors(Display *d, XErrorEvent *e) { (void)d; (void)e; return 0; }

Atom A(const char *name) { return XInternAtom(G.d, name, False); }

/* ------------------------------------------------------------ start and main loop */
static double read_dpi(void) {
	char *db = XResourceManagerString(G.d);
	if (db) {
		char *at = strstr(db, "Xft.dpi:");
		if (at) {
			double v = atof(at + 8);
			if (v > 40 && v < 400) return v;
		}
	}
	return 96;
}

void glass_init(void) {
	G.d = XOpenDisplay(NULL);
	if (!G.d) { fprintf(stderr, "no display\n"); exit(1); }
	XSetErrorHandler(ignore_errors);
	G.screen = DefaultScreen(G.d);
	G.root = RootWindow(G.d, G.screen);
	XVisualInfo vi;
	if (XMatchVisualInfo(G.d, G.screen, 32, TrueColor, &vi)) {
		G.visual = vi.visual;
	} else {
		G.visual = DefaultVisual(G.d, G.screen);
	}
	G.cmap = XCreateColormap(G.d, G.root, G.visual, AllocNone);
	G.dpi = read_dpi();
	snprintf(G.home, sizeof G.home, "%s", getenv("HOME") ? getenv("HOME") : "/");
	snprintf(G.run, sizeof G.run, "%s", getenv("XDG_RUNTIME_DIR") ? getenv("XDG_RUNTIME_DIR") : "/tmp");
	signal(SIGCHLD, SIG_DFL);
}

static GWin *find(Window id) {
	for (GWin *w = all; w; w = w->next)
		if (w->id == id) return w;
	return NULL;
}

void (*glass_root_event)(XEvent *);

static void dispatch(void) {
	while (XPending(G.d)) {
		XEvent e;
		XNextEvent(G.d, &e);
		if (e.type == MappingNotify) XRefreshKeyboardMapping(&e.xmapping);       /* the layout changed */
		if (e.type == Expose) {
			if (e.xexpose.count == 0) {
				GWin *w = find(e.xexpose.window);
				if (w) gwin_redraw(w);
			}
			continue;
		}
		GWin *w = find(e.xany.window);
		if (w && w->event) w->event(w, &e);
		else if (glass_root_event) glass_root_event(&e);
	}
	XFlush(G.d);
}

/* Xlib can read events into its queue during any call, so the loop asks Xlib, not just the socket */
static gboolean x_prepare(GSource *s, gint *timeout) { (void)s; *timeout = -1; return XPending(G.d) > 0; }
static gboolean x_check(GSource *s) { (void)s; return XPending(G.d) > 0; }
static gboolean x_dispatch(GSource *s, GSourceFunc f, gpointer u) { (void)s; (void)f; (void)u; dispatch(); return TRUE; }
static GSourceFuncs x_funcs = {x_prepare, x_check, x_dispatch, NULL, NULL, NULL};

void glass_run(void) {
	GSource *s = g_source_new(&x_funcs, sizeof(GSource));
	g_source_add_unix_fd(s, ConnectionNumber(G.d), G_IO_IN);
	g_source_attach(s, NULL);
	XFlush(G.d);
	g_main_loop_run(g_main_loop_new(NULL, FALSE));
}

/* ------------------------------------------------------------ windows */
GWin *gwin_new(const char *title, const char *res_name, const char *res_class, const char *type,
               bool override, long events) {
	GWin *w = calloc(1, sizeof *w);
	w->w = w->h = 1;
	XSetWindowAttributes a = {0};
	a.colormap = G.cmap;
	a.border_pixel = 0;
	a.background_pixmap = None;          /* like GTK: the server never paints over a frame */
	a.override_redirect = override;
	a.event_mask = events | ExposureMask;
	w->id = XCreateWindow(G.d, G.root, 0, 0, 1, 1, 0, 32, InputOutput, G.visual,
	                      CWColormap | CWBorderPixel | CWBackPixmap | CWOverrideRedirect | CWEventMask, &a);
	XStoreName(G.d, w->id, title);
	XChangeProperty(G.d, w->id, A("_NET_WM_NAME"), A("UTF8_STRING"), 8, PropModeReplace,
	                (const unsigned char *)title, (int)strlen(title));
	XClassHint ch = {(char *)res_name, (char *)res_class};
	XSetClassHint(G.d, w->id, &ch);
	if (type) {
		char full[96];
		snprintf(full, sizeof full, "_NET_WM_WINDOW_TYPE_%s", type);
		Atom t = A(full);
		XChangeProperty(G.d, w->id, A("_NET_WM_WINDOW_TYPE"), XA_ATOM, 32, PropModeReplace,
		                (unsigned char *)&t, 1);
	}
	long pid = getpid();
	XChangeProperty(G.d, w->id, A("_NET_WM_PID"), XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&pid, 1);
	w->gc = XCreateGC(G.d, w->id, 0, NULL);
	w->next = all;
	all = w;
	return w;
}

void gwin_move_resize(GWin *w, int x, int y, int width, int height) {
	if (width < 1) width = 1;
	if (height < 1) height = 1;
	if (x == w->x && y == w->y && width == w->w && height == w->h) return;
	bool resized = width != w->w || height != w->h;
	w->x = x, w->y = y, w->w = width, w->h = height;
	XMoveResizeWindow(G.d, w->id, x, y, (unsigned)width, (unsigned)height);
	if (resized && w->img) { cairo_surface_destroy(w->img); w->img = NULL; }
}

void gwin_show(GWin *w) {
	if (!w->mapped) {
		XMapRaised(G.d, w->id);
		w->mapped = true;
	}
}

void gwin_hide(GWin *w) {
	if (w->mapped) {
		XUnmapWindow(G.d, w->id);
		w->mapped = false;
	}
}

void gwin_raise(GWin *w) { XRaiseWindow(G.d, w->id); }

/* Each frame is drawn off screen, then sent whole with a plain PutImage: the compositor is always told
 * about it (drawing through cairo's X backend left the effects showing an old frame). */
void gwin_redraw(GWin *w) {
	if (!w->mapped || !w->draw) return;
	if (!w->img) w->img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w->w, w->h);
	static int timing = -1;
	if (timing < 0) timing = getenv("NIVAL_TIMING") != NULL;
	gint64 t0 = timing ? g_get_monotonic_time() : 0;
	cairo_t *cr = cairo_create(w->img);
	w->draw(w, cr);
	cairo_destroy(cr);
	cairo_surface_flush(w->img);
	XImage im = {0};
	im.width = w->w, im.height = w->h;
	im.format = ZPixmap;
	im.data = (char *)cairo_image_surface_get_data(w->img);
	im.byte_order = LSBFirst;
	im.bitmap_unit = 32, im.bitmap_bit_order = LSBFirst, im.bitmap_pad = 32;
	im.depth = 32;
	im.bytes_per_line = cairo_image_surface_get_stride(w->img);
	im.bits_per_pixel = 32;
	im.red_mask = 0xff0000, im.green_mask = 0xff00, im.blue_mask = 0xff;
	if (!XInitImage(&im)) return;
	gint64 t1 = timing ? g_get_monotonic_time() : 0;
	XPutImage(G.d, w->id, w->gc, &im, 0, 0, 0, 0, (unsigned)w->w, (unsigned)w->h);
	XFlush(G.d);
	if (timing) {
		XSync(G.d, False);
		fprintf(stderr, "frame draw %.1f send %.1f\n", (t1 - t0) / 1000.0, (g_get_monotonic_time() - t1) / 1000.0);
	}
}

void gwin_input_rects(GWin *w, XRectangle *r, int n) {
	XShapeCombineRectangles(G.d, w->id, ShapeInput, 0, 0, r, n, ShapeSet, Unsorted);
}

void gwin_shape_rects(GWin *w, XRectangle *r, int n) {
	XShapeCombineRectangles(G.d, w->id, ShapeBounding, 0, 0, r, n, ShapeSet, Unsorted);
}

void gwin_destroy(GWin *w) {
	for (GWin **p = &all; *p; p = &(*p)->next)
		if (*p == w) { *p = w->next; break; }
	if (w->img) cairo_surface_destroy(w->img);
	XFreeGC(G.d, w->gc);
	XDestroyWindow(G.d, w->id);
	free(w);
}

/* ------------------------------------------------------------ drawing */
void glass_clear(cairo_t *cr) {
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, 0, 0, 0, 0);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
}

void rounded(cairo_t *cr, double x, double y, double w, double h, double r) {
	r = fmin(r, fmin(w / 2, h / 2));
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3 * M_PI / 2);
	cairo_close_path(cr);
}

/* the bright edge of the glass: stops are (position, alpha) pairs */
void rim(cairo_t *cr, double x0, double y0, double x1, double y1, const double *stops, int n, double width) {
	cairo_pattern_t *g = cairo_pattern_create_linear(x0, y0, x1, y1);
	for (int i = 0; i < n; i++) cairo_pattern_add_color_stop_rgba(g, stops[2 * i], 1, 1, 1, stops[2 * i + 1]);
	cairo_set_source(cr, g);
	cairo_set_line_width(cr, width);
	cairo_stroke(cr);
	cairo_pattern_destroy(g);
}

PangoLayout *text(cairo_t *cr, const char *font, const char *s) {
	PangoLayout *l = pango_cairo_create_layout(cr);
	pango_cairo_context_set_resolution(pango_layout_get_context(l), G.dpi);
	pango_layout_context_changed(l);
	PangoFontDescription *f = pango_font_description_from_string(font);
	pango_layout_set_font_description(l, f);
	pango_font_description_free(f);
	pango_layout_set_text(l, s, -1);
	return l;
}

void text_size(PangoLayout *l, int *w, int *h) { pango_layout_get_pixel_size(l, w, h); }

/* ------------------------------------------------------------ icons */
static cairo_surface_t *scaled(cairo_surface_t *src, int size) {
	int sw = cairo_image_surface_get_width(src), sh = cairo_image_surface_get_height(src);
	if (sw <= 0 || sh <= 0) return NULL;
	double k = fmin((double)size / sw, (double)size / sh);
	int w = (int)lround(sw * k), h = (int)lround(sh * k);
	if (w < 1) w = 1;
	if (h < 1) h = 1;
	cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	cairo_t *cr = cairo_create(out);
	cairo_scale(cr, k, k);
	cairo_set_source_surface(cr, src, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
	cairo_paint(cr);
	cairo_destroy(cr);
	return out;
}

static bool exists(const char *p) { struct stat s; return stat(p, &s) == 0 && S_ISREG(s.st_mode); }

static bool ends(const char *s, const char *tail) {
	size_t a = strlen(s), b = strlen(tail);
	return a >= b && strcmp(s + a - b, tail) == 0;
}

/* where an icon of this name lives, preferring pictures that are already pixels */
static bool find_icon(const char *name, char *out, size_t n) {
	if (name[0] == '/') {
		if (!exists(name)) return false;
		snprintf(out, n, "%s", name);
		return true;
	}
	static const char *themes[] = {"%s/.local/share/icons/%s", "/usr/share/icons/%s",
	                               "%s/.local/share/flatpak/exports/share/icons/%s",
	                               "/var/lib/flatpak/exports/share/icons/%s"};
	static const char *names[] = {"Nival-Glass", "Papirus-Dark", "Papirus", "hicolor", "Adwaita"};
	static const char *sizes[] = {"64x64", "48x48", "128x128", "256x256", "scalable", "symbolic", "96x96", "84x84",
	                              "42x42", "32x32", "24x24", "22x22", "512x512", "16x16"};
	const unsigned nsizes = sizeof sizes / sizeof *sizes;
	static const char *kinds[] = {"apps", "places", "devices", "mimetypes", "categories", "status", "actions"};
	char base[512], p[700];
	for (int ext = 0; ext < 2; ext++) {
		const char *e = ext == 0 ? "png" : "svg";
		for (unsigned t = 0; t < 4; t++)
			for (unsigned m = 0; m < 5; m++) {
				if (t == 1 || t == 3) snprintf(base, sizeof base, themes[t], names[m]);
				else snprintf(base, sizeof base, themes[t], G.home, names[m]);
				for (unsigned s = 0; s < nsizes; s++)
					for (unsigned k = 0; k < 7; k++) {
						snprintf(p, sizeof p, "%s/%s/%s/%s.%s", base, sizes[s], kinds[k], name, e);
						if (exists(p)) { snprintf(out, n, "%s", p); return true; }
					}
			}
		snprintf(p, sizeof p, "/usr/share/pixmaps/%s.%s", name, e);
		if (exists(p)) { snprintf(out, n, "%s", p); return true; }
	}
	return false;
}

bool icon_waiting;                      /* set when icon_load says NULL only because the picture is still being made */
static GHashTable *making;              /* cache file -> TRUE while queued or being made */
static GQueue jobs = G_QUEUE_INIT;      /* argv arrays still to run */
static int running;
static guint changed_soon;

static gboolean tell_changed(gpointer u) {
	(void)u;
	changed_soon = 0;
	if (glass_icons_changed) glass_icons_changed();
	return G_SOURCE_REMOVE;
}

static void run_jobs(void);

static void made(GPid pid, gint status, gpointer key) {
	(void)status;
	g_spawn_close_pid(pid);
	g_hash_table_remove(making, key);
	g_free(key);
	running--;
	run_jobs();
	if (!changed_soon) changed_soon = g_timeout_add(60, tell_changed, NULL);    /* one redraw for a burst */
}

/* at most two converters at a time: opening the app menu the first time must not start sixty */
static void run_jobs(void) {
	while (running < 2 && !g_queue_is_empty(&jobs)) {
		char **argv = g_queue_pop_head(&jobs);
		GPid pid;
		if (g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD |
		                  G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &pid, NULL)) {
			running++;
			g_child_watch_add(pid, made, g_strdup(argv[6]));
		} else {
			g_hash_table_remove(making, argv[6]);
		}
		g_strfreev(argv);
	}
}

/* SVG pictures are turned into PNG once, by ImageMagick, in the background */
static cairo_surface_t *from_svg(const char *path, int size) {
	char cache[700], dir[600];
	snprintf(dir, sizeof dir, "%s/.cache/nival-icons", G.home);
	mkdir(dir, 0755);
	unsigned h = 5381;
	for (const char *c = path; *c; c++) h = h * 33 + (unsigned char)*c;
	snprintf(cache, sizeof cache, "%s/%08x-%d.png", dir, h, size);
	struct stat a, b;
	if (stat(cache, &a) == 0 && stat(path, &b) == 0 && a.st_mtime >= b.st_mtime) {
		cairo_surface_t *s = cairo_image_surface_create_from_png(cache);
		if (cairo_surface_status(s) == CAIRO_STATUS_SUCCESS) return s;
		cairo_surface_destroy(s);
	}
	if (!making) making = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	icon_waiting = true;
	if (g_hash_table_contains(making, cache)) return NULL;
	char geom[32], tmp[720];
	snprintf(geom, sizeof geom, "%dx%d", size, size);
	snprintf(tmp, sizeof tmp, "PNG32:%s.tmp", cache);
	/* write to a temporary name, then move it into place: a half-written file is never read */
	char script[2200];
	snprintf(script, sizeof script, "magick -background none -density 384 \"$1\" -resize %s \"$2\" && mv \"$3.tmp\" \"$3\"",
	         geom);
	const char *argv[] = {"sh", "-c", script, "sh", path, tmp, cache, NULL};
	g_hash_table_add(making, g_strdup(cache));
	g_queue_push_tail(&jobs, g_strdupv((char **)argv));
	run_jobs();
	return NULL;
}

cairo_surface_t *icon_load(const char *name, int size) {
	char path[700];
	if (!name || !*name || !find_icon(name, path, sizeof path)) return NULL;
	cairo_surface_t *raw;
	if (ends(path, ".svg") || ends(path, ".svgz")) {
		raw = from_svg(path, size);
		if (!raw) return NULL;
		/* fall through to scaling, the cache may be a little off size */
	} else if (ends(path, ".png")) {
		raw = cairo_image_surface_create_from_png(path);
	} else {
		return NULL;
	}
	if (cairo_surface_status(raw) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(raw); return NULL; }
	cairo_surface_t *out = scaled(raw, size);
	cairo_surface_destroy(raw);
	return out;
}

/* _NET_WM_ICON pixels (one number per pixel, straight alpha) to a picture */
cairo_surface_t *icon_from_argb(const unsigned long *data, int w, int h, int size) {
	cairo_surface_t *big = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	unsigned char *px = cairo_image_surface_get_data(big);
	int stride = cairo_image_surface_get_stride(big);
	for (int y = 0; y < h; y++) {
		uint32_t *row = (uint32_t *)(px + y * stride);
		for (int x = 0; x < w; x++) {
			unsigned long p = data[y * w + x];
			unsigned a = (p >> 24) & 255, r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
			row[x] = a << 24 | (r * a / 255) << 16 | (g * a / 255) << 8 | (b * a / 255);
		}
	}
	cairo_surface_mark_dirty(big);
	cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, size, size);
	cairo_t *cr = cairo_create(out);
	cairo_scale(cr, (double)size / w, (double)size / h);
	cairo_set_source_surface(cr, big, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_destroy(big);
	return out;
}

/* ------------------------------------------------------------ X helpers */
unsigned char *prop(Window w, const char *name, Atom type, unsigned long *n, int *format) {
	Atom got;
	int f = 0;
	unsigned long count = 0, after;
	unsigned char *data = NULL;
	if (XGetWindowProperty(G.d, w, A(name), 0, 1 << 22, False, type, &got, &f, &count, &after, &data) != Success ||
	    !data) {
		if (n) *n = 0;
		return NULL;
	}
	if (n) *n = count;
	if (format) *format = f;
	return data;
}

long *prop32(Window w, const char *name, unsigned long *n) {
	int f = 0;
	unsigned char *d = prop(w, name, AnyPropertyType, n, &f);
	if (d && f != 32) { XFree(d); *n = 0; return NULL; }
	return (long *)d;
}

char *window_title(Window w) {
	unsigned long n;
	unsigned char *t = prop(w, "_NET_WM_NAME", A("UTF8_STRING"), &n, NULL);
	if (!t || !n) {
		if (t) XFree(t);
		t = prop(w, "WM_NAME", AnyPropertyType, &n, NULL);
	}
	char *out = g_strndup(t ? (char *)t : "", n);
	if (t) XFree(t);
	if (!g_utf8_validate(out, -1, NULL)) {
		char *fixed = g_utf8_make_valid(out, -1);
		g_free(out);
		out = fixed;
	}
	return out;
}

char *window_class(Window w) {
	XClassHint ch = {0};
	char *out;
	if (XGetClassHint(G.d, w, &ch)) {
		out = g_strdup(ch.res_class ? ch.res_class : "");
		if (ch.res_name) XFree(ch.res_name);
		if (ch.res_class) XFree(ch.res_class);
	} else {
		out = g_strdup("");
	}
	return out;
}

bool window_has(Window w, const char *list_prop, const char *atom_name) {
	unsigned long n;
	long *v = prop32(w, list_prop, &n);
	Atom want = A(atom_name);
	bool found = false;
	for (unsigned long i = 0; v && i < n; i++)
		if ((Atom)v[i] == want) found = true;
	if (v) XFree(v);
	return found;
}

void client_message(Window w, const char *type, long a, long b, long c, long d, long e) {
	XEvent ev = {0};
	ev.xclient.type = ClientMessage;
	ev.xclient.window = w;
	ev.xclient.message_type = A(type);
	ev.xclient.format = 32;
	long v[5] = {a, b, c, d, e};
	for (int i = 0; i < 5; i++) ev.xclient.data.l[i] = v[i];
	XSendEvent(G.d, G.root, False, SubstructureRedirectMask | SubstructureNotifyMask, &ev);
	XFlush(G.d);
}

void mouse_at(int *x, int *y) {
	Window r, c;
	int wx, wy;
	unsigned m;
	XQueryPointer(G.d, G.root, &r, &c, x, y, &wx, &wy, &m);
}

int monitors(Mon *out, int max) {
	int n = 0;
	XRRMonitorInfo *m = XRRGetMonitors(G.d, G.root, True, &n);
	int k = 0;
	for (int i = 0; m && i < n && k < max; i++)
		out[k++] = (Mon){m[i].x, m[i].y, m[i].width, m[i].height, m[i].primary};
	if (m) XRRFreeMonitors(m);
	if (!k) out[k++] = (Mon){0, 0, DisplayWidth(G.d, G.screen), DisplayHeight(G.d, G.screen), true};
	return k;
}

Mon monitor_at(int x, int y) {
	Mon ms[8];
	int n = monitors(ms, 8);
	for (int i = 0; i < n; i++)
		if (x >= ms[i].x && x < ms[i].x + ms[i].w && y >= ms[i].y && y < ms[i].y + ms[i].h) return ms[i];
	return ms[0];
}

Mon monitor_of_mouse(void) {
	int x, y;
	mouse_at(&x, &y);
	return monitor_at(x, y);
}

/* ------------------------------------------------------------ misc */
/* laptops name it BAT0, BAT1, BATT, CMB0; mice and controllers have a "scope" of Device and are not it */
const char *battery_file(const char *what) {
	static char path[2][300];
	static int turn;
	const char *root = "/sys/class/power_supply";
	char *found = NULL;
	GDir *dir = g_dir_open(root, 0, NULL);
	for (const char *n; dir && (n = g_dir_read_name(dir));) {
		char p[300];
		snprintf(p, sizeof p, "%s/%s/type", root, n);
		char *type = slurp(p);
		snprintf(p, sizeof p, "%s/%s/scope", root, n);
		char *scope = slurp(p);
		if (g_str_has_prefix(type, "Battery") && !g_str_has_prefix(scope, "Device") && (!found || strcmp(n, found) < 0)) {
			g_free(found);
			found = g_strdup(n);
		}
		g_free(type), g_free(scope);
	}
	if (dir) g_dir_close(dir);
	char *out = path[turn ^= 1];
	snprintf(out, sizeof path[0], "%s/%s/%s", root, found ? found : "BAT0", what);
	g_free(found);
	return out;
}

char *slurp(const char *path) {
	char *s = NULL;
	if (!g_file_get_contents(path, &s, NULL, NULL)) return g_strdup("");
	return s;
}

double now(void) {
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

char *desktop_get(const char *path, const char *key) {
	char *s = slurp(path), *out = NULL;
	bool in_entry = false;
	size_t kl = strlen(key);
	for (char *line = strtok(s, "\n"); line; line = strtok(NULL, "\n")) {
		if (line[0] == '[') { in_entry = strcmp(line, "[Desktop Entry]") == 0; continue; }
		if (in_entry && strncmp(line, key, kl) == 0 && line[kl] == '=') { out = g_strstrip(g_strdup(line + kl + 1)); break; }
	}
	g_free(s);
	return out;
}

static void child_setup(gpointer u) { (void)u; setsid(); }

void spawn(const char *const argv[]) {
	g_spawn_async(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL |
	              G_SPAWN_STDERR_TO_DEV_NULL, child_setup, NULL, NULL, NULL);
}

void launch_desktop(const char *path) {
	char *exec = desktop_get(path, "Exec");
	if (!exec) return;
	/* drop the %f %u ... placeholders (no files are being opened) */
	GString *cmd = g_string_new(NULL);
	for (char *c = exec; *c; c++) {
		if (*c == '%' && c[1]) { if (c[1] == '%') g_string_append_c(cmd, '%'); c++; continue; }
		g_string_append_c(cmd, *c);
	}
	char *term = desktop_get(path, "Terminal");
	if (term && !strcmp(term, "true")) g_string_prepend(cmd, "nival-term ");
	char **env = g_get_environ();
	const char *pre = getenv("NIVAL_LD_PRELOAD");
	if (pre && *pre) env = g_environ_setenv(env, "LD_PRELOAD", pre, TRUE);
	const char *argv[] = {"sh", "-c", cmd->str, NULL};
	g_spawn_async(NULL, (char **)argv, env, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL |
	              G_SPAWN_STDERR_TO_DEV_NULL, child_setup, NULL, NULL, NULL);
	g_strfreev(env);
	g_free(term);
	g_free(exec);
	g_string_free(cmd, TRUE);
}

/* ------------------------------------------------------------ cards */
void glass_panel(cairo_t *cr, double w, double h, bool urgent) {
	rounded(cr, 1, 1, w - 2, h - 2, 28);
	if (urgent) cairo_set_source_rgba(cr, 0.22, 0.02, 0.05, 0.70);
	else cairo_set_source_rgba(cr, 0, 0, 0, 0.62);
	cairo_fill_preserve(cr);
	const double glows[3][7] = {{0, 0, 0.55, 1, 1, 1, 0.11}, {w, h, 0.65, 0.45, 0.5, 0.8, 0.10}, {w * 0.85, 0, 0.35, 1, 1, 1, 0.08}};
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
	rounded(cr, 1, 1, w - 2, h - 2, 28);
	cairo_set_line_width(cr, 1.6);
	cairo_stroke(cr);
	rounded(cr, 4, 4, w - 8, h - 8, 25);
	cairo_set_line_width(cr, 0.6);
	cairo_stroke(cr);
	cairo_pattern_destroy(r);
}

cairo_surface_t *png_fit(const char *path, int w, int h) {
	cairo_surface_t *raw = cairo_image_surface_create_from_png(path);
	if (cairo_surface_status(raw) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(raw); return NULL; }
	int sw = cairo_image_surface_get_width(raw), sh = cairo_image_surface_get_height(raw);
	double k = fmin((double)w / sw, (double)h / sh);
	int ow = MAX(1, (int)(sw * k)), oh = MAX(1, (int)(sh * k));
	cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, ow, oh);
	cairo_t *cr = cairo_create(out);
	cairo_scale(cr, k, k);
	cairo_set_source_surface(cr, raw, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
	cairo_paint(cr);
	cairo_destroy(cr);
	cairo_surface_destroy(raw);
	return out;
}

cairo_surface_t *icon_symbolic(const char *name, int size) {
	char sym[300];
	snprintf(sym, sizeof sym, "%s-symbolic", name);
	cairo_surface_t *s = name[0] != '/' ? icon_load(sym, size) : NULL;
	if (!s) return icon_load(name, size);
	cairo_surface_t *white = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, cairo_image_surface_get_width(s),
	                                                    cairo_image_surface_get_height(s));
	cairo_t *cr = cairo_create(white);
	cairo_set_source_rgba(cr, 1, 1, 1, 1);
	cairo_mask_surface(cr, s, 0, 0);
	cairo_destroy(cr);
	cairo_surface_destroy(s);
	return white;
}

void gwin_opacity(GWin *w, double a) {
	unsigned long v = (unsigned long)(fmax(0, fmin(1, a)) * 0xffffffffUL);
	if (a >= 1) XDeleteProperty(G.d, w->id, A("_NET_WM_WINDOW_OPACITY"));
	else XChangeProperty(G.d, w->id, A("_NET_WM_WINDOW_OPACITY"), XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&v, 1);
}

int frame_ms(void) {
	static double asked = -10;
	static int ms = 16;
	if (now() - asked < 2) return ms;
	asked = now();
	double best = 0;
	XRRScreenResources *r = XRRGetScreenResourcesCurrent(G.d, G.root);
	for (int i = 0; r && i < r->ncrtc; i++) {
		XRRCrtcInfo *c = XRRGetCrtcInfo(G.d, r, r->crtcs[i]);
		for (int k = 0; c && c->mode && k < r->nmode; k++) {
			XRRModeInfo *m = &r->modes[k];
			if (m->id == c->mode && m->hTotal && m->vTotal) best = fmax(best, (double)m->dotClock / m->hTotal / m->vTotal);
		}
		if (c) XRRFreeCrtcInfo(c);
	}
	if (r) XRRFreeScreenResources(r);
	/* above 240 Hz the eye gains nothing from a dock, and drawing more would only cost power */
	ms = best < 50 ? 16 : (int)fmax(4, round(1000 / best));
	if (best > 50 && best < 66) ms = 16;
	return ms;
}
