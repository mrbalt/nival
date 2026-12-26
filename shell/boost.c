/* Nival Boost: the window for /usr/local/bin/nival-boost, which does the root part and checks every value.
 * Auto-tune is ~/.local/bin/nival-boost-tune, started only while it is used; closing its input cancels it. */
#include "ui.h"
#include <X11/keysym.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#define HELPER "/usr/local/bin/nival-boost"
#define BODY "Inter 10"
#define BOLD "Inter Bold 10"
#define SMALL "Inter 9"

/* ------------------------------------------------------------ JSON, just enough */
typedef struct J { char kind; double n; char *s; GPtrArray *keys, *items; } J;     /* kind: n s b 0 [ { */

static void j_free(J *j) {
	if (!j) return;
	g_free(j->s);
	if (j->keys) g_ptr_array_free(j->keys, TRUE);
	if (j->items) g_ptr_array_free(j->items, TRUE);
	g_free(j);
}

static void blank(const char **p) { while (**p && strchr(" \t\r\n", **p)) (*p)++; }

static char *j_string(const char **p) {
	if (**p != '"') return NULL;
	GString *s = g_string_new(NULL);
	for ((*p)++; **p && **p != '"'; (*p)++) {
		if (**p != '\\') { g_string_append_c(s, **p); continue; }
		(*p)++;
		if (!**p) break;
		if (**p == 'u') {
			unsigned c = 0, low = 0;
			if (sscanf(*p + 1, "%4x", &c) != 1 || strlen(*p) < 5) break;
			*p += 4;
			if (c >= 0xd800 && c < 0xdc00 && (*p)[1] == '\\' && (*p)[2] == 'u' && strlen(*p) >= 7 && sscanf(*p + 3, "%4x", &low) == 1)
				c = 0x10000 + ((c - 0xd800) << 10) + (low - 0xdc00), *p += 6;
			if (c && g_unichar_validate(c)) g_string_append_unichar(s, c);
		} else {
			const char *from = "nrtbf", *to = "\n\r\t\b\f", *at = strchr(from, **p);
			g_string_append_c(s, at ? to[at - from] : **p);
		}
	}
	if (**p == '"') { (*p)++; return g_string_free(s, FALSE); }
	g_string_free(s, TRUE);
	return NULL;
}

static J *j_value(const char **p, int deep) {
	blank(p);
	J *j = g_new0(J, 1);
	if (deep > 20) goto bad;
	if (**p == '{' || **p == '[') {
		char close = **p == '{' ? '}' : ']';
		j->kind = *(*p)++;
		j->items = g_ptr_array_new_with_free_func((GDestroyNotify)j_free);
		j->keys = g_ptr_array_new_with_free_func(g_free);
		for (blank(p); **p != close; blank(p)) {
			if (j->items->len) { if (**p != ',') goto bad; (*p)++; blank(p); }
			if (close == '}') {
				char *k = j_string(p);
				if (!k) goto bad;
				g_ptr_array_add(j->keys, k);
				blank(p);
				if (*(*p) != ':') goto bad;
				(*p)++;
			}
			J *v = j_value(p, deep + 1);
			if (!v) goto bad;
			g_ptr_array_add(j->items, v);
		}
		(*p)++;
		return j;
	}
	if (**p == '"') { j->kind = 's'; if ((j->s = j_string(p))) return j; goto bad; }
	if (!strncmp(*p, "true", 4)) { j->kind = 'b', j->n = 1, *p += 4; return j; }
	if (!strncmp(*p, "false", 5)) { j->kind = 'b', *p += 5; return j; }
	if (!strncmp(*p, "null", 4)) { j->kind = '0', *p += 4; return j; }
	char *end;
	j->kind = 'n', j->n = g_ascii_strtod(*p, &end);
	if (end != *p) { *p = end; return j; }
bad:
	j_free(j);
	return NULL;
}

static J *at(J *o, const char *key) {
	for (guint i = 0; o && o->kind == '{' && i < o->items->len; i++)
		if (!strcmp(o->keys->pdata[i], key)) return o->items->pdata[i];
	return NULL;
}
static int count(J *a) { return a && a->items ? (int)a->items->len : 0; }
static J *nth(J *a, int i) { return i < count(a) ? a->items->pdata[i] : NULL; }
static bool has(J *j) { return j && j->kind != '0'; }
static double num(J *j, double other) { return j && (j->kind == 'n' || j->kind == 'b') ? j->n : other; }
static const char *str(J *j) { return j && j->kind == 's' ? j->s : ""; }

/* ------------------------------------------------------------ state */
typedef struct { char *key, *label, *unit, *group; char **names; int n; double lo, hi, stock, value, due; } Knob;
typedef struct { double v[60]; int n; } Trail;

static UI ui;
static GWin *win;
static J *data;
static GPtrArray *knobs;                     /* Knob* */
static J *presets;                           /* the user's own: name -> {slider: value} */
static char *status, *failed;                /* failed: the helper gave no answer */
static double hold;                          /* keep the message until then */
static bool hidden, agreed, naming;
static GString *name;
static char **wanted;                        /* the change waiting for "I understand the risk" */
static char *wanted_preset;
static bool asking, ask_tune;
static int page;
static double scroll[5], tall[5];
static Trail heat, power, card, fan;
static char *disk_text, *cube_text, *tune_text;
static bool disk_busy, cube_busy;
static GSubprocess *tuning;
static char **soft;                          /* pairs: name, what; first letter + or - */
static bool soft_asked;
static guint frame;

static gboolean paint(gpointer p) { frame = 0; if (win && !hidden) gwin_redraw(win); return G_SOURCE_REMOVE; }
static void redraw(void) { if (!frame) frame = g_timeout_add(frame_ms(), paint, NULL); }

static void put(char **where, char *text) { g_free(*where); *where = text; redraw(); }
static void say(char *text) { put(&status, text); hold = now() + 6; }

/* ------------------------------------------------------------ the helper: one question at a time, in order */
typedef void (*Done)(int code, const char *out, const char *err, void *data);
typedef struct { char **argv; Done done; void *data; GCancellable *stop; guint limit; bool change; } Job;
static GQueue jobs = G_QUEUE_INIT;
static bool working;
static void next_job(void);

static void job_done(Job *j, int code, const char *out, const char *err) {
	working = false;
	if (j->done) j->done(code, out ? out : "", err ? err : "", j->data);
	g_strfreev(j->argv);
	g_clear_object(&j->stop);
	g_free(j);
	next_job();
}

static gboolean job_late(gpointer p) { Job *j = p; j->limit = 0; g_cancellable_cancel(j->stop); return G_SOURCE_REMOVE; }

static void job_read(GObject *o, GAsyncResult *r, gpointer p) {
	Job *j = p;
	char *out = NULL, *err = NULL;
	GError *e = NULL;
	bool ok = g_subprocess_communicate_utf8_finish(G_SUBPROCESS(o), r, &out, &err, &e);
	if (j->limit) g_source_remove(j->limit);
	int code = ok && g_subprocess_get_if_exited(G_SUBPROCESS(o)) ? g_subprocess_get_exit_status(G_SUBPROCESS(o)) : 1;
	if (!ok) g_subprocess_force_exit(G_SUBPROCESS(o));
	job_done(j, code, out, ok ? g_strstrip(err) : "it took too long");
	g_free(out), g_free(err), g_clear_error(&e);
	g_object_unref(o);
}

static void next_job(void) {
	if (working) return;
	Job *j = g_queue_pop_head(&jobs);
	if (!j) return;
	working = true;
	GError *e = NULL;
	GSubprocess *s = g_subprocess_newv((const char *const *)j->argv, G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE, &e);
	if (!s) { char *m = g_strdup(e->message); g_error_free(e); job_done(j, 1, "", m); g_free(m); return; }
	j->stop = g_cancellable_new();
	j->limit = g_timeout_add_seconds(15, job_late, j);
	g_subprocess_communicate_utf8_async(s, NULL, j->stop, job_read, j);
}

static void helper(bool change, Done done, void *data, const char *a, const char *b, const char *c) {
	Job *j = g_new0(Job, 1);
	const char *argv[] = {"doas", "-n", HELPER, a, b, c, NULL};
	j->argv = g_strdupv((char **)argv), j->done = done, j->data = data, j->change = change;
	g_queue_push_tail(&jobs, j);
	next_job();
}

static bool changes_waiting(void) {
	for (GList *l = jobs.head; l; l = l->next) if (((Job *)l->data)->change) return true;
	return false;
}

/* ------------------------------------------------------------ reading the PC */
static bool asked;

static void trail(Trail *t, double v) {
	if (t->n == 60) memmove(t->v, t->v + 1, 59 * sizeof *t->v), t->n = 59;
	t->v[t->n++] = v;
}

static void knob_free(Knob *k) {
	g_free(k->key), g_free(k->label), g_free(k->unit), g_free(k->group), g_strfreev(k->names), g_free(k);
}

static Knob *knob(const char *key) {
	for (guint i = 0; i < knobs->len; i++) if (!strcmp(((Knob *)knobs->pdata[i])->key, key)) return knobs->pdata[i];
	return NULL;
}

static void take_knobs(J *all) {
	GPtrArray *fresh = g_ptr_array_new_with_free_func((GDestroyNotify)knob_free);
	bool quiet = changes_waiting();
	for (int i = 0; i < count(all); i++) {
		J *o = nth(all, i);
		Knob *k = g_new0(Knob, 1), *old = knob(all->keys->pdata[i]);
		k->key = g_strdup(all->keys->pdata[i]);
		k->label = g_strdup(str(at(o, "label"))), k->unit = g_strdup(str(at(o, "unit"))), k->group = g_strdup(str(at(o, "group")));
		k->lo = num(at(o, "min"), 0), k->hi = num(at(o, "max"), 0), k->stock = num(at(o, "stock"), 0), k->value = num(at(o, "value"), 0);
		J *names = at(o, "names");
		if ((k->n = count(names))) {
			k->names = g_new0(char *, k->n + 1);
			for (int n = 0; n < k->n; n++) k->names[n] = g_strdup(str(nth(names, n)));
		}
		if (old && (old->due || quiet)) k->value = CLAMP(old->value, k->lo, k->hi), k->due = old->due;      /* the user is still moving it */
		g_ptr_array_add(fresh, k);
	}
	g_ptr_array_free(knobs, TRUE);
	knobs = fresh;
}

static void got_status(int code, const char *out, const char *err, void *u) {
	asked = false;
	const char *p = out;
	J *s = j_value(&p, 0);
	if (!s || s->kind != '{' || !at(s, "knobs")) {
		j_free(s);
		put(&failed, access(HELPER, F_OK) ? g_strdup("Not set up yet. In a terminal run:  doas sh ~/nival-fixes/boost/install.sh")
		                                  : g_strdup_printf("The helper did not answer: %s", *err ? err : "no reason given"));
		return;
	}
	g_clear_pointer(&failed, g_free);
	j_free(data);
	data = s;
	take_knobs(at(s, "knobs"));
	J *i = at(s, "info");
	if (has(at(s, "temp"))) trail(&heat, num(at(s, "temp"), 0));
	if (has(at(i, "watts"))) trail(&power, num(at(i, "watts"), 0));
	if (has(at(nth(at(i, "gpus"), 0), "temp"))) trail(&card, num(at(nth(at(i, "gpus"), 0), "temp"), 0));
	if (count(at(i, "fans"))) trail(&fan, num(nth(at(i, "fans"), 0), 0));
	if (now() > hold) {
		const char *m = str(at(s, "message"));
		char *t = has(at(s, "temp")) ? g_strdup_printf("CPU %.0f °C (boost stops at %.0f)", floor(num(at(s, "temp"), 0)), num(at(s, "limit"), 0))
		                             : g_strdup("No temperature sensor");
		put(&status, *m ? g_strdup(m) : g_strdup_printf("%s  •  %s", t, num(at(s, "charger"), 0) ? "charger in" : "on battery"));
		g_free(t);
	}
	redraw();
}

static void refresh(void) { if (!asked) { asked = true; helper(false, got_status, NULL, "status", NULL, NULL); } }
static gboolean every3(gpointer p) { if (!hidden) refresh(); return G_SOURCE_CONTINUE; }

/* ------------------------------------------------------------ changing things */
static void changed(int code, const char *out, const char *err, void *u) {
	if (code) say(g_strdup_printf("Not changed: %s", *err ? err : "the helper failed"));
	refresh();
}

static bool may(void) {
	if (!agreed) asking = true, redraw();
	return agreed;
}

static void change(const char *a, const char *b, const char *c) {
	bool lowering = !strcmp(a, "off") || (!strcmp(a, "preset") && (!strcmp(b, "normal") || !strcmp(b, "quiet")));
	if (!lowering && !may()) {
		const char *argv[] = {a, b, c, NULL};
		g_strfreev(wanted);
		wanted = g_strdupv((char **)argv);
		return;
	}
	helper(true, changed, NULL, a, b, c);
}

static void set_knob(Knob *k) {
	char v[32];
	snprintf(v, sizeof v, "%.0f", k->value);
	k->due = 0;
	change("set", k->key, v);
}

/* sliders are sent once they rest for 0.7 s */
static gboolean settle(gpointer p) {
	bool more = false;
	for (guint i = 0; i < knobs->len; i++) {
		Knob *k = knobs->pdata[i];
		if (k->due && now() >= k->due) set_knob(k);
		else if (k->due) more = true;
	}
	return more;
}
static void moved(Knob *k) {
	static guint timer;
	k->due = now() + 0.7;
	if (timer && g_main_context_find_source_by_id(NULL, timer)) return;
	timer = g_timeout_add(100, settle, NULL);
}

/* ---- the user's own presets, in the same file as before */
static char *presets_file(void) { return g_strdup_printf("%s/.config/modern/boost-presets.json", G.home); }

static void presets_load(void) {
	char *f = presets_file(), *t = NULL;
	if (g_file_get_contents(f, &t, NULL, NULL)) { const char *p = t; presets = j_value(&p, 0); }
	if (!presets || presets->kind != '{') { j_free(presets); const char *p = "{}"; presets = j_value(&p, 0); }
	g_free(f), g_free(t);
}

static void quote(GString *s, const char *t) {
	g_string_append_c(s, '"');
	for (; *t; t++) {
		if (*t == '"' || *t == '\\') g_string_append_c(s, '\\');
		if ((unsigned char)*t < 32) g_string_append_printf(s, "\\u%04x", *t);
		else g_string_append_c(s, *t);
	}
	g_string_append_c(s, '"');
}

static bool presets_store(void) {
	GString *s = g_string_new("{");
	for (int i = 0; i < count(presets); i++) {
		J *o = nth(presets, i);
		if (o->kind != '{') continue;
		if (s->len > 1) g_string_append_c(s, ',');
		g_string_append(s, "\n ");
		quote(s, presets->keys->pdata[i]);
		g_string_append(s, ": {");
		for (int k = 0; k < count(o); k++) {
			if (k) g_string_append(s, ", ");
			quote(s, o->keys->pdata[k]);
			g_string_append_printf(s, ": %.0f", num(nth(o, k), 0));
		}
		g_string_append_c(s, '}');
	}
	g_string_append(s, "\n}\n");
	char *f = presets_file(), *dir = g_path_get_dirname(f);
	g_mkdir_with_parents(dir, 0755);
	bool ok = g_file_set_contents(f, s->str, s->len, NULL);          /* writes beside it, then swaps */
	g_free(f), g_free(dir), g_string_free(s, TRUE);
	return ok;
}

static void preset_drop(const char *n) {
	for (int i = 0; i < count(presets); i++)
		if (!strcmp(presets->keys->pdata[i], n)) { g_ptr_array_remove_index(presets->keys, i); g_ptr_array_remove_index(presets->items, i); return; }
}

static void preset_save(void) {
	char *n = g_strdup(name->str);
	g_strstrip(n);
	if (g_utf8_strlen(n, -1) > 24) *g_utf8_offset_to_pointer(n, 24) = 0;
	if (!*n) say(g_strdup("Type a name first."));
	else if (!data) say(g_strdup("Boost is not set up yet, so there is nothing to save."));
	else {
		J *o = g_new0(J, 1);
		o->kind = '{', o->keys = g_ptr_array_new_with_free_func(g_free), o->items = g_ptr_array_new_with_free_func((GDestroyNotify)j_free);
		for (guint i = 0; i < knobs->len; i++) {        /* only what differs from how the PC came */
			Knob *k = knobs->pdata[i];
			if (k->value == k->stock) continue;
			J *v = g_new0(J, 1);
			v->kind = 'n', v->n = k->value;
			g_ptr_array_add(o->keys, g_strdup(k->key)), g_ptr_array_add(o->items, v);
		}
		preset_drop(n);
		g_ptr_array_add(presets->keys, g_strdup(n)), g_ptr_array_add(presets->items, o);
		say(presets_store() ? g_strdup_printf("Saved “%s” (%d setting%s).", n, count(o), count(o) == 1 ? "" : "s") : g_strdup("Could not save it: is the disk full?"));
		naming = false;
		g_string_truncate(name, 0);
	}
	g_free(n);
}

typedef struct { char *name; bool failed; } Use;
static void use_step(int code, const char *out, const char *err, void *p) {
	Use *u = p;
	if (!code || code == 64 || u->failed) return;       /* 64: a slider this PC does not have */
	u->failed = true;
	say(g_strdup_printf("Not applied: %s", *err ? err : "the helper failed"));
	/* the rest of this preset must not follow, and nothing half-done stays */
	for (GList *l = jobs.head; l;) {
		GList *n = l->next;
		Job *j = l->data;
		if (j->done == use_step && j->data == u) { g_strfreev(j->argv); g_free(j); g_queue_delete_link(&jobs, l); }
		l = n;
	}
}
static void use_end(int code, const char *out, const char *err, void *p) {
	Use *u = p;
	if (u->failed) helper(true, NULL, NULL, "preset", "normal", NULL);
	else say(g_strdup_printf("Using “%s”.", u->name));
	g_free(u->name), g_free(u);
	refresh();
}
static int by_name(gconstpointer a, gconstpointer b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static void preset_use(const char *n) {
	J *o = at(presets, n);
	if (!o) return;
	if (count(o) && !may()) { put(&wanted_preset, g_strdup(n)); return; }
	Use *u = g_new0(Use, 1);
	u->name = g_strdup(n);
	helper(true, use_step, u, "preset", "normal", NULL);
	GPtrArray *keys = g_ptr_array_new();
	for (int i = 0; i < count(o); i++) if (strcmp(o->keys->pdata[i], "gpumin")) g_ptr_array_add(keys, o->keys->pdata[i]);
	g_ptr_array_sort(keys, by_name);
	if (at(o, "gpumin")) g_ptr_array_add(keys, "gpumin");     /* highest graphics speed before lowest, so neither pushes the other away */
	for (guint i = 0; i < keys->len; i++) {
		char v[32];
		snprintf(v, sizeof v, "%.0f", num(at(o, keys->pdata[i]), 0));
		helper(true, use_step, u, "set", keys->pdata[i], v);
	}
	g_ptr_array_free(keys, TRUE);
	helper(false, use_end, u, "status", NULL, NULL);
}

/* ------------------------------------------------------------ tests */
static int speed_test(void) {                /* runs as its own process: write, then read back 256 MB */
	char f[700];
	snprintf(f, sizeof f, "%s/.cache/nival-speedtest", g_get_home_dir());
	struct statvfs v;
	if (statvfs(g_get_home_dir(), &v) || (double)v.f_bavail * v.f_frsize < 756.0 * (1 << 20)) { puts("Test failed: not enough free space"); return 0; }
	char *block = g_malloc(1 << 20);
	for (int i = 0; i < 1 << 20; i += 256) if (getrandom(block + i, 256, 0) != 256) return 1;
	int fd = open(f, O_CREAT | O_TRUNC | O_RDWR | O_CLOEXEC, 0600);
	if (fd < 0) { puts("Test failed: cannot write here"); return 0; }
	unlink(f);                               /* gone by itself, whatever happens */
	double t = now();
	for (int i = 0; i < 256; i++) if (write(fd, block, 1 << 20) != 1 << 20) { puts("Test failed: the drive stopped writing"); return 0; }
	if (fsync(fd)) { puts("Test failed: the drive stopped writing"); return 0; }
	double w = 256 / (now() - t);
	posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);      /* read the drive, not the copy in memory */
	lseek(fd, 0, SEEK_SET);
	t = now();
	while (read(fd, block, 1 << 20) > 0) ;
	printf("Write %.0f MB/s  •  Read %.0f MB/s\n", w, 256 / (now() - t));
	return 0;
}

static void test_done(GObject *o, GAsyncResult *r, gpointer p) {
	char *out = NULL;
	bool cube = p, ok = g_subprocess_communicate_utf8_finish(G_SUBPROCESS(o), r, &out, NULL, NULL) && g_subprocess_get_if_exited(G_SUBPROCESS(o))
	                    && !g_subprocess_get_exit_status(G_SUBPROCESS(o)) && out && *g_strstrip(out);
	char *last = ok ? strrchr(out, '\n') : NULL;
	put(cube ? &cube_text : &disk_text, g_strdup(ok ? last ? last + 1 : out : "The test did not run"));
	*(cube ? &cube_busy : &disk_busy) = false;
	g_free(out);
	g_object_unref(o);
}

static void test_run(bool cube) {
	char *apple = g_strdup_printf("%s/.local/bin/nival-apple", G.home);
	GSubprocess *s = cube ? g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL, "timeout", "60", apple, "--test", NULL)
	                      : g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE, NULL, "/proc/self/exe", "--speed", NULL);
	g_free(apple);
	put(cube ? &cube_text : &disk_text, g_strdup(s ? cube ? "Testing for about 9 seconds…" : "Testing…" : "The test did not run"));
	if (!s) return;
	*(cube ? &cube_busy : &disk_busy) = true;
	g_subprocess_communicate_utf8_async(s, NULL, NULL, test_done, GINT_TO_POINTER(cube));
}

static void tune_line(GObject *o, GAsyncResult *r, gpointer p) {
	char *line = g_data_input_stream_read_line_finish_utf8(G_DATA_INPUT_STREAM(o), r, NULL, NULL);
	if (!line) {
		g_object_unref(o);
		g_clear_object(&tuning);
		if (!tune_text) put(&tune_text, g_strdup("Auto-tune did not start."));
		refresh(), redraw();
		return;
	}
	put(&tune_text, g_strcompress(line));             /* \n inside a line means a new line */
	g_free(line);
	g_data_input_stream_read_line_async(G_DATA_INPUT_STREAM(o), G_PRIORITY_DEFAULT, NULL, tune_line, NULL);
}

static void tune(void) {
	if (tuning) {                              /* second press cancels: it puts everything back to normal, then ends */
		g_output_stream_close(g_subprocess_get_stdin_pipe(tuning), NULL, NULL);
		put(&tune_text, g_strdup("Stopping…"));
		return;
	}
	if (!num(at(data, "power_ok"), num(at(data, "charger"), 0))) { put(&tune_text, g_strdup("Battery is below 30%. Plug in the charger first.")); return; }
	if (!may()) { ask_tune = true; return; }
	char *prog = g_strdup_printf("%s/.local/bin/nival-boost-tune", G.home);
	tuning = g_subprocess_new(G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE, NULL, prog, NULL);
	g_free(prog);
	if (!tuning) { put(&tune_text, g_strdup("Auto-tune did not start.")); return; }
	put(&tune_text, g_strdup("Starting…"));
	g_data_input_stream_read_line_async(g_data_input_stream_new(g_subprocess_get_stdout_pipe(tuning)), G_PRIORITY_DEFAULT, NULL, tune_line, NULL);
}

/* ------------------------------------------------------------ software */
static bool icd(const char *part) {
	const char *dirs[] = {"/usr/share/vulkan/icd.d", "/etc/vulkan/icd.d"};
	for (int i = 0; i < 2; i++) {
		GDir *d = g_dir_open(dirs[i], 0, NULL);
		const char *f;
		bool yes = false;
		while (d && !yes && (f = g_dir_read_name(d))) yes = strstr(f, part);
		if (d) g_dir_close(d);
		if (yes) return true;
	}
	return false;
}
static bool vendor(const char *id) {
	J *g = at(at(data, "info"), "gpus");
	for (int i = 0; i < count(g); i++) if (!strcmp(str(at(nth(g, i), "vendor")), id)) return true;
	return !data;
}

static void soft_done(GObject *o, GAsyncResult *r, gpointer p) {
	char *flat = NULL;
	if (o) { g_subprocess_communicate_utf8_finish(G_SUBPROCESS(o), r, &flat, NULL, NULL); g_object_unref(o); }
	static const char *apps[][4] = {
		{"Steam", "steam", "com.valvesoftware.Steam", "PC games"}, {"Sober", "", "org.vinegarhq.Sober", "Roblox"},
		{"Heroic", "heroic", "com.heroicgameslauncher.hgl", "Epic and GOG games"}, {"Lutris", "lutris", "net.lutris.Lutris", "Other games"},
		{"Prism Launcher", "", "org.prismlauncher.PrismLauncher", "Minecraft"}, {"Wine", "wine", "org.winehq.Wine", "Windows programs"},
		{"GameMode", "gamemoderun", "", "Full CPU speed while a game runs"}, {"MangoHud", "mangohud", "", "FPS and temperatures on screen"},
		{"Gamescope", "gamescope", "", "Upscaling and frame limits"}};
	GPtrArray *a = g_ptr_array_new();
	for (guint i = 0; i < G_N_ELEMENTS(apps); i++) {
		char *path = *apps[i][1] ? g_find_program_in_path(apps[i][1]) : NULL;
		bool yes = path || (*apps[i][2] && flat && strstr(flat, apps[i][2]));
		g_free(path);
		g_ptr_array_add(a, g_strdup_printf("%c%s", yes ? '+' : '-', apps[i][0])), g_ptr_array_add(a, g_strdup(apps[i][3]));
	}
	static const char *drv[][4] = {{"0x8086", "Vulkan for Intel", "intel", ""}, {"0x1002", "Vulkan for AMD", "radeon", ""}, {"0x10de", "Vulkan for NVIDIA", "nvidia", "nouveau"}};
	for (int i = 0; i < 3; i++) if (vendor(drv[i][0])) {
		bool yes = icd(drv[i][2]) || (*drv[i][3] && icd(drv[i][3]));
		g_ptr_array_add(a, g_strdup_printf("%c%s", yes ? '+' : '-', drv[i][1])), g_ptr_array_add(a, g_strdup("Graphics driver for games"));
	}
	g_ptr_array_add(a, NULL);
	g_strfreev(soft);
	soft = (char **)g_ptr_array_free(a, FALSE);
	g_free(flat);
	redraw();
}
static void soft_look(void) {
	soft_asked = true;
	GSubprocess *s = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL, "flatpak", "list", "--app", "--columns=application", NULL);
	if (s) g_subprocess_communicate_utf8_async(s, NULL, NULL, soft_done, NULL);
	else soft_done(NULL, NULL, NULL);
}

/* ------------------------------------------------------------ drawing */
static double para(UI *u, const char *s, const char *font, double x, double y, double alpha, double width, bool warn) {
	PangoLayout *l = text(u->cr, font, s);
	pango_layout_set_width(l, (int)width * PANGO_SCALE);
	pango_layout_set_wrap(l, PANGO_WRAP_WORD_CHAR);
	pango_layout_set_spacing(l, 2 * PANGO_SCALE);
	int w, h;
	text_size(l, &w, &h);
	cairo_move_to(u->cr, x, y + 1);
	cairo_set_source_rgba(u->cr, 0, 0, 0, 0.45 * alpha);
	pango_cairo_show_layout(u->cr, l);
	cairo_move_to(u->cr, x, y);
	cairo_set_source_rgba(u->cr, 1, warn ? 0.8 : 1, warn ? 0.4 : 1, alpha);
	pango_cairo_show_layout(u->cr, l);
	g_object_unref(l);
	return h;
}

static void tile(UI *u, Rect r, const char *label, const char *value, Trail *t, double lo, double hi) {
	ui_glass_surface(u, r, 20, 0, false, 0, false);
	cairo_t *cr = u->cr;
	if (t->n > 1) {                          /* the last three minutes */
		double top = hi, w = r.w / 59;
		for (int i = 0; i < t->n; i++) top = fmax(top, t->v[i]);
		cairo_save(cr);
		rounded(cr, r.x + 1, r.y + 1, r.w - 2, r.h - 2, 19);
		cairo_clip(cr);
		double x0 = r.x + r.w - (t->n - 1) * w;
		for (int i = 0; i < t->n; i++) {
			double y = r.y + r.h - 5 - (r.h * 0.42) * CLAMP((t->v[i] - lo) / (top - lo), 0, 1);
			if (i) cairo_line_to(cr, x0 + i * w, y);
			else cairo_new_path(cr), cairo_move_to(cr, x0, y);
		}
		cairo_path_t *line = cairo_copy_path(cr);
		cairo_line_to(cr, r.x + r.w, r.y + r.h), cairo_line_to(cr, x0, r.y + r.h), cairo_close_path(cr);
		cairo_set_source_rgba(cr, u->accent[0], u->accent[1], u->accent[2], 0.28);
		cairo_fill(cr);
		cairo_append_path(cr, line), cairo_path_destroy(line);
		cairo_set_source_rgba(cr, 0.5 + u->accent[0] / 2, 0.5 + u->accent[1] / 2, 0.5 + u->accent[2] / 2, 0.8);
		cairo_set_line_width(cr, 1.6);
		cairo_stroke(cr);
		cairo_restore(cr);
	}
	ui_text(u, label, SMALL, r.x + 14, r.y + 11, 0.7, (int)r.w - 24, true);
	ui_text(u, value, "Inter Ultra-Bold 15", r.x + 14, r.y + 28, 1, (int)r.w - 20, true);
}

static double row(UI *u, Rect b, double y, const char *key, const char *value) {
	ui_text(u, key, BOLD, b.x, y, 0.7, 130, true);
	return y + para(u, value, BODY, b.x + 140, y, 1, b.w - 140, false) + 12;
}

/* "Advanced Micro Devices, Inc. [AMD/ATI] HawkPoint2 [Radeon 740M Graphics] (rev ca)" -> "Radeon 740M Graphics" */
static char *short_name(const char *s) {
	const char *a = strrchr(s, '['), *z = a ? strchr(a, ']') : NULL;
	return z && z - a > 4 ? g_strndup(a + 1, z - a - 1) : g_strdup(s);
}

static double info_page(UI *u, Rect b) {
	J *i = at(data, "info"), *g = at(i, "gpus"), *f = at(i, "fans");
	double y = b.y, tw = (b.w - 3 * 10) / 4;
	char v[4][32] = {"–", "–", "–", "–"};
	J *first = nth(g, 0);
	if (has(at(data, "temp"))) snprintf(v[0], 32, "%.0f °C", num(at(data, "temp"), 0));
	if (has(at(i, "watts"))) snprintf(v[1], 32, "%.0f W", num(at(i, "watts"), 0));
	if (has(at(first, "temp"))) snprintf(v[2], 32, "%.0f °C", num(at(first, "temp"), 0));
	if (count(f)) snprintf(v[3], 32, "%.0f rpm", num(nth(f, 0), 0));
	const char *names[] = {"Processor", "CPU power", "Graphics", "Fans"};
	Trail *t[] = {&heat, &power, &card, &fan};
	double lo[] = {30, 0, 30, 0}, hi[] = {100, 45, 90, 4500};
	for (int k = 0; k < 4; k++) tile(u, (Rect){b.x + k * (tw + 10), y, tw, 92}, names[k], v[k], t[k], lo[k], hi[k]);
	y += 116;
	if (!i) return y;
	char s[600];
	snprintf(s, sizeof s, "%s (%.0f threads)", str(at(i, "cpu")), num(at(i, "threads"), 0));
	if (num(at(i, "mhz"), 0)) { size_t n = strlen(s); snprintf(s + n, sizeof s - n, "\n%.0f MHz now", num(at(i, "mhz"), 0)); }
	y = row(u, b, y, "Processor", s);
	for (int k = 0; k < count(g); k++) {
		J *c = nth(g, k);
		char *nm = short_name(str(at(c, "name"))), key[32];
		GString *l = g_string_new(nm);
		g_string_append_printf(l, "\n%s driver", str(at(c, "driver")));
		if (num(at(c, "mhz"), 0)) g_string_append_printf(l, "  •  %.0f MHz", num(at(c, "mhz"), 0));
		if (num(at(c, "temp"), 0)) g_string_append_printf(l, "  •  %.0f °C", num(at(c, "temp"), 0));
		if (num(at(c, "watts"), 0)) g_string_append_printf(l, "  •  %.0f W", num(at(c, "watts"), 0));
		snprintf(key, sizeof key, k ? "Graphics %d" : "Graphics", k + 1);
		y = row(u, b, y, key, l->str);
		g_string_free(l, TRUE), g_free(nm);
	}
	const char *speed = str(at(i, "ramspeed"));
	snprintf(s, sizeof s, "%g GB, %g GB free%s%s", num(nth(at(i, "ram"), 0), 0), num(nth(at(i, "ram"), 1), 0), *speed ? "  •  " : "", speed);
	y = row(u, b, y, "Memory", s);
	GString *fs = g_string_new(NULL);
	bool same = true;
	for (int k = 1; k < count(f); k++) if (num(nth(f, k), 0) != num(nth(f, 0), 0)) same = false;
	for (int k = 0; k < (same ? MIN(count(f), 1) : count(f)); k++) g_string_append_printf(fs, "%s%.0f rpm", k ? ", " : "", num(nth(f, k), 0));
	y = row(u, b, y, "Fans", fs->len ? fs->str : "not reported by this PC");
	g_string_free(fs, TRUE);
	if (has(at(i, "battery"))) { snprintf(s, sizeof s, "%.0f%%", num(at(i, "battery"), 0)); y = row(u, b, y, "Battery", s); }
	return y;
}

static double knobs_page(UI *u, Rect b, double y, const char *group, const char *none) {
	bool any = false;
	for (guint i = 0; i < knobs->len; i++) {
		Knob *k = knobs->pdata[i];
		if (strcmp(k->group, group)) continue;
		any = true;
		char v[80], id[80];
		int at_ = (int)k->value;
		if (k->names) snprintf(v, sizeof v, "%s", at_ >= 0 && at_ < k->n ? k->names[at_] : "?");
		else snprintf(v, sizeof v, "%.0f %s", k->value, k->unit);
		ui_text(u, k->label, "Inter Bold 11", b.x, y, 1, (int)b.w - 130, true);
		if (!k->names) ui_text(u, v, "Inter Bold 11", b.x + b.w - ui_text_width(u, v, "Inter Bold 11"), y, k->value == k->stock ? 0.75 : 1, 0, true);
		y += 26;
		if (k->names && k->n <= 4) {
			double w = (b.w - (k->n - 1) * 8) / k->n;
			for (int n = 0; n < k->n; n++) {
				if (n < k->lo || n > k->hi) continue;
				snprintf(id, sizeof id, "k%s%d", k->key, n);
				if (ui_button(u, id, (Rect){b.x + n * (w + 8), y, w, 36}, k->names[n], UI_ROUND | (n == at_ ? UI_ON : 0)) && n != at_) {
					k->value = n;
					set_knob(k);
				}
			}
			y += 54;
			continue;
		}
		snprintf(id, sizeof id, "k%s", k->key);
		Rect s = {b.x + 11, y, b.w - 22, 22};
		double sx = s.x + s.w * (k->hi > k->lo ? (k->stock - k->lo) / (k->hi - k->lo) : 0);
		rounded(u->cr, sx - 1, y + 21, 2, 6, 1);              /* where it came from the factory */
		cairo_set_source_rgba(u->cr, 1, 1, 1, 0.45);
		cairo_fill(u->cr);
		int nw = ui_text_width(u, "normal", "Inter 8");
		ui_text(u, "normal", "Inter 8", CLAMP(sx - nw / 2.0, b.x, b.x + b.w - nw), y + 27, 0.55, 0, false);
		if (k->hi > k->lo && ui_slider(u, id, s, &k->value, k->lo, k->hi)) moved(k);
		y += 54;
	}
	return any ? y : y + para(u, none, BODY, b.x, y, 0.75, b.w, false) + 12;
}

static double heading(UI *u, Rect b, double y, const char *s) { ui_text(u, s, "Inter Bold 12", b.x, y + 6, 1, 0, true); return y + 32; }
static double note(UI *u, Rect b, double y, const char *s) { return y + para(u, s, SMALL, b.x, y, 0.72, b.w, false) + 14; }

static double draw_page(UI *u, Rect b) {
	double y = b.y;
	char s[600];
	if (page == 0) return info_page(u, b);
	if (page == 1) {
		J *fw = at(at(data, "info"), "firmware");
		if (count(fw)) {
			int n = snprintf(s, sizeof s, "This PC's firmware lists at most %.0f W sustained", num(nth(fw, 0), 0));
			if (num(nth(fw, 1), 0)) n += snprintf(s + n, sizeof s - n, " and %.0f W in short bursts", num(nth(fw, 1), 0));
			snprintf(s + n, sizeof s - n, ". A higher setting may be accepted and have no effect: check “CPU power” on the Info tab while a game runs.");
			y += para(u, s, SMALL, b.x, y, 1, b.w, true) + 14;
		}
		y = knobs_page(u, b, y, "cpu", data ? "Nothing adjustable on this processor." : "Waiting for the helper…");
		y = note(u, b, y, "Power limits and speed preference come from this PC's own firmware. Voltages are never raised.");
		y = heading(u, b, y, "Auto-tune");
		y = note(u, b, y, "Tries what this PC's processor and graphics card offer, one setting after the other, and keeps only what is measurably faster. "
		                  "Takes 3 to 12 minutes and shows the 3D test now and then. Voltage is not changed. Close games first; a charger is best.");
		if (ui_button(u, "tune", (Rect){b.x, y, b.w, 40}, tuning ? "Cancel" : "Start auto-tune", UI_ROUND | (data ? 0 : UI_DISABLED))) tune();
		y += 54;
		if (tune_text) y += para(u, tune_text, BODY, b.x, y, 1, b.w, false) + 14;
	} else if (page == 2) {
		y = knobs_page(u, b, y, "gpu", data ? "No adjustable graphics chip found." : "Waiting for the helper…");
		if (vendor("0x10de") && data)
			y = note(u, b, y, knob("nvcore") ? "NVIDIA overclock: raise the core in small steps and run the 3D test after each. If the picture glitches or a game crashes, go lower. "
			         "A freeze is not damage: restart, and everything is back to normal. It is switched off by itself when the card gets too hot."
			         : "NVIDIA card: overclocking needs NVIDIA's own driver and a GTX 16 / RTX 20 or newer.");
		else if (data)
			y = note(u, b, y, "Intel graphics: the core clock can be held higher but not past its top speed. It shares the PC's memory. AMD cards get core, memory and "
			         "power sliders when overdrive is enabled (kernel option amdgpu.ppfeaturemask=0xffffffff). Too high a clock can freeze the screen: restart to reset.");
		if (ui_button(u, "cube", (Rect){b.x, y, b.w, 40}, cube_busy ? cube_text : cube_text ? "Test again" : "3D test: how fast is this card?", UI_ROUND | (cube_busy ? UI_DISABLED : 0))) test_run(true);
		y += 54;
		if (cube_text && !cube_busy) y += para(u, cube_text, BODY, b.x, y, 1, b.w, false) + 14;
	} else if (page == 3) {
		y = knobs_page(u, b, y, "usb", data ? "No USB drive plugged in." : "Waiting for the helper…");
		if (ui_button(u, "disk", (Rect){b.x, y, b.w, 40}, disk_busy ? disk_text : disk_text ? "Test again" : "Test this drive's speed", UI_ROUND | (disk_busy ? UI_DISABLED : 0))) test_run(false);
		y += 54;
		if (disk_text && !disk_busy) y += para(u, disk_text, "Inter Bold 11", b.x, y, 1, b.w, false) + 14;
		y = note(u, b, y, "A bigger write cache copies sooner but holds more in memory: always eject.");
		y = heading(u, b, y, "Memory (XMP/EXPO)");
		y = note(u, b, y, "Only the BIOS can change memory speed: restart, press Del or F2, find XMP or EXPO, save. Many laptops have no such option. "
		                  "If the PC stops starting, reset the BIOS.");
	} else {
		if (!soft_asked) soft_look();
		if (!soft) y = note(u, b, y, "Looking…");
		for (int i = 0; soft && soft[i]; i += 2) {
			bool yes = soft[i][0] == '+';
			cairo_new_path(u->cr);
			cairo_arc(u->cr, b.x + 6, y + 9, 5, 0, 2 * M_PI);
			if (yes) cairo_set_source_rgba(u->cr, 0.35, 0.85, 0.5, 1), cairo_fill(u->cr);
			else cairo_set_source_rgba(u->cr, 1, 1, 1, 0.35), cairo_set_line_width(u->cr, 1.4), cairo_stroke(u->cr);
			ui_text(u, soft[i] + 1, BOLD, b.x + 24, y, yes ? 1 : 0.6, 170, true);
			ui_text(u, soft[i + 1], BODY, b.x + 200, y, yes ? 0.85 : 0.5, (int)b.w - 310, true);
			const char *t = yes ? "installed" : "not installed";
			ui_text(u, t, SMALL, b.x + b.w - 10 - ui_text_width(u, t, SMALL), y + 1, yes ? 0.8 : 0.5, 0, true);
			y += 32;
		}
	}
	return y;
}

static void quit(void) {
	if (tuning) g_output_stream_close(g_subprocess_get_stdin_pipe(tuning), NULL, NULL);      /* it resets everything, then ends */
	for (guint i = 0; i < knobs->len; i++) {                /* a slider let go less than 0.7 s ago */
		Knob *k = knobs->pdata[i];
		if (!k->due || !agreed) continue;
		char v[32];
		snprintf(v, sizeof v, "%.0f", k->value);
		const char *argv[] = {"doas", "-n", HELPER, "set", k->key, v, NULL};
		g_spawn_sync(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, NULL, NULL);
	}
	exit(0);
}

static void yes_boost(void) {
	agreed = true, asking = false;
	char *f = g_strdup_printf("%s/.config/modern/boost-agreed", G.home), *d = g_path_get_dirname(f);
	g_mkdir_with_parents(d, 0755);
	g_file_set_contents(f, "", 0, NULL);
	g_free(f), g_free(d);
	if (wanted) helper(true, changed, NULL, wanted[0], wanted[0] ? wanted[1] : NULL, wanted[0] && wanted[1] ? wanted[2] : NULL);
	if (wanted_preset) { char *n = wanted_preset; wanted_preset = NULL; preset_use(n); g_free(n); }
	if (ask_tune) tune();
	g_clear_pointer(&wanted, g_strfreev);
	ask_tune = false;
}
static void no_boost(void) {
	asking = ask_tune = false;
	g_clear_pointer(&wanted, g_strfreev);
	g_clear_pointer(&wanted_preset, g_free);
	refresh();
}

static void draw_ask(UI *u, int w, int h, double t) {
	cairo_t *cr = u->cr;
	rounded(cr, 1, 1, w - 2, h - 2, 38);
	cairo_set_source_rgba(cr, 0, 0, 0, 0.72 * t);
	cairo_fill(cr);
	Rect p = {34, h / 2.0 - 195 + (1 - t) * 18, w - 68, 380};
	cairo_push_group(cr);
	rounded(cr, p.x, p.y, p.w, p.h, 30);
	cairo_set_source_rgb(cr, 0.07, 0.07, 0.09);
	cairo_fill(cr);
	ui_glass_surface(u, p, 30, 0, false, 0, false);
	ui_text(u, "Before you boost", "Inter Ultra-Bold 16", p.x + 26, p.y + 24, 1, 0, true);
	para(u, "Boosting makes your PC use more power and run hotter.\n\n"
	        "•  Keep the vents clear, never on a bed or blanket. Boosting drains the battery much faster.\n"
	        "•  Heat and power wear the battery, fan and chips faster. You use this at your own risk.\n"
	        "•  Nival drops every boost when the chip nears its heat limit or the battery drops below 30%, and everything resets on restart.\n"
	        "•  No safeguard can cover every PC. If it smells hot, freezes or shuts off, stop using it.", BODY, p.x + 26, p.y + 66, 0.92, p.w - 52, false);
	double bw = (p.w - 62) / 2;
	if (ui_button(u, "no", (Rect){p.x + 26, p.y + p.h - 66, bw, 42}, "Cancel", UI_ROUND) || u->key == XK_Escape) no_boost();
	if (ui_button(u, "yes", (Rect){p.x + 36 + bw, p.y + p.h - 66, bw, 42}, "I understand the risk", UI_ROUND | UI_ON)) yes_boost();
	cairo_pop_group_to_source(cr);
	cairo_paint_with_alpha(cr, t);
}

static void draw(GWin *w, cairo_t *cr) {
	UI *u = &ui;
	ui_begin(u, cr);
	glass_clear(cr);                    /* or the last frame shines through */
	glass_panel(cr, w->w, w->h, false);
	UI kept = *u;
	bool covered = asking;
	if (covered) u->mx = u->my = -1000, u->pressed = u->released = u->down = false, u->wheel = 0, u->key = NoSymbol, u->typed[0] = 0;

	ui_text(u, "Nival Boost", "Inter Ultra-Bold 18", 24, 22, 1, 0, true);
	if (ui_button(u, "min", (Rect){w->w - 104, 22, 36, 36}, "–", UI_ROUND)) XIconifyWindow(G.d, w->id, G.screen);
	if (ui_button(u, "close", (Rect){w->w - 60, 22, 36, 36}, "✕", UI_ROUND)) quit();
	Rect b = {24, 66, w->w - 48, 0};
	double y = b.y;
	if (failed) y += para(u, failed, BODY, b.x, y, 1, b.w, true) + 12;
	else { ui_text(u, status ? status : "Reading your PC…", BODY, b.x, y, 0.85, (int)b.w, true); y += 30; }

	static const char *pre[4][2] = {{"quiet", "Quiet"}, {"normal", "Normal"}, {"gaming", "Gaming"}, {"max", "Max"}};
	double pw = (b.w - 3 * 8) / 4;
	for (int i = 0; i < 4; i++) {
		bool on = !strcmp(str(at(data, "preset")), pre[i][0]);
		if (ui_button(u, pre[i][0], (Rect){b.x + i * (pw + 8), y, pw, 44}, pre[i][1], UI_ROUND | UI_BOLD | (on ? UI_ON : 0) | (data && !failed && !tuning ? 0 : UI_DISABLED)))
			change("preset", pre[i][0], NULL);
	}
	y += 54;
	/* own presets, then "save these settings" */
	double x = b.x;
	char *use = NULL, *drop = NULL;
	for (int i = 0; i < count(presets); i++) {
		const char *n = presets->keys->pdata[i];
		char id[100];
		double cw = MIN(ui_text_width(u, n, "Inter 11") + 32, 200);
		if (x + cw + 30 > b.x + b.w) x = b.x, y += 42;
		snprintf(id, sizeof id, "u%.80s", n);
		if (ui_button(u, id, (Rect){x, y, cw, 34}, n, UI_ROUND | (tuning ? UI_DISABLED : 0))) use = g_strdup(n);
		snprintf(id, sizeof id, "d%.80s", n);
		Rect cross = {x + cw + 2, y + 5, 24, 24};
		if (ui_hit(u, id, cross)) drop = g_strdup(n);
		ui_text(u, "✕", SMALL, cross.x + 7, cross.y + 5, ui_inside(u, cross) ? 1 : 0.5, 0, true);
		x += cw + 34;
	}
	if (naming) {
		if (x > b.x) x = b.x, y += 42;
		bool enter;
		ui_entry(u, "plain:name", (Rect){b.x, y, b.w - 190, 36}, name, "Name for these settings", &enter);
		if (ui_button(u, "save", (Rect){b.x + b.w - 182, y, 88, 36}, "Save", UI_ROUND | UI_ON) || enter) preset_save();
		if (ui_button(u, "nosave", (Rect){b.x + b.w - 88, y, 88, 36}, "Cancel", UI_ROUND) || u->key == XK_Escape) naming = false, g_string_truncate(name, 0);
	} else {
		if (x + 210 > b.x + b.w) x = b.x, y += 42;
		if (ui_button(u, "add", (Rect){x, y, 210, 34}, "+  Save these settings", UI_ROUND | (data ? 0 : UI_DISABLED))) {
			naming = true;
			put(&u->focus, g_strdup("plain:name"));
		}
	}
	if (!naming && u->focus) g_clear_pointer(&u->focus, g_free);
	if (use) preset_use(use);
	if (drop) { preset_drop(drop); presets_store(); say(g_strdup_printf("Deleted “%s”.", drop)); }
	g_free(use), g_free(drop);
	y += 48;
	y += para(u, "More speed means more heat and battery drain. Resets on restart.", SMALL, b.x, y, 0.95, b.w, true) + 12;

	static const char *tab[] = {"Info", "CPU", "Graphics", "Drives & RAM", "Software"};
	static const double share[] = {0.14, 0.14, 0.21, 0.29, 0.22};
	x = b.x;
	for (int i = 0; i < 5; i++) {
		char id[8];
		snprintf(id, sizeof id, "t%d", i);
		double tw = (b.w - 4 * 6) * share[i];
		if (ui_button(u, id, (Rect){x, y, tw, 36}, tab[i], UI_ROUND | (page == i ? UI_ON : 0)) && page != i) {
			page = i;
			double *v = g_hash_table_lookup(u->anim, "page");
			if (v) *v = 0;
		}
		x += tw + 6;
	}
	y += 50;
	Rect view = {b.x - 10, y, b.w + 20, w->h - y - 80};
	double t = ui_ease(u, "page", 1, 14);
	if (t < 1) cairo_push_group(cr);
	ui_scroll_begin(u, view, &scroll[page]);
	int shown = page;
	double end = draw_page(u, (Rect){b.x, y + 6 + (1 - t) * 14, b.w, 0});
	tall[shown] = end - y;
	ui_scroll_end(u, view, tall[shown], &scroll[shown]);
	if (t < 1) { cairo_pop_group_to_source(cr); cairo_paint_with_alpha(cr, t); }
	if (ui_button(u, "off", (Rect){b.x, w->h - 66, b.w, 44}, "Put everything back to normal", UI_ROUND | (data && !tuning ? 0 : UI_DISABLED))) change("off", NULL, NULL);

	if (covered) u->mx = kept.mx, u->my = kept.my, u->pressed = kept.pressed, u->released = kept.released, u->down = kept.down, u->key = kept.key;
	double ask = ui_ease(u, "ask", asking ? 1 : 0, 16);
	if (ask > 0) draw_ask(u, w->w, w->h, ask);
	ui_end(u);
	if (u->again) redraw();
}

static void event(GWin *w, XEvent *e) {
	if (e->type == ClientMessage) {
		if ((Atom)e->xclient.data.l[0] == A("WM_DELETE_WINDOW")) quit();
		return;
	}
	if (e->type == UnmapNotify) { hidden = true; return; }
	if (e->type == MapNotify) { if (hidden) hidden = false, refresh(), redraw(); return; }
	if (e->type == ConfigureNotify || !ui_event(&ui, e)) return;
	if (e->type == MotionNotify) { redraw(); return; }           /* as many as the mouse sends; one frame is enough */
	gwin_redraw(w);
	if (e->type == ButtonPress && e->xbutton.button == 1 && !ui.hit_any && !asking) {
		ui_start_move(&ui, e);
		g_clear_pointer(&ui.active, g_free);
	}
}

static gboolean blink(gpointer p) { if (naming && !hidden) redraw(); return G_SOURCE_CONTINUE; }

int main(int argc, char **argv) {
	if (argc > 1 && !strcmp(argv[1], "--speed")) return speed_test();
	XSetLocaleModifiers("");
	glass_init();
	knobs = g_ptr_array_new_with_free_func((GDestroyNotify)knob_free);
	name = g_string_new(NULL);
	char *f = g_strdup_printf("%s/.config/modern/boost-agreed", G.home);
	agreed = !access(f, F_OK);
	g_free(f);
	presets_load();
	Mon m = monitor_of_mouse();
	int width = 600, height = MIN(760, m.h - 80);
	win = gwin_new("Nival Boost", "nival-boost", "Nival-dialog", "NORMAL", false,
	               KeyPressMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask | StructureNotifyMask);
	win->draw = draw, win->event = event;
	struct { unsigned long flags, functions, decorations; long input_mode; unsigned long status; } hints = {2, 0, 0, 0, 0};
	XChangeProperty(G.d, win->id, A("_MOTIF_WM_HINTS"), A("_MOTIF_WM_HINTS"), 32, PropModeReplace, (unsigned char *)&hints, 5);
	Atom del = A("WM_DELETE_WINDOW");
	XSetWMProtocols(G.d, win->id, &del, 1);
	XWMHints wm = {.flags = InputHint, .input = True};
	XSetWMHints(G.d, win->id, &wm);
	int x = m.x + (m.w - width) / 2, y = m.y + (m.h - height) / 2;
	XSizeHints sh = {.flags = USPosition | USSize | PPosition | PSize | PMinSize | PMaxSize, .x = x, .y = y, .width = width, .height = height,
	                 .min_width = width, .max_width = width, .min_height = height, .max_height = height};
	XSetWMNormalHints(G.d, win->id, &sh);
	gwin_move_resize(win, x, y, width, height);
	ui_init(&ui, win);
	refresh();
	gwin_show(win);
	redraw();
	g_timeout_add_seconds(3, every3, NULL);
	g_timeout_add(550, blink, NULL);
	glass_run();
	return 0;
}
