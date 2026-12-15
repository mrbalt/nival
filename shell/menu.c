/* Glass pop-up menus: rounded dark glass, items light up under the mouse, one level of submenu,
 * long lists scroll with the wheel. */
#include "glass.h"
#include <X11/keysym.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define FONT "Inter 11"
#define EDGE 6          /* glass around the items */
#define ITEM_PAD_Y 7
#define ITEM_PAD_X 14
#define SEP_H 9

typedef struct {
	char *label;
	void (*cb)(void *);
	void *data;
	void (*free_data)(void *);
	GlassMenu *sub;
	bool sep;
	int y, h;
} Item;

struct GlassMenu {
	GPtrArray *items;
	GWin *win;
	int hover, content_h, text_h;
	double scroll;
	GlassMenu *parent, *open_sub;
	void (*closed)(void *);
	void *cdata;
	double opened_at;
};

static GlassMenu *top;

GlassMenu *gmenu_new(void) {
	GlassMenu *m = calloc(1, sizeof *m);
	m->items = g_ptr_array_new();
	m->hover = -1;
	return m;
}

void gmenu_add(GlassMenu *m, const char *label, void (*cb)(void *), void *data, void (*free_data)(void *)) {
	Item *it = calloc(1, sizeof *it);
	it->label = g_strdup(label);
	it->cb = cb, it->data = data, it->free_data = free_data;
	g_ptr_array_add(m->items, it);
}

void gmenu_separator(GlassMenu *m) {
	Item *it = calloc(1, sizeof *it);
	it->sep = true;
	g_ptr_array_add(m->items, it);
}

GlassMenu *gmenu_submenu(GlassMenu *m, const char *label) {
	gmenu_add(m, label, NULL, NULL, NULL);
	Item *it = g_ptr_array_index(m->items, m->items->len - 1);
	it->sub = gmenu_new();
	it->sub->parent = m;
	return it->sub;
}

bool gmenu_open(void) { return top != NULL; }

static void free_menu(GlassMenu *m) {
	for (unsigned i = 0; i < m->items->len; i++) {
		Item *it = g_ptr_array_index(m->items, i);
		if (it->sub) free_menu(it->sub);
		if (it->free_data && it->data) it->free_data(it->data);
		g_free(it->label);
		free(it);
	}
	g_ptr_array_free(m->items, TRUE);
	if (m->win) gwin_destroy(m->win);
	free(m);
}

static void hide_sub(GlassMenu *m) {
	if (!m->open_sub) return;
	hide_sub(m->open_sub);
	gwin_hide(m->open_sub->win);
	m->open_sub = NULL;
}

/* closes everything; runs the chosen item, if any, after the menu has gone */
static void close_all(Item *chosen) {
	GlassMenu *m = top;
	if (!m) return;
	top = NULL;
	XUngrabPointer(G.d, CurrentTime);
	XUngrabKeyboard(G.d, CurrentTime);
	hide_sub(m);
	gwin_hide(m->win);
	XFlush(G.d);
	if (chosen && chosen->cb) chosen->cb(chosen->data);
	if (m->closed) m->closed(m->cdata);
	free_menu(m);
}

static void measure(GlassMenu *m, int *width) {
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *cr = cairo_create(s);
	int widest = 120, y = EDGE;
	for (unsigned i = 0; i < m->items->len; i++) {
		Item *it = g_ptr_array_index(m->items, i);
		it->y = y;
		if (it->sep) { it->h = SEP_H; y += SEP_H; continue; }
		PangoLayout *l = text(cr, FONT, it->label);
		int tw, th;
		text_size(l, &tw, &th);
		g_object_unref(l);
		m->text_h = th;
		it->h = th + 2 * ITEM_PAD_Y;
		y += it->h;
		int need = tw + 2 * ITEM_PAD_X + (it->sub ? 22 : 0);
		if (need > widest) widest = need;
	}
	m->content_h = y + EDGE;
	*width = widest + 2 * EDGE;
	cairo_destroy(cr);
	cairo_surface_destroy(s);
}

static void draw(GWin *w, cairo_t *cr) {
	GlassMenu *m = w->data;
	glass_clear(cr);
	rounded(cr, 0.5, 0.5, w->w - 1, w->h - 1, 18);
	cairo_set_source_rgba(cr, 0, 0, 0, 0.86);
	cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, 1, 1, 1, 0.20);
	cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
	cairo_save(cr);
	cairo_rectangle(cr, 0, EDGE, w->w, w->h - 2 * EDGE);
	cairo_clip(cr);
	cairo_translate(cr, 0, -m->scroll);
	for (unsigned i = 0; i < m->items->len; i++) {
		Item *it = g_ptr_array_index(m->items, i);
		if (it->sep) {
			cairo_rectangle(cr, EDGE + 8, it->y + SEP_H / 2, w->w - 2 * EDGE - 16, 1);
			cairo_set_source_rgba(cr, 1, 1, 1, 0.15);
			cairo_fill(cr);
			continue;
		}
		if ((int)i == m->hover || (it->sub && it->sub == m->open_sub)) {
			rounded(cr, EDGE, it->y, w->w - 2 * EDGE, it->h, 12);
			cairo_set_source_rgba(cr, 1, 1, 1, 0.16);
			cairo_fill(cr);
		}
		PangoLayout *l = text(cr, FONT, it->label);
		cairo_move_to(cr, EDGE + ITEM_PAD_X, it->y + ITEM_PAD_Y);
		cairo_set_source_rgba(cr, 1, 1, 1, 1);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
		if (it->sub) {
			double cx = w->w - EDGE - 16, cy = it->y + it->h / 2.0;
			cairo_move_to(cr, cx - 3, cy - 5);
			cairo_line_to(cr, cx + 2, cy);
			cairo_line_to(cr, cx - 3, cy + 5);
			cairo_set_line_width(cr, 1.6);
			cairo_set_source_rgba(cr, 1, 1, 1, 0.7);
			cairo_stroke(cr);
		}
	}
	cairo_restore(cr);
}

static int item_at(GlassMenu *m, int y) {
	double cy = y + m->scroll;
	if (y < EDGE || y > m->win->h - EDGE) return -1;
	for (unsigned i = 0; i < m->items->len; i++) {
		Item *it = g_ptr_array_index(m->items, i);
		if (!it->sep && cy >= it->y && cy < it->y + it->h) return (int)i;
	}
	return -1;
}

static Mon screen_of(int x, int y) { return monitor_at(x, y); }

static void event(GWin *w, XEvent *e);

static void place(GlassMenu *m, int x, int y, bool upward_ok) {
	int width;
	measure(m, &width);
	Mon s = screen_of(x, y);
	int height = m->content_h;
	if (height > s.h - 24) height = s.h - 24;
	if (x + width > s.x + s.w) x = s.x + s.w - width;
	if (x < s.x) x = s.x;
	if (y + height > s.y + s.h) y = upward_ok ? y - height : s.y + s.h - height - 8;
	if (y < s.y) y = s.y + 4;
	if (!m->win) {
		m->win = gwin_new("Nival menu", "nival-menu", "Nival-menu", "POPUP_MENU", true,
		                  ButtonPressMask | ButtonReleaseMask | PointerMotionMask | KeyPressMask | LeaveWindowMask);
		m->win->draw = draw;
		m->win->event = event;
		m->win->data = m;
	}
	m->scroll = 0;
	m->hover = -1;
	gwin_move_resize(m->win, x, y, width, height);
	gwin_show(m->win);
	gwin_raise(m->win);
	gwin_redraw(m->win);
}

static void open_sub(GlassMenu *m, Item *it) {
	if (m->open_sub == it->sub) return;
	hide_sub(m);
	m->open_sub = it->sub;
	it->sub->opened_at = now();
	int width;
	measure(it->sub, &width);
	int x = m->win->x + m->win->w - 4, y = m->win->y + it->y - (int)m->scroll - EDGE;
	Mon s = screen_of(m->win->x, m->win->y);
	if (x + width > s.x + s.w) x = m->win->x - width + 4;
	place(it->sub, x, y, false);
}

static bool inside(GlassMenu *m, int rx, int ry) {
	for (; m; m = m->open_sub)
		if (m->win && m->win->mapped && rx >= m->win->x && rx < m->win->x + m->win->w && ry >= m->win->y &&
		    ry < m->win->y + m->win->h)
			return true;
	return false;
}

static void event(GWin *w, XEvent *e) {
	GlassMenu *m = w->data;
	if (!top) return;
	switch (e->type) {
	case MotionNotify: {
		if (!inside(top, e->xmotion.x_root, e->xmotion.y_root)) break;
		if (e->xmotion.x < 0 || e->xmotion.y < 0 || e->xmotion.x >= w->w || e->xmotion.y >= w->h) break;
		int i = item_at(m, e->xmotion.y);
		if (i != m->hover) {
			m->hover = i;
			if (i >= 0) {
				Item *it = g_ptr_array_index(m->items, i);
				if (it->sub) open_sub(m, it);
				else hide_sub(m);
			}
			gwin_redraw(w);
		}
		break;
	}
	case ButtonPress:
		if (!inside(top, e->xbutton.x_root, e->xbutton.y_root)) { close_all(NULL); break; }
		if (e->xbutton.button == 4 || e->xbutton.button == 5) {
			double most = m->content_h - w->h;
			m->scroll += e->xbutton.button == 5 ? 48 : -48;
			m->scroll = fmax(0, fmin(most > 0 ? most : 0, m->scroll));
			m->hover = item_at(m, e->xbutton.y);
			gwin_redraw(w);
		}
		break;
	case ButtonRelease: {
		if (e->xbutton.button > 3) break;
		if (now() - top->opened_at < 0.3) break;       /* the click that opened the menu */
		if (!inside(top, e->xbutton.x_root, e->xbutton.y_root)) break;
		if (e->xbutton.x < 0 || e->xbutton.y < 0 || e->xbutton.x >= w->w || e->xbutton.y >= w->h) break;
		int i = item_at(m, e->xbutton.y);
		if (i < 0) break;
		Item *it = g_ptr_array_index(m->items, i);
		if (it->sub) open_sub(m, it);
		else close_all(it);
		break;
	}
	case KeyPress: {
		KeySym k = XLookupKeysym(&e->xkey, 0);
		GlassMenu *focus = top;
		while (focus->open_sub) focus = focus->open_sub;
		if (k == XK_Escape) close_all(NULL);
		else if (k == XK_Left && focus->parent) { hide_sub(focus->parent); gwin_redraw(focus->parent->win); }
		else if (k == XK_Down || k == XK_Up) {
			int n = (int)focus->items->len, i = focus->hover;
			for (int step = 0; step < n; step++) {
				i = (i + (k == XK_Down ? 1 : n - 1)) % n;
				if (!((Item *)g_ptr_array_index(focus->items, i))->sep) break;
			}
			focus->hover = i;
			Item *it = g_ptr_array_index(focus->items, i);
			if (it->y - focus->scroll < EDGE) focus->scroll = it->y - EDGE;
			if (it->y + it->h - focus->scroll > focus->win->h - EDGE) focus->scroll = it->y + it->h - focus->win->h + EDGE;
			gwin_redraw(focus->win);
		} else if ((k == XK_Return || k == XK_Right) && focus->hover >= 0) {
			Item *it = g_ptr_array_index(focus->items, focus->hover);
			if (it->sub) { open_sub(focus, it); it->sub->hover = 0; gwin_redraw(it->sub->win); }
			else if (k == XK_Return) close_all(it);
		}
		break;
	}
	}
}

void gmenu_popup(GlassMenu *m, int x, int y, void (*closed)(void *), void *data) {
	if (top) close_all(NULL);
	top = m;
	m->closed = closed, m->cdata = data;
	m->opened_at = now();
	place(m, x, y, true);
	XGrabPointer(G.d, m->win->id, True, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync,
	             GrabModeAsync, None, None, CurrentTime);
	XGrabKeyboard(G.d, m->win->id, True, GrabModeAsync, GrabModeAsync, CurrentTime);
	XFlush(G.d);
}
