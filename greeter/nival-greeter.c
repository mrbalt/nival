/* The Nival login screen in C: clock, round picture, one password pill, power buttons. No toolkit, so it is there at once.
 * F1, a crash or any error: the launcher (nival-greeter) starts the login screen from before. */
#define _GNU_SOURCE
#include <X11/XKBlib.h>
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/cursorfont.h>
#include <X11/extensions/Xrandr.h>
#include <X11/keysym.h>
#include <cairo/cairo-xlib.h>
#include <glib-unix.h>
#include <gio/gio.h>
#include <locale.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* the parts of LightDM's library used here (its header files are not installed) */
typedef struct LightDMGreeter LightDMGreeter; typedef struct LightDMUser LightDMUser; typedef struct LightDMUserList LightDMUserList;
LightDMGreeter *lightdm_greeter_new(void);
gboolean lightdm_greeter_connect_to_daemon_sync(LightDMGreeter *, GError **), lightdm_greeter_authenticate(LightDMGreeter *, const char *, GError **), lightdm_greeter_respond(LightDMGreeter *, const char *, GError **);
gboolean lightdm_greeter_cancel_authentication(LightDMGreeter *, GError **), lightdm_greeter_get_is_authenticated(LightDMGreeter *), lightdm_greeter_start_session_sync(LightDMGreeter *, const char *, GError **);
const char *lightdm_greeter_get_select_user_hint(LightDMGreeter *), *lightdm_greeter_get_default_session_hint(LightDMGreeter *), *lightdm_user_get_name(LightDMUser *);
LightDMUserList *lightdm_user_list_get_instance(void); GList *lightdm_user_list_get_users(LightDMUserList *); uid_t lightdm_user_get_uid(LightDMUser *);
gboolean lightdm_get_can_suspend(void), lightdm_get_can_restart(void), lightdm_get_can_shutdown(void), lightdm_suspend(GError **), lightdm_restart(GError **), lightdm_shutdown(GError **);

#define SHARE "/usr/share/nival-greeter"
#define WALLPAPER "/usr/share/backgrounds/nival-login"
typedef struct { const char *label; int kind; gboolean (*act)(GError **); } Button;
static struct {
	Display *d; Window win; int w, h; double k; cairo_surface_t *out, *frame, *back, *logo; XIC ic; bool demo;
	LightDMGreeter *g; GPtrArray *names; unsigned index; const char *user;
	char pass[512], message[256], *answer; bool prompted, busy, caps, bad;
	double shake, started, eased[4], fade; int hover; Button b[3]; int nb; guint anim; int code;
} S;
static GMainLoop *loop;
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }

/* ---- drawing */
static void pill(cairo_t *c, double x, double y, double w, double h) { double r = h / 2; cairo_new_sub_path(c); cairo_arc(c, x + w - r, y + r, r, -M_PI / 2, M_PI / 2); cairo_arc(c, x + r, y + r, r, M_PI / 2, 3 * M_PI / 2); cairo_close_path(c); }
static void glass(cairo_t *c, double light, double edge, double top, double bottom) {
	cairo_set_source_rgba(c, .04, .04, .05, .50); cairo_fill_preserve(c); cairo_set_source_rgba(c, 1, 1, 1, light); cairo_fill_preserve(c);
	cairo_pattern_t *p = cairo_pattern_create_linear(0, top, 0, bottom); cairo_pattern_add_color_stop_rgba(p, 0, 1, 1, 1, fmin(1, edge * 1.5)); cairo_pattern_add_color_stop_rgba(p, .45, 1, 1, 1, edge * .35); cairo_pattern_add_color_stop_rgba(p, 1, 1, 1, 1, edge * .8);
	cairo_set_source(c, p); cairo_set_line_width(c, 1.4); cairo_stroke(c); cairo_pattern_destroy(p);                       /* a rim lit from above, like the rest of Nival */
}
static int text(cairo_t *c, const char *s, const char *font, double cx, double y, double alpha) {
	PangoLayout *l = pango_cairo_create_layout(c); pango_cairo_context_set_resolution(pango_layout_get_context(l), 126);
	PangoFontDescription *f = pango_font_description_from_string(font); pango_layout_set_font_description(l, f); pango_font_description_free(f); pango_layout_set_text(l, s, -1);
	int w, h; pango_layout_get_pixel_size(l, &w, &h); cairo_move_to(c, cx - w / 2., y); cairo_set_source_rgba(c, 1, 1, 1, alpha); pango_cairo_show_layout(c, l); g_object_unref(l); return w;
}
static void layout(double *mid, double *face, double *pillY, double *row) { *mid = S.w / 2.; *face = S.h * .43; *pillY = *face + 185 * S.k; *row = S.h - 155 * S.k; }
static double button_x(int i) { return S.w / 2. + (i - (S.nb - 1) / 2.) * 130; }
static void draw(void) {
	double mid, face, py, row, k = S.k; layout(&mid, &face, &py, &row); char b[128], f[64]; time_t t = time(0); struct tm lt; localtime_r(&t, &lt); cairo_t *c = cairo_create(S.frame);
	double in = S.fade, up = (1 - in) * 14; cairo_set_source_surface(c, S.back, 0, 0); cairo_paint(c);
	cairo_push_group(c);
	strftime(b, 128, "%I:%M", &lt); snprintf(f, 64, "Inter Light %d", (int)(76 * k)); text(c, b[0] == '0' ? b + 1 : b, f, mid, S.h * .07 - up, 1);
	strftime(b, 128, "%A, %B %-d", &lt); snprintf(f, 64, "Inter %d", (int)(16 * k)); text(c, b, f, mid, S.h * .07 + 155 * k - up, .8);
	double r = 96 * k; cairo_new_sub_path(c); cairo_arc(c, mid, face, r, 0, 2 * M_PI); glass(c, .10, .45, face - r, face + r);
	if (S.logo) { int lw = cairo_image_surface_get_width(S.logo), lh = cairo_image_surface_get_height(S.logo); double s = 1.23 * r / fmax(lw, lh); cairo_save(c); cairo_translate(c, mid - lw * s / 2, face - lh * s / 2); cairo_scale(c, s, s); cairo_set_source_surface(c, S.logo, 0, 0); cairo_paint(c); cairo_restore(c); }
	text(c, S.user, "Inter Bold 18", mid, face + 118 * k, 1); if (S.names->len > 1) text(c, "Click to switch account", "Inter 9", mid, face + 158 * k, .45);
	double x = mid + sin(S.shake * 30) * 14 * S.shake; pill(c, x - 190, py, 380, 58); glass(c, .08, .38, py, py + 58);
	int n = g_utf8_strlen(S.pass, -1);
	if (!n) text(c, "Password", "Inter 12", x - 112, py + 17, .45);
	else { int show = n > 20 ? 20 : n; cairo_set_source_rgba(c, 1, 1, 1, .95); for (int i = 0; i < show; i++) { cairo_new_sub_path(c); cairo_arc(c, x - 160 + i * 13.5, py + 29, 4.2, 0, 2 * M_PI); cairo_fill(c); } }
	if (!S.busy && fmod(now() - S.started, 1.1) < .6) { cairo_rectangle(c, x - 170 + (n ? 3 + (n > 20 ? 20 : n) * 13.5 : 0), py + 19, 1.6, 20); cairo_set_source_rgba(c, 1, 1, 1, .9); cairo_fill(c); }
	cairo_new_sub_path(c); cairo_arc(c, x + 160, py + 29, 22, 0, 2 * M_PI); glass(c, .2 + .16 * S.eased[3], .5, py + 7, py + 51);
	cairo_set_line_cap(c, CAIRO_LINE_CAP_ROUND); cairo_set_line_join(c, CAIRO_LINE_JOIN_ROUND); cairo_set_source_rgb(c, 1, 1, 1); cairo_set_line_width(c, 2.5);
	if (S.busy) { double a = (now() - S.started) * 6; cairo_new_sub_path(c); cairo_arc(c, x + 160, py + 29, 9, a, a + 4.2); }                                            /* signing in: a turning ring */
	else { cairo_move_to(c, x + 151, py + 29); cairo_line_to(c, x + 169, py + 29); cairo_move_to(c, x + 162, py + 22); cairo_line_to(c, x + 169, py + 29); cairo_line_to(c, x + 162, py + 36); }
	cairo_stroke(c);
	if (*S.message) text(c, S.message, "Inter 11", mid, py + 74, .85); else if (S.caps) text(c, "Caps Lock is on", "Inter 11", mid, py + 74, .7);
	for (int i = 0; i < S.nb; i++) {
		double bx = button_x(i), e = S.eased[i], rr = 34 + 2.5 * e; cairo_new_sub_path(c); cairo_arc(c, bx, row, rr, 0, 2 * M_PI); glass(c, .10 + .14 * e, .4 + .15 * e, row - rr, row + rr); cairo_set_source_rgb(c, 1, 1, 1); cairo_set_line_width(c, 3); cairo_new_path(c);
#define RAD(a) ((a) * M_PI / 180)
		if (S.b[i].kind == 0) { cairo_arc(c, bx, row, 13, RAD(20), RAD(290)); cairo_curve_to(c, bx - 4, row - 5, bx + 2, row + 5, bx + 12, row + 4); }
		else if (S.b[i].kind == 1) { cairo_arc(c, bx, row, 12, RAD(-50), RAD(230)); cairo_stroke(c); cairo_move_to(c, bx + 8, row - 17); cairo_line_to(c, bx + 9, row - 8); cairo_line_to(c, bx, row - 8); }
		else { cairo_arc(c, bx, row + 1, 12, RAD(-55), RAD(235)); cairo_stroke(c); cairo_move_to(c, bx, row - 17); cairo_line_to(c, bx, row - 3); }
		cairo_stroke(c); text(c, S.b[i].label, "Inter 9", bx, row + 47, .75 + .25 * e);
	}
	cairo_pop_group_to_source(c); cairo_paint_with_alpha(c, in); cairo_destroy(c);
	c = cairo_create(S.out); cairo_set_operator(c, CAIRO_OPERATOR_SOURCE); cairo_set_source_surface(c, S.frame, 0, 0); cairo_paint(c); cairo_destroy(c); cairo_surface_flush(S.out); XFlush(S.d);
}
static gboolean step(gpointer u) {                                      /* runs only while something moves */
	(void)u; static double last; double t = now(), dt = last && t - last < .1 ? t - last : .016; last = t; bool more = S.busy; double e = 1 - exp(-dt * 14);
	for (int i = 0; i < 4; i++) { double goal = S.hover == i ? 1 : 0; S.eased[i] += (goal - S.eased[i]) * e; if (fabs(goal - S.eased[i]) > .01) more = true; else S.eased[i] = goal; }
	if (S.fade < 1) { double s = fmin(1, (t - S.started) / .28); S.fade = 1 - pow(1 - s, 3); more = true; }
	if (S.shake > 0) { S.shake = fmax(0, S.shake - dt * 2.5); more = true; }
	draw(); if (more) return G_SOURCE_CONTINUE; S.anim = 0; last = 0; return G_SOURCE_REMOVE;
}
static void moving(void) { if (!S.anim) S.anim = g_timeout_add(8, step, 0); }
static gboolean blink(gpointer u) { (void)u; if (!S.anim) draw(); return G_SOURCE_CONTINUE; }

/* ---- signing in */
static void wipe(void) { explicit_bzero(S.pass, sizeof S.pass); }
static void forget_answer(void) { if (S.answer) { explicit_bzero(S.answer, strlen(S.answer)); free(S.answer); S.answer = 0; } }
static void begin(void) { S.prompted = S.busy = false; forget_answer(); if (S.g) lightdm_greeter_authenticate(S.g, S.user, 0); }
static void answer(void) { S.prompted = false; lightdm_greeter_respond(S.g, S.answer, 0); forget_answer(); }
static void on_prompt(LightDMGreeter *g, const char *t, int kind, gpointer u) { (void)g; (void)t; (void)kind; (void)u; S.prompted = true; if (S.answer) answer(); }       /* Enter may come before the question */
static void on_message(LightDMGreeter *g, const char *t, int kind, gpointer u) { (void)g; (void)kind; (void)u; snprintf(S.message, sizeof S.message, "%s", t); moving(); }
static char *last_file(void) { return g_build_filename(g_get_home_dir(), ".cache/nival-greeter/last-user", NULL); }
static void on_done(LightDMGreeter *g, gpointer u) {
	(void)u;
	if (lightdm_greeter_get_is_authenticated(g)) {
		char *p = last_file(), *dir = g_path_get_dirname(p); g_mkdir_with_parents(dir, 0700); g_file_set_contents(p, S.user, -1, 0); g_free(dir); g_free(p);
		const char *s = lightdm_greeter_get_default_session_hint(g); GError *e = 0; wipe();
		if (lightdm_greeter_start_session_sync(g, s && *s ? s : "nival", &e)) { S.code = 0; g_main_loop_quit(loop); return; }
		snprintf(S.message, sizeof S.message, "%s", e ? e->message : "The desktop could not start"); g_clear_error(&e); begin(); moving(); return;
	}
	strcpy(S.message, "Wrong password"); S.bad = true; S.shake = 1; wipe(); begin(); moving();
}
static void submit(void) {
	if (S.busy) return;
	forget_answer(); S.answer = strdup(S.pass); S.busy = true; S.message[0] = 0; moving(); if (S.g && S.prompted) answer();
}
static void next_user(void) { if (S.names->len < 2 || S.busy) return; S.index = (S.index + 1) % S.names->len; S.user = S.names->pdata[S.index]; if (S.g) lightdm_greeter_cancel_authentication(S.g, 0); wipe(); S.message[0] = 0; begin(); moving(); }

/* ---- keys and mouse */
static int at(double x, double y) { double mid, face, py, row; layout(&mid, &face, &py, &row); for (int i = 0; i < S.nb; i++) if (hypot(x - button_x(i), y - row) <= 40) return i; return hypot(x - mid - 160, y - py - 29) <= 24 ? 3 : -1; }
static void key(XKeyEvent *e) {
	char b[64] = ""; KeySym s = 0; Status st; int n = S.ic ? Xutf8LookupString(S.ic, e, b, 63, &s, &st) : XLookupString(e, b, 63, &s, 0); b[n > 0 && n < 64 ? n : 0] = 0;
	if (s == XK_F1) { S.code = 3; g_main_loop_quit(loop); return; }
	unsigned on = 0; XkbGetIndicatorState(S.d, XkbUseCoreKbd, &on); S.caps = on & 1;
	if (S.busy) return;
	if (s == XK_Return || s == XK_KP_Enter) { submit(); return; }
	if (s == XK_Escape || (s == XK_u && e->state & ControlMask)) wipe();
	else if (s == XK_BackSpace) { if (e->state & ControlMask) wipe(); else { char *q = g_utf8_find_prev_char(S.pass, S.pass + strlen(S.pass)); if (q) memset(q, 0, strlen(q)); } }
	else if (n > 0 && (unsigned char)b[0] >= 32 && b[0] != 127 && !(e->state & (ControlMask | Mod1Mask)) && g_utf8_validate(b, -1, 0) && strlen(S.pass) + n < sizeof S.pass) { strcat(S.pass, b); S.message[0] = 0; }
	else { moving(); return; }
	explicit_bzero(b, sizeof b); S.started = now() - 1.1; moving();                  /* the caret stays lit while typing */
}
static void click(XButtonEvent *e) {
	if (e->button != 1) return;
	double mid, face, py, row; layout(&mid, &face, &py, &row); int i = at(e->x, e->y);
	if (i == 3) submit(); else if (i >= 0) { GError *g = 0; if (S.b[i].act && !S.b[i].act(&g)) snprintf(S.message, sizeof S.message, "%s", g ? g->message : "That did not work"); g_clear_error(&g); moving(); }
	else if (fabs(e->x - mid) < 130 && e->y > face - 100 * S.k && e->y < face + 160 * S.k) next_user();
}
static gboolean events(gint fd, GIOCondition cond, gpointer u) {
	(void)fd; (void)u; if (cond & (G_IO_HUP | G_IO_ERR)) exit(4);
	while (XPending(S.d)) { XEvent e; XNextEvent(S.d, &e); if (XFilterEvent(&e, None)) continue; if (e.type == MappingNotify) XRefreshKeyboardMapping(&e.xmapping);
		if (e.type == Expose && !e.xexpose.count) draw(); else if (e.type == KeyPress) key(&e.xkey); else if (e.type == ButtonPress) click(&e.xbutton);
		else if (e.type == MotionNotify) { int i = at(e.xmotion.x, e.xmotion.y); if (i != S.hover) { S.hover = i; moving(); } } }
	return G_SOURCE_CONTINUE;
}
static gboolean x_waiting(GSource *s, gint *t) { (void)s; *t = -1; return XPending(S.d) > 0; }
static gboolean x_check(GSource *s) { (void)s; return XPending(S.d) > 0; }
static gboolean x_go(GSource *s, GSourceFunc f, gpointer u) { (void)s; (void)f; (void)u; return events(0, 0, 0); }
static int by_uid(const void *a, const void *b) { return (int)lightdm_user_get_uid(*(LightDMUser **)a) - (int)lightdm_user_get_uid(*(LightDMUser **)b); }

/* the wallpaper at this screen's size, darkened a little; kept as a ready picture, because unpacking a PNG is the slowest step */
static void backdrop(void) {
	S.back = cairo_image_surface_create(CAIRO_FORMAT_RGB24, S.w, S.h); struct stat a, b; char *keep = g_strdup_printf("%s/.cache/nival-greeter/back-%dx%d", g_get_home_dir(), S.w, S.h); int stride = cairo_image_surface_get_stride(S.back); size_t size = (size_t)stride * S.h;
	if (!stat(keep, &a) && (size_t)a.st_size == size && !stat(WALLPAPER ".png", &b) && a.st_mtime >= b.st_mtime) { FILE *f = fopen(keep, "re"); bool ok = f && fread(cairo_image_surface_get_data(S.back), 1, size, f) == size; if (f) fclose(f); if (ok) { cairo_surface_mark_dirty(S.back); g_free(keep); return; } }
	cairo_t *c = cairo_create(S.back); cairo_surface_t *p = cairo_image_surface_create_from_png(WALLPAPER ".png");
	if (!cairo_surface_status(p)) { double w = cairo_image_surface_get_width(p), h = cairo_image_surface_get_height(p), s = fmax(S.w / w, S.h / h); cairo_translate(c, (S.w - w * s) / 2, (S.h - h * s) / 2); cairo_scale(c, s, s); cairo_set_source_surface(c, p, 0, 0); cairo_paint(c); cairo_identity_matrix(c); cairo_set_source_rgba(c, 0, 0, 0, .25); cairo_paint(c); }
	else { cairo_set_source_rgb(c, .04, .05, .08); cairo_paint(c); }
	cairo_surface_destroy(p); cairo_destroy(c); cairo_surface_flush(S.back); char *dir = g_path_get_dirname(keep); g_mkdir_with_parents(dir, 0700); g_file_set_contents(keep, (char *)cairo_image_surface_get_data(S.back), size, 0); g_free(dir); g_free(keep);
}
int main(int argc, char **argv) {
	setlocale(LC_ALL, ""); double t0 = now(); S.demo = argc > 1 && !strcmp(argv[1], "--demo"); S.hover = -1; S.code = 1; S.names = g_ptr_array_new(); loop = g_main_loop_new(0, FALSE);
	S.d = XOpenDisplay(0); if (!S.d) return 4;
	Window root = DefaultRootWindow(S.d); int sx = 0, sy = 0, n = 0, scr = DefaultScreen(S.d); S.w = DisplayWidth(S.d, scr); S.h = DisplayHeight(S.d, scr);
	XRRMonitorInfo *m = XRRGetMonitors(S.d, root, True, &n); if (m && n > 0) { int p = 0; for (int i = 0; i < n; i++) if (m[i].primary) p = i; sx = m[p].x; sy = m[p].y; S.w = m[p].width; S.h = m[p].height; } if (m) XRRFreeMonitors(m);
	S.k = fmin(1, S.h / 1000.); XSetWindowBackground(S.d, root, BlackPixel(S.d, scr)); XClearWindow(S.d, root);                                  /* other screens stay black */
	XSetWindowAttributes a = {.override_redirect = True, .background_pixmap = None, .event_mask = ExposureMask | KeyPressMask | ButtonPressMask | PointerMotionMask, .cursor = XCreateFontCursor(S.d, XC_left_ptr)}; XDefineCursor(S.d, root, a.cursor);
	S.win = XCreateWindow(S.d, root, sx, sy, S.w, S.h, 0, CopyFromParent, InputOutput, CopyFromParent, CWOverrideRedirect | CWBackPixmap | CWEventMask | CWCursor, &a); XStoreName(S.d, S.win, "Nival login");
	XSetLocaleModifiers(""); XIM im = XOpenIM(S.d, 0, 0, 0); if (im) S.ic = XCreateIC(im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing, XNClientWindow, S.win, NULL);
	S.out = cairo_xlib_surface_create(S.d, S.win, DefaultVisual(S.d, scr), S.w, S.h); S.frame = cairo_image_surface_create(CAIRO_FORMAT_RGB24, S.w, S.h); backdrop();
	S.logo = cairo_image_surface_create_from_png(SHARE "/logo.png"); if (cairo_surface_status(S.logo)) S.logo = 0;
	if (S.demo) { S.user = "demo"; g_ptr_array_add(S.names, "demo"); }
	else {
		S.g = lightdm_greeter_new(); g_signal_connect(S.g, "show-prompt", G_CALLBACK(on_prompt), 0); g_signal_connect(S.g, "show-message", G_CALLBACK(on_message), 0); g_signal_connect(S.g, "authentication-complete", G_CALLBACK(on_done), 0);
		GError *e = 0; if (!lightdm_greeter_connect_to_daemon_sync(S.g, &e)) { fprintf(stderr, "no connection to LightDM: %s\n", e ? e->message : "?"); return 5; }
		GPtrArray *us = g_ptr_array_new(); for (GList *l = lightdm_user_list_get_users(lightdm_user_list_get_instance()); l; l = l->next) g_ptr_array_add(us, l->data);
		if (!us->len) { fprintf(stderr, "no accounts\n"); return 6; }
		qsort(us->pdata, us->len, sizeof(void *), by_uid); for (unsigned i = 0; i < us->len; i++) g_ptr_array_add(S.names, g_strdup(lightdm_user_get_name(us->pdata[i])));      /* the first account made comes first */
		char *p = last_file(), *was = 0; g_file_get_contents(p, &was, 0, 0); if (was) g_strstrip(was); const char *want[] = {was, lightdm_greeter_get_select_user_hint(S.g)};                        /* whoever signed in last is chosen */
		for (int w = 0; w < 2; w++) for (unsigned i = 0; want[w] && i < S.names->len; i++) if (!strcmp(S.names->pdata[i], want[w])) S.index = i;
		S.user = S.names->pdata[S.index]; g_free(was); g_free(p); g_ptr_array_free(us, TRUE);
	}
	if (S.demo || lightdm_get_can_suspend()) S.b[S.nb++] = (Button){"Sleep", 0, S.demo ? 0 : lightdm_suspend};
	if (S.demo || lightdm_get_can_restart()) S.b[S.nb++] = (Button){"Restart", 1, S.demo ? 0 : lightdm_restart};
	if (S.demo || lightdm_get_can_shutdown()) S.b[S.nb++] = (Button){"Shut down", 2, S.demo ? 0 : lightdm_shutdown};
	XMapRaised(S.d, S.win); XSync(S.d, False); for (int i = 0; i < 100 && XGrabKeyboard(S.d, S.win, True, GrabModeAsync, GrabModeAsync, CurrentTime) != GrabSuccess; i++) usleep(10000);
	XSetInputFocus(S.d, S.win, RevertToPointerRoot, CurrentTime); unsigned on = 0; XkbGetIndicatorState(S.d, XkbUseCoreKbd, &on); S.caps = on & 1;
	static GSourceFuncs fn = {x_waiting, x_check, x_go, 0, 0, 0}; GSource *src = g_source_new(&fn, sizeof(GSource)); g_source_add_unix_fd(src, ConnectionNumber(S.d), G_IO_IN | G_IO_HUP | G_IO_ERR); g_source_attach(src, 0);
	S.started = now(); draw(); moving(); begin(); g_timeout_add(550, blink, 0); if (getenv("NIVAL_TIMES")) fprintf(stderr, "ready in %.0f ms\n", (now() - t0) * 1000);
	g_main_loop_run(loop); XUngrabKeyboard(S.d, CurrentTime); wipe(); XCloseDisplay(S.d); return S.code;
}
