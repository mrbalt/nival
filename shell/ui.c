/* See ui.h. */
#include "ui.h"
#include <X11/keysym.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void ui_read_accent(UI *u) {
	char p[600];
	snprintf(p, sizeof p, "%s/.config/modern/settings.env", G.home);
	char *env = slurp(p);
	u->accent[0] = 0x5b / 255.0, u->accent[1] = 0x6c / 255.0, u->accent[2] = 0xc9 / 255.0;
	char *at = strstr(env, "ACCENT=");
	if (at) {
		at += 7;
		while (*at == '\'' || *at == '"') at++;
		unsigned r, g, b;
		if (*at == '#' && sscanf(at + 1, "%2x%2x%2x", &r, &g, &b) == 3)
			u->accent[0] = r / 255.0, u->accent[1] = g / 255.0, u->accent[2] = b / 255.0;
	}
	g_free(env);
}

void ui_init(UI *u, GWin *w) {
	memset(u, 0, sizeof *u);
	u->win = w;
	u->mx = u->my = -1000;
	u->anim = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	u->last = now();
	ui_read_accent(u);
	XIM im = XOpenIM(G.d, NULL, NULL, NULL);
	if (im) u->ic = XCreateIC(im, XNInputStyle, XIMPreeditNothing | XIMStatusNothing, XNClientWindow, w->id,
	                          XNFocusWindow, w->id, NULL);
}

bool ui_event(UI *u, XEvent *e) {
	switch (e->type) {
	case MotionNotify:
		u->mx = e->xmotion.x, u->my = e->xmotion.y;
		return true;
	case LeaveNotify:
		if (!u->down) u->mx = u->my = -1000;
		return true;
	case ButtonPress:
		u->mx = e->xbutton.x, u->my = e->xbutton.y;
		if (e->xbutton.button == 4) u->wheel = -1;
		else if (e->xbutton.button == 5) u->wheel = 1;
		else if (e->xbutton.button == 1) u->down = true, u->pressed = true;
		return true;
	case ButtonRelease:
		u->mx = e->xbutton.x, u->my = e->xbutton.y;
		if (e->xbutton.button == 1) u->down = false, u->released = true;
		return true;
	case KeyPress: {
		char buf[64] = "";
		KeySym k = NoSymbol;
		Status st;
		int len = u->ic ? Xutf8LookupString(u->ic, &e->xkey, buf, sizeof buf - 1, &k, &st)
		                : XLookupString(&e->xkey, buf, sizeof buf - 1, &k, NULL);
		buf[len > 0 ? len : 0] = 0;
		u->key = k;
		u->key_state = e->xkey.state;
		if ((unsigned char)buf[0] >= 32 && buf[0] != 127 && !(e->xkey.state & (ControlMask | Mod1Mask)))
			snprintf(u->typed, sizeof u->typed, "%s", buf);
		return true;
	}
	}
	return false;
}

void ui_begin(UI *u, cairo_t *cr) {
	u->cr = cr;
	u->again = false;
	if (u->pressed) {
		g_free(u->active);
		u->active = NULL;
		u->hit_any = false;
	}
}

void ui_end(UI *u) {
	if (u->released) { g_free(u->active); u->active = NULL; }
	u->pressed = u->released = false;
	u->wheel = 0;
	u->typed[0] = 0;
	u->key = NoSymbol;
	u->last = now();
	u->cr = NULL;
}

bool ui_inside(UI *u, Rect r) { return u->mx >= r.x && u->mx < r.x + r.w && u->my >= r.y && u->my < r.y + r.h; }

/* eases toward goal; about 200 ms like the style sheet's transitions */
double ui_ease(UI *u, const char *id, double goal, double speed) {
	double *v = g_hash_table_lookup(u->anim, id);
	if (!v) {
		v = g_new(double, 1);
		*v = goal;
		g_hash_table_insert(u->anim, g_strdup(id), v);
	}
	double dt = fmin(0.05, fmax(0.001, now() - u->last));
	*v += (goal - *v) * (1 - exp(-dt * speed));
	if (fabs(goal - *v) < 0.01) *v = goal;
	else u->again = true;
	return *v;
}

/* ------------------------------------------------------------ text */
static PangoLayout *lay(UI *u, const char *s, const char *font, int width) {
	PangoLayout *l = text(u->cr, font, s);
	if (width > 0) {
		pango_layout_set_width(l, width * PANGO_SCALE);
		pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
	}
	return l;
}

int ui_text(UI *u, const char *s, const char *font, double x, double y, double alpha, int width, bool shadow) {
	PangoLayout *l = lay(u, s, font, width);
	int w, h;
	text_size(l, &w, &h);
	if (shadow) {                                   /* text-shadow: 0 1px 2px rgba(0,0,0,0.55) */
		cairo_move_to(u->cr, x, y + 1);
		cairo_set_source_rgba(u->cr, 0, 0, 0, 0.45 * alpha);
		pango_cairo_show_layout(u->cr, l);
	}
	cairo_move_to(u->cr, x, y);
	cairo_set_source_rgba(u->cr, 1, 1, 1, alpha);
	pango_cairo_show_layout(u->cr, l);
	g_object_unref(l);
	return h;
}

int ui_text_height(UI *u, const char *s, const char *font, int width) {
	PangoLayout *l = text(u->cr, font, s);
	if (width > 0) {
		pango_layout_set_width(l, width * PANGO_SCALE);
		pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
	}
	int w, h;
	text_size(l, &w, &h);
	g_object_unref(l);
	return h;
}

int ui_text_width(UI *u, const char *s, const char *font) {
	PangoLayout *l = text(u->cr, font, s);
	int w, h;
	text_size(l, &w, &h);
	g_object_unref(l);
	return w;
}

/* ------------------------------------------------------------ glass controls */
/* button, entry, .bubble from the style sheet: hardly any fill, light caught on the top-left and
 * bottom-right edges, a soft shadow; brighter on hover, filled when pressed, accent when on */
static void paint_surface(UI *u, cairo_t *cr, Rect r, double radius, double hover, bool on, double press, bool disabled) {
	radius = fmin(radius, fmin(r.w, r.h) / 2);
	if (disabled) cairo_push_group(cr);
	for (int i = 3; i >= 1; i--) {                  /* 0 8px 22px rgba(0,0,0,.28..35) */
		double grow = i * 4;
		rounded(cr, r.x - grow / 2, r.y + 6 - grow / 2 + i, r.w + grow, r.h + grow, radius + grow / 2);
		cairo_set_source_rgba(cr, 0, 0, 0, (0.07 + 0.02 * hover) / i);
		cairo_fill(cr);
	}
	rounded(cr, r.x, r.y, r.w, r.h, radius);
	double fill = 0.34;
	cairo_set_source_rgba(cr, 0, 0, 0, fill);
	cairo_fill_preserve(cr);
	if (hover > 0) {
		cairo_set_source_rgba(cr, 1, 1, 1, 0.10 * hover);
		cairo_fill_preserve(cr);
	}
	if (press > 0) {
		cairo_set_source_rgba(cr, 1, 1, 1, 0.12 * press);
		cairo_fill_preserve(cr);
	}
	if (on) {
		cairo_set_source_rgba(cr, u->accent[0], u->accent[1], u->accent[2], 0.55);
		cairo_fill_preserve(cr);
	}
	double a = 150 * M_PI / 180;                    /* linear-gradient(150deg, ...) */
	double dx = sin(a) * r.w, dy = -cos(a) * r.h;
	cairo_pattern_t *g = cairo_pattern_create_linear(r.x + r.w / 2 - dx / 2, r.y + r.h / 2 - dy / 2,
	                                                 r.x + r.w / 2 + dx / 2, r.y + r.h / 2 + dy / 2);
	cairo_pattern_add_color_stop_rgba(g, 0, 1, 1, 1, 0.11);
	cairo_pattern_add_color_stop_rgba(g, 0.38, 1, 1, 1, 0.015);
	cairo_pattern_add_color_stop_rgba(g, 0.70, 1, 1, 1, 0);
	cairo_pattern_add_color_stop_rgba(g, 1, 1, 1, 1, 0.07);
	cairo_set_source(cr, g);
	cairo_fill(cr);
	cairo_pattern_destroy(g);
	if (hover > 0) {                                /* inset 0 0 18px rgba(255,255,255,.14) */
		rounded(cr, r.x + 2, r.y + 2, r.w - 4, r.h - 4, radius - 2);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.05 * hover);
		cairo_set_line_width(cr, 4);
		cairo_stroke(cr);
	}
	/* inset 1px 1px 0 (top-left) and -1px -1px 0 (bottom-right) */
	double tl = 0.30 + 0.45 * hover, br = 0.14 + 0.31 * hover;
	cairo_pattern_t *rimg = cairo_pattern_create_linear(r.x, r.y, r.x + r.w, r.y + r.h);
	cairo_pattern_add_color_stop_rgba(rimg, 0, 1, 1, 1, tl);
	cairo_pattern_add_color_stop_rgba(rimg, 0.5, 1, 1, 1, tl * 0.25);
	cairo_pattern_add_color_stop_rgba(rimg, 1, 1, 1, 1, br);
	rounded(cr, r.x + 0.75, r.y + 0.75, r.w - 1.5, r.h - 1.5, radius - 0.75);
	cairo_set_source(cr, rimg);
	cairo_set_line_width(cr, 1.2);
	cairo_stroke(cr);
	cairo_pattern_destroy(rimg);
	if (disabled) {
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, 0.45);
	}
}

/* Painting the shadows and gradients for every control on every frame made Settings slow, so each
 * distinct look is painted once into a picture and copied from then on. */
#define EDGE 16                      /* room around the control for its shadow */
void ui_glass_surface(UI *u, Rect r, double radius, double hover, bool on, double press, bool disabled) {
	static GHashTable *looks;
	if (!looks) looks = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)cairo_surface_destroy);
	int w = (int)lround(r.w), h = (int)lround(r.h);
	if (w < 1 || h < 1) return;
	int hv = (int)lround(hover * 6), pv = (int)lround(press * 4);      /* a few steps are enough to look smooth */
	char key[120];
	snprintf(key, sizeof key, "%d %d %.0f %d %d %d %d %.2f %.2f %.2f", w, h, radius, hv, pv, on, disabled,
	         u->accent[0], u->accent[1], u->accent[2]);
	cairo_surface_t *s = g_hash_table_lookup(looks, key);
	if (!s) {
		if (g_hash_table_size(looks) > 160) g_hash_table_remove_all(looks);
		s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w + 2 * EDGE, h + 2 * EDGE);
		cairo_t *cr = cairo_create(s);
		paint_surface(u, cr, (Rect){EDGE, EDGE, w, h}, radius, hv / 6.0, on, pv / 4.0, disabled);
		cairo_destroy(cr);
		g_hash_table_insert(looks, g_strdup(key), s);
	}
	cairo_set_source_surface(u->cr, s, round(r.x) - EDGE, round(r.y) - EDGE);
	cairo_paint(u->cr);
}

static bool clicked(UI *u, const char *id, Rect r, bool disabled) {
	bool hot = ui_inside(u, r) && !disabled;
	if (hot && u->pressed) {
		g_free(u->active);
		u->active = g_strdup(id);
		u->hit_any = true;
	}
	return hot && u->released && u->active && !strcmp(u->active, id);
}

bool ui_hit(UI *u, const char *id, Rect r) { return clicked(u, id, r, false); }

bool ui_button(UI *u, const char *id, Rect r, const char *label, int flags) {
	bool disabled = flags & UI_DISABLED;
	bool hot = ui_inside(u, r) && !disabled;
	bool held = hot && u->down && u->active && !strcmp(u->active, id);
	char key[200];
	snprintf(key, sizeof key, "%s#hover", id);
	double hover = ui_ease(u, key, hot ? 1 : 0, 16);
	snprintf(key, sizeof key, "%s#press", id);
	double press = ui_ease(u, key, held ? 1 : 0, 30);
	bool fire = clicked(u, id, r, disabled);
	ui_glass_surface(u, r, (flags & UI_ROUND) ? r.h / 2 : (r.h > 60 ? 28 : r.h / 2), hover, flags & UI_ON, press, disabled);
	if (label && *label) {
		const char *font = (flags & UI_BOLD) ? "Inter Bold 11" : "Inter 11";
		int tw = ui_text_width(u, label, font);
		int th = ui_text_height(u, label, font, 0);
		if (disabled) cairo_push_group(u->cr);
		ui_text(u, label, font, r.x + (r.w - MIN(tw, r.w - 24)) / 2, r.y + (r.h - th) / 2, 1, (int)r.w - 24, true);
		if (disabled) { cairo_pop_group_to_source(u->cr); cairo_paint_with_alpha(u->cr, 0.45); }
	}
	return fire;
}

bool ui_slider(UI *u, const char *id, Rect r, double *value, double lo, double hi) {
	cairo_t *cr = u->cr;
	bool hot = ui_inside(u, (Rect){r.x - 10, r.y - 8, r.w + 20, r.h + 16});
	if (hot && u->pressed) {
		g_free(u->active);
		u->active = g_strdup(id);
		u->hit_any = true;
	}
	bool dragging = u->down && u->active && !strcmp(u->active, id);
	bool changed = false;
	if (dragging || (hot && u->pressed)) {
		double v = lo + (hi - lo) * fmax(0, fmin(1, (u->mx - r.x) / r.w));
		v = round(v);
		if (v != *value) { *value = v; changed = true; }
	}
	if (hot && u->wheel && !u->in_scroll) {
		*value = fmax(lo, fmin(hi, *value - u->wheel * 5));
		changed = true;
	}
	double share = (*value - lo) / (hi - lo);
	double cy = r.y + r.h / 2;
	rounded(cr, r.x, cy - 4, r.w, 8, 4);            /* trough */
	cairo_set_source_rgba(cr, 1, 1, 1, 0.14);
	cairo_fill(cr);
	if (share > 0) {                                /* highlight */
		rounded(cr, r.x, cy - 4, fmax(8, r.w * share), 8, 4);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.85);
		cairo_fill(cr);
	}
	char key[200];
	snprintf(key, sizeof key, "%s#knob", id);
	double grow = ui_ease(u, key, dragging ? 1 : hot ? 0.5 : 0, 18);
	double kx = r.x + r.w * share, kr = 9 + grow * 2;
	for (int i = 3; i >= 1; i--) {                  /* box-shadow: 0 2px 8px rgba(0,0,0,.5) */
		cairo_arc(cr, kx, cy + 2, kr + i * 1.5, 0, 2 * M_PI);
		cairo_set_source_rgba(cr, 0, 0, 0, 0.16 / i);
		cairo_fill(cr);
	}
	cairo_arc(cr, kx, cy, kr, 0, 2 * M_PI);
	cairo_set_source_rgba(cr, 1, 1, 1, 1);
	cairo_fill(cr);
	return changed;
}

static bool entry(UI *u, const char *id, Rect r, GString *s, const char *placeholder, bool *enter, bool secret) {
	cairo_t *cr = u->cr;
	bool hot = ui_inside(u, r);
	if (hot && u->pressed) {
		g_free(u->focus);
		u->focus = g_strdup(id);
		u->hit_any = true;
	}
	bool focused = u->focus && !strcmp(u->focus, id);
	bool changed = false;
	if (enter) *enter = false;
	if (focused) {
		if (u->typed[0]) { g_string_append(s, u->typed); changed = true; }
		if (u->key == XK_BackSpace && s->len) {
			const char *prev = g_utf8_find_prev_char(s->str, s->str + s->len);
			g_string_truncate(s, prev ? (gsize)(prev - s->str) : 0);
			if (u->key_state & ControlMask) g_string_truncate(s, 0);
			changed = true;
		}
		if ((u->key == XK_Return || u->key == XK_KP_Enter) && enter) *enter = true;
	}
	char key[200];
	snprintf(key, sizeof key, "%s#hover", id);
	double hover = ui_ease(u, key, hot || focused ? 1 : 0, 16);
	ui_glass_surface(u, r, r.h / 2, hover * 0.6, false, 0, false);
	bool plain = g_str_has_prefix(id, "plain:");     /* not a search box: no magnifier */
	double in = plain ? 18 : 36;
	if (!plain) {
	cairo_set_source_rgba(cr, 1, 1, 1, 0.75);       /* magnifier */
	cairo_set_line_width(cr, 1.6);
	double mx = r.x + 20, my = r.y + r.h / 2 - 1.5;
	cairo_new_path(cr);   /* or a line is drawn from wherever the last text ended */
	cairo_arc(cr, mx, my, 5.5, 0, 2 * M_PI);
	cairo_stroke(cr);
	cairo_move_to(cr, mx + 4, my + 4);
	cairo_line_to(cr, mx + 8, my + 8);
	cairo_stroke(cr);
	}
	bool empty = !s->len;
	GString *dots = g_string_new(NULL);
	for (long i = secret ? g_utf8_strlen(s->str, -1) : 0; i > 0; i--) g_string_append(dots, "•");
	PangoLayout *l = text(cr, "Inter 11", empty ? placeholder : secret ? dots->str : s->str);
	g_string_free(dots, TRUE);
	pango_layout_set_width(l, (int)(r.w - in - 16) * PANGO_SCALE);
	pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_START);
	int tw, th;
	text_size(l, &tw, &th);
	cairo_move_to(cr, r.x + in, r.y + (r.h - th) / 2);
	cairo_set_source_rgba(cr, 1, 1, 1, empty ? 0.5 : 1);
	pango_cairo_show_layout(cr, l);
	g_object_unref(l);
	if (focused && fmod(now(), 1.1) < 0.6) {        /* caret-color: #ffffff */
		double cx = r.x + in + (empty ? 0 : MIN(tw, r.w - in - 16)) + 1;
		cairo_rectangle(cr, cx, r.y + 9, 1.5, r.h - 18);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.95);
		cairo_fill(cr);
	}
	return changed;
}

bool ui_entry(UI *u, const char *id, Rect r, GString *s, const char *placeholder, bool *enter) {
	return entry(u, id, r, s, placeholder, enter, false);
}

bool ui_entry_secret(UI *u, const char *id, Rect r, GString *s, const char *placeholder, bool *enter) {
	return entry(u, id, r, s, placeholder, enter, true);
}

static GHashTable *icons;

cairo_surface_t *ui_symbolic(const char *name, int size) {
	if (!icons) icons = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)cairo_surface_destroy);
	char key[300];
	snprintf(key, sizeof key, "%d %s", size, name);
	cairo_surface_t *s = g_hash_table_lookup(icons, key);
	if (!s && (s = icon_symbolic(name, size))) g_hash_table_insert(icons, g_strdup(key), s);
	return s;
}

void ui_icons_forget(void) {
	if (icons) g_hash_table_remove_all(icons);
}

void ui_icon(UI *u, cairo_surface_t *s, double cx, double cy, double size) {
	if (!s) return;
	int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s);
	double k = size / fmax(w, h);
	cairo_save(u->cr);
	cairo_translate(u->cr, cx - w * k / 2, cy - h * k / 2);
	cairo_scale(u->cr, k, k);
	cairo_set_source_surface(u->cr, s, 0, 0);
	cairo_paint(u->cr);
	cairo_restore(u->cr);
}

/* there is no title bar, so any empty spot moves the window */
void ui_start_move(UI *u, XEvent *press) {
	XUngrabPointer(G.d, CurrentTime);
	client_message(u->win->id, "_NET_WM_MOVERESIZE", press->xbutton.x_root, press->xbutton.y_root, 8, 1, 1);
	u->down = false;
}

/* ------------------------------------------------------------ switches, check boxes, drop-downs */
bool ui_switch(UI *u, const char *id, double x, double y, bool *value) {
	Rect r = {x, y, 46, 24};
	bool fire = clicked(u, id, r, false);
	if (fire) *value = !*value;
	char key[200];
	snprintf(key, sizeof key, "%s#sw", id);
	double t = ui_ease(u, key, *value ? 1 : 0, 18);
	rounded(u->cr, x, y, 46, 24, 12);
	cairo_set_source_rgba(u->cr, 1 - t * (1 - u->accent[0]), 1 - t * (1 - u->accent[1]), 1 - t * (1 - u->accent[2]),
	                      0.14 + 0.5 * t);
	cairo_fill_preserve(u->cr);
	cairo_set_source_rgba(u->cr, 1, 1, 1, 0.30);
	cairo_set_line_width(u->cr, 1);
	cairo_stroke(u->cr);
	cairo_arc(u->cr, x + 12 + 22 * t, y + 12, 9, 0, 2 * M_PI);
	cairo_set_source_rgba(u->cr, 1, 1, 1, 1);
	cairo_fill(u->cr);
	return fire;
}

bool ui_check(UI *u, const char *id, Rect r, const char *label, bool *value) {
	bool fire = clicked(u, id, r, false);
	if (fire) *value = !*value;
	cairo_t *cr = u->cr;
	double by = r.y + (r.h - 18) / 2;
	rounded(cr, r.x + 1, by, 18, 18, 6);
	cairo_set_source_rgba(cr, 1, 1, 1, *value ? 0.85 : 0.10);
	cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, 1, 1, 1, 0.40);
	cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
	if (*value) {
		cairo_move_to(cr, r.x + 5, by + 9);
		cairo_line_to(cr, r.x + 8.5, by + 13);
		cairo_line_to(cr, r.x + 15, by + 5);
		cairo_set_source_rgba(cr, 0, 0, 0, 1);
		cairo_set_line_width(cr, 2);
		cairo_stroke(cr);
	}
	if (label && *label) {
		int th = ui_text_height(u, label, "Inter 11", 0);
		ui_text(u, label, "Inter 11", r.x + 28, r.y + (r.h - th) / 2, 1, (int)r.w - 28, true);
	}
	return fire;
}

typedef struct { UI *u; void (*pick)(int, void *); void *data; int index; } Choice;

static void chose(void *p) {
	Choice *c = p;
	c->pick(c->index, c->data);
}

static void combo_closed(void *p) {
	UI *u = p;
	if (u->win->draw) gwin_redraw(u->win);
}

void ui_combo(UI *u, const char *id, Rect r, const char *current, char **items, int n, void (*pick)(int, void *),
              void *data) {
	bool hot = ui_inside(u, r);
	char key[200];
	snprintf(key, sizeof key, "%s#hover", id);
	double hover = ui_ease(u, key, hot ? 1 : 0, 16);
	bool fire = clicked(u, id, r, false);
	ui_glass_surface(u, r, r.h / 2, hover, false, 0, false);
	int th = ui_text_height(u, "Ag", "Inter Bold 11", 0);
	ui_text(u, current ? current : "", "Inter Bold 11", r.x + 18, r.y + (r.h - th) / 2, 1, (int)r.w - 54, true);
	double cx = r.x + r.w - 22, cy = r.y + r.h / 2;
	cairo_move_to(u->cr, cx - 5, cy - 2);
	cairo_line_to(u->cr, cx, cy + 3);
	cairo_line_to(u->cr, cx + 5, cy - 2);
	cairo_set_source_rgba(u->cr, 1, 1, 1, 0.8);
	cairo_set_line_width(u->cr, 1.6);
	cairo_stroke(u->cr);
	if (fire && n > 0) {
		GlassMenu *m = gmenu_new();
		for (int i = 0; i < n; i++) {
			Choice *c = g_new(Choice, 1);
			*c = (Choice){u, pick, data, i};
			gmenu_add(m, items[i], chose, c, g_free);
		}
		int wx, wy;
		Window child;
		XTranslateCoordinates(G.d, u->win->id, G.root, (int)r.x, (int)(r.y + r.h - u->oy + 4), &wx, &wy, &child);
		u->down = false;
		gmenu_popup(m, wx, wy, combo_closed, u);
	}
}

/* ------------------------------------------------------------ scrolling */
void ui_scroll_begin(UI *u, Rect view, double *scroll) {
	cairo_save(u->cr);
	cairo_rectangle(u->cr, view.x, view.y, view.w, view.h);
	cairo_clip(u->cr);
	u->saved_my = u->my;
	if (!ui_inside(u, view) && !u->down) u->my = -10000;
	u->oy = *scroll;
	u->my += (int)*scroll;
	u->in_scroll = true;
	cairo_translate(u->cr, 0, -*scroll);
}

void ui_scroll_end(UI *u, Rect view, double content_h, double *scroll) {
	cairo_restore(u->cr);
	u->my = (int)u->saved_my;
	u->oy = 0;
	u->in_scroll = false;
	double most = fmax(0, content_h - view.h);
	if (u->wheel && ui_inside(u, view)) *scroll += u->wheel * 60;
	double want = fmax(0, fmin(most, *scroll));
	if (want != *scroll || u->wheel) u->again = true;
	*scroll = want;
	if (most > 0) {
		double bar = fmax(30, view.h * view.h / content_h), at = view.y + (view.h - bar) * *scroll / most;
		rounded(u->cr, view.x + view.w - 5, at, 4, bar, 2);
		cairo_set_source_rgba(u->cr, 1, 1, 1, 0.25);
		cairo_fill(u->cr);
	}
}
