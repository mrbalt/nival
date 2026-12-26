/* nival-desk: the small background jobs of the Nival desktop in one program that sleeps until something happens.
 *   window snapping, title bars kept on screen, Super opens the app menu, screens and TV sound when a cable goes in,
 *   no lock while something plays, the Wi-Fi sign-in window
 * Replaces the scripts nival-snap, nival-rescue, nival-waitrelease, super-tap, nival-hotplug, nival-awake, portal-watch.
 *   nival-desk            run          nival-desk check    say whether something is playing or full screen */
#define _GNU_SOURCE
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xrandr.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

/* the few parts of XInput 2 used here (its headers are not installed; this layout never changes) */
typedef struct { int deviceid, mask_len; unsigned char *mask; } XIEventMask;
typedef struct { int type; unsigned long serial; Bool send_event; Display *display; int extension, evtype; Time time; int deviceid, sourceid, detail, flags; } XIRawHead;
int XISelectEvents(Display *, Window, XIEventMask *, int);
int XIQueryVersion(Display *, int *, int *);
enum { RAW_KEY = 13, RAW_KEY_UP, RAW_BUTTON, RAW_BUTTON_UP };

enum { EDGE = 16, TITLE = 40, SIDE = 3 };          /* how close to the edge counts; the window frame */
static Display *d; static Window root; static char home[400], run[400];

static double now(void) { struct timespec t; clock_gettime(CLOCK_BOOTTIME, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static int quiet(Display *x, XErrorEvent *e) { (void)x; (void)e; return 0; }       /* windows vanish at any moment: fine */
static pid_t start(const char *cmd) {
	pid_t p = fork(); if (p) return p;
	setsid(); int n = open("/dev/null", O_RDWR | O_CLOEXEC); dup2(n, 0); dup2(n, 1); dup2(n, 2);
	signal(SIGCHLD, SIG_DFL); sigset_t none; sigemptyset(&none); sigprocmask(SIG_SETMASK, &none, 0); execl("/bin/sh", "sh", "-c", cmd, (char *)0); _exit(127);
}
static bool line(const char *path, char *b, int n) {
	int f = open(path, O_RDONLY | O_CLOEXEC); if (f < 0) return false;
	int k = read(f, b, n - 1); close(f); if (k < 0) k = 0; b[k] = 0; b[strcspn(b, "\n")] = 0; return true;
}

/* ---- windows */
static Atom atom(const char *n) { return XInternAtom(d, n, False); }
static int longs(Window w, const char *name, Atom type, long *out, int max) {
	Atom t; int f; unsigned long n = 0, left; unsigned char *p = 0;
	if (XGetWindowProperty(d, w, atom(name), 0, max, False, type, &t, &f, &n, &left, &p) || !p) return 0;
	if (f != 32) n = 0;
	for (unsigned long i = 0; i < n; i++) out[i] = ((long *)p)[i];
	XFree(p); return n;
}
static bool has(Window w, const char *list, const char *what) {
	long v[32]; Atom a = atom(what); int n = longs(w, list, XA_ATOM, v, 32);
	for (int i = 0; i < n; i++) if ((Atom)v[i] == a) return true;
	return false;
}
static Window active(void) { long w = 0; return longs(root, "_NET_ACTIVE_WINDOW", XA_WINDOW, &w, 1) ? (Window)w : 0; }
typedef struct { int x, y, w, h; } Box;
static bool where(Window w, Box *b) {
	XWindowAttributes a; Window c; if (!w || !XGetWindowAttributes(d, w, &a)) return false;
	b->w = a.width; b->h = a.height; return XTranslateCoordinates(d, w, root, 0, 0, &b->x, &b->y, &c);
}
static bool screen_at(int x, int y, Box *b, bool nearest) {
	int n = 0; XRRMonitorInfo *m = XRRGetMonitors(d, root, True, &n); bool ok = false;
	for (int i = 0; i < n && !ok; i++) if (x >= m[i].x && x < m[i].x + m[i].width && y >= m[i].y && y < m[i].y + m[i].height) { *b = (Box){m[i].x, m[i].y, m[i].width, m[i].height}; ok = true; }
	if (!ok && nearest && n > 0) { *b = (Box){m[0].x, m[0].y, m[0].width, m[0].height}; ok = true; }
	if (m) XRRFreeMonitors(m);
	return ok;
}
static void pause_ms(int ms) { XSync(d, False); usleep(ms * 1000); }

/* bring back a window whose title bar went above the top of its screen */
static void rescue(Window w) {
	long f[4]; Box b, s;
	if (has(w, "_NET_WM_STATE", "_NET_WM_STATE_FULLSCREEN") || has(w, "_NET_WM_WINDOW_TYPE", "_NET_WM_WINDOW_TYPE_DOCK") || has(w, "_NET_WM_WINDOW_TYPE", "_NET_WM_WINDOW_TYPE_DESKTOP")) return;
	if (longs(w, "_NET_FRAME_EXTENTS", XA_CARDINAL, f, 4) != 4 || f[2] != TITLE || !where(w, &b)) return;
	if (!screen_at(b.x + b.w / 2, b.y + b.h / 2, &s, true) || b.y - TITLE >= s.y) return;
	int most = s.h - TITLE - SIDE; if (b.h > most) b.h = most;
	XResizeWindow(d, w, b.w, b.h); XMoveWindow(d, w, b.x - SIDE, s.y); pause_ms(30);
	Box after; if (where(w, &after) && after.y < s.y + TITLE) XMoveWindow(d, w, b.x - SIDE, s.y + TITLE);
	XFlush(d);
}
static void rescue_all(void) { long w[256]; int n = longs(root, "_NET_CLIENT_LIST", XA_WINDOW, w, 256); for (int i = 0; i < n; i++) rescue(w[i]); }

/* ---- snapping: drag to an edge = half, a corner = quarter, top middle = full; drag away = old size again */
typedef struct { Window w; int width, height; } Old;
static Old old[64]; static int olds;
static struct { Window w; Box at; int x, y, ex, ey; bool max; double look, drop; } drag;
static void pressed(void) { drag.w = 0; drag.drop = 0; drag.look = now() + .08; Window r, c; int a, b; unsigned m; XQueryPointer(d, root, &r, &c, &drag.x, &drag.y, &a, &b, &m); }
static void released(void) { Window r, c; int a, b; unsigned m; XQueryPointer(d, root, &r, &c, &drag.ex, &drag.ey, &a, &b, &m); if (drag.w) drag.drop = now() + .1; }      /* where you let go: the hand may move on at once */
static void grabbed(void) {                                  /* shortly after the press: the right window is in front now */
	drag.look = 0; Window w = active();
	if (!w || has(w, "_NET_WM_WINDOW_TYPE", "_NET_WM_WINDOW_TYPE_DOCK") || has(w, "_NET_WM_WINDOW_TYPE", "_NET_WM_WINDOW_TYPE_DESKTOP") || !where(w, &drag.at)) return;
	drag.max = has(w, "_NET_WM_STATE", "_NET_WM_STATE_MAXIMIZED_VERT") || has(w, "_NET_WM_STATE", "_NET_WM_STATE_MAXIMIZED_HORZ"); drag.w = w;
}
static void dropped(void) {
	drag.drop = 0; Window w = drag.w; drag.w = 0; Box b, s; if (!w) return;
	int px = drag.ex, py = drag.ey;
	if (!where(w, &b)) return;
	if (drag.max) { if ((px - drag.x) * (px - drag.x) + (py - drag.y) * (py - drag.y) <= 900) return; drag.at.w = b.w; drag.at.h = b.h; }
	else if (b.w != drag.at.w || b.h != drag.at.h || (b.x == drag.at.x && b.y == drag.at.y)) return;      /* only a move counts */
	rescue(w); if (!where(w, &b) || !screen_at(px, py, &s, false)) return;
	long f[4]; int fl = SIDE, fr = SIDE, ft = TITLE, fb = SIDE;                    /* browsers draw their own title bar: no frame */
	if (longs(w, "_NET_FRAME_EXTENTS", XA_CARDINAL, f, 4) == 4) { fl = f[0]; fr = f[1]; ft = f[2]; fb = f[3]; }
	int x = px - s.x, y = py - s.y, hw = s.w / 2, hh = s.h / 2, cx = s.w / 8, cy = s.h / 5; Box to = {s.x, s.y, 0, 0};
	bool L = x <= EDGE, R = x >= s.w - 1 - EDGE, T = y <= EDGE, B = y >= s.h - 1 - EDGE;
	if (L || R) { to.w = hw; to.h = s.h; if (R) { to.x += hw; to.w = s.w - hw; } if (y <= cy) to.h = hh; else if (y >= s.h - cy) { to.y += hh; to.h = s.h - hh; } }
	else if (T) { if (x <= cx) to.w = hw, to.h = hh; else if (x >= s.w - cx) to.x += hw, to.w = s.w - hw, to.h = hh; else to.w = s.w, to.h = s.h; }
	else if (B && x <= cx) to.y += hh, to.w = hw, to.h = s.h - hh;
	else if (B && x >= s.w - cx) to.x += hw, to.y += hh, to.w = s.w - hw, to.h = s.h - hh;
	int i = 0; while (i < olds && old[i].w != w) i++;
	if (to.w) {
		if (i == olds) { if (olds == 64) { memmove(old, old + 1, 63 * sizeof *old); i = --olds; } old[i] = (Old){w, drag.at.w, drag.at.h}; olds++; }
		XMoveWindow(d, w, to.x, to.y); XResizeWindow(d, w, to.w - fl - fr, to.h - ft - fb);
	} else if (i < olds) {
		XResizeWindow(d, w, old[i].width, old[i].height); XMoveWindow(d, w, px - old[i].width / 2, b.y - ft); old[i] = old[--olds];
	}
	XFlush(d);
}

/* ---- the app menu: the dock shows it and watches this file */
static bool dock_runs(void) {
	static int pid; char p[64], b[64];
	if (pid) { snprintf(p, 64, "/proc/%d/comm", pid); if (line(p, b, 64) && !strcmp(b, "nival-dock")) return true; pid = 0; }
	DIR *l = opendir("/proc"); struct dirent *e;
	while (l && (e = readdir(l))) if (atoi(e->d_name) > 0) { snprintf(p, 64, "/proc/%.20s/comm", e->d_name); if (line(p, b, 64) && !strcmp(b, "nival-dock")) { pid = atoi(e->d_name); break; } }
	if (l) closedir(l);
	return pid != 0;
}
static void menu(void) {
	char p[500]; snprintf(p, 500, "%s/nival-apps.toggle", run); static unsigned n;
	if (!dock_runs()) { start("exec \"$HOME/.local/bin/nival-apps\""); return; }
	int f = open(p, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600); if (f >= 0) { dprintf(f, "%d%u\n", getpid(), ++n); close(f); }
}

/* ---- playing: a sound that is not paused, or a full screen window in front */
static bool playing(void) {
	bool ask = false, told = false; char p[300], b[64]; DIR *l = opendir("/proc/asound"); struct dirent *e;             /* is any sound card busy? costs nothing */
	while (l && !ask && (e = readdir(l))) if (!strncmp(e->d_name, "card", 4)) for (int i = 0; i < 16 && !ask; i++) {
		snprintf(p, 300, "/proc/asound/%.40s/pcm%dp/sub0/status", e->d_name, i); if (line(p, b, 64)) { told = true; if (strstr(b, "RUNNING")) ask = true; } }
	if (l) closedir(l);
	l = opendir("/sys/class/bluetooth"); while (l && !ask && (e = readdir(l))) if (strchr(e->d_name, ':')) ask = true;
	if (l) closedir(l);
	if (!ask && told) return false;                       /* kernels without that list: always ask the sound server */
	FILE *f = popen("LC_ALL=C pactl list sink-inputs 2>/dev/null", "r"); char t[1024]; bool live = false, filter = false, found = false;
	while (f && fgets(t, sizeof t, f)) {
		if (!strncmp(t, "Sink Input", 10)) { found |= live && !filter; live = filter = false; }
		if (strstr(t, "Corked: no")) live = true;
		if (strstr(t, "node.name = \"effect_") || strstr(t, "node.name = \"filter")) filter = true;
	}
	if (f) pclose(f);
	return found || (live && !filter);
}
static bool watching(void) { Window w = active(); return (w && has(w, "_NET_WM_STATE", "_NET_WM_STATE_FULLSCREEN")) || playing(); }
static void awake(bool busy) {            /* "-enable" restarts the countdown, so say it once, after the playing stopped */
	static bool held = true;
	if (busy) { XResetScreenSaver(d); XFlush(d); start("exec xautolock -disable"); held = true; }
	else if (held) { start("exec xautolock -enable"); held = false; }
}

/* ---- screens, TV sound and Steam */
static void cables(char *b, int n) {
	int k = 0; char p[400], s[32]; struct dirent **l; int c = scandir("/sys/class/drm", &l, 0, alphasort); b[0] = 0;
	for (int i = 0; i < c; i++) { if (strchr(l[i]->d_name, '-')) { snprintf(p, 400, "/sys/class/drm/%s/status", l[i]->d_name); if (line(p, s, 32) && k < n - 40) k += snprintf(b + k, n - k, "%s=%s ", l[i]->d_name, s); } free(l[i]); }
	if (c >= 0) free(l);
}
static bool steam(void) {
	char p[600]; const char *t = "exports/share/applications/com.valvesoftware.Steam.desktop"; struct stat s;
	snprintf(p, 600, "%s/.local/share/flatpak/%s", home, t); if (!lstat(p, &s)) return true;
	snprintf(p, 600, "/var/lib/flatpak/%s", t); return !lstat(p, &s);
}
#define BIN "\"$HOME/.local/bin/"
static void screens(bool first) {
	start(first ? BIN "nival-monitors\" apply; " BIN "nival-touch\" map" : BIN "nival-monitors\" apply; " BIN "nival-touch\" map; " BIN "nival-dock-restart\"; sleep 2; exec " BIN "nival-tv-sound\"");
}

/* ---- the network: a new way out means a new check for a sign-in page */
static bool router(char *b, int n) {
	FILE *f = fopen("/proc/net/route", "re"); char t[256], dev[32], dest[16], via[16]; b[0] = 0;
	while (f && fgets(t, 256, f)) if (sscanf(t, "%31s %15s %15s", dev, dest, via) == 3 && !strcmp(dest, "00000000")) { snprintf(b, n, "%s-%s", dev, via); break; }
	if (f) fclose(f);
	return b[0];
}
static int netlink(int proto, unsigned groups) {
	int s = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, proto); struct sockaddr_nl a = {.nl_family = AF_NETLINK, .nl_groups = groups};
	if (s >= 0 && bind(s, (void *)&a, sizeof a)) { close(s); s = -1; }
	return s;
}

static void ended(int s) { (void)s; }
static int work(void) {
	d = XOpenDisplay(0); if (!d) return 1;
	XSetErrorHandler(quiet); fcntl(ConnectionNumber(d), F_SETFD, FD_CLOEXEC); root = DefaultRootWindow(d);
	int op, ev, er, major = 2, minor = 2; if (!XQueryExtension(d, "XInputExtension", &op, &ev, &er)) return 1;
	XIQueryVersion(d, &major, &minor);
	unsigned char bits[4] = {0}; for (int i = RAW_KEY; i <= RAW_BUTTON_UP; i++) bits[i >> 3] |= 1 << (i & 7);
	XIEventMask m = {1, 4, bits}; XISelectEvents(d, root, &m, 1); XFlush(d);                                /* 1: every mouse and keyboard together */
	KeyCode sl = XKeysymToKeycode(d, XStringToKeysym("Super_L")), sr = XKeysymToKeycode(d, XStringToKeysym("Super_R")); if (!sl) sl = 133; if (!sr) sr = 134;
	int cable = netlink(NETLINK_KOBJECT_UEVENT, 1), net = netlink(NETLINK_ROUTE, RTMGRP_IPV4_ROUTE);
	sigset_t child, open_; sigemptyset(&child); sigaddset(&child, SIGCHLD); signal(SIGCHLD, ended); sigprocmask(SIG_BLOCK, &child, &open_); sigdelset(&open_, SIGCHLD);      /* a finished helper wakes the wait below */
	double t0 = now(), save = t0 + 3, sound = t0 + 6, game = t0 + 20, lock = t0 + 2, look = 0, plug = 0, portal = t0 + 6;
	char was[1024], is[1024], gw[64], online[64] = ""; cables(was, sizeof was); bool had = steam(), alone = false; pid_t asking = 0, looking = 0;
	screens(true);
	for (;;) {
		double t = now(), next = t + 60;
		if (drag.look && t >= drag.look) grabbed();
		if (drag.drop && t >= drag.drop) dropped();
		if (save && t >= save) { save = 0; rescue_all(); }
		if (sound && t >= sound) { sound = 0; start("exec " BIN "nival-tv-sound\""); }
		if (game && t >= game) { game = 0; start("exec " BIN "nival-steam\" --setup"); }
		if (t >= lock) { lock = t + 45; if (!looking) looking = start("exec " BIN "nival-desk\" check"); }     /* asked in a second process: snapping must never wait for the sound server */
		if (t >= look || (plug && t >= plug)) {                                    /* a cable event, or a look now and then in case one was missed */
			plug = 0; look = t + 30; cables(is, sizeof is); if (strcmp(is, was)) { strcpy(was, is); screens(false); }
			bool s = steam(); if (s != had) { had = s; game = t + 5; }
		}
		int st; pid_t p; while ((p = waitpid(-1, &st, WNOHANG)) > 0) if (p == looking) { looking = 0; awake(WIFEXITED(st) && !WEXITSTATUS(st)); } else if (p == asking) { asking = 0; if (WIFEXITED(st) && !WEXITSTATUS(st)) { router(online, 64); portal = t + 300; } else { online[0] = 0; portal = t + 6; } }
		if (t >= portal && !asking) { if (router(gw, 64)) asking = start("exec " BIN "nival-signin\""); else online[0] = 0; portal = t + (asking ? 300 : 60); }
		double when[] = {drag.look, drag.drop, save, sound, game, lock, look, plug, portal}; for (int i = 0; i < 9; i++) if (when[i] && when[i] < next) next = when[i];
		XFlush(d);
		struct pollfd f[3] = {{ConnectionNumber(d), POLLIN, 0}, {cable, POLLIN, 0}, {net, POLLIN, 0}};
		if (!XPending(d)) { int ms = (next - now()) * 1000 + 1; if (ppoll(f, 3, &(struct timespec){ms < 0 ? 0 : ms / 1000, ms < 0 ? 0 : ms % 1000 * 1000000L}, &open_) < 0 && errno != EINTR) return 1; }
		char b[8192]; int n;
		if (f[1].revents & POLLIN) while ((n = recv(cable, b, sizeof b, 0)) > 0) if (memmem(b, n, "SUBSYSTEM=drm", 13)) plug = now() + .7;    /* let the screen settle */
		if (f[2].revents & POLLIN) { while (recv(net, b, sizeof b, 0) > 0) ; if (router(gw, 64) && strcmp(gw, online)) portal = now() + 1; }
		if (f[0].revents & (POLLHUP | POLLERR)) return 0;
		while (XPending(d)) {
			XEvent e; XNextEvent(d, &e); XGenericEventCookie *k = &e.xcookie;
			if (e.type == MappingNotify) XRefreshKeyboardMapping(&e.xmapping);
			if (k->type != GenericEvent || k->extension != op || !XGetEventData(d, k)) continue;
			int what = k->evtype, code = ((XIRawHead *)k->data)->detail; XFreeEventData(d, k); bool super = code == sl || code == sr;
			if (what == RAW_KEY) alone = super; else if (what == RAW_KEY_UP) { if (super && alone) menu(); if (super) alone = false; }
			else { if (what == RAW_BUTTON) alone = false; if (code == 1) { if (what == RAW_BUTTON) pressed(); else { if (drag.look) grabbed(); released(); } } }
		}
	}
}

int main(int c, char **v) {
	snprintf(home, 400, "%s", getenv("HOME") ?: "/"); snprintf(run, 400, "%s", getenv("XDG_RUNTIME_DIR") ?: "/tmp");
	if (c > 1 && !strcmp(v[1], "check")) { d = XOpenDisplay(0); if (!d) return 1; XSetErrorHandler(quiet); root = DefaultRootWindow(d); bool w = watching(); puts(w ? "watching" : "idle"); return !w; }
	char p[500]; snprintf(p, 500, "%s/nival-desk.lock", run); int k = open(p, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	for (int i = 0; flock(k, LOCK_EX | LOCK_NB); i++) { if (i == 20) return 0; usleep(100000); }                 /* only one at a time */
	return work();
}
