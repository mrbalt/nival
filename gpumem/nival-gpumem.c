/* nival-gpumem: NVIDIA's driver can hold a laptop card's memory below its rated speed while a game runs (RTX 4050: 5871 instead of
 * 8001 MHz, 5-10% fewer FPS). This asks for the rated speed while something 3D works on the charger, and lets go afterwards.
 * A card that is already at its power limit is different: there full memory speed takes watts away from the core and costs FPS (measured:
 * 90 instead of 100 FPS; even a softer lock, 7001 or more, cost 6%). Then the card's memory is left alone.
 * It never goes above the maker's own maximum. If /etc/nival-gpu.conf holds "UUID MHz" for exactly this card (measured on this PC,
 * at most 200), the core also gets that much more meanwhile. Did the PC go down during that? Then 50 MHz less next time. Only for tests: NIVAL_ROOT (a pretend system), NIVAL_TICK (ms), NIVAL_ROUNDS */
#define _GNU_SOURCE
#include <fcntl.h>
#include <glob.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

enum { BUSY = 40, HOT = 84, COOL = 78 };                      /* % of the card in use; C: too hot, and cool enough again */
static const char *R = ""; static volatile sig_atomic_t leave; static bool on, faster; static int more, mode;
static void stop(int s) { (void)s; leave = 1; }
static int num(const char *f) { char p[400], b[32]; snprintf(p, 400, "%s%s", R, f); int h = open(p, O_RDONLY | O_CLOEXEC); if (h < 0) return -1; int n = read(h, b, 31); close(h); if (n <= 0) return -1; b[n] = 0; return atoi(b); }
static bool charger(void) {                                   /* a PC without a battery counts as plugged in */
	glob_t g; char p[400]; int seen = 0, yes = 0; snprintf(p, 400, "%s/sys/class/power_supply/A*/online", R);
	if (!glob(p, 0, 0, &g)) for (size_t i = 0; i < g.gl_pathc; i++) { seen++; yes += num(g.gl_pathv[i] + strlen(R)) == 1; }
	globfree(&g); return !seen || yes;
}
static bool run(char **v, char **env, char *out, int size) {  /* runs a program; given up after 6 seconds */
	int p[2]; if (pipe2(p, O_CLOEXEC)) return false;
	pid_t c = fork(); if (c < 0) { close(p[0]); close(p[1]); return false; }
	if (!c) { int n = open("/dev/null", O_RDWR); dup2(p[1], 1); dup2(n, 0); dup2(n, 2); execve(v[0], v, env); _exit(127); }
	close(p[1]); char b[300]; int n = 0, k, st = 1; struct pollfd f = {p[0], POLLIN, 0};
	for (;;) { int r = poll(&f, 1, 6000); if (r <= 0) { kill(c, SIGKILL); break; } k = read(p[0], b + n, 299 - n); if (k <= 0) break; n += k; if (n >= 299) n = 0; }
	close(p[0]); waitpid(c, &st, 0); b[n] = 0; if (out) snprintf(out, size, "%s", b);
	return WIFEXITED(st) && !WEXITSTATUS(st);
}
static bool smi(char *a, char *out, int size) {
	char prog[400]; snprintf(prog, 400, "%s/usr/bin/nvidia-smi", R);
	return run((char *[]){prog, "--id=0", a, out ? "--format=csv,noheader,nounits" : 0, 0}, environ, out, size);
}
static bool text(const char *f, char *b, int size) { char p[400]; snprintf(p, 400, "%s%s", R, f); int h = open(p, O_RDONLY | O_CLOEXEC); if (h < 0) return false; int n = read(h, b, size - 1); close(h); b[n < 0 ? 0 : n] = 0; return n > 0; }
static void put(const char *f, const char *b) { char p[400]; snprintf(p, 400, "%s%s", R, f); int h = open(p, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644); if (h < 0) return; if (write(h, b, strlen(b)) < 0) {} fsync(h); close(h); }
static void gone(const char *f) { char p[400]; snprintf(p, 400, "%s%s", R, f); unlink(p); }
#define CONF "/etc/nival-gpu.conf"
#define TRYING "/var/lib/nival-gpu.trying"
static bool core(int mhz) {                                   /* through Nival Boost, which knows NVIDIA's library */
	char prog[400], a[40], out[200]; snprintf(prog, 400, "%s/usr/local/bin/nival-boost", R); snprintf(a, 40, "{\"core\": %d}", mhz);
	return run((char *[]){prog, "nvml", "set", a, 0}, (char *[]){"LD_PRELOAD=/lib/libgcompat.so.0", "LD_LIBRARY_PATH=/usr/lib/nival/nvidia", "NIVAL_NVML=1", "PATH=/usr/bin:/bin", 0}, out, 200) && strstr(out, "\"failed\": []");
}
static bool own(void) { char b[4000]; return text("/run/nival-boost/state.json", b, 4000) && strstr(b, "\"nvcore\""); }   /* set by hand in Boost: that wins */
static void ready(void) {                                     /* is there a number for exactly this card? */
	char b[200], id[100] = "", card[200]; more = 0;
	if (!text(CONF, b, 200) || sscanf(b, "%99s %d", id, &more) != 2 || strncmp(id, "GPU-", 4)) { more = 0; return; }
	if (more > 200) more = 200;
	char t[8]; if (text(TRYING, t, 8)) { more -= 50; if (more < 0) more = 0; snprintf(b, 200, "%s %d\n", id, more); put(CONF, b); gone(TRYING); }
	if (more <= 0 || !smi("--query-gpu=uuid", card, 200) || strncmp(card, id, strlen(id))) more = 0;
}
enum { FREE, FULL, LIMIT };                                   /* no game; memory at full speed; at the power limit: memory left alone */
static void full(int want, int mhz) {
	char a[64]; if (want == mode && !!want == on) return;
	mode = want;
	if (want == FULL) snprintf(a, 64, "--lock-memory-clocks=%d,%d", mhz, mhz); else strcpy(a, "--reset-memory-clocks");
	if (!want && faster) { if (!own()) core(0); faster = false; gone(TRYING); }
	if (smi(a, 0, 0) || !want) on = want != FREE;
	if (want && on && !faster && more > 0 && !own()) { put(TRYING, "1"); faster = core(more); if (!faster) gone(TRYING); }
}
int main(void) {
	if (geteuid()) R = getenv("NIVAL_ROOT") ?: "/nowhere";
	int tick = atoi(getenv("NIVAL_TICK") ?: "3000"), rounds = atoi(getenv("NIVAL_ROUNDS") ?: "0"), before = -1, quiet = 0, wait = 0, fails = 0; bool hot = false; char b[100];
	struct sigaction a = {.sa_handler = stop}; sigaction(SIGTERM, &a, 0); sigaction(SIGINT, &a, 0);
	smi("--reset-memory-clocks", 0, 0); ready(); if (more > 0 && !own()) core(0);     /* left over from one that was killed */
	while (!leave) {
		int users = num("/sys/module/nvidia/refcnt"), use, max, temp, now, top; float heat; char cap[20];     /* the temperature comes with decimals */
		if (users <= 2 || !charger()) { full(FREE, 0); before = -1; }        /* nobody uses the card, or on battery: do not even ask it */
		else if (on || users != before || ++wait >= 10) {       /* asked at once when a program comes or goes, otherwise every 30 s */
			wait = 0;
			if (smi("--query-gpu=utilization.gpu,clocks.max.mem,temperature.gpu,clocks.gr,clocks.max.gr,clocks_throttle_reasons.sw_power_cap", b, 100) && (*cap = 0, sscanf(b, "%d, %d, %f, %d, %d, %19[^\n]", &use, &max, &heat, &now, &top, cap)) >= 5 && max > 0) {
				temp = heat; if (now * 2 < top) use = 0;                            /* busy at a low speed: a light game, which needs none of this */
				fails = 0; hot = temp >= HOT || (hot && temp > COOL);
				if (hot) { full(FREE, 0); before = -1; }
				else if (use >= BUSY) {                              /* once at the limit, it stays so for this game: no switching to and fro */
					quiet = 0; before = -1; full(mode == LIMIT || !strcmp(cap, "Active") ? LIMIT : FULL, max);
				}
				else if (on) { if (++quiet >= 4) { full(FREE, 0); quiet = 0; } }       /* a loading screen is not the end of a game */
				else if (users == before || ++quiet >= 5) { before = users; quiet = 0; }  /* a new program may take a while to begin */
			} else { full(FREE, 0); if (++fails >= 5) return 0; }           /* a card that cannot do this: stop for good */
		}
		if (rounds && !--rounds) break;
		if (!leave) usleep(tick * 1000);
	}
	full(FREE, 0); return 0;
}
