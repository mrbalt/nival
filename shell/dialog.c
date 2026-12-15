/* The yad options the Settings pages use (forms, lists, text boxes, questions), drawn in glass.
 * Used as a page inside Settings, or in its own window when there is no Settings open. */
#include "settings.h"
#include <X11/keysym.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
	char *label, kind[8];
	GString *text;                /* TEXT, FL, CLR, CB (chosen) */
	double num, lo, hi, step;
	bool flag;
	char **items;
	int nitems;
	bool picking;                 /* CLR: swatches shown */
	GPid chooser;
} Field;

struct Dialog {
	char *title, *message, *sep;
	bool form, list, checklist, textinfo, editable, printall, entry;
	int width, height, print_column;
	GPtrArray *fields;
	GPtrArray *buttons;           /* "Label:code" */
	int ncols;
	char **kinds;
	GPtrArray *rows;              /* char** of ncols */
	bool *checked;
	int selected;
	double last_click;
	GString *doc;                 /* text-info / entry */
	int cursor;                   /* byte offset in doc */
	char **choices;
	int nchoices;
	double scroll;
	bool follow;                  /* scroll so the cursor is visible */
	DialogDone done;
	void *data;
	bool finished;
};

static const char *FLAGS[] = {"center", "form", "list", "checklist", "no-headers", "text-info", "editable",
                              "print-all", "entry", NULL};
static const char *VALUES[] = {"title", "width", "height", "separator", "field", "button", "text", "filename",
                               "column", "print-column", "entry-text", "window-icon", NULL};

static bool in(const char **set, const char *k) {
	for (int i = 0; set[i]; i++)
		if (!strcmp(set[i], k)) return true;
	return false;
}

bool dialog_supported(int argc, char **argv) {
	bool rest = false;
	for (int i = 0; i < argc; i++) {
		const char *w = argv[i];
		if (w[0] != '-' || w[1] != '-') { rest = true; continue; }
		const char *eq = strchr(w + 2, '=');
		char *key = eq ? g_strndup(w + 2, (gsize)(eq - w - 2)) : g_strdup(w + 2);
		bool flag = in(FLAGS, key), value = in(VALUES, key);
		g_free(key);
		if (!flag && !value) {
			if (!rest) return false;
			rest = true;
			continue;
		}
		if (value && !eq) return false;
	}
	return true;
}

static void add_field(Dialog *d, const char *spec, const char *value) {
	Field *f = g_new0(Field, 1);
	const char *colon = strrchr(spec, ':');
	f->label = colon ? g_strndup(spec, (gsize)(colon - spec)) : g_strdup(spec);
	snprintf(f->kind, sizeof f->kind, "%s", colon ? colon + 1 : "");
	f->text = g_string_new(NULL);
	if (!strcmp(f->kind, "NUM")) {
		f->num = atof(value);
		f->lo = 0, f->hi = 100, f->step = 1;
		const char *bang = strchr(value, '!');
		if (bang) {
			f->lo = atof(bang + 1);                 /* "24..48": %lf would swallow the first dot */
			const char *dots = strstr(bang + 1, "..");
			if (dots) f->hi = atof(dots + 2);
			const char *s = strchr(bang + 1, '!');
			if (s && atof(s + 1) > 0) f->step = atof(s + 1);
		}
	} else if (!strcmp(f->kind, "CB")) {
		f->items = g_strsplit(value, "!", -1);
		f->nitems = (int)g_strv_length(f->items);
		for (int i = 0; i < f->nitems; i++)
			if (f->items[i][0] == '^') {
				memmove(f->items[i], f->items[i] + 1, strlen(f->items[i]));
				g_string_assign(f->text, f->items[i]);
			}
		if (!f->text->len && f->nitems) g_string_assign(f->text, f->items[0]);
	} else if (!strcmp(f->kind, "CHK")) {
		f->flag = !g_ascii_strcasecmp(value, "TRUE");
	} else if (!strcmp(f->kind, "CLR")) {
		g_string_assign(f->text, *value ? value : "#5b6cc9");
	} else {
		g_string_assign(f->text, value);
	}
	g_ptr_array_add(d->fields, f);
}

Dialog *dialog_new(int argc, char **argv, const char *input, DialogDone done, void *data) {
	Dialog *d = g_new0(Dialog, 1);
	d->done = done, d->data = data;
	d->sep = g_strdup("|");
	d->width = 460, d->height = -1;
	d->fields = g_ptr_array_new();
	d->buttons = g_ptr_array_new_with_free_func(g_free);
	d->rows = g_ptr_array_new();
	d->doc = g_string_new(NULL);
	GPtrArray *specs = g_ptr_array_new(), *cols = g_ptr_array_new(), *rest = g_ptr_array_new();
	char *filename = NULL, *entry_text = NULL;
	bool started = false;
	for (int i = 0; i < argc; i++) {
		char *w = argv[i];
		const char *eq = w[0] == '-' && w[1] == '-' ? strchr(w + 2, '=') : NULL;
		char *key = w[0] == '-' && w[1] == '-' ? (eq ? g_strndup(w + 2, (gsize)(eq - w - 2)) : g_strdup(w + 2)) : NULL;
		bool flag = key && in(FLAGS, key), value = key && in(VALUES, key) && eq;
		if (flag) {
			d->form |= !strcmp(key, "form"), d->list |= !strcmp(key, "list");
			d->checklist |= !strcmp(key, "checklist"), d->textinfo |= !strcmp(key, "text-info");
			d->editable |= !strcmp(key, "editable"), d->printall |= !strcmp(key, "print-all");
			d->entry |= !strcmp(key, "entry");
		} else if (value) {
			const char *v = eq + 1;
			if (!strcmp(key, "title")) g_free(d->title), d->title = g_strdup(v);
			else if (!strcmp(key, "text")) g_free(d->message), d->message = g_strcompress(v);
			else if (!strcmp(key, "separator")) g_free(d->sep), d->sep = g_strdup(v);
			else if (!strcmp(key, "width")) d->width = atoi(v);
			else if (!strcmp(key, "height")) d->height = atoi(v);
			else if (!strcmp(key, "print-column")) d->print_column = atoi(v);
			else if (!strcmp(key, "field")) g_ptr_array_add(specs, (void *)v);
			else if (!strcmp(key, "button")) g_ptr_array_add(d->buttons, g_strdup(v));
			else if (!strcmp(key, "column")) g_ptr_array_add(cols, (void *)v);
			else if (!strcmp(key, "filename")) filename = (char *)v;
			else if (!strcmp(key, "entry-text")) entry_text = (char *)v;
		} else {
			g_ptr_array_add(rest, w);
			started = true;
		}
		g_free(key);
	}
	(void)started;
	if (!d->buttons->len) {
		g_ptr_array_add(d->buttons, g_strdup("Cancel:1"));
		g_ptr_array_add(d->buttons, g_strdup("OK:0"));
	}
	if (d->form)
		for (unsigned i = 0; i < specs->len; i++)
			add_field(d, specs->pdata[i], i < rest->len ? rest->pdata[i] : "");
	if (d->list) {
		d->ncols = cols->len ? (int)cols->len : 1;
		d->kinds = g_new0(char *, d->ncols + 1);
		for (int i = 0; i < d->ncols; i++) {
			const char *c = i < (int)cols->len ? strchr(cols->pdata[i], ':') : NULL;
			d->kinds[i] = g_strdup(c ? c + 1 : "");
		}
		char **cells;
		int n = 0;
		char **lines = NULL;
		if (rest->len) {
			cells = (char **)rest->pdata, n = (int)rest->len;
		} else {
			lines = g_strsplit(input ? input : "", "\n", -1);
			cells = lines, n = (int)g_strv_length(lines);
			if (n && !*cells[n - 1]) n--;
		}
		for (int i = 0; i + d->ncols <= n; i += d->ncols) {
			char **row = g_new0(char *, d->ncols + 1);
			for (int k = 0; k < d->ncols; k++) row[k] = g_strdup(cells[i + k]);
			g_ptr_array_add(d->rows, row);
		}
		if (lines) g_strfreev(lines);
		d->checked = g_new0(bool, d->rows->len + 1);
		for (unsigned i = 0; d->checklist && i < d->rows->len; i++)
			d->checked[i] = !g_ascii_strcasecmp(((char **)d->rows->pdata[i])[0], "TRUE");
		d->selected = d->rows->len ? 0 : -1;
	}
	if (d->textinfo) {
		if (filename) {
			char *s = slurp(filename);
			g_string_assign(d->doc, s);
			g_free(s);
		} else if (input) {
			g_string_assign(d->doc, input);
		}
		if (!g_utf8_validate(d->doc->str, -1, NULL)) {
			char *fixed = g_utf8_make_valid(d->doc->str, -1);
			g_string_assign(d->doc, fixed);
			g_free(fixed);
		}
		d->cursor = 0;
	}
	if (d->entry) {
		GPtrArray *items = g_ptr_array_new();
		if (entry_text) g_ptr_array_add(items, g_strdup(entry_text));
		for (unsigned i = 0; i < rest->len; i++) g_ptr_array_add(items, g_strdup(rest->pdata[i]));
		d->nchoices = (int)items->len;
		g_ptr_array_add(items, NULL);
		d->choices = (char **)g_ptr_array_free(items, FALSE);
		if (d->nchoices) g_string_assign(d->doc, d->choices[0]);
	}
	g_ptr_array_free(specs, TRUE), g_ptr_array_free(cols, TRUE), g_ptr_array_free(rest, TRUE);
	return d;
}

void dialog_free(Dialog *d) {
	if (!d) return;
	for (unsigned i = 0; i < d->fields->len; i++) {
		Field *f = d->fields->pdata[i];
		g_free(f->label);
		g_string_free(f->text, TRUE);
		g_strfreev(f->items);
		g_free(f);
	}
	for (unsigned i = 0; i < d->rows->len; i++) g_strfreev(d->rows->pdata[i]);
	g_ptr_array_free(d->fields, TRUE), g_ptr_array_free(d->buttons, TRUE), g_ptr_array_free(d->rows, TRUE);
	g_strfreev(d->kinds), g_strfreev(d->choices);
	g_string_free(d->doc, TRUE);
	g_free(d->checked), g_free(d->title), g_free(d->message), g_free(d->sep);
	g_free(d);
}

const char *dialog_title(Dialog *d) { return d->title ? d->title : "Settings"; }

void dialog_size(Dialog *d, int *w, int *h) {
	*w = MAX(d->width, 380);
	if (d->height > 0) { *h = d->height; return; }
	*h = 150 + (d->message ? 40 : 0);
	if (d->form) *h += 52 * (int)d->fields->len;
	else if (d->list || d->textinfo) *h += 320;
	else if (d->entry) *h += 56;
}

bool dialog_wants_frames(Dialog *d) { return d->textinfo && d->editable; }

/* ------------------------------------------------------------ the answer */
static void row_value(Dialog *d, int i, GString *out) {
	char **row = d->rows->pdata[i];
	for (int k = 0; k < d->ncols; k++) {
		if (d->print_column && k != d->print_column - 1) continue;
		const char *v = d->checklist && k == 0 ? (d->checked[i] ? "TRUE" : "FALSE") : row[k];
		g_string_append(out, v);
		g_string_append(out, d->sep);
	}
	g_string_append_c(out, '\n');
}

static void finish(Dialog *d, int code) {
	if (d->finished) return;
	d->finished = true;
	GString *out = g_string_new(NULL);
	if (code % 2 == 0) {          /* yad only prints for even codes */
		if (d->form) {
			for (unsigned i = 0; i < d->fields->len; i++) {
				Field *f = d->fields->pdata[i];
				if (!strcmp(f->kind, "NUM")) g_string_append_printf(out, "%d", (int)lround(f->num));
				else if (!strcmp(f->kind, "CHK")) g_string_append(out, f->flag ? "TRUE" : "FALSE");
				else if (strcmp(f->kind, "LBL")) g_string_append(out, f->text->str);
				g_string_append(out, d->sep);
			}
			g_string_append_c(out, '\n');
		} else if (d->list) {
			if (d->printall)
				for (unsigned i = 0; i < d->rows->len; i++) row_value(d, (int)i, out);
			else if (d->selected >= 0)
				row_value(d, d->selected, out);
		} else if (d->textinfo) {
			if (d->editable) g_string_append(out, d->doc->str);
		} else if (d->entry) {
			g_string_append(out, d->doc->str);
			g_string_append_c(out, '\n');
		}
	}
	d->done(code, out->str, d->data);
	g_string_free(out, TRUE);
}

void dialog_cancel(Dialog *d) { finish(d, 252); }

/* ------------------------------------------------------------ form */
static char *strip_markup(const char *s) {
	char *plain = NULL;
	if (pango_parse_markup(s, -1, 0, NULL, &plain, NULL, NULL)) return plain;
	return g_strdup(s);
}

static void picked_item(int i, void *p) {
	Field *f = p;
	g_string_assign(f->text, f->items[i]);
	settings_redraw();
}

typedef struct { Field *f; GString *out; } Chooser;

static gboolean chooser_read(GIOChannel *ch, GIOCondition c, gpointer p) {
	Chooser *ch_ = p;
	char buf[1024];
	gsize n = 0;
	GIOStatus st = g_io_channel_read_chars(ch, buf, sizeof buf, &n, NULL);
	if (n) g_string_append_len(ch_->out, buf, (gssize)n);
	if (st == G_IO_STATUS_NORMAL || st == G_IO_STATUS_AGAIN) return G_SOURCE_CONTINUE;
	g_strstrip(ch_->out->str);
	if (*ch_->out->str) g_string_assign(ch_->f->text, ch_->out->str);
	g_string_free(ch_->out, TRUE);
	g_free(ch_);
	settings_redraw();
	return G_SOURCE_REMOVE;
}

/* the picture chooser is still the system's file dialog; it goes when Files is rewritten */
static void choose_file(Field *f) {
	const char *argv[] = {"/usr/bin/yad", "--file", "--title=Choose a picture", "--center", "--width=760", "--height=480",
	                      "--file-filter=Pictures | *.png *.jpg *.jpeg *.webp *.bmp", NULL};
	int fd;
	if (!g_spawn_async_with_pipes(NULL, (char **)argv, NULL, 0, NULL, NULL, NULL, NULL, &fd, NULL, NULL)) return;
	Chooser *c = g_new0(Chooser, 1);
	c->f = f, c->out = g_string_new(NULL);
	GIOChannel *ch = g_io_channel_unix_new(fd);
	g_io_channel_set_encoding(ch, NULL, NULL);
	g_io_channel_set_close_on_unref(ch, TRUE);
	g_io_add_watch(ch, G_IO_IN | G_IO_HUP, chooser_read, c);
	g_io_channel_unref(ch);
}

static const char *SWATCHES[] = {"#000000", "#5b6cc9", "#3b82f6", "#06b6d4", "#10b981", "#84cc16",
                                 "#f59e0b", "#f97316", "#ef4444", "#ec4899", "#a855f7", "#e5e7eb"};

static void colour_dot(cairo_t *cr, double x, double y, double r, const char *hex) {
	unsigned a = 0, b = 0, c = 0;
	if (*hex == '#') sscanf(hex + 1, "%2x%2x%2x", &a, &b, &c);
	cairo_arc(cr, x, y, r, 0, 2 * M_PI);
	cairo_set_source_rgb(cr, a / 255.0, b / 255.0, c / 255.0);
	cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, 1, 1, 1, 0.6);
	cairo_set_line_width(cr, 1.2);
	cairo_stroke(cr);
}

static double draw_form(Dialog *d, UI *u, double x, double y, double w) {
	double label_w = 0;
	for (unsigned i = 0; i < d->fields->len; i++) {
		Field *f = d->fields->pdata[i];
		if (!strcmp(f->kind, "LBL")) continue;
		int lw = ui_text_width(u, f->label, "Inter 11");
		if (lw > label_w) label_w = lw;
	}
	label_w = fmin(label_w, w * 0.5);
	double cx = x + label_w + 18, cw = w - label_w - 18;
	for (unsigned i = 0; i < d->fields->len; i++) {
		Field *f = d->fields->pdata[i];
		char id[32];
		snprintf(id, sizeof id, "field%u", i);
		if (!strcmp(f->kind, "LBL")) {
			char *plain = strip_markup(f->label);
			char *up = g_utf8_strup(plain, -1);
			ui_text(u, up, "Inter Bold 9", x, y + 10, 0.72, (int)w, true);
			g_free(up), g_free(plain);
			y += 34;
			continue;
		}
		int th = ui_text_height(u, "Ag", "Inter 11", 0);
		ui_text(u, f->label, "Inter 11", x, y + (40 - th) / 2.0, 1, (int)label_w, true);
		if (!strcmp(f->kind, "NUM")) {
			double v = f->num;
			if (ui_slider(u, id, (Rect){cx + 8, y + 8, cw - 76, 24}, &v, f->lo, f->hi)) {
				v = f->lo + round((v - f->lo) / f->step) * f->step;
				f->num = fmax(f->lo, fmin(f->hi, v));
			}
			char n[16];
			snprintf(n, sizeof n, "%d", (int)lround(f->num));
			ui_text(u, n, "Inter Bold 11", cx + cw - 48, y + (40 - th) / 2.0, 1, 48, true);
		} else if (!strcmp(f->kind, "CB")) {
			ui_combo(u, id, (Rect){cx, y + 2, cw, 36}, f->text->str, f->items, f->nitems, picked_item, f);
		} else if (!strcmp(f->kind, "CHK")) {
			ui_switch(u, id, cx, y + 8, &f->flag);
		} else if (!strcmp(f->kind, "FL")) {
			const char *name = f->text->len ? (strrchr(f->text->str, '/') ? strrchr(f->text->str, '/') + 1 : f->text->str)
			                                : "(keep the current one)";
			if (ui_button(u, id, (Rect){cx, y + 2, cw, 36}, name, 0)) choose_file(f);
		} else if (!strcmp(f->kind, "CLR")) {
			if (ui_button(u, id, (Rect){cx, y + 2, 140, 36}, NULL, 0)) f->picking = !f->picking;
			colour_dot(u->cr, cx + 22, y + 20, 10, f->text->str);
			ui_text(u, f->text->str, "Inter Bold 11", cx + 42, y + (40 - th) / 2.0, 1, 90, true);
			if (f->picking) {
				y += 44;
				for (int s = 0; s < 12; s++) {
					char sid[40];
					snprintf(sid, sizeof sid, "%s-s%d", id, s);
					double sx = cx + s * fmin(34, cw / 12);
					Rect r = {sx, y + 4, 28, 28};
					bool hit = ui_inside(u, r);
					colour_dot(u->cr, sx + 14, y + 18, hit || !strcmp(f->text->str, SWATCHES[s]) ? 13 : 10, SWATCHES[s]);
					if (hit && u->pressed) {
						u->hit_any = true;
						g_string_assign(f->text, SWATCHES[s]);
						u->again = true;
					}
				}
			}
		} else {
			bool enter;
			ui_entry(u, id, (Rect){cx, y + 2, cw, 36}, f->text, "", &enter);
		}
		y += 48;
	}
	return y;
}

/* ------------------------------------------------------------ lists */
static void draw_list(Dialog *d, UI *u, Rect view) {
	double rh = 40, content = d->rows->len * rh;
	if (u->key == XK_Down || u->key == XK_Up) {
		int n = (int)d->rows->len;
		if (n) d->selected = CLAMP(d->selected + (u->key == XK_Down ? 1 : -1), 0, n - 1);
		if (d->selected * rh < d->scroll) d->scroll = d->selected * rh;
		if ((d->selected + 1) * rh > d->scroll + view.h) d->scroll = (d->selected + 1) * rh - view.h;
	}
	if (u->key == XK_space && d->checklist && d->selected >= 0) d->checked[d->selected] = !d->checked[d->selected];
	ui_scroll_begin(u, view, &d->scroll);
	for (unsigned i = 0; i < d->rows->len; i++) {
		char **row = d->rows->pdata[i];
		Rect r = {view.x, view.y + i * rh, view.w - 10, rh};
		if (r.y + rh < view.y + d->scroll || r.y > view.y + d->scroll + view.h) continue;
		bool hot = ui_inside(u, r);
		if ((int)i == d->selected || hot) {
			rounded(u->cr, r.x, r.y + 2, r.w, rh - 4, 10);
			cairo_set_source_rgba(u->cr, 1, 1, 1, (int)i == d->selected ? 0.20 : 0.10);
			cairo_fill(u->cr);
		}
		int first = d->checklist ? 1 : 0;
		double x = r.x + 12, left = r.w - 24;
		if (d->checklist) {
			char id[24];
			snprintf(id, sizeof id, "chk%u", i);
			ui_check(u, id, (Rect){x, r.y, 24, rh}, "", &d->checked[i]);
			x += 34, left -= 34;
		}
		int shown = 0;
		for (int k = first; k < d->ncols; k++) shown += strcmp(d->kinds[k], "IMG") != 0;
		int col = 0;
		for (int k = first; k < d->ncols; k++) {
			if (!strcmp(d->kinds[k], "IMG")) {
				ui_icon(u, ui_symbolic(row[k], 20), x + 10, r.y + rh / 2, 20);
				x += 30, left -= 30;
				continue;
			}
			int th = ui_text_height(u, "Ag", "Inter 11", 0);
			double cw = left / shown;
			ui_text(u, row[k], "Inter 11", x + col * cw, r.y + (rh - th) / 2, col ? 0.75 : 1, (int)cw - 10, true);
			col++;
		}
		if (hot && u->pressed) {
			u->hit_any = true;
			bool twice = d->selected == (int)i && now() - d->last_click < 0.4;
			d->selected = (int)i;
			d->last_click = now();
			u->again = true;
			if (twice && !d->checklist) finish(d, 0);
		}
	}
	ui_scroll_end(u, view, content, &d->scroll);
	if (u->key == XK_Return && !d->checklist) finish(d, 0);
}

/* ------------------------------------------------------------ text box */
static void paste_in(Dialog *d) {
	Atom clip = A("CLIPBOARD"), utf8 = A("UTF8_STRING"), prop_ = A("NIVAL_PASTE");
	XConvertSelection(G.d, clip, utf8, prop_, G.root, CurrentTime);
	XFlush(G.d);
	for (int i = 0; i < 100; i++) {
		XEvent e;
		if (XCheckTypedWindowEvent(G.d, G.root, SelectionNotify, &e)) {
			if (e.xselection.property == None) return;
			unsigned long n;
			unsigned char *s = prop(G.root, "NIVAL_PASTE", utf8, &n, NULL);
			if (s && g_utf8_validate((char *)s, (gssize)n, NULL)) {
				g_string_insert_len(d->doc, d->cursor, (char *)s, (gssize)n);
				d->cursor += (int)n;
			}
			if (s) XFree(s);
			XDeleteProperty(G.d, G.root, prop_);
			return;
		}
		g_usleep(3000);
	}
}

static int prev_char(Dialog *d, int at) {
	if (at <= 0) return 0;
	const char *p = g_utf8_find_prev_char(d->doc->str, d->doc->str + at);
	return p ? (int)(p - d->doc->str) : 0;
}

static int next_char(Dialog *d, int at) {
	if (at >= (int)d->doc->len) return (int)d->doc->len;
	return (int)(g_utf8_next_char(d->doc->str + at) - d->doc->str);
}

static void draw_text(Dialog *d, UI *u, Rect view) {
	cairo_t *cr = u->cr;
	PangoLayout *l = text(cr, "Monospace 10", d->doc->str);
	pango_layout_set_width(l, (int)(view.w - 30) * PANGO_SCALE);
	pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
	if (d->editable) {
		KeySym k = u->key;
		bool changed = false;
		if ((u->key_state & ControlMask) && (k == XK_v || k == XK_V)) paste_in(d), changed = true;
		else if (u->typed[0]) {
			g_string_insert(d->doc, d->cursor, u->typed);
			d->cursor += (int)strlen(u->typed);
			changed = true;
		} else if (k == XK_Return || k == XK_KP_Enter) {
			g_string_insert_c(d->doc, d->cursor++, '\n');
			changed = true;
		} else if (k == XK_BackSpace && d->cursor) {
			int p = prev_char(d, d->cursor);
			g_string_erase(d->doc, p, d->cursor - p);
			d->cursor = p;
			changed = true;
		} else if (k == XK_Delete && d->cursor < (int)d->doc->len) {
			g_string_erase(d->doc, d->cursor, next_char(d, d->cursor) - d->cursor);
			changed = true;
		} else if (k == XK_Left) d->cursor = prev_char(d, d->cursor), d->follow = true;
		else if (k == XK_Right) d->cursor = next_char(d, d->cursor), d->follow = true;
		else if (k == XK_Up || k == XK_Down || k == XK_Home || k == XK_End) {
			int line, xpos;
			pango_layout_index_to_line_x(l, d->cursor, FALSE, &line, &xpos);
			PangoLayoutLine *pl = pango_layout_get_line_readonly(l, line);
			if (k == XK_Home) d->cursor = pl->start_index;
			else if (k == XK_End) d->cursor = pl->start_index + pl->length;
			else {
				int to = line + (k == XK_Down ? 1 : -1);
				if (to >= 0 && to < pango_layout_get_line_count(l)) {
					PangoLayoutLine *other = pango_layout_get_line_readonly(l, to);
					int idx, trail;
					pango_layout_line_x_to_index(other, xpos, &idx, &trail);
					while (trail--) idx = next_char(d, idx);
					d->cursor = MIN(idx, other->start_index + other->length);
				}
			}
			d->follow = true;
		}
		if (changed) {
			pango_layout_set_text(l, d->doc->str, -1);
			d->follow = true;
		}
	}
	int tw, th;
	text_size(l, &tw, &th);
	rounded(cr, view.x, view.y, view.w, view.h, 18);
	cairo_set_source_rgba(cr, 0, 0, 0, 0.30);
	cairo_fill_preserve(cr);
	cairo_set_source_rgba(cr, 1, 1, 1, 0.14);
	cairo_set_line_width(cr, 1);
	cairo_stroke(cr);
	Rect inner = {view.x + 6, view.y + 8, view.w - 12, view.h - 16};
	PangoRectangle cur;
	pango_layout_index_to_pos(l, d->cursor, &cur);
	double cy = (double)cur.y / PANGO_SCALE, ch = (double)cur.height / PANGO_SCALE;
	if (d->follow) {
		if (cy < d->scroll) d->scroll = cy;
		if (cy + ch > d->scroll + inner.h) d->scroll = cy + ch - inner.h;
		d->follow = false;
	}
	ui_scroll_begin(u, inner, &d->scroll);
	if (d->editable && u->pressed && ui_inside(u, inner)) {
		u->hit_any = true;
		int idx, trail;
		pango_layout_xy_to_index(l, (int)(u->mx - inner.x - 8) * PANGO_SCALE, (int)(u->my - inner.y) * PANGO_SCALE, &idx, &trail);
		while (trail--) idx = next_char(d, idx);
		d->cursor = idx;
		pango_layout_index_to_pos(l, d->cursor, &cur);
		cy = (double)cur.y / PANGO_SCALE;
	}
	cairo_move_to(cr, inner.x + 8, inner.y);
	cairo_set_source_rgba(cr, 1, 1, 1, 0.94);
	pango_cairo_show_layout(cr, l);
	if (d->editable && fmod(now(), 1.1) < 0.6) {
		cairo_rectangle(cr, inner.x + 8 + (double)cur.x / PANGO_SCALE, inner.y + cy, 1.5, ch);
		cairo_set_source_rgba(cr, 1, 1, 1, 0.95);
		cairo_fill(cr);
	}
	ui_scroll_end(u, inner, th, &d->scroll);
	g_object_unref(l);
}

static void picked_choice(int i, void *p) {
	Dialog *d = p;
	g_string_assign(d->doc, d->choices[i]);
	settings_redraw();
}

/* ------------------------------------------------------------ the whole thing */
void dialog_draw(Dialog *d, UI *u, Rect r, bool heading) {
	double y = r.y;
	if (heading) {
		ui_text(u, d->title ? d->title : "Nival", "Inter Ultra-Bold 20", r.x, y, 1, (int)r.w, true);
		y += 46;
	}
	if (d->message) {
		PangoLayout *l = text(u->cr, "Inter 11", "");
		pango_layout_set_width(l, (int)r.w * PANGO_SCALE);
		pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
		if (pango_parse_markup(d->message, -1, 0, NULL, NULL, NULL, NULL)) pango_layout_set_markup(l, d->message, -1);
		else pango_layout_set_text(l, d->message, -1);
		int tw, th;
		text_size(l, &tw, &th);
		cairo_move_to(u->cr, r.x, y);
		cairo_set_source_rgba(u->cr, 1, 1, 1, 1);
		pango_cairo_show_layout(u->cr, l);
		g_object_unref(l);
		y += th + 14;
	}
	/* buttons along the bottom; wrap to more rows if they do not fit */
	double bx[16], by[16], bw[16], row = 0, x = 0;
	int n = MIN((int)d->buttons->len, 16);
	char *labels[16];
	int codes[16];
	for (int i = 0; i < n; i++) {
		const char *spec = d->buttons->pdata[i], *colon = strrchr(spec, ':');
		codes[i] = colon ? atoi(colon + 1) : 0;
		labels[i] = colon && colon > spec ? g_strndup(spec, (gsize)(colon - spec)) : g_strdup(spec);
		bw[i] = fmax(84, ui_text_width(u, labels[i], "Inter 11") + 40);
		if (x > 0 && x + bw[i] > r.w) row++, x = 0;
		bx[i] = x, by[i] = row;
		x += bw[i] + 10;
	}
	double rows = row + 1, top = r.y + r.h - rows * 46 + 8;
	double used = x - 10;
	for (int i = 0; i < n; i++) {
		char id[24];
		snprintf(id, sizeof id, "btn%d", i);
		double shift = rows == 1 ? r.w - used : 0;
		if (ui_button(u, id, (Rect){r.x + shift + bx[i], top + by[i] * 46, bw[i], 36}, labels[i], UI_ROUND))
			finish(d, codes[i]);
		g_free(labels[i]);
	}
	Rect body = {r.x, y, r.w, top - y - 14};
	if (d->finished) return;
	if (d->form) {
		ui_scroll_begin(u, body, &d->scroll);
		double end = draw_form(d, u, body.x, body.y, body.w - 10);
		ui_scroll_end(u, body, end - body.y, &d->scroll);
	} else if (d->list) {
		draw_list(d, u, body);
	} else if (d->textinfo) {
		draw_text(d, u, body);
	} else if (d->entry) {
		bool enter;
		ui_entry(u, "entry", (Rect){r.x, y, r.w - (d->nchoices ? 130 : 0), 38}, d->doc, "Type here", &enter);
		if (d->nchoices)
			ui_combo(u, "choices", (Rect){r.x + r.w - 120, y, 120, 38}, "Pick", d->choices, d->nchoices, picked_choice, d);
		if (!u->focus) u->focus = g_strdup("entry");
		if (enter) finish(d, 0);
	}
	if (u->key == XK_Escape) finish(d, 252);
}
