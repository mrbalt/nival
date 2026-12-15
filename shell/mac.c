/* The MAC address page: see it, set your own, make a random one, or go back to the real one.
 * NetworkManager does the work ("cloned-mac-address"), per saved network, with no password. */
#include "settings.h"
#include <X11/keysym.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct {
	char dev[32], uuid[48], network[64], now_[24], set[32];
	GString *box;
	double read_at, changed_at;
	char note[160];
} M;

static char *out_of(const char *const argv[]) {
	char *out = NULL;
	g_spawn_sync(NULL, (char **)argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, NULL,
	             NULL);
	return out ? out : g_strdup("");
}

static void read_state(void) {
	M.read_at = now();
	M.uuid[0] = M.network[0] = M.set[0] = M.now_[0] = 0;
	const char *a[] = {"nmcli", "-t", "-f", "UUID,TYPE,DEVICE,NAME", "connection", "show", "--active", NULL};
	char *t = out_of(a), **lines = g_strsplit(t, "\n", -1);
	for (int i = 0; lines[i]; i++) {
		char **f = g_strsplit(lines[i], ":", 4);
		if (g_strv_length(f) == 4 && strstr(f[1], "wireless") && !M.uuid[0]) {
			snprintf(M.uuid, sizeof M.uuid, "%s", f[0]);
			snprintf(M.dev, sizeof M.dev, "%s", f[2]);
			char *name = g_strcompress(f[3]);              /* nmcli escapes ':' as '\:' */
			snprintf(M.network, sizeof M.network, "%s", name);
			g_free(name);
		}
		g_strfreev(f);
	}
	g_strfreev(lines), g_free(t);
	if (M.uuid[0]) {
		const char *b[] = {"nmcli", "-g", "802-11-wireless.cloned-mac-address", "connection", "show", M.uuid, NULL};
		char *v = out_of(b);
		g_strstrip(v);
		char *plain = g_strcompress(v);
		snprintf(M.set, sizeof M.set, "%s", plain);
		g_free(plain), g_free(v);
	}
	if (M.dev[0]) {
		char p[96];
		snprintf(p, sizeof p, "/sys/class/net/%s/address", M.dev);
		char *s = slurp(p);
		g_strstrip(s);
		char *up = g_ascii_strup(s, -1);
		snprintf(M.now_, sizeof M.now_, "%s", up);
		g_free(up), g_free(s);
	}
}

/* random, "made on this machine" and for one device only */
static void random_mac(GString *s) {
	unsigned char m[6];
	for (int i = 0; i < 6; i++) m[i] = (unsigned char)g_random_int_range(0, 256);
	m[0] = (unsigned char)((m[0] & 0xfc) | 0x02);
	g_string_printf(s, "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
}

/* "aa-bb-.." or "AA:BB:.." to the usual form; NULL, or why it cannot be used */
static const char *tidy(const char *in, char out[18]) {
	unsigned v[6];
	char end;
	char *t = g_strdup(in);
	g_strstrip(t);
	g_strdelimit(t, "-", ':');
	int n = strlen(t) == 17 ? sscanf(t, "%2x:%2x:%2x:%2x:%2x:%2x%c", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &end) : 0;
	g_free(t);
	if (n != 6) return "Type it as six pairs, like 02:1A:2B:3C:4D:5E.";
	if (v[0] & 1) return "The first pair must be an even number.";
	if (!(v[0] | v[1] | v[2] | v[3] | v[4] | v[5])) return "All zeros is not an address.";
	snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X", v[0], v[1], v[2], v[3], v[4], v[5]);
	return NULL;
}

/* save it for this network and reconnect; if the network refuses it, put the old setting back */
static void apply(const char *value) {
	const char *script = "nmcli connection modify \"$1\" 802-11-wireless.cloned-mac-address \"$2\" || exit 1\n"
	                     "nmcli --wait 30 connection up \"$1\" && exit 0\n"
	                     "nmcli connection modify \"$1\" 802-11-wireless.cloned-mac-address \"$3\"\n"
	                     "nmcli connection up \"$1\"\n"
	                     "notify-send 'MAC address' 'That network did not accept the new address, so the old one is back.'";
	const char *argv[] = {"sh", "-c", script, "mac", M.uuid, value, M.set, NULL};
	spawn(argv);
	M.changed_at = now();
	snprintf(M.note, sizeof M.note, "Reconnecting to %s. Wi-Fi drops for a few seconds.", M.network);
}

void mac_open(void) {
	if (!M.box) M.box = g_string_new(NULL);
	g_string_truncate(M.box, 0);
	M.note[0] = 0;
	M.changed_at = 0;
	read_state();
}

void mac_draw(UI *u, Rect r) {
	if (now() - M.read_at > (now() - M.changed_at < 40 ? 2 : 6)) read_state();
	double y = r.y;
	if (!M.uuid[0]) {
		ui_text(u, "Connect to a Wi-Fi network first.", "Inter 11", r.x, y, 1, (int)r.w, true);
		if (M.note[0]) ui_text(u, M.note, "Inter 8.5", r.x, y + 30, 0.72, (int)r.w, true);
		return;
	}
	ui_text(u, "YOUR ADDRESS NOW", "Inter Bold 9", r.x + 2, y, 0.72, 0, true);
	ui_text(u, M.now_, "Inter Ultra-Bold 24", r.x, y + 22, 1, 0, true);
	char line[200];
	const char *kind = !*M.set || !strcmp(M.set, "permanent") ? "the real one"
	                 : !strcmp(M.set, "random") ? "a new random one at every connection"
	                 : !strcmp(M.set, "stable") ? "a made-up one that stays the same" : "one you set";
	snprintf(line, sizeof line, "On %s: %s", M.network, kind);
	ui_text(u, line, "Inter 9.5", r.x, y + 70, 0.72, (int)r.w, true);
	y += 112;

	bool enter;
	ui_text(u, "NEW ADDRESS", "Inter Bold 9", r.x + 2, y, 0.72, 0, true);
	y += 24;
	ui_entry(u, "macbox", (Rect){r.x, y, r.w - 270, 40}, M.box, "02:1A:2B:3C:4D:5E", &enter);
	if (ui_button(u, "macrandom", (Rect){r.x + r.w - 258, y, 140, 40}, "Make random", UI_ROUND)) {
		random_mac(M.box);
		M.note[0] = 0;
		u->again = true;
	}
	bool use = ui_button(u, "macuse", (Rect){r.x + r.w - 108, y, 108, 40}, "Use it", UI_ROUND | UI_ON);
	if (use || enter) {
		char mac[18];
		const char *why = tidy(M.box->str, mac);
		if (why) snprintf(M.note, sizeof M.note, "%s", why);
		else g_string_assign(M.box, mac), apply(mac);
		u->again = true;
	}
	y += 62;
	bool every = !strcmp(M.set, "random");
	if (ui_button(u, "macevery", (Rect){r.x, y, 300, 40}, every ? "New one every time: on" : "New one every time: off",
	              UI_ROUND | (every ? UI_ON : 0))) {
		apply(every ? "permanent" : "random");
		snprintf(M.set, sizeof M.set, "%s", every ? "permanent" : "random");
		u->again = true;
	}
	if (ui_button(u, "macreal", (Rect){r.x + 312, y, 220, 40}, "Use the real one", UI_ROUND)) {
		apply("permanent");
		u->again = true;
	}
	y += 58;
	if (M.note[0]) ui_text(u, M.note, "Inter Bold 9.5", r.x, y, 1, (int)r.w, true);
	y += 30;
	ui_text(u, "This only changes the network you are on. Other saved networks keep their own setting.", "Inter 8.5", r.x, y,
	        0.72, (int)r.w, true);
	ui_text(u, "School and work networks can have rules about this, and may ask you to sign in again.", "Inter 8.5", r.x,
	        y + 18, 0.72, (int)r.w, true);
}
