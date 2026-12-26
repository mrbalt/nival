/* nival-cores: some processors have fast and slow cores that look the same to Linux (Ryzen with Zen 4c / 5c, for example). A game whose
 * main thread lands on a slow one stutters. This keeps only the one or two threads of a game that clearly work hardest on the fast cores (side jobs such as downloads do not count); all its other
 * threads may still use every core. Runs as the user, needs no rights, and leaves at once when all cores are alike.
 * Threads that a game placed itself are never touched.   nival-cores --show  what it sees   Only for tests: NIVAL_CORES_FAST=0,4 */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum { TICK = 2, BUSY = 15, GAMES = 8, THREADS = 1024 };    /* seconds; % of one core */
static cpu_set_t fast, all; static int cores;               /* cores: how many real fast cores there are */
static volatile sig_atomic_t leave; static void stop(int s) { (void)s; leave = 1; }
typedef struct { int tid; unsigned long long used; float load, rank; bool seen, held; } Thread;      /* rank: load, weighed by what the thread is for */
typedef struct { int pid; unsigned long long born; bool seen; int n; float total; Thread t[THREADS]; } Game;
static Game *game[GAMES];

static int slurp(const char *f, char *b, int size) { int h = open(f, O_RDONLY | O_CLOEXEC), n = 0, k; if (h < 0) return -1; while (n < size - 1 && (k = read(h, b + n, size - 1 - n)) > 0) n += k; close(h); b[n] = 0; return n; }
static int number(const char *f) { char b[32]; return slurp(f, b, 32) > 0 ? atoi(b) : -1; }
static void list(char *s, cpu_set_t *m) { while (*s && isdigit(*s)) { int a = strtol(s, &s, 10), b = a; if (*s == '-') b = strtol(s + 1, &s, 10); for (; a <= b && a < CPU_SETSIZE; a++) CPU_SET(a, m); if (*s == ',') s++; } }
static bool look(void) {                                    /* exactly two clearly different kinds of core, or nothing to do */
	char p[120], b[4096], *e = getenv("NIVAL_CORES_FAST"); CPU_ZERO(&fast); sched_getaffinity(0, sizeof all, &all);
	if (e) list(e, &fast);
	else if (slurp("/sys/devices/cpu_core/cpus", b, sizeof b) > 0 && !access("/sys/devices/cpu_atom", F_OK)) list(b, &fast);       /* Intel says it itself */
	else {
		int low = 0, high = 0, rank[CPU_SETSIZE] = {0};
		for (int i = 0; i < CPU_SETSIZE; i++) if (CPU_ISSET(i, &all)) {
			snprintf(p, 120, "/sys/devices/system/cpu/cpu%d/acpi_cppc/highest_perf", i); int r = rank[i] = number(p);
			if (r <= 0) return false;
			if (!low) low = high = r; else if (r != low && r != high) { if (low != high) return false; if (r < low) low = r; else high = r; }   /* ordinary Ryzens rank every core a bit differently */
		}
		if (low * 10 > high * 9) return false;
		for (int i = 0; i < CPU_SETSIZE; i++) if (rank[i] && rank[i] == high) CPU_SET(i, &fast);
	}
	CPU_AND(&fast, &fast, &all); cores = 0;
	for (int i = 0; i < CPU_SETSIZE; i++) if (CPU_ISSET(i, &fast)) { snprintf(p, 120, "/sys/devices/system/cpu/cpu%d/topology/thread_siblings_list", i); if (number(p) == i || number(p) < 0) cores++; }
	return cores > 0 && !CPU_EQUAL(&fast, &all);
}
static bool has(const char *env, int n, const char *key) { int k = strlen(key); for (const char *p = env; p < env + n; p += strlen(p) + 1) if (!strncmp(p, key, k)) return true; return false; }
static bool draws(int pid) {                                /* has a graphics card open */
	char p[64], q[330], l[64]; snprintf(p, 64, "/proc/%d/fd", pid); DIR *d = opendir(p); if (!d) return false; bool yes = false; struct dirent *e;
	while (!yes && (e = readdir(d))) { snprintf(q, 330, "%s/%s", p, e->d_name); int n = readlink(q, l, 63); if (n > 0) { l[n] = 0; yes = !strncmp(l, "/dev/nvidia", 11) || !strncmp(l, "/dev/dri/", 9); } }
	closedir(d); return yes;
}
static bool is_game(int pid) {                              /* started by Steam, Wine/Proton, Lutris, Heroic, GameMode or Minecraft, and it draws */
	static char b[262144]; char p[64]; int n; snprintf(p, 64, "/proc/%d/comm", pid); if (slurp(p, b, 64) <= 0) return false;
	if (!strncmp(b, "steam", 5) || !strncmp(b, "wineserver", 10) || !strncmp(b, "explorer.exe", 12)) return false;
	snprintf(p, 64, "/proc/%d/environ", pid); n = slurp(p, b, sizeof b); if (n <= 0) return false;
	if (!has(b, n, "SteamGameId=") && !has(b, n, "WINEPREFIX=") && !has(b, n, "LUTRIS_GAME_UUID=") && !has(b, n, "HEROIC_APP_NAME=") && !has(b, n, "GAMEMODERUNEXEC=") && !has(b, n, "INST_JAVA=") && !has(b, n, "NIVAL_GAME=")) return false;
	return has(b, n, "NIVAL_GAME=test") || draws(pid);
}
static bool times(const char *f, unsigned long long *used, unsigned long long *born) {
	char b[1024], *p; unsigned long long u, s; if (slurp(f, b, sizeof b) <= 0 || !(p = strrchr(b, ')'))) return false;
	if (sscanf(p + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %llu %llu %*d %*d %*d %*d %*d %*d %llu", &u, &s, born) != 3) return false;
	*used = u + s; return true;
}
static void hold(Thread *t, bool want) {                    /* only from "every core" to "fast ones" and back */
	cpu_set_t m; if (sched_getaffinity(t->tid, sizeof m, &m)) return;
	if (want && CPU_EQUAL(&m, &all)) t->held = !sched_setaffinity(t->tid, sizeof fast, &fast);
	else if (want) t->held = CPU_EQUAL(&m, &fast);
	else { if (CPU_EQUAL(&m, &fast)) sched_setaffinity(t->tid, sizeof all, &all); t->held = false; }
}
static float weight(int pid, int tid) {                     /* side jobs never count, however busy; the thread a frame waits for counts more */
	static const char *side[] = {"background", "compil", "download", "analysis", "mangohud"}, *lead[] = {"GameThread", "UnityMain", "MainThread", "Main Thread"};
	char p[80], b[32]; snprintf(p, 80, "/proc/%d/task/%d/comm", pid, tid); if (slurp(p, b, 32) <= 0) return 1; b[strcspn(b, "\n")] = 0;
	for (int i = 0; i < 5; i++) if (strcasestr(b, side[i])) return 0;
	for (int i = 0; i < 4; i++) if (!strcmp(b, lead[i])) return 1.5f;
	return 1;
}
static int order(const void *a, const void *b) { const Thread *x = *(Thread *const *)a, *y = *(Thread *const *)b; float p = x->rank * (x->held ? 1.3f : 1), q = y->rank * (y->held ? 1.3f : 1); return p < q ? 1 : p > q ? -1 : 0; }
static void tend(Game *g, double dt, bool letgo) {
	char p[80]; snprintf(p, 80, "/proc/%d/task", g->pid); DIR *d = opendir(p); struct dirent *e; static long hz; if (!hz) hz = sysconf(_SC_CLK_TCK);
	for (int i = 0; i < g->n; i++) g->t[i].seen = false;
	while (d && (e = readdir(d))) {
		int tid = atoi(e->d_name); unsigned long long used, born; if (tid <= 0) continue;
		snprintf(p, 80, "/proc/%d/task/%d/stat", g->pid, tid); if (!times(p, &used, &born)) continue;
		Thread *t = 0; for (int i = 0; i < g->n && !t; i++) if (g->t[i].tid == tid) t = &g->t[i];
		if (!t) { if (g->n == THREADS) continue; t = &g->t[g->n++]; *t = (Thread){.tid = tid, .used = used}; }
		else { float now = (used - t->used) * 100. / hz / dt; t->load = t->load ? t->load * .5f + now * .5f : now; t->used = used; }
		t->seen = true;
	}
	if (d) closedir(d);
	int n = 0; static Thread *by[THREADS]; for (int i = 0; i < g->n; i++) if (g->t[i].seen) g->t[n++] = g->t[i];
	g->n = n; g->total = 0; for (int i = 0; i < n; i++) { by[i] = &g->t[i]; g->total += g->t[i].load; g->t[i].rank = g->t[i].load < BUSY / 2 ? g->t[i].load : g->t[i].load * weight(g->pid, g->t[i].tid); }
	qsort(by, n, sizeof *by, order); int most = 0;
	for (int k = 1; k <= 2 && k <= cores && k <= n; k++) {   /* only threads that clearly stand out: with equal ones this would only make a crowd */
		float next = k < n ? by[k]->rank : 0; if (by[k - 1]->rank > 0 && by[k - 1]->load >= BUSY && by[k - 1]->rank >= next * (by[k - 1]->held ? 1.2f : 1.4f)) most = k;
	}
	for (int i = n - 1; i >= 0; i--) hold(by[i], !letgo && i < most);        /* a new thread inherits the place of the one that made it: freed here */
}
static void drop(int i) { free(game[i]); game[i] = 0; }
static void scan(void) {
	static double last; struct timespec c; clock_gettime(CLOCK_MONOTONIC, &c); double now = c.tv_sec + c.tv_nsec / 1e9, dt = now - last; last = now;
	static struct { int pid; unsigned long long used, born; bool seen; } old[4096]; static int count; static long hz; if (!hz) hz = sysconf(_SC_CLK_TCK);
	for (int i = 0; i < GAMES; i++) if (game[i]) game[i]->seen = false;
	for (int i = 0; i < count; i++) old[i].seen = false;
	Game *top = 0; for (int i = 0; i < GAMES; i++) if (game[i] && (!top || game[i]->total > top->total)) top = game[i];      /* one game at a time: the one that works hardest */
	DIR *d = opendir("/proc"); struct dirent *e; struct stat s; char p[64]; uid_t me = getuid();
	while (d && (e = readdir(d))) {
		int pid = atoi(e->d_name), at = -1; unsigned long long used, born; if (pid <= 0) continue;
		snprintf(p, 64, "/proc/%d", pid); if (stat(p, &s) || s.st_uid != me) continue;
		snprintf(p, 64, "/proc/%d/stat", pid); if (!times(p, &used, &born)) continue;
		for (int i = 0; i < GAMES; i++) if (game[i] && game[i]->pid == pid) { if (game[i]->born == born) { game[i]->seen = true; tend(game[i], dt, game[i] != top); } goto next; }
		for (int i = 0; i < count; i++) if (old[i].pid == pid) { at = i; break; }
		if (at < 0) { if (count == 4096) continue; at = count++; old[at].pid = pid; old[at].born = 0; }
		if (old[at].born == born && (used - old[at].used) * 100. / hz / dt >= BUSY && is_game(pid))      /* only busy programs are looked at closely */
			for (int i = 0; i < GAMES; i++) if (!game[i]) { if ((game[i] = calloc(1, sizeof(Game)))) { game[i]->pid = pid; game[i]->born = born; game[i]->seen = true; tend(game[i], dt, true); } break; }
		old[at].used = used; old[at].born = born; old[at].seen = true;
		next:;
	}
	if (d) closedir(d);
	int n = 0; for (int i = 0; i < count; i++) if (old[i].seen) old[n++] = old[i];
	count = n;
	for (int i = 0; i < GAMES; i++) if (game[i] && !game[i]->seen) drop(i);
}
int main(int argc, char **argv) {
	bool two = look();
	if (argc > 1 && !strcmp(argv[1], "--show")) {
		if (!two) { puts("All cores are alike: nothing to do."); return 0; }
		printf("Fast cores: %d, threads", cores); for (int i = 0; i < CPU_SETSIZE; i++) if (CPU_ISSET(i, &fast)) printf(" %d", i);
		puts(""); return 0;
	}
	if (!two) return 0;
	struct sigaction a = {.sa_handler = stop}; sigaction(SIGTERM, &a, 0); sigaction(SIGINT, &a, 0); sigaction(SIGHUP, &a, 0);
	while (!leave) { scan(); if (!leave) sleep(TICK); }
	for (int i = 0; i < GAMES; i++) if (game[i]) tend(game[i], 1, true);
	return 0;
}
