/* nival-hw: power modes and fan curves, without starting programs all day.
 *   nival-hw power /home/NAME    plugged in: performance; battery: the mode you chose there; 15% or less: saver; a game: performance.
 *       The Battery panel writes your choice to ~/.config/nival-power/request. Watts are left to the PC's maker, unless
 *       /etc/nival-power.conf sets them:  WATTS="saver balanced performance"
 *   nival-hw fans                fan curves for the HP Victus 15 (board 8DD0): HP's own automatic mode can leave the fans off at 99 C.
 *       Choose in Nival Boost, or: echo quiet > /run/nival-fans/curve  (quiet, balanced, cool, full). Own curves: /etc/nival-fans.conf
 * Only for tests: NIVAL_ROOT (a pretend system), NIVAL_ONCE, NIVAL_TICK (ms), NIVAL_ROUNDS */
#define _GNU_SOURCE
#include <fcntl.h>
#include <glob.h>
#include <linux/netlink.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <syslog.h>
#include <unistd.h>

static const char *R = "";
static char *path(const char *f) { static char b[8][400]; static int i; char *p = b[i++ & 7]; snprintf(p, 400, "%s%s", R, f); return p; }
static bool get(const char *f, char *b, int n) {              /* first line of a file */
	b[0] = 0; int h = open(f, O_RDONLY | O_CLOEXEC); if (h < 0) return false;
	int k = read(h, b, n - 1); close(h); if (k < 0) k = 0; b[k] = 0; b[strcspn(b, "\n")] = 0; return k > 0;
}
static bool num(const char *f, int *v) { char b[32]; if (!get(f, b, 32) || !b[0] || strspn(b, "0123456789") != strlen(b)) return false; *v = atoi(b); return true; }
static bool put(const char *f, const char *s) { int h = open(f, O_WRONLY | O_TRUNC | O_CLOEXEC); if (h < 0) return false; int n = strlen(s); bool ok = write(h, s, n) == n; close(h); return ok; }
static void save(const char *f, const char *s) { char t[420]; snprintf(t, 420, "%s.new", f); FILE *o = fopen(t, "we"); if (!o) return; fprintf(o, "%s\n", s); fclose(o); chmod(t, 0644); rename(t, f); }

/* ---- power */
static char held[4096];
static void set(const char *v, const char *f) {               /* not what Nival Boost is in charge of, and only when it differs */
	char n[64], *h = held; int l = strlen(f); while ((h = strstr(h, f))) { if ((h == held || h[-1] == '\n') && (h[l] == '\n' || !h[l])) return; h += l; }
	if (access(f, W_OK) || (get(f, n, 64) && !strcmp(n, v))) return;
	put(f, v);
}
static void profile(const char *want) {                       /* the maker's own power mode: the first name this PC knows */
	char *p = path("/sys/firmware/acpi/platform_profile"), c[256], k[260], w[80], w2[80]; if (access(p, W_OK)) return;
	char f[420]; snprintf(f, 420, "%s_choices", p); get(f, c, 256); snprintf(k, 260, " %s ", c); snprintf(w, 80, "%s", want);
	for (char *s, *t = strtok_r(w, " ", &s); t; t = strtok_r(0, " ", &s)) { snprintf(w2, 80, " %s ", t); if (strstr(k, w2)) { set(t, p); return; } }
}
static void apply(const char *mode, char watts[3][16]) {
	static char applied[16]; int f = open(path("/run/nival-boost/held"), O_RDONLY | O_CLOEXEC), n = f < 0 ? 0 : read(f, held, sizeof held - 1); if (f >= 0) close(f); held[n < 0 ? 0 : n] = 0;
	int i = !strcmp(mode, "saver") ? 0 : !strcmp(mode, "performance") ? 2 : 1; const char *epp[] = {"power", "balance_power", "performance"};
	glob_t g; if (!glob(path("/sys/devices/system/cpu/cpu[0-9]*/cpufreq/energy_performance_preference"), 0, 0, &g)) for (size_t k = 0; k < g.gl_pathc; k++) set(epp[i], g.gl_pathv[k]);
	globfree(&g);
	set(i ? "0" : "1", path("/sys/devices/system/cpu/intel_pstate/no_turbo")); set(i ? "1" : "0", path("/sys/devices/system/cpu/cpufreq/boost"));
	if (watts[i][0]) { char w[32]; snprintf(w, 32, "%s000000", watts[i]); set(w, path("/sys/class/powercap/intel-rapl:0/constraint_0_power_limit_uw")); }
	if (!strcmp(mode, applied)) return;                        /* only when the mode changes, so the laptop's own power key keeps working */
	snprintf(applied, 16, "%s", mode); profile(i == 0 ? "low-power quiet cool balanced" : i == 2 ? "performance balanced-performance balanced" : "balanced");
}
static bool known(const char *m) { return !strcmp(m, "saver") || !strcmp(m, "balanced") || !strcmp(m, "performance"); }
static int power(const char *who) {
	char request[400], game[400], dir[400], boot[64], b[256], seen[64], battery[16] = "balanced", current[16], shown[128] = "", watts[3][16] = {{0}}; int last = -1; bool low = false;
	snprintf(dir, 400, "%s/.config/nival-power", who); snprintf(request, 400, "%.380s/request", dir); snprintf(game, 400, "%.380s/game", dir); get(path("/proc/sys/kernel/random/boot_id"), boot, 64);
	FILE *c = fopen(path("/etc/nival-power.conf"), "re"); while (c && fgets(b, 256, c)) if (!strncmp(b, "WATTS=", 6)) { char *q = b + 6; q[strcspn(q, "\n")] = 0; if (*q == '"') q++; q[strcspn(q, "\"")] = 0;
		if (strspn(q, "0123456789 ") == strlen(q)) sscanf(q, "%15s %15s %15s", watts[0], watts[1], watts[2]); break; }
	if (c) fclose(c);
	mkdir(path("/var/lib/nival-power"), 0755); if (get(path("/var/lib/nival-power/battery"), b, 16) && known(b)) strcpy(battery, b);
	strcpy(current, battery); get(request, seen, 64);
	int up = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT); struct sockaddr_nl a = {.nl_family = AF_NETLINK, .nl_groups = 1}; bind(up, (void *)&a, sizeof a);
	int in = inotify_init1(IN_CLOEXEC | IN_NONBLOCK), watch = -1;
	for (;;) {
		if (watch < 0) watch = inotify_add_watch(in, dir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE);       /* the folder may appear later */
		int ac = -1, percent = -1, v; glob_t g;
		if (!glob(path("/sys/class/power_supply/A[CD]*/online"), 0, 0, &g)) for (size_t i = 0; i < g.gl_pathc; i++) if (num(g.gl_pathv[i], &v) && ac != 1) ac = v;
		globfree(&g);
		if (!glob(path("/sys/class/power_supply/BAT*/capacity"), 0, 0, &g)) for (size_t i = 0; i < g.gl_pathc && percent < 0; i++) if (num(g.gl_pathv[i], &v)) percent = v;
		globfree(&g);
		if (ac < 0 && percent < 0) ac = 1;                    /* a desktop PC: always plugged in */
		if (ac < 0) ac = 0;
		if (ac != last) { strcpy(current, ac == 1 ? "performance" : battery); low = false; last = ac; }
		get(request, b, 64);
		if (strcmp(b, seen)) { strcpy(seen, b); b[strcspn(b, " ")] = 0; if (known(b)) { strcpy(current, b); if (ac != 1) { strcpy(battery, b); save(path("/var/lib/nival-power/battery"), battery); } } }
		if (ac != 1 && percent >= 0 && percent <= 15) { if (!low) { strcpy(current, "saver"); low = true; } } else low = false;      /* once each time it drops */
		const char *use = current; get(game, b, 64); if (!low && boot[0] && !strcmp(b, boot)) use = "performance";
		apply(use, watts);
		char p[16] = "?", l[128]; if (percent >= 0) snprintf(p, 16, "%d", percent);
		snprintf(l, 128, "%s %s %d %s", use, battery, ac, p); if (strcmp(l, shown) || access(path("/run/nival-power.status"), F_OK)) { save(path("/run/nival-power.status"), l); strcpy(shown, l); }
		if (getenv("NIVAL_ONCE")) return 0;
		/* sleep until the charger, the battery or your choice changes; look every 30 s anyway */
		struct pollfd f[2] = {{up, POLLIN, 0}, {in, POLLIN, 0}}; bool go = false; char e[8192]; int n, left = 30000;
		while (!go && left > 0) { if (poll(f, 2, left) <= 0) break;
			while ((n = recv(up, e, sizeof e, 0)) > 0) if (memmem(e, n, "SUBSYSTEM=power_supply", 22)) go = true;
			if (read(in, e, sizeof e) > 0) go = true; while (read(in, e, sizeof e) > 0) ;
			if (!go) left -= 1000; }
		if (go) usleep(200000);
	}
}

/* ---- fans: "temperature:speed", speed in hundreds of rpm, 15 to 43. They never stop. Measured at 25 W: 1500 rpm settles at 86 C, 4300 at 81 C. */
static char curves[3][200] = {"50:15 75:18 85:25 92:33 97:43", "50:15 65:20 75:26 83:33 90:40 94:43", "35:20 50:26 60:32 70:39 78:43"};
static const char *names[] = {"quiet", "balanced", "cool", "full"};
static char hp[400]; static volatile sig_atomic_t leave;
static void stop(int s) { (void)s; leave = 1; }
static void hw(const char *name, char *out) { glob_t g; char n[64]; out[0] = 0; if (!glob(path("/sys/class/hwmon/hwmon*/name"), 0, 0, &g)) for (size_t i = 0; i < g.gl_pathc && !out[0]; i++) if (get(g.gl_pathv[i], n, 64) && !strcmp(n, name)) snprintf(out, 400, "%.*s", (int)strlen(g.gl_pathv[i]) - 5, g.gl_pathv[i]); globfree(&g); }
static const char *in(const char *dir, const char *f) { static char b[4][440]; static int i; char *p = b[i++ & 3]; snprintf(p, 440, "%s/%s", dir, f); return p; }
static int speed(int t, const char *c) {
	int lt = 0, lr = 0, pt, pr, n, rpm = -1; bool first = true;
	while (sscanf(c, " %d:%d%n", &pt, &pr, &n) == 2) { c += n; if (t <= pt) { rpm = first || pt == lt ? pr : lr + (pr - lr) * (t - lt) / (pt - lt); break; } lt = pt; lr = pr; first = false; }
	if (rpm < 0) rpm = first ? 43 : lr;                       /* an unreadable curve: full, never slow */
	return rpm < 15 ? 15 : rpm > 43 ? 43 : rpm;
}
static void manual(int rpm) { int v; char s[16]; if (!num(in(hp, "pwm1_enable"), &v) || v != 1) put(in(hp, "pwm1_enable"), "1"); snprintf(s, 16, "%d", (rpm * 255 + 42) / 43); put(in(hp, "pwm1"), s); put(in(hp, "pwm2"), s); }
static int card(void) {                                       /* the NVIDIA card's temperature, or -1; given up after 3 seconds */
	int p[2]; if (pipe2(p, O_CLOEXEC)) return -1;
	pid_t c = fork(); if (c < 0) { close(p[0]); close(p[1]); return -1; }
	if (!c) { dup2(p[1], 1); int n = open("/dev/null", O_RDWR); dup2(n, 0); dup2(n, 2); execl("/usr/bin/nvidia-smi", "nvidia-smi", "--query-gpu=temperature.gpu", "--format=csv,noheader", (char *)0); _exit(1); }
	close(p[1]); char b[64] = ""; struct pollfd f = {p[0], POLLIN, 0}; int n = poll(&f, 1, 3000) > 0 ? read(p[0], b, 63) : 0; close(p[0]); if (n <= 0) kill(c, SIGKILL); waitpid(c, 0, 0);
	return n > 0 && b[0] >= '0' && b[0] <= '9' ? atoi(b) : -1;
}
static int fans(void) {
	char k[400] = "", c[32], b[300], s[128]; int start = 1, smooth = -1, last = 0, age = 0, still = 0, gpu = -1, tick = 0, wait = 4, fan = 0, look = 0, v, tickms = atoi(getenv("NIVAL_TICK") ?: "2000"), rounds = atoi(getenv("NIVAL_ROUNDS") ?: "0"); bool ours = false;
	FILE *o = fopen(path("/etc/nival-fans.conf"), "re"); while (o && fgets(b, 300, o)) { char key[32], val[200]; if (sscanf(b, " %31[A-Za-z]=\"%199[^\"]\"", key, val) != 2 && sscanf(b, " %31[A-Za-z]=%199s", key, val) != 2) continue;
		for (int i = 0; i < 3; i++) if (!strcmp(key, names[i]) && strchr(val, ':')) strcpy(curves[i], val);
		if (!strcmp(key, "START")) for (int i = 0; i < 4; i++) if (!strcmp(val, names[i])) start = i; }
	if (o) fclose(o);
	struct sigaction a = {.sa_handler = stop}; sigaction(SIGTERM, &a, 0); sigaction(SIGINT, &a, 0);
	mkdir(path("/run/nival-fans"), 0755); save(path("/run/nival-fans/curve"), names[start]); bool smi = !*R && !access("/usr/bin/nvidia-smi", X_OK);
	while (!leave) {
		if (access(in(hp, "pwm1_enable"), R_OK) || !hp[0]) { hw("hp", hp); ours = false; }
		if (access(in(k, "temp1_input"), R_OK) || !k[0]) hw("k10temp", k);
		if (!hp[0]) { usleep(tickms * 1000); if (rounds && !--rounds) break; continue; }
		get(path("/run/nival-fans/curve"), c, 32); int want = 1; for (int i = 0; i < 4; i++) if (!strcmp(c, names[i])) want = i;
		int t = k[0] && num(in(k, "temp1_input"), &v) ? v / 100 : 950;             /* no thermometer: act as if hot */
		if (smi && ++tick >= wait) { tick = 0; gpu = num("/sys/module/nvidia/refcnt", &v) && v > 2 ? card() : -1; wait = gpu >= 0 && gpu < 55 ? 8 : 4; }        /* only while a program uses the card: asking would keep it awake */
		if (gpu >= 0 && (gpu + 8) * 10 > t) t = (gpu + 8) * 10;
		/* short spikes should not make noise: follow lasting heat, faster above 95 C */
		if (smooth < 0) smooth = t; else if (t > 950) smooth += (t - smooth + 2) / 3; else if (t > smooth) smooth += (t - smooth + 4) / 5; else smooth -= (smooth - t + 9) / 10;
		/* asking for the fan speed keeps HP's firmware busy for 0.3 s: every 10 s is enough while they turn, every time when in doubt */
		if (fan < 500 || !ours || ++look >= 5) { fan = num(in(hp, "fan1_input"), &v) ? v : 0; look = 0; }
		int now = smooth / 10, mode = num(in(hp, "pwm1_enable"), &v) ? v : -1, rpm = 0; age++;
		if (want == 3) { if (mode != 0) put(in(hp, "pwm1_enable"), "0"); ours = false; }
		else { rpm = speed(now, curves[want]); if (!ours || mode != 1 || abs(rpm - last) >= 2 || age >= 15) { manual(rpm); ours = true; last = rpm; age = 0; } }    /* repeated every 30 s: sleep may change it */
		still = fan < 500 ? still + 1 : 0;
		if (still >= 4) { put(in(hp, "pwm1_enable"), "0"); usleep(tickms * 2000); ours = false; still = 0; if (!*R) { openlog("nival-hw", 0, LOG_DAEMON); syslog(LOG_WARNING, "the fans stood still at %d C: started them", now); } }
		char w[8] = "full"; if (want != 3) snprintf(w, 8, "%d", rpm); snprintf(s, 128, "%s %d %s %d", names[want], now, w, fan); save(path("/run/nival-fans/status"), s);
		if (rounds && !--rounds) return 0;
		if (!leave) usleep(tickms * 1000);
	}
	if (hp[0]) manual(30);                                     /* never leave them to HP's automatic mode: a safe, steady speed */
	return 0;
}

int main(int c, char **v) {
	if (geteuid()) R = getenv("NIVAL_ROOT") ?: "/nowhere";
	if (c == 3 && !strcmp(v[1], "power")) return power(v[2]);
	if (c == 2 && !strcmp(v[1], "fans")) return fans();
	fprintf(stderr, "usage: nival-hw power /home/NAME | fans\n"); return 2;
}
