/* Notifications as dark liquid glass cards, the same look as Settings.
 * Every card goes away after 15 seconds (it waits while the mouse rests on it); urgent ones too.
 * Left-click opens or closes one, right-click closes them all. Volume and brightness get a slim slider card. */
#include "glass.h"
#include "shell.h"
#include <gio/gio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define STAY 15.0
#define WIDTH 372
#define ICON 36
#define GAP 10
#define MOST 5

static const char XML[] =
    "<node>"
    " <interface name='org.freedesktop.Notifications'>"
    "  <method name='Notify'><arg type='s' direction='in'/><arg type='u' direction='in'/><arg type='s' direction='in'/>"
    "   <arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='as' direction='in'/>"
    "   <arg type='a{sv}' direction='in'/><arg type='i' direction='in'/><arg type='u' direction='out'/></method>"
    "  <method name='CloseNotification'><arg type='u' direction='in'/></method>"
    "  <method name='GetCapabilities'><arg type='as' direction='out'/></method>"
    "  <method name='GetServerInformation'><arg type='s' direction='out'/><arg type='s' direction='out'/>"
    "   <arg type='s' direction='out'/><arg type='s' direction='out'/></method>"
    "  <signal name='NotificationClosed'><arg type='u'/><arg type='u'/></signal>"
    "  <signal name='ActionInvoked'><arg type='u'/><arg type='s'/></signal>"
    " </interface>"
    " <interface name='org.dunstproject.cmd0'>"
    "  <property name='paused' type='b' access='readwrite'/>"
    " </interface>"
    "</node>";

typedef struct Card {
	unsigned number;
	char *tag;
	bool osd, hovered, urgent, has_default, placed;
	double y, slide, left;
	int value;                   /* -1: none */
	int height, width, text_x, text_h;
	cairo_surface_t *icon;
	PangoLayout *title, *body;
	char number_text[8];
	char *icon_name;             /* waiting for this icon to be made */
	GWin *win;
	struct Card *next;
} Card;

typedef struct {
	unsigned number;
	char *tag, *app_icon, *summary, *body;
	char **actions;
	GVariant *hints;
} Waiting;

static struct {
	Card *cards;                  /* oldest first */
	GPtrArray *waiting;
	unsigned next;
	bool paused;
	GHashTable *rang;
	double ticked, last;
	GDBusConnection *bus;
	guint timer;
	cairo_t *measure;
} N;

static void emit(const char *name, GVariant *v) {
	if (N.bus) g_dbus_connection_emit_signal(N.bus, NULL, "/org/freedesktop/Notifications",
	                                         "org.freedesktop.Notifications", name, v, NULL);
}

static void play(const char *name) {
	char path[600];
	snprintf(path, sizeof path, "%s/.local/bin/nival-chime", G.home);
	const char *argv[] = {path, name, NULL};
	spawn(argv);
}

static const char *sound_for(const char *icon, const char *title, int urgency) {
	const char *base = strrchr(icon, '/') ? strrchr(icon, '/') + 1 : icon;
	char *words = g_ascii_strdown(g_strconcat(base, " ", title, NULL), -1);
	static const struct { const char *name, *keys[8]; } table[] = {
	    {"warning", {"warning", "error", "battery-low", "battery-caution", "could not", "failed", "offline", NULL}},
	    {"message", {"mail", "message", "chat", NULL}},
	    {"update", {"software", "install", "update", "download", "setting up", NULL}},
	    {"success", {"connected", "online", "ready", "complete", "done", "network", NULL}},
	    {"capture", {"screenshot", "record", "camera", NULL}}};
	const char *found = NULL;
	for (unsigned i = 0; !found && i < G_N_ELEMENTS(table); i++)
		for (int k = 0; table[i].keys[k] && !found; k++)
			if (strstr(words, table[i].keys[k])) found = table[i].name;
	g_free(words);
	return found ? found : urgency == 2 ? "warning" : "notify";
}

/* ------------------------------------------------------------ pictures */
static cairo_surface_t *from_image_data(GVariant *v) {
	gint32 w, h, stride, bits, channels;
	gboolean alpha;
	GVariant *bytes;
	g_variant_get(v, "(iiibii@ay)", &w, &h, &stride, &alpha, &bits, &channels, &bytes);
	gsize n;
	const guchar *px = g_variant_get_fixed_array(bytes, &n, 1);
	cairo_surface_t *out = NULL;
	if (w > 0 && h > 0 && bits == 8 && (gsize)stride * (gsize)(h - 1) + (gsize)w * (gsize)channels <= n) {
		cairo_surface_t *full = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
		unsigned char *dst = cairo_image_surface_get_data(full);
		int ds = cairo_image_surface_get_stride(full);
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) {
				const guchar *p = px + y * stride + x * channels;
				unsigned a = alpha && channels == 4 ? p[3] : 255;
				((uint32_t *)(dst + y * ds))[x] = a << 24 | (p[0] * a / 255) << 16 | (p[1] * a / 255) << 8 | (p[2] * a / 255);
			}
		cairo_surface_mark_dirty(full);
		out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, ICON, ICON);
		cairo_t *cr = cairo_create(out);
		cairo_scale(cr, (double)ICON / w, (double)ICON / h);
		cairo_set_source_surface(cr, full, 0, 0);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
		cairo_paint(cr);
		cairo_destroy(cr);
		cairo_surface_destroy(full);
	}
	g_variant_unref(bytes);
	return out;
}

static cairo_surface_t *picture(const char *app_icon, GVariant *hints) {
	GVariant *data = g_variant_lookup_value(hints, "image-data", NULL);
	if (!data) data = g_variant_lookup_value(hints, "image_data", NULL);
	if (data) {
		cairo_surface_t *s = g_variant_is_of_type(data, G_VARIANT_TYPE("(iiibiiay)")) ? from_image_data(data) : NULL;
		g_variant_unref(data);
		if (s) return s;
	}
	const char *name = app_icon;
	char *path = NULL;
	g_variant_lookup(hints, "image-path", "&s", &name);
	if (!name || !*name) name = app_icon;
	if (!name || !*name) return NULL;
	if (g_str_has_prefix(name, "file://")) name = path = g_filename_from_uri(name, NULL, NULL);
	cairo_surface_t *s = name ? icon_symbolic(name, ICON) : NULL;
	g_free(path);
	return s;
}

/* ------------------------------------------------------------ cards */
static PangoLayout *layout(const char *s, const char *font, int width, int lines, bool markup) {
	PangoLayout *l = text(N.measure, font, "");
	pango_layout_set_width(l, width * PANGO_SCALE);
	pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
	pango_layout_set_height(l, -lines);
	pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END);
	if (markup && pango_parse_markup(s, -1, 0, NULL, NULL, NULL, NULL)) pango_layout_set_markup(l, s, -1);
	else pango_layout_set_text(l, s, -1);
	return l;
}

static void card_draw(GWin *w, cairo_t *cr) {
	Card *c = w->data;
	glass_clear(cr);
	if (c->osd) {
		glass_panel(cr, c->width, c->height, false);
		if (c->icon) {
			cairo_save(cr);
			cairo_translate(cr, 22, 16);
			cairo_scale(cr, 26.0 / cairo_image_surface_get_width(c->icon), 26.0 / cairo_image_surface_get_height(c->icon));
			cairo_set_source_surface(cr, c->icon, 0, 0);
			cairo_paint(cr);
			cairo_restore(cr);
		}
		double shares[2][2] = {{1, 0.18}, {c->value / 100.0, 0.96}};
		for (int i = 0; i < 2; i++)
			if (shares[i][0] > 0) {
				rounded(cr, 62, 25, fmax(8, 196 * shares[i][0]), 8, 4);
				cairo_set_source_rgba(cr, 1, 1, 1, shares[i][1]);
				cairo_fill(cr);
			}
		PangoLayout *l = text(cr, "Inter Bold 11", c->number_text);
		int tw, th;
		text_size(l, &tw, &th);
		cairo_move_to(cr, c->width - 22 - tw, (c->height - th) / 2.0);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.95);
		pango_cairo_show_layout(cr, l);
		g_object_unref(l);
		return;
	}
	glass_panel(cr, WIDTH, c->height, c->urgent);
	if (c->icon) {
		int iw = cairo_image_surface_get_width(c->icon), ih = cairo_image_surface_get_height(c->icon);
		cairo_set_source_surface(cr, c->icon, 22 + (ICON - iw) / 2.0, (c->height - ih) / 2.0);
		cairo_paint(cr);
	}
	double y = (c->height - c->text_h) / 2.0;
	PangoLayout *ls[2] = {c->title, c->body};
	double alphas[2] = {1.0, 0.76};
	for (int i = 0; i < 2; i++) {
		if (!ls[i]) continue;
		pango_cairo_update_layout(cr, ls[i]);
		cairo_move_to(cr, c->text_x, y);
		cairo_set_source_rgba(cr, 1, 1, 1, alphas[i]);
		pango_cairo_show_layout(cr, ls[i]);
		int tw, th;
		text_size(ls[i], &tw, &th);
		y += th + 3;
	}
	if (c->value >= 0) {
		double room = WIDTH - c->text_x - 24;
		double shares[2][2] = {{1, 0.16}, {c->value / 100.0, 0.95}};
		for (int i = 0; i < 2; i++)
			if (shares[i][0] > 0) {
				rounded(cr, c->text_x, y + 5, fmax(6, room * shares[i][0]), 6, 3);
				cairo_set_source_rgba(cr, 1, 1, 1, shares[i][1]);
				cairo_fill(cr);
			}
	}
}

static void close_card(unsigned number, unsigned reason);
static void close_all(void);

static void card_event(GWin *w, XEvent *e) {
	Card *c = w->data;
	if (e->type == EnterNotify) c->hovered = true;
	else if (e->type == LeaveNotify) c->hovered = false;
	else if (e->type == ButtonPress) {
		if (e->xbutton.button == 3) close_all();
		else {
			if (c->has_default) emit("ActionInvoked", g_variant_new("(us)", c->number, "default"));
			close_card(c->number, 2);
		}
	}
}

static Card *find(unsigned number) {
	for (Card *c = N.cards; c; c = c->next)
		if (c->number == number) return c;
	return NULL;
}

static int count(void) {
	int n = 0;
	for (Card *c = N.cards; c; c = c->next) n++;
	return n;
}

static Card *new_card(unsigned number) {
	Card *c = calloc(1, sizeof *c);
	c->number = number;
	c->slide = 1.0;
	c->value = -1;
	c->win = gwin_new("Nival notification", "nival-notify", "Nival-notify", "NOTIFICATION", true,
	                  ButtonPressMask | EnterWindowMask | LeaveWindowMask);
	c->win->draw = card_draw;
	c->win->event = card_event;
	c->win->data = c;
	Card **p = &N.cards;
	while (*p) p = &(*p)->next;
	*p = c;
	return c;
}

static void free_card(Card *c) {
	gwin_destroy(c->win);
	if (c->icon) cairo_surface_destroy(c->icon);
	if (c->title) g_object_unref(c->title);
	if (c->body) g_object_unref(c->body);
	g_free(c->tag);
	g_free(c->icon_name);
	free(c);
}

static void close_card(unsigned number, unsigned reason) {
	for (Card **p = &N.cards; *p; p = &(*p)->next)
		if ((*p)->number == number) {
			Card *c = *p;
			*p = c->next;
			free_card(c);
			emit("NotificationClosed", g_variant_new("(uu)", number, reason));
			XFlush(G.d);
			return;
		}
}

static void close_all(void) {
	while (N.cards) close_card(N.cards->number, 2);
}

static void fill(Card *c, const char *app_icon, const char *summary, const char *body, const char *const *actions,
                 GVariant *hints) {
	if (c->icon) cairo_surface_destroy(c->icon);
	c->icon = picture(app_icon, hints);
	g_free(c->icon_name);
	c->icon_name = NULL;
	if (!c->icon) {
		const char *ip = NULL;
		g_variant_lookup(hints, "image-path", "&s", &ip);
		const char *name = ip && *ip ? ip : app_icon;
		if (name && *name && !g_str_has_prefix(name, "file://")) c->icon_name = g_strdup(name);
	}
	guchar urgency = 1;
	g_variant_lookup(hints, "urgency", "y", &urgency);
	c->urgent = urgency == 2;
	GVariant *value = g_variant_lookup_value(hints, "value", NULL);
	c->value = -1;
	if (value) {
		if (g_variant_is_of_type(value, G_VARIANT_TYPE_INT32)) c->value = g_variant_get_int32(value);
		else if (g_variant_is_of_type(value, G_VARIANT_TYPE_UINT32)) c->value = (int)g_variant_get_uint32(value);
		else if (g_variant_is_of_type(value, G_VARIANT_TYPE_INT64)) c->value = (int)g_variant_get_int64(value);
		else if (g_variant_is_of_type(value, G_VARIANT_TYPE_DOUBLE)) c->value = (int)g_variant_get_double(value);
		c->value = CLAMP(c->value, 0, 100);
		g_variant_unref(value);
	}
	c->has_default = false;
	for (int i = 0; actions[i]; i += 2) {
		if (!strcmp(actions[i], "default")) c->has_default = true;
		if (!actions[i + 1]) break;
	}
	c->left = STAY;
	if (c->osd) {
		c->left = 1.6, c->height = 58, c->width = 320;
		snprintf(c->number_text, sizeof c->number_text, "%d", MAX(0, c->value));
		gwin_move_resize(c->win, c->win->x, c->win->y, c->width, c->height);
		gwin_redraw(c->win);
		return;
	}
	c->text_x = 22 + (c->icon ? ICON + 14 : 0);
	int room = WIDTH - c->text_x - 22;
	if (c->title) g_object_unref(c->title);
	if (c->body) g_object_unref(c->body);
	c->title = layout(summary, "Inter Bold 10.5", room, 2, false);
	c->body = body && *body ? layout(body, "Inter 10", room, 4, true) : NULL;
	int tw, th;
	text_size(c->title, &tw, &th);
	int height = th;
	if (c->body) {
		text_size(c->body, &tw, &th);
		height += 3 + th;
	}
	if (c->value >= 0) height += 16;
	c->text_h = height;
	c->height = MAX(height, ICON) + 34;
	gwin_move_resize(c->win, c->win->x, c->win->y, WIDTH, c->height);
	gwin_redraw(c->win);
}

/* stack the cards at the top right of the screen the mouse is on, easing into place */
static void step_once(double passed) {
	Mon s = monitor_of_mouse();
	double ease = 1 - exp(-passed * 14);
	double top = s.y + 40;
	for (Card *c = N.cards; c; c = c->next) {
		double fade = fmax(0.05, 1 - c->slide) * fmin(1.0, c->left / 0.35);
		c->slide += (0 - c->slide) * ease;
		if (c->osd) {
			gwin_move_resize(c->win, s.x + (s.w - c->width) / 2, (int)(s.y + s.h - 160 + c->slide * 30), c->width, c->height);
		} else {
			if (!c->placed) c->y = top, c->placed = true;
			c->y += (top - c->y) * ease;
			gwin_move_resize(c->win, (int)(s.x + s.w - WIDTH - 20 + c->slide * 60), (int)c->y, WIDTH, c->height);
			top += c->height + GAP;
		}
		gwin_opacity(c->win, fade);
	}
	XFlush(G.d);
}

static gboolean step(gpointer u) {
	(void)u;
	double t = now(), passed = t - N.last;
	N.last = t;
	for (Card *c = N.cards, *next; c; c = next) {
		next = c->next;
		if (!c->hovered) c->left -= passed;
		if (c->left <= 0) close_card(c->number, 1);
	}
	step_once(passed);
	if (!N.cards) { N.timer = 0; return G_SOURCE_REMOVE; }
	return G_SOURCE_CONTINUE;
}

static void show(unsigned number, const char *tag, bool osd, const char *app_icon, const char *summary, const char *body,
                 const char *const *actions, GVariant *hints) {
	Card *c = find(number);
	if (!c) {
		while (!osd && count() >= MOST) close_card(N.cards->number, 4);
		c = new_card(number);
		c->osd = osd;
	}
	g_free(c->tag);
	c->tag = g_strdup(tag);
	guchar urgency = 1;
	g_variant_lookup(hints, "urgency", "y", &urgency);
	if (c->osd) {
		if (now() - N.ticked > 0.07) {          /* one tick per volume or brightness step */
			N.ticked = now();
			play("tick");
		}
	} else if (!g_hash_table_contains(N.rang, GUINT_TO_POINTER(number))) {
		g_hash_table_add(N.rang, GUINT_TO_POINTER(number));
		const char *ip = "";
		g_variant_lookup(hints, "image-path", "&s", &ip);
		play(sound_for(app_icon && *app_icon ? app_icon : ip, summary, urgency));
	}
	fill(c, app_icon, summary, body, actions, hints);
	if (!N.timer) {
		N.last = now();
		N.timer = g_timeout_add(30, step, NULL);
	}
	step_once(0);
	gwin_show(c->win);
	gwin_redraw(c->win);
}

/* ------------------------------------------------------------ D-Bus */
static void call(GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *method,
                 GVariant *p, GDBusMethodInvocation *inv, gpointer u) {
	(void)bus, (void)sender, (void)path, (void)iface, (void)u;
	if (!strcmp(method, "Notify")) {
		const char *app, *app_icon, *summary, *body;
		guint32 replaces;
		gint32 expire;
		const char **actions;
		GVariant *hints;
		g_variant_get(p, "(&su&s&s&s^a&s@a{sv}i)", &app, &replaces, &app_icon, &summary, &body, &actions, &hints, &expire);
		const char *tag = NULL;
		if (!g_variant_lookup(hints, "x-dunst-stack-tag", "&s", &tag))
			g_variant_lookup(hints, "x-canonical-private-synchronous", "&s", &tag);
		unsigned number = replaces;
		if (!number && tag)
			for (Card *c = N.cards; c; c = c->next)
				if (c->tag && !strcmp(c->tag, tag)) number = c->number;
		if (!number) number = N.next++;
		guchar urgency = 1;
		g_variant_lookup(hints, "urgency", "y", &urgency);
		GVariant *value = g_variant_lookup_value(hints, "value", NULL);
		bool has_value = value != NULL;
		if (value) g_variant_unref(value);
		if (!strcmp(app, "osd") && has_value) {
			show(number, tag, true, app_icon, summary, body, actions, hints);
		} else if (N.paused && urgency != 2) {
			Waiting *w = calloc(1, sizeof *w);
			*w = (Waiting){number, g_strdup(tag), g_strdup(app_icon), g_strdup(summary), g_strdup(body),
			               g_strdupv((char **)actions), g_variant_ref(hints)};
			g_ptr_array_add(N.waiting, w);
		} else {
			show(number, tag, false, app_icon, summary, body, actions, hints);
		}
		g_free(actions);
		g_variant_unref(hints);
		g_dbus_method_invocation_return_value(inv, g_variant_new("(u)", number));
	} else if (!strcmp(method, "CloseNotification")) {
		guint32 n;
		g_variant_get(p, "(u)", &n);
		close_card(n, 3);
		g_dbus_method_invocation_return_value(inv, NULL);
	} else if (!strcmp(method, "GetCapabilities")) {
		const char *caps[] = {"body", "body-markup", "actions", "icon-static", NULL};
		g_dbus_method_invocation_return_value(inv, g_variant_new("(^as)", caps));
	} else {
		g_dbus_method_invocation_return_value(inv, g_variant_new("(ssss)", "Nival glass", "Nival", "1", "1.2"));
	}
}

static GVariant *get(GDBusConnection *b, const char *s, const char *p, const char *i, const char *name, GError **e,
                     gpointer u) {
	(void)b, (void)s, (void)p, (void)i, (void)name, (void)e, (void)u;
	return g_variant_new_boolean(N.paused);
}

static void free_waiting(gpointer p) {
	Waiting *w = p;
	g_free(w->tag), g_free(w->app_icon), g_free(w->summary), g_free(w->body);
	g_strfreev(w->actions);
	g_variant_unref(w->hints);
	free(w);
}

/* "Do Not Disturb" in the arrow menu */
static gboolean set(GDBusConnection *b, const char *s, const char *p, const char *i, const char *name, GVariant *v,
                    GError **e, gpointer u) {
	(void)b, (void)s, (void)p, (void)i, (void)name, (void)e, (void)u;
	N.paused = g_variant_get_boolean(v);
	if (!N.paused) {
		GPtrArray *waiting = N.waiting;
		N.waiting = g_ptr_array_new_with_free_func(free_waiting);
		for (unsigned k = waiting->len > MOST ? waiting->len - MOST : 0; k < waiting->len; k++) {
			Waiting *w = g_ptr_array_index(waiting, k);
			show(w->number, w->tag, false, w->app_icon, w->summary, w->body, (const char *const *)w->actions, w->hints);
		}
		g_ptr_array_unref(waiting);
	}
	return TRUE;
}

static const GDBusInterfaceVTable vtable = {call, get, set, {0}};

static void acquired(GDBusConnection *bus, const char *name, gpointer u) {
	(void)name, (void)u;
	N.bus = bus;
	GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(XML, NULL);
	for (int i = 0; info->interfaces[i]; i++)
		g_dbus_connection_register_object(bus, "/org/freedesktop/Notifications", info->interfaces[i], &vtable, NULL, NULL,
		                                  NULL);
	g_dbus_node_info_unref(info);
}

void notify_start(void) {
	N.next = 1;
	N.waiting = g_ptr_array_new_with_free_func(free_waiting);
	N.rang = g_hash_table_new(g_direct_hash, g_direct_equal);
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	N.measure = cairo_create(s);
	cairo_surface_destroy(s);
	/* no "do not queue" flag: if another notification program holds the name, take over when it stops */
	g_bus_own_name(G_BUS_TYPE_SESSION, "org.freedesktop.Notifications", G_BUS_NAME_OWNER_FLAGS_NONE, NULL, acquired,
	               NULL, NULL, NULL);
}

/* an icon finished being made: cards that were waiting for one get it (their layout leaves room for it) */
void notify_icons_changed(void) {
	for (Card *c = N.cards; c; c = c->next) {
		if (c->icon || !c->icon_name) continue;
		c->icon = icon_symbolic(c->icon_name, ICON);
		if (!c->icon) continue;
		g_free(c->icon_name);
		c->icon_name = NULL;
		if (!c->osd) {
			c->text_x = 22 + ICON + 14;
			int room = WIDTH - c->text_x - 22;
			pango_layout_set_width(c->title, room * PANGO_SCALE);
			if (c->body) pango_layout_set_width(c->body, room * PANGO_SCALE);
			int tw, th, h;
			text_size(c->title, &tw, &h);
			if (c->body) { text_size(c->body, &tw, &th); h += 3 + th; }
			if (c->value >= 0) h += 16;
			c->text_h = h;
			c->height = MAX(h, ICON) + 34;
			gwin_move_resize(c->win, c->win->x, c->win->y, WIDTH, c->height);
		}
		gwin_redraw(c->win);
	}
}
