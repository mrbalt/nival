/* The Network page: a Wi-Fi tab (turn it on or off, join networks) and the MAC address tab.
 * NetworkManager does the work. */
#include "settings.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct { char *ssid; int signal; bool used, locked, saved; } Ap;

static struct {
	int tab;
	GArray *aps;
	GString *pass;
	char *want;                /* network waiting for its password */
	bool on;
	char info[200], note[200];
	double read_at, busy_at, scroll;
} N;

static char *nm(const char *const argv[]) {
	char *out = NULL;
	g_spawn_sync(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, NULL,
	             NULL);
	return out ? out : g_strdup("");
}

static void free_ap(gpointer p) { g_free(((Ap *)p)->ssid); }

static void read_state(void) {
	N.read_at = now();
	const char *r[] = {"nmcli", "radio", "wifi", NULL};
	char *t = nm(r);
	N.on = g_str_has_prefix(t, "enabled");
	g_free(t);

	const char *s[] = {"nmcli", "-t", "-f", "NAME", "connection", "show", NULL};
	char *saved = nm(s);
	char **known = g_strsplit(saved, "\n", -1);

	g_array_set_size(N.aps, 0);
	const char *l[] = {"nmcli", "-t", "-f", "IN-USE,SIGNAL,SECURITY,SSID", "device", "wifi", "list", "--rescan", "no", NULL};
	t = nm(l);
	char **lines = g_strsplit(t, "\n", -1);
	for (int i = 0; lines[i]; i++) {
		char **f = g_strsplit(lines[i], ":", 4);
		if (g_strv_length(f) == 4 && *f[3]) {
			Ap a = {g_strcompress(f[3]), atoi(f[1]), *f[0] == '*', *f[2] != 0, false};
			for (int k = 0; known[k]; k++) a.saved |= !strcmp(known[k], f[3]);
			Ap *old = NULL;
			for (guint k = 0; k < N.aps->len; k++)
				if (!strcmp(g_array_index(N.aps, Ap, k).ssid, a.ssid)) old = &g_array_index(N.aps, Ap, k);
			if (!old) g_array_append_val(N.aps, a);
			else {
				old->used |= a.used;
				old->signal = MAX(old->signal, a.signal);
				g_free(a.ssid);
			}
		}
		g_strfreev(f);
	}
	g_strfreev(lines), g_strfreev(known), g_free(t), g_free(saved);

	const char *d[] = {"sh", "-c",
	                   "ip -4 route get 1.1.1.1 2>/dev/null | awk '{for(i=1;i<NF;i++){if($i==\"src\")s=$(i+1);if($i==\"via\")v=$(i+1)}}"
	                   " END{if(s)printf \"IP %s   •   Router %s\",s,v}'", NULL};
	t = nm(d);
	snprintf(N.info, sizeof N.info, "%s", t);
	g_free(t);
}

/* runs in the background and says how it went */
static void join(const char *ssid, const char *password, bool saved) {
	const char *script =
	    "if [ \"$3\" = saved ]; then nmcli --wait 30 connection up id \"$1\"\n"
	    "elif [ -n \"$2\" ]; then printf '%s\\n' \"$2\" | nmcli --wait 30 --ask device wifi connect \"$1\"\n"
	    "else nmcli --wait 30 device wifi connect \"$1\"; fi\n"
	    "if [ $? = 0 ]; then notify-send 'Wi-Fi' \"Connected to $1\"; else\n"
	    "[ \"$3\" = saved ] || nmcli connection delete id \"$1\"\n"
	    "notify-send 'Wi-Fi' \"Could not connect to $1. Check the password.\"; fi";
	const char *argv[] = {"sh", "-c", script, "wifi", ssid, password, saved ? "saved" : "new", NULL};
	spawn(argv);
	N.busy_at = now();
	snprintf(N.note, sizeof N.note, "Connecting to %s…", ssid);
}

static void run3(const char *a, const char *b, const char *c, const char *d) {
	const char *argv[] = {"nmcli", a, b, c, d, NULL};
	spawn(argv);
	N.busy_at = now();
}

static void want(const char *ssid) {
	g_free(N.want);
	N.want = g_strdup(ssid);
	g_string_truncate(N.pass, 0);
}

static void wifi_draw(UI *u, Rect r) {
	if (now() - N.read_at > (now() - N.busy_at < 30 ? 2 : 6)) {
		read_state();
		if (now() - N.busy_at > 30) N.note[0] = 0;
	}
	double y = r.y;
	bool on = N.on;
	ui_text(u, "Wi-Fi", "Inter Bold 11", r.x, y + 3, 1, 0, true);
	if (ui_switch(u, "wifion", r.x + 70, y, &on)) {
		run3("radio", "wifi", on ? "on" : "off", NULL);
		N.on = on;
		want(NULL);
		u->again = true;
	}
	if (ui_button(u, "wifiscan", (Rect){r.x + r.w - 110, y - 6, 110, 36}, "Scan", UI_ROUND | (N.on ? 0 : UI_DISABLED))) {
		run3("device", "wifi", "rescan", NULL);
		snprintf(N.note, sizeof N.note, "Looking for networks…");
	}
	y += 36;
	const char *line = *N.note ? N.note : *N.info ? N.info : N.on ? "Not connected" : "Wi-Fi is off";
	ui_text(u, line, "Inter 9.5", r.x, y, 0.72, (int)r.w, true);
	y += 30;
	if (!N.on) return;

	if (N.want) {
		char t[160];
		snprintf(t, sizeof t, "Password for %s", N.want);
		ui_text(u, t, "Inter Bold 9.5", r.x, y, 1, (int)r.w, true);
		y += 24;
		bool enter;
		ui_entry_secret(u, "wifipass", (Rect){r.x, y, r.w - 236, 40}, N.pass, "Password", &enter);
		bool go = ui_button(u, "wifigo", (Rect){r.x + r.w - 224, y, 108, 40}, "Connect", UI_ROUND | UI_ON);
		if ((go || enter) && N.pass->len) {
			join(N.want, N.pass->str, false);
			want(NULL);
			u->again = true;
		}
		if (ui_button(u, "wificancel", (Rect){r.x + r.w - 108, y, 108, 40}, "Cancel", UI_ROUND)) want(NULL), u->again = true;
		y += 54;
	}

	Rect view = {r.x - 6, y, r.w + 12, r.y + r.h - y};
	ui_scroll_begin(u, view, &N.scroll);
	double top = y;
	for (guint i = 0; i < N.aps->len; i++) {
		Ap *a = &g_array_index(N.aps, Ap, i);
		char id[32], sub[96];
		snprintf(sub, sizeof sub, "%d%% signal  •  %s%s", a->signal, a->locked ? "Password" : "Open",
		         a->used ? "  •  Connected" : a->saved ? "  •  Saved" : "");
		ui_text(u, a->ssid, "Inter Bold 10", r.x + 4, y + 2, 1, (int)r.w - 240, true);
		ui_text(u, sub, "Inter 8.5", r.x + 4, y + 22, 0.72, (int)r.w - 240, true);
		snprintf(id, sizeof id, "ap%u", i);
		if (ui_button(u, id, (Rect){r.x + r.w - 110, y + 3, 110, 36}, a->used ? "Disconnect" : "Connect",
		              UI_ROUND | (a->used ? UI_ON : 0))) {
			if (a->used) run3("connection", "down", "id", a->ssid);
			else if (a->saved || !a->locked) join(a->ssid, "", a->saved);
			else want(a->ssid);
			u->again = true;
		}
		snprintf(id, sizeof id, "forget%u", i);
		if (a->saved && ui_button(u, id, (Rect){r.x + r.w - 214, y + 3, 92, 36}, "Forget", UI_ROUND)) {
			run3("connection", "delete", "id", a->ssid);
			u->again = true;
		}
		y += 52;
	}
	if (!N.aps->len) ui_text(u, "No networks found yet. Press Scan.", "Inter 10", r.x, y + 8, 0.72, 0, true);
	ui_scroll_end(u, view, y - top + 8, &N.scroll);
}

void net_open(int tab) {
	if (!N.aps) {
		N.aps = g_array_new(FALSE, FALSE, sizeof(Ap));
		g_array_set_clear_func(N.aps, free_ap);
		N.pass = g_string_new(NULL);
	}
	N.tab = tab;
	N.scroll = 0;
	N.note[0] = 0;
	want(NULL);
	read_state();
	if (N.on) run3("device", "wifi", "rescan", NULL);
	mac_open();
}

void net_draw(UI *u, Rect r) {
	const char *names[2] = {"Wi-Fi", "MAC address"};
	for (int i = 0; i < 2; i++)
		if (ui_button(u, names[i], (Rect){r.x + i * 152, r.y, 144, 36}, names[i], UI_ROUND | (N.tab == i ? UI_ON : 0))) {
			N.tab = i;
			u->again = true;
		}
	cairo_rectangle(u->cr, r.x + N.tab * 152 + 52, r.y + 42, 40, 3);   /* which tab is showing */
	cairo_set_source_rgba(u->cr, u->accent[0], u->accent[1], u->accent[2], 1);
	cairo_fill(u->cr);
	Rect body = {r.x, r.y + 56, r.w, r.h - 56};
	if (N.tab) mac_draw(u, body);
	else wifi_draw(u, body);
}
