/* Arrange screens, pick resolution, refresh rate and scaling: the C version of nival-monitors.
 * Screens are still set with the xrandr command, so the layout rules match what was saved before. */
#include "monitors.h"
#include <gio/gio.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define SCREENS 16
#define NATIVE "Same as resolution"

static char *SIDES[] = {"Right of main", "Left of main", "Above main", "Below main", "Mirror main"};
static char *ROTATIONS[] = {"normal", "left", "right", "inverted"};
static const char *SIZES[] = {"3840x2160", "3200x1800", "2560x1600", "2560x1440", "1920x1200",
                              "1920x1080", "1600x900", "1366x768", "1280x720"};

typedef struct {
	char name[32], rotate[12], mode[16], rate[12], best[16];
	char panel[20];              /* which physical screen this is, from its EDID */
	bool connected, primary, on;
	int w, h, x, y;
	GPtrArray *modes;            /* char* resolution */
	GPtrArray *rates;            /* GPtrArray of char*, same order */
} Output;

typedef struct {
	char name[32], mode[16], rate[12], desktop[24], panel[20];
	bool on, main, has_pos;
	int side, rotate, pos[2];
	double offset;
} Setting;

typedef struct { int n; Output o[SCREENS]; } Outputs;
typedef struct { int n; Setting s[SCREENS]; } Settings;
typedef struct { bool on; double x, y, w, h; } Place;

/* ------------------------------------------------------------ what is plugged in */
static char *command(const char *const argv[], const char *input, int *status) {
	char *out = NULL, *err = NULL;
	GSubprocess *p = g_subprocess_newv(argv, G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE |
	                                   (input ? G_SUBPROCESS_FLAGS_STDIN_PIPE : 0), NULL);
	if (!p) { if (status) *status = 1; return g_strdup(""); }
	g_subprocess_communicate_utf8(p, input, NULL, &out, &err, NULL);
	int code = g_subprocess_get_if_exited(p) ? g_subprocess_get_exit_status(p) : 1;
	g_object_unref(p);
	if (status) *status = code;
	if (code && status) { g_free(out); return err ? err : g_strdup(""); }
	g_free(err);
	return out ? out : g_strdup("");
}

static int mode_index(Output *o, const char *res) {
	for (unsigned i = 0; i < o->modes->len; i++)
		if (!strcmp(o->modes->pdata[i], res)) return (int)i;
	return -1;
}

static void outputs_free(Outputs *all) {
	for (int i = 0; i < all->n; i++) {
		if (all->o[i].modes) g_ptr_array_unref(all->o[i].modes);
		if (all->o[i].rates) g_ptr_array_unref(all->o[i].rates);
	}
	memset(all, 0, sizeof *all);
}

/* screens list 59.93, 59.96, 60.00 and 60.01: that is one choice. Keep the roundest, fastest first */
static double off_round(const char *rate) { return fabs(atof(rate) - round(atof(rate))); }

static void add_rate(GPtrArray *list, const char *rate) {
	for (unsigned q = 0; q < list->len; q++)
		if (fabs(atof(list->pdata[q]) - atof(rate)) < 0.5) {
			if (off_round(rate) < off_round(list->pdata[q])) g_free(list->pdata[q]), list->pdata[q] = g_strdup(rate);
			return;
		}
	unsigned at = 0;
	while (at < list->len && atof(list->pdata[at]) > atof(rate)) at++;
	g_ptr_array_insert(list, (int)at, g_strdup(rate));
}

static const char *same_rate(GPtrArray *list, const char *rate) {
	for (unsigned q = 0; q < list->len; q++)
		if (*rate && fabs(atof(list->pdata[q]) - atof(rate)) < 0.5) return list->pdata[q];
	return NULL;
}

static void query(Outputs *all) {
	outputs_free(all);
	const char *argv[] = {"xrandr", "--query", "--props", NULL};
	char *text = command(argv, NULL, NULL);
	char **lines = g_strsplit(text, "\n", -1);
	GRegex *head = g_regex_new("^(\\S+) (connected|disconnected)( primary)?(?: (\\d+)x(\\d+)\\+(\\d+)\\+(\\d+))?( left| right| inverted)?", 0, 0, NULL);
	GRegex *mode = g_regex_new("^\\s+(\\d+x\\d+)\\S*\\s+(.*)$", 0, 0, NULL);
	GRegex *rates = g_regex_new("(\\d+\\.\\d+)([*+ ]*)", 0, 0, NULL);
	Output *cur = NULL;
	for (int i = 0; lines[i]; i++) {
		GMatchInfo *m = NULL;
		if (g_regex_match(head, lines[i], 0, &m) && all->n < SCREENS) {
			cur = &all->o[all->n++];
			char **g = g_match_info_fetch_all(m);
			int n = (int)g_strv_length(g);
			snprintf(cur->name, sizeof cur->name, "%s", g[1]);
			cur->connected = !strcmp(g[2], "connected");
			cur->primary = n > 3 && *g[3];
			cur->on = n > 4 && *g[4];
			if (cur->on) cur->w = atoi(g[4]), cur->h = atoi(g[5]), cur->x = atoi(g[6]), cur->y = atoi(g[7]);
			snprintf(cur->rotate, sizeof cur->rotate, "%s", n > 8 && *g[8] ? g[8] + 1 : "normal");
			cur->modes = g_ptr_array_new_with_free_func(g_free);
			cur->rates = g_ptr_array_new_with_free_func((GDestroyNotify)g_ptr_array_unref);
			g_strfreev(g);
			g_match_info_free(m);
			continue;
		}
		if (cur && !*cur->panel && strstr(lines[i], "00ffffffffffff00")) {
			const char *id = strstr(lines[i], "00ffffffffffff00") + 16;      /* maker, model, serial number */
			if (strlen(id) >= 16) snprintf(cur->panel, sizeof cur->panel, "%.16s", id);
		}
		g_match_info_free(m);
		m = NULL;                /* the next match may not run; never free this one twice */
		if (cur && g_regex_match(mode, lines[i], 0, &m)) {
			char *res = g_match_info_fetch(m, 1), *rest = g_match_info_fetch(m, 2);
			GMatchInfo *r = NULL;
			g_regex_match(rates, rest, 0, &r);
			while (g_match_info_matches(r)) {
				char *rate = g_match_info_fetch(r, 1), *flags = g_match_info_fetch(r, 2);
				int k = mode_index(cur, res);
				if (k < 0) {
					k = (int)cur->modes->len;
					g_ptr_array_add(cur->modes, g_strdup(res));
					g_ptr_array_add(cur->rates, g_ptr_array_new_with_free_func(g_free));
				}
				GPtrArray *list = cur->rates->pdata[k];
				add_rate(list, rate);
				if (strchr(flags, '*'))
					snprintf(cur->mode, sizeof cur->mode, "%s", res), snprintf(cur->rate, sizeof cur->rate, "%s", rate);
				if (strchr(flags, '+') && !*cur->best) snprintf(cur->best, sizeof cur->best, "%s", res);
				g_free(rate), g_free(flags);
				g_match_info_next(r, NULL);
			}
			g_match_info_free(r);
			g_free(res), g_free(rest);
		}
		g_match_info_free(m);
	}
	for (int i = 0; i < all->n; i++)
		if (all->o[i].modes->len && !*all->o[i].best)
			snprintf(all->o[i].best, sizeof all->o[i].best, "%s", (char *)all->o[i].modes->pdata[0]);
	g_regex_unref(head), g_regex_unref(mode), g_regex_unref(rates);
	g_strfreev(lines);
	g_free(text);
}

static Output *output(Outputs *all, const char *name) {
	for (int i = 0; i < all->n; i++)
		if (!strcmp(all->o[i].name, name)) return &all->o[i];
	return NULL;
}

static Setting *setting(Settings *all, const char *name) {
	for (int i = 0; i < all->n; i++)
		if (!strcmp(all->s[i].name, name)) return &all->s[i];
	return NULL;
}

static int side_index(const char *s) {
	for (int i = 0; i < 5; i++)
		if (!strcmp(SIDES[i], s)) return i;
	return 0;
}

static int rotation_index(const char *s) {
	for (int i = 0; i < 4; i++)
		if (!strcmp(ROTATIONS[i], s)) return i;
	return 0;
}

static const char *highest_rate(GPtrArray *rates) {
	const char *best = rates->len ? rates->pdata[0] : "";
	for (unsigned i = 1; i < rates->len; i++)
		if (atof(rates->pdata[i]) > atof(best)) best = rates->pdata[i];
	return best;
}

/* the live layout in the same form as the saved file */
static void current_settings(Outputs *outs, Settings *out) {
	const char *main_name = NULL;
	for (int i = 0; i < outs->n; i++)
		if (outs->o[i].primary && outs->o[i].on) { main_name = outs->o[i].name; break; }
	for (int i = 0; !main_name && i < outs->n; i++)
		if (outs->o[i].on) main_name = outs->o[i].name;
	Output *m = main_name ? output(outs, main_name) : NULL;
	memset(out, 0, sizeof *out);
	for (int i = 0; i < outs->n; i++) {
		Output *o = &outs->o[i];
		if (!o->connected || !o->modes->len) continue;
		Setting *s = &out->s[out->n++];
		snprintf(s->name, sizeof s->name, "%s", o->name);
		snprintf(s->panel, sizeof s->panel, "%s", o->panel);
		s->on = o->on;
		snprintf(s->mode, sizeof s->mode, "%s", *o->mode ? o->mode : o->best);
		snprintf(s->rate, sizeof s->rate, "%s", o->rate);
		snprintf(s->desktop, sizeof s->desktop, NATIVE);
		s->rotate = rotation_index(o->rotate);
		s->main = main_name && !strcmp(o->name, main_name);
		if (!o->on) continue;
		int w = o->w, h = o->h, x = o->x, y = o->y;
		if (s->rotate == 1 || s->rotate == 2) { int t = w; w = h; h = t; }
		char size[24];
		snprintf(size, sizeof size, "%dx%d", w, h);
		if (strcmp(size, s->mode)) snprintf(s->desktop, sizeof s->desktop, "%s", size);
		s->has_pos = true, s->pos[0] = x, s->pos[1] = y;
		if (m && o != m) {
			if (x == m->x && y == m->y) s->side = 4;
			else if (x >= m->x + m->w) s->side = 0;
			else if (x + w <= m->x) s->side = 1;
			else if (y + h <= m->y) s->side = 2;
			else s->side = 3;
			if (s->side < 2) s->offset = (double)(y - m->y) / m->h;
			else if (s->side < 4) s->offset = (double)(x - m->x) / m->w;
		}
	}
}

/* ------------------------------------------------------------ the saved file (a little JSON reader) */
static const char *skip(const char *p) {
	while (*p && strchr(" \t\r\n,:", *p)) p++;
	return p;
}

static const char *json_string(const char *p, char *out, size_t size) {
	size_t n = 0;
	if (*p == '"') p++;
	while (*p && *p != '"') {
		if (*p == '\\' && p[1]) p++;
		if (n + 1 < size) out[n++] = *p;
		p++;
	}
	out[n] = 0;
	return *p ? p + 1 : p;
}

static const char *json_value(const char *p, char *out, size_t size) {
	if (*p == '"') return json_string(p, out, size);
	size_t n = 0;
	while (*p && !strchr(",}] \t\r\n", *p)) {
		if (n + 1 < size) out[n++] = *p;
		p++;
	}
	out[n] = 0;
	return p;
}

static const char *json_output(const char *p, Setting *s) {
	p = skip(p);
	if (*p != '{') return p;
	p = skip(p + 1);
	while (*p && *p != '}') {
		char key[32], v[32];
		p = skip(json_string(p, key, sizeof key));
		if (*p == '[') {
			p = skip(p + 1);
			for (int i = 0; *p && *p != ']'; i++) {
				const char *q = json_value(p, v, sizeof v);
				if (q == p) return p + strlen(p);
				if (i < 2 && !strcmp(key, "pos")) s->pos[i] = atoi(v), s->has_pos = true;
				p = skip(q);
			}
			if (*p) p = skip(p + 1);
			continue;
		}
		const char *q = json_value(p, v, sizeof v);
		if (q == p) return p + strlen(p);
		p = skip(q);
		if (!strcmp(key, "on")) s->on = !strcmp(v, "true");
		else if (!strcmp(key, "main")) s->main = !strcmp(v, "true");
		else if (!strcmp(key, "mode")) snprintf(s->mode, sizeof s->mode, "%s", v);
		else if (!strcmp(key, "rate")) snprintf(s->rate, sizeof s->rate, "%s", v);
		else if (!strcmp(key, "desktop")) snprintf(s->desktop, sizeof s->desktop, "%s", v);
		else if (!strcmp(key, "side")) s->side = side_index(v);
		else if (!strcmp(key, "rotate")) s->rotate = rotation_index(v);
		else if (!strcmp(key, "offset")) s->offset = g_ascii_strtod(v, NULL);
	}
	return *p ? p + 1 : p;
}

static char *conf_path(void) {
	return g_strdup_printf("%s/.config/modern/monitors.json", G.home);
}

static void load(Settings *out, int *dpi) {
	memset(out, 0, sizeof *out);
	*dpi = 0;
	char *path = conf_path(), *text = slurp(path);
	g_free(path);
	char *d = strstr(text, "\"dpi\"");
	if (d) *dpi = atoi(skip(d + 5));
	char *o = strstr(text, "\"outputs\"");
	if (o) {
		const char *p = skip(o + 9);
		if (*p == '{') p = skip(p + 1);
		while (*p == '"' && out->n < SCREENS) {
			Setting *s = &out->s[out->n++];
			s->on = true;
			snprintf(s->desktop, sizeof s->desktop, NATIVE);
			char key[64];
			p = skip(json_string(p, key, sizeof key));
			char *at = strchr(key, '@');         /* "eDP-1@0dae601500000000": the plug and the screen on it */
			if (at) *at = 0, snprintf(s->panel, sizeof s->panel, "%.16s", at + 1);
			snprintf(s->name, sizeof s->name, "%.31s", key);
			p = skip(json_output(p, s));
		}
	}
	g_free(text);
}

/* what was saved for the screens that are here now. Another PC or another monitor on the same plug has its own
 * settings; older files do not say which screen they meant: they count if that screen can show what was saved */
static void mine(Settings *all, Outputs *outs) {
	Settings here = {0};
	for (int i = 0; i < outs->n; i++) {
		Output *o = &outs->o[i];
		Setting *best = NULL;
		if (!o->connected) continue;
		for (int k = 0; k < all->n; k++) {
			Setting *s = &all->s[k];
			if (strcmp(s->name, o->name)) continue;
			if (*o->panel && !strcmp(s->panel, o->panel)) { best = s; break; }
			if (!*s->panel && mode_index(o, s->mode) >= 0) best = s;
		}
		if (best) here.s[here.n] = *best, snprintf(here.s[here.n++].panel, sizeof best->panel, "%s", o->panel);
	}
	*all = here;
}

static void save(Settings *now_, int dpi) {
	Settings saved;
	int old;
	load(&saved, &old);
	for (int i = 0; i < now_->n; i++) {
		Setting *s = NULL;
		for (int k = 0; k < saved.n && !s; k++)
			if (!strcmp(saved.s[k].name, now_->s[i].name) && !strcmp(saved.s[k].panel, now_->s[i].panel)) s = &saved.s[k];
		if (!s && saved.n < SCREENS) s = &saved.s[saved.n++];
		if (!s) s = setting(&saved, now_->s[i].name);      /* full: the oldest one for this plug makes room */
		if (s) *s = now_->s[i];
	}
	GString *j = g_string_new("{\n  \"outputs\": {");
	for (int i = 0; i < saved.n; i++) {
		Setting *s = &saved.s[i];
		char off[G_ASCII_DTOSTR_BUF_SIZE];
		g_ascii_dtostr(off, sizeof off, s->offset);
		g_string_append_printf(j, "%s\n    \"%s%s%s\": {\n      \"offset\": %s,\n      \"on\": %s,\n      \"main\": %s,\n"
		                       "      \"mode\": \"%s\",\n      \"rate\": \"%s\",\n      \"desktop\": \"%s\",\n"
		                       "      \"side\": \"%s\",\n      \"rotate\": \"%s\"", i ? "," : "", s->name, *s->panel ? "@" : "", s->panel, off,
		                       s->on ? "true" : "false", s->main ? "true" : "false", s->mode, s->rate, s->desktop,
		                       SIDES[s->side], ROTATIONS[s->rotate]);
		if (s->has_pos) g_string_append_printf(j, ",\n      \"pos\": [%d, %d]", s->pos[0], s->pos[1]);
		g_string_append(j, "\n    }");
	}
	g_string_append_printf(j, "\n  },\n  \"dpi\": %d\n}\n", dpi);
	char *path = conf_path(), *dir = g_path_get_dirname(path);
	g_mkdir_with_parents(dir, 0755);
	g_file_set_contents(path, j->str, -1, NULL);
	g_free(path), g_free(dir);
	g_string_free(j, TRUE);
}

/* ------------------------------------------------------------ where every screen goes */
typedef struct {
	Settings live;
	int main;                    /* index into live, -1 if nothing */
	Place r[SCREENS];
} Layout;

static void logical(Layout *l, Outputs *outs, int i, double *w, double *h) {
	Setting *s = &l->live.s[i];
	if (s->side == 4 && i != l->main) { logical(l, outs, l->main, w, h); return; }
	Output *o = output(outs, s->name);
	const char *res = mode_index(o, s->mode) >= 0 ? s->mode : o->best;
	int a = 0, b = 0;
	sscanf(!strcmp(s->desktop, NATIVE) ? res : s->desktop, "%dx%d", &a, &b);
	bool turned = s->rotate == 1 || s->rotate == 2;
	*w = turned ? b : a, *h = turned ? a : b;
}

static void layout(Settings *in, Outputs *outs, Layout *l) {
	memset(l, 0, sizeof *l);
	l->main = -1;
	for (int i = 0; i < in->n; i++) {
		Output *o = output(outs, in->s[i].name);
		if (o && o->connected && o->modes->len) l->live.s[l->live.n++] = in->s[i];
	}
	for (int i = 0; i < outs->n; i++) {
		Output *o = &outs->o[i];
		if (!o->connected || !o->modes->len || setting(&l->live, o->name) || l->live.n >= SCREENS) continue;
		Setting *s = &l->live.s[l->live.n++];
		snprintf(s->name, sizeof s->name, "%s", o->name);
		s->on = true;
		snprintf(s->mode, sizeof s->mode, "%s", o->best);
		snprintf(s->desktop, sizeof s->desktop, NATIVE);
	}
	bool any = false;
	for (int i = 0; i < l->live.n; i++) any |= l->live.s[i].on;
	for (int i = 0; !any && i < l->live.n; i++) l->live.s[i].on = true;
	for (int i = 0; i < l->live.n; i++)
		if (l->live.s[i].on && l->live.s[i].main) { l->main = i; break; }
	for (int i = 0; l->main < 0 && i < l->live.n; i++)
		if (l->live.s[i].on) l->main = i;
	if (l->main < 0) return;
	double mw, mh;
	logical(l, outs, l->main, &mw, &mh);
	l->r[l->main] = (Place){true, 0, 0, mw, mh};
	double used[4] = {0};
	for (int i = 0; i < l->live.n; i++) {
		Setting *s = &l->live.s[i];
		if (i == l->main || !s->on) continue;
		double w, h, x, y;
		logical(l, outs, i, &w, &h);
		if (s->side < 2) {               /* right or left: slide up and down, always sharing some edge */
			y = fmax(100 - h, fmin(mh - 100, round(s->offset * mh)));
			x = s->side == 0 ? mw + used[0] : -used[1] - w;
			used[s->side] += w;
		} else if (s->side < 4) {        /* above or below: slide sideways */
			x = fmax(100 - w, fmin(mw - 100, round(s->offset * mw)));
			y = s->side == 2 ? -used[2] - h : mh + used[3];
			used[s->side] += h;
		} else {
			x = 0, y = 0;
		}
		l->r[i] = (Place){true, x, y, w, h};
	}
	double dx = 1e9, dy = 1e9;
	for (int i = 0; i < l->live.n; i++)
		if (l->r[i].on) dx = fmin(dx, l->r[i].x), dy = fmin(dy, l->r[i].y);
	for (int i = 0; i < l->live.n; i++)
		if (l->r[i].on) l->r[i].x -= dx, l->r[i].y -= dy;
}

/* turn a dropped rectangle into side and offset next to the main screen */
static void place_beside(Place m, Place r, int *side, double *offset) {
	double nx = ((r.x + r.w / 2) - (m.x + m.w / 2)) / ((m.w + r.w) / 2);
	double ny = ((r.y + r.h / 2) - (m.y + m.h / 2)) / ((m.h + r.h) / 2);
	double pos, length, full;
	if (fabs(nx) >= fabs(ny)) *side = nx >= 0 ? 0 : 1, pos = r.y - m.y, length = r.h, full = m.h;
	else *side = ny >= 0 ? 3 : 2, pos = r.x - m.x, length = r.w, full = m.w;
	double targets[3] = {0, (full - length) / 2, full - length};    /* snap: start, middle, end */
	for (int i = 0; i < 3; i++)
		if (fabs(pos - targets[i]) < 0.08 * full) pos = targets[i];
	*offset = pos / full;
}

/* one xrandr command; it never leaves every screen off */
static GPtrArray *build(Settings *in, Outputs *outs, bool exact) {
	Layout l;
	layout(in, outs, &l);
	if (l.main < 0) return NULL;
	GPtrArray *cmd = g_ptr_array_new_with_free_func(g_free);
#define ADD(x) g_ptr_array_add(cmd, g_strdup(x))
	ADD("xrandr");
	for (int i = 0; i < outs->n; i++) {
		Output *o = &outs->o[i];
		Setting *s = setting(&l.live, o->name);
		int k = s ? (int)(s - l.live.s) : -1;
		if (!s || !l.r[k].on) {
			ADD("--output"), ADD(o->name), ADD("--off");
			continue;
		}
		Place r = l.r[k];
		if (exact && s->has_pos) r.x = s->pos[0], r.y = s->pos[1];
		const char *res = mode_index(o, s->mode) >= 0 ? s->mode : o->best;
		GPtrArray *rates = o->rates->pdata[mode_index(o, res)];
		const char *rate = same_rate(rates, s->rate);
		if (!rate) rate = highest_rate(rates);      /* nothing chosen: 120, 144, 165 Hz screens run at full speed */
		ADD("--output"), ADD(o->name), ADD("--mode"), ADD(res), ADD("--rate"), ADD(rate), ADD("--rotate"),
		    ADD(ROTATIONS[s->rotate]);
		int w = (int)r.w, h = (int)r.h;
		if (s->rotate == 1 || s->rotate == 2) w = (int)r.h, h = (int)r.w;
		char size[32], pos[32];
		snprintf(size, sizeof size, "%dx%d", w, h);
		if (strcmp(size, res)) ADD("--scale-from"), ADD(size);
		else ADD("--scale"), ADD("1x1");
		snprintf(pos, sizeof pos, "%dx%d", (int)r.x, (int)r.y);
		ADD("--pos"), ADD(pos);
		if (k == l.main) ADD("--primary");
	}
#undef ADD
	g_ptr_array_add(cmd, NULL);
	return cmd;
}

/* true if xrandr took it; else why not */
static bool run_xrandr(GPtrArray *cmd, char *why, size_t size) {
	if (!cmd) return false;
	int status = 0;
	char *out = command((const char *const *)cmd->pdata, NULL, &status);
	if (status && why) {
		char *nl = strchr(out, '\n');
		if (nl) *nl = 0;
		snprintf(why, size, "%s", out);
	}
	g_free(out);
	g_ptr_array_unref(cmd);
	return !status;
}

/* ------------------------------------------------------------ keeping windows in their places */
typedef struct { Window win; char screen[32]; double fx, fy, fw, fh; } Remembered;
typedef struct { Window win; int x, y, w, h, l, r, t, b; } Framed;

static int app_windows(Framed *out, int max) {
	unsigned long n = 0;
	unsigned char *list = prop(G.root, "_NET_CLIENT_LIST", XA_WINDOW, &n, NULL);
	int count = 0;
	for (unsigned long i = 0; list && i < n && count < max; i++) {
		Window w = ((Window *)list)[i];
		if (window_has(w, "_NET_WM_WINDOW_TYPE", "_NET_WM_WINDOW_TYPE_DOCK") ||
		    window_has(w, "_NET_WM_WINDOW_TYPE", "_NET_WM_WINDOW_TYPE_DESKTOP") ||
		    window_has(w, "_NET_WM_STATE", "_NET_WM_STATE_FULLSCREEN") ||
		    window_has(w, "_NET_WM_STATE", "_NET_WM_STATE_MAXIMIZED_VERT"))
			continue;
		Window root, child;
		int x, y;
		unsigned gw, gh, bw, depth;
		if (!XGetGeometry(G.d, w, &root, &x, &y, &gw, &gh, &bw, &depth)) continue;
		XTranslateCoordinates(G.d, w, G.root, 0, 0, &x, &y, &child);
		Framed f = {.win = w};
		unsigned long en = 0;
		unsigned char *e = prop(w, "_NET_FRAME_EXTENTS", XA_CARDINAL, &en, NULL);
		if (e && en == 4) f.l = (int)((long *)e)[0], f.r = (int)((long *)e)[1], f.t = (int)((long *)e)[2], f.b = (int)((long *)e)[3];
		if (e) XFree(e);
		f.x = x - f.l, f.y = y - f.t, f.w = (int)gw + f.l + f.r, f.h = (int)gh + f.t + f.b;
		out[count++] = f;
	}
	if (list) XFree(list);
	return count;
}

static int remember_windows(Remembered *out, int max) {
	Outputs o = {0};
	query(&o);
	Framed w[128];
	int n = app_windows(w, 128), count = 0;
	for (int i = 0; i < n && count < max; i++) {
		double cx = w[i].x + w[i].w / 2.0, cy = w[i].y + w[i].h / 2.0;
		for (int k = 0; k < o.n; k++) {
			Output *s = &o.o[k];
			if (!s->on || cx < s->x || cx >= s->x + s->w || cy < s->y || cy >= s->y + s->h) continue;
			Remembered *r = &out[count++];
			r->win = w[i].win;
			snprintf(r->screen, sizeof r->screen, "%s", s->name);
			r->fx = (double)(w[i].x - s->x) / s->w, r->fy = (double)(w[i].y - s->y) / s->h;
			r->fw = (double)w[i].w / s->w, r->fh = (double)w[i].h / s->h;
			break;
		}
	}
	outputs_free(&o);
	return count;
}

/* put windows back with the same share of the screen, so they never look huge or tiny */
static void restore_windows(const Remembered *saved, int count) {
	Outputs o = {0};
	query(&o);
	Output *main_ = NULL;
	for (int i = 0; i < o.n; i++)
		if (o.o[i].on && (!main_ || o.o[i].primary)) main_ = &o.o[i];
	if (main_) {
		Framed w[128];
		int n = app_windows(w, 128);
		for (int i = 0; i < count; i++) {
			const Framed *f = NULL;
			for (int k = 0; k < n; k++)
				if (w[k].win == saved[i].win) f = &w[k];
			if (!f) continue;
			Output *s = output(&o, saved[i].screen);
			if (!s || !s->on) s = main_;
			int ww = MAX(MIN(300, s->w), MIN(s->w, (int)lround(saved[i].fw * s->w)));
			int hh = MAX(MIN(200, s->h), MIN(s->h, (int)lround(saved[i].fh * s->h)));
			int x = s->x + MAX(0, MIN(s->w - ww, (int)lround(saved[i].fx * s->w)));
			int y = s->y + MAX(0, MIN(s->h - hh, (int)lround(saved[i].fy * s->h)));
			XResizeWindow(G.d, f->win, (unsigned)MAX(1, ww - f->l - f->r), (unsigned)MAX(1, hh - f->t - f->b));
			XMoveWindow(G.d, f->win, x, y);
		}
		XSync(G.d, False);
	}
	outputs_free(&o);
}

static void set_dpi(int dpi) {
	char n[16], line[32];
	snprintf(n, sizeof n, "%d", dpi);
	const char *a[] = {"xrandr", "--dpi", n, NULL};
	g_free(command(a, NULL, NULL));
	snprintf(line, sizeof line, "Xft.dpi: %d\n", dpi);
	const char *b[] = {"xrdb", "-merge", NULL};
	g_free(command(b, line, NULL));
}

/* used at login and when a cable is plugged in or out */
int monitors_apply_saved(void) {
	Outputs o = {0};
	Settings s;
	int dpi;
	query(&o);
	load(&s, &dpi);
	mine(&s, &o);
	GPtrArray *cmd = build(&s, &o, false);
	if (cmd && getenv("NIVAL_MONITORS_DRY")) {      /* only show what would run */
		for (unsigned i = 0; i < cmd->len && cmd->pdata[i]; i++) printf("%s ", (char *)cmd->pdata[i]);
		puts("");
		return 0;
	}
	if (cmd) {
		static Remembered saved[128];
		int n = remember_windows(saved, 128);
		char why[200] = "";
		if (!run_xrandr(cmd, why, sizeof why)) {
			fprintf(stderr, "%s\n", why);
			const char *a[] = {"xrandr", "--auto", NULL};
			g_free(command(a, NULL, NULL));
		}
		sleep(1);
		restore_windows(saved, n);
	}
	if (dpi) {
		char num[16];
		snprintf(num, sizeof num, "%d", dpi);
		const char *a[] = {"xrandr", "--dpi", num, NULL};
		g_free(command(a, NULL, NULL));
	}
	outputs_free(&o);
	return 0;
}

/* ------------------------------------------------------------ the page */
static struct {
	Outputs outs;
	Settings set;
	int tab, dpi;
	int drag;                    /* index into set, -1 none */
	double grab_x, grab_y, k, ox, oy;
	Layout shown;
	char status[200];
	/* a change waiting to be kept */
	bool waiting;
	int left;
	guint timer, reread;
	Settings before;
	Remembered windows[128];
	int nwindows;
} M;

static void read_all_again(void) {
	query(&M.outs);
	current_settings(&M.outs, &M.set);
	Settings saved;
	int dpi;
	load(&saved, &dpi);
	mine(&saved, &M.outs);
	for (int i = 0; i < saved.n; i++) {
		Setting *s = setting(&M.set, saved.s[i].name);
		if (s) s->side = saved.s[i].side, s->offset = saved.s[i].offset;
	}
	M.dpi = dpi ? dpi : 126;
	if (M.tab >= M.set.n) M.tab = 0;
}

void monitors_open(void) {
	read_all_again();
	M.drag = -1;
	snprintf(M.status, sizeof M.status, "Changes revert after 15 seconds unless you keep them.");
}

static void refresh_desktop(void) {
	char *p = g_strdup_printf("%s/.local/bin/nival-dock-restart", G.home);
	const char *argv[] = {p, NULL};
	spawn(argv);
	g_free(p);
}

static gboolean reread_later(gpointer p) {
	M.reread = 0;
	read_all_again();
	settings_redraw();
	return G_SOURCE_REMOVE;
}

static void settle(bool keep) {
	if (!M.waiting) return;
	M.waiting = false;
	if (M.timer) g_source_remove(M.timer), M.timer = 0;
	if (keep) {
		save(&M.set, M.dpi);
		set_dpi(M.dpi);
		snprintf(M.status, sizeof M.status, "Saved. New text size applies to apps you open from now on.");
	} else {
		Outputs o = {0};
		query(&o);
		run_xrandr(build(&M.before, &o, true), NULL, 0);
		outputs_free(&o);
		restore_windows(M.windows, M.nwindows);
		snprintf(M.status, sizeof M.status, "Reverted.");
	}
	refresh_desktop();
	if (!M.reread) M.reread = g_timeout_add(700, reread_later, NULL);
	settings_redraw();
}

void monitors_leave(void) { settle(false); }

static gboolean countdown(gpointer p) {
	if (--M.left <= 0) {
		M.timer = 0;
		settle(false);
		return G_SOURCE_REMOVE;
	}
	settings_redraw();
	return G_SOURCE_CONTINUE;
}

static gboolean after_apply(gpointer p) {
	restore_windows(M.windows, M.nwindows);
	settings_redraw();
	return G_SOURCE_REMOVE;
}

static void apply(void) {
	Outputs o = {0};
	query(&o);
	current_settings(&o, &M.before);
	M.nwindows = remember_windows(M.windows, 128);
	char why[200] = "";
	if (!run_xrandr(build(&M.set, &o, false), why, sizeof why)) {
		snprintf(M.status, sizeof M.status, "The screen refused that: %s", why);
		run_xrandr(build(&M.before, &o, true), NULL, 0);
	} else {
		M.waiting = true;
		M.left = 15;
		M.timer = g_timeout_add_seconds(1, countdown, NULL);
		g_timeout_add(1000, after_apply, NULL);
	}
	outputs_free(&o);
}

static void set_highest_rate(Setting *s) {
	Output *o = output(&M.outs, s->name);
	int k = mode_index(o, s->mode);
	if (k < 0) return;
	GPtrArray *rates = o->rates->pdata[k];
	snprintf(s->rate, sizeof s->rate, "%s", highest_rate(rates));
}

static void pick_mode(int i, void *p) {
	Setting *s = &M.set.s[M.tab];
	Output *o = output(&M.outs, s->name);
	if (i < (int)o->modes->len) snprintf(s->mode, sizeof s->mode, "%s", (char *)o->modes->pdata[i]);
	set_highest_rate(s);
	settings_redraw();
}

static void pick_rate(int i, void *p) {
	Setting *s = &M.set.s[M.tab];
	Output *o = output(&M.outs, s->name);
	int k = mode_index(o, s->mode);
	if (k >= 0) {
		GPtrArray *rates = o->rates->pdata[k];
		if (i < (int)rates->len) snprintf(s->rate, sizeof s->rate, "%s", (char *)rates->pdata[i]);
	}
	settings_redraw();
}

static void pick_desktop(int i, void *p) {
	Setting *s = &M.set.s[M.tab];
	snprintf(s->desktop, sizeof s->desktop, "%s", i == 0 ? NATIVE : SIZES[i - 1]);
	settings_redraw();
}

static void pick_side(int i, void *p) {
	Setting *s = &M.set.s[M.tab];
	if (s->side != i) s->side = i, s->offset = 0;
	settings_redraw();
}

static void pick_rotate(int i, void *p) {
	M.set.s[M.tab].rotate = i;
	settings_redraw();
}

static void preview(UI *u, Rect a) {
	cairo_t *cr = u->cr;
	Layout l;
	layout(&M.set, &M.outs, &l);
	if (l.main < 0) return;
	if (M.drag < 0) {
		double tw = 0, th = 0;
		for (int i = 0; i < l.live.n; i++)
			if (l.r[i].on) tw = fmax(tw, l.r[i].x + l.r[i].w), th = fmax(th, l.r[i].y + l.r[i].h);
		M.k = fmin(a.w * 0.6 / tw, a.h * 0.7 / th);      /* leave room to drag around */
		M.ox = a.x + (a.w - tw * M.k) / 2, M.oy = a.y + (a.h - th * M.k) / 2;
		M.shown = l;
	}
	Layout *sh = &M.shown;
	if (M.drag < 0 && u->pressed && ui_inside(u, a)) {
		double px = (u->mx - M.ox) / M.k, py = (u->my - M.oy) / M.k;
		for (int i = 0; i < sh->live.n; i++) {
			Place r = sh->r[i];
			if (r.on && px >= r.x && px < r.x + r.w && py >= r.y && py < r.y + r.h) {
				M.drag = i, M.grab_x = px - r.x, M.grab_y = py - r.y;
				u->hit_any = true;
			}
		}
		if (M.drag >= 0) {
			Setting *s = setting(&M.set, sh->live.s[M.drag].name);
			if (s) M.tab = (int)(s - M.set.s);
		}
	}
	if (M.drag >= 0) {
		sh->r[M.drag].x = (u->mx - M.ox) / M.k - M.grab_x;
		sh->r[M.drag].y = (u->my - M.oy) / M.k - M.grab_y;
		if (!u->down) {
			/* dragging the main screen is the same as moving its neighbour the other way */
			for (int i = 0; i < sh->live.n; i++) {
				if (i == sh->main || !sh->r[i].on || (M.drag != sh->main && i != M.drag)) continue;
				Setting *s = setting(&M.set, sh->live.s[i].name);
				if (s) place_beside(sh->r[sh->main], sh->r[i], &s->side, &s->offset);
			}
			M.drag = -1;
			u->again = true;
		}
	}
	rounded(cr, a.x, a.y, a.w, a.h, 18);
	cairo_set_source_rgba(cr, 0, 0, 0, 0.30);
	cairo_fill(cr);
	for (int pass = 0; pass < 2; pass++) {
		for (int i = 0; i < sh->live.n; i++) {
			Place r = sh->r[i];
			if (!r.on || (pass == 0) == (i == M.drag)) continue;    /* the dragged one on top */
			double x = M.ox + r.x * M.k + 1, y = M.oy + r.y * M.k + 1, w = r.w * M.k - 2, h = r.h * M.k - 2;
			rounded(cr, x, y, w, h, 10);
			cairo_set_source_rgba(cr, u->accent[0], u->accent[1], u->accent[2], 0.35);
			cairo_fill_preserve(cr);
			cairo_set_source_rgba(cr, 1, 1, 1, i == sh->main ? 0.22 : 0.08);
			cairo_fill_preserve(cr);
			cairo_set_source_rgba(cr, 1, 1, 1, i == sh->main ? 0.95 : 0.6);
			cairo_set_line_width(cr, 1.6);
			cairo_stroke(cr);
			char label[64], size[32];
			snprintf(label, sizeof label, "%s%s", sh->live.s[i].name, i == sh->main ? " (main)" : "");
			snprintf(size, sizeof size, "%dx%d", (int)r.w, (int)r.h);
			ui_text(u, label, "Inter Bold 9", x + 8, y + 6, 1, (int)w - 12, true);
			ui_text(u, size, "Inter 8.5", x + 8, y + 22, 0.72, (int)w - 12, true);
		}
	}
}

static void row_label(UI *u, const char *s, double x, double y) {
	int th = ui_text_height(u, "Ag", "Inter 11", 0);
	ui_text(u, s, "Inter 11", x, y + (34 - th) / 2.0, 1, 190, true);
}

void monitors_draw(UI *u, Rect r) {
	double y = r.y;
	bool small = r.h < 640;
	preview(u, (Rect){r.x, y, r.w, small ? 140 : 170});
	y += small ? 146 : 178;
	ui_text(u, "Drag a screen to where it sits on your desk.", "Inter 8.5", r.x + 2, y, 0.72, 0, true);
	y += 24;
	if (!M.set.n) {
		ui_text(u, "No screen found.", "Inter 11", r.x, y, 1, 0, true);
		return;
	}
	double x = r.x;
	for (int i = 0; i < M.set.n; i++) {
		char label[64], id[24];
		snprintf(label, sizeof label, "%s%s", M.set.s[i].name, g_str_has_prefix(M.set.s[i].name, "eDP") ? " (laptop)" : "");
		snprintf(id, sizeof id, "tab%d", i);
		double w = ui_text_width(u, label, "Inter 11") + 44;
		if (ui_button(u, id, (Rect){x, y, w, 32}, label, UI_ROUND | (i == M.tab ? UI_ON : 0))) M.tab = i, u->again = true;
		x += w + 8;
	}
	y += 40;
	Setting *s = &M.set.s[M.tab];
	Output *o = output(&M.outs, s->name);
	if (!o) return;
	double cx = r.x + 200, cw = r.w - 200;
	row_label(u, "Turned on", r.x, y);
	ui_switch(u, "on", cx, y + 5, &s->on);
	bool was = s->main;
	ui_check(u, "main", (Rect){cx + 70, y, 260, 34}, "This is my main screen", &s->main);
	if (s->main && !was)
		for (int i = 0; i < M.set.n; i++)
			if (i != M.tab) M.set.s[i].main = false;
	y += 36;
	row_label(u, "Resolution", r.x, y);
	ui_combo(u, "mode", (Rect){cx, y, cw, 32}, s->mode, (char **)o->modes->pdata, (int)o->modes->len, pick_mode, NULL);
	y += 36;
	row_label(u, "Refresh rate", r.x, y);
	int k = mode_index(o, s->mode);
	GPtrArray *rates = k >= 0 ? o->rates->pdata[k] : NULL;
	static char hz[16][24], *hzs[16];
	char now_hz[24];
	int nhz = 0;
	for (; rates && nhz < 16 && nhz < (int)rates->len; nhz++) {
		snprintf(hz[nhz], sizeof hz[nhz], "%.0f Hz%s", atof(rates->pdata[nhz]), !nhz && rates->len > 1 ? " (smoothest)" : "");
		hzs[nhz] = hz[nhz];
	}
	snprintf(now_hz, sizeof now_hz, "%.0f Hz", atof(s->rate));
	ui_combo(u, "rate", (Rect){cx, y, cw, 32}, now_hz, hzs, nhz, pick_rate, NULL);
	y += 36;
	row_label(u, "Desktop size (scaling)", r.x, y);
	static char *desktops[10];
	desktops[0] = NATIVE;
	for (int i = 0; i < 9; i++) desktops[i + 1] = (char *)SIZES[i];
	ui_combo(u, "desktop", (Rect){cx, y, cw, 32}, s->desktop, desktops, 10, pick_desktop, NULL);
	y += 36;
	row_label(u, "Position", r.x, y);
	bool is_main = M.shown.main >= 0 && !strcmp(M.shown.live.s[M.shown.main].name, s->name);
	if (is_main) ui_button(u, "side-main", (Rect){cx, y, cw, 32}, "Main screen", UI_DISABLED);
	else ui_combo(u, "side", (Rect){cx, y, cw, 32}, SIDES[s->side], SIDES, 5, pick_side, NULL);
	y += 36;
	row_label(u, "Rotation", r.x, y);
	ui_combo(u, "rotate", (Rect){cx, y, cw, 32}, ROTATIONS[s->rotate], ROTATIONS, 4, pick_rotate, NULL);
	y += 36;
	row_label(u, "Quick picks", r.x, y);
	const char *picks[3][3] = {{"4K sharp", "3840x2160", NATIVE}, {"2K", "3840x2160", "2560x1440"},
	                           {"1080p fast", "1920x1080", NATIVE}};
	x = cx;
	for (int i = 0; i < 3; i++) {
		if (mode_index(o, picks[i][1]) < 0) continue;
		double w = ui_text_width(u, picks[i][0], "Inter 11") + 28;
		if (ui_button(u, picks[i][0], (Rect){x, y, w, 32}, picks[i][0], UI_ROUND)) {
			snprintf(s->mode, sizeof s->mode, "%s", picks[i][1]);
			snprintf(s->desktop, sizeof s->desktop, "%s", picks[i][2]);
			set_highest_rate(s);
			u->again = true;
		}
		x += w + 8;
	}

	/* the bottom row: either the usual buttons or the question after applying */
	double by = r.y + r.h - 36;
	if (M.waiting) {
		char q[120];
		snprintf(q, sizeof q, "Keep these screen settings? Reverting in %d s.", M.left);
		ui_text(u, q, "Inter Bold 11", r.x, by + 8, 1, (int)r.w - 220, true);
		if (ui_button(u, "revert", (Rect){r.x + r.w - 210, by, 100, 36}, "Revert", UI_ROUND)) settle(false);
		if (ui_button(u, "keep", (Rect){r.x + r.w - 100, by, 100, 36}, "Keep", UI_ROUND | UI_ON)) settle(true);
		return;
	}
	ui_text(u, M.status, "Inter 8.5", r.x + 2, by - 22, 0.72, (int)r.w, true);
	char dpi[40];
	snprintf(dpi, sizeof dpi, "Text size %d", M.dpi);
	if (ui_button(u, "dpi-", (Rect){r.x, by, 36, 36}, "−", UI_ROUND)) M.dpi = MAX(72, M.dpi - 6), u->again = true;
	ui_text(u, dpi, "Inter 11", r.x + 46, by + 8, 1, 0, true);
	if (ui_button(u, "dpi+", (Rect){r.x + 156, by, 36, 36}, "+", UI_ROUND)) M.dpi = MIN(240, M.dpi + 6), u->again = true;
	if (ui_button(u, "apply", (Rect){r.x + r.w - 100, by, 100, 36}, "Apply", UI_ROUND | UI_ON)) apply();
	if (ui_button(u, "detect", (Rect){r.x + r.w - 210, by, 100, 36}, "Detect", UI_ROUND)) {
		read_all_again();
		u->again = true;
	}
}
