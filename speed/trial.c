/* One program for both systems (static, so it brings its own C library): it measures the processor and the kernel.
 * vs TEST SECONDS  prints one number. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static double span;
static volatile uint64_t sink;                  /* results go here, so the compiler cannot skip the work */

/* ---- processor only: must come out equal on both systems */
static uint64_t mix(uint64_t s, int n) { double f = 1; for (int i = 0; i < n; i++) { s ^= s << 13; s ^= s >> 7; s ^= s << 17; f = f * 0.999999 + (s & 7) * 1e-6; } return s ^ (uint64_t)(f * 1e6); }
static void *spin(void *out) { uint64_t s = 88172645463325252ull; double n = 0, end = now() + span; while (now() < end) { s = mix(s, 20000) | 1; n += 0.02; } sink = s; *(double *)out = n; return 0; }
static double cpu(int threads) {
	pthread_t t[512]; double got[512], sum = 0, a = now();
	for (int i = 0; i < threads; i++) pthread_create(&t[i], 0, spin, &got[i]);
	for (int i = 0; i < threads; i++) { pthread_join(t[i], 0); sum += got[i]; }
	return sum / (now() - a);
}

/* ---- kernel */
static double pipes(void) {
	int a[2], b[2]; char c = 0; if (pipe(a) || pipe(b)) exit(1);
	pid_t p = fork(); if (!p) { prctl(PR_SET_PDEATHSIG, SIGKILL); while (read(a[0], &c, 1) == 1) if (write(b[1], &c, 1) != 1) break; _exit(0); }
	double s = now(), n = 0; while (now() - s < span) for (int i = 0; i < 100; i++, n++) if (write(a[1], &c, 1) != 1 || read(b[0], &c, 1) != 1) exit(1);
	s = now() - s; kill(p, SIGKILL); waitpid(p, 0, 0); return n / s / 1000;
}
static double launch(void) {
	double s = now(), n = 0;
	while (now() - s < span) { pid_t p = vfork(); if (!p) { execl("/proc/self/exe", "vs", "nothing", (char *)0); _exit(1); } int st; waitpid(p, &st, 0); if (st) exit(1); n++; }
	return n / (now() - s);
}
static double faults(void) {
	size_t size = 256u << 20; double s = now(), n = 0;
	while (now() - s < span) { char *m = mmap(0, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); if (m == MAP_FAILED) exit(1); for (size_t i = 0; i < size; i += 4096) m[i] = 1; munmap(m, size); n += 0.25; }
	return n / (now() - s);
}
static double calls(void) { double s = now(), n = 0; while (now() - s < span) { for (int i = 0; i < 1000; i++) syscall(SYS_getppid); n += 0.001; } return n / (now() - s); }
static double files(const char *dir) {
	char f[300]; double s = now(), n = 0;
	while (now() - s < span) for (int i = 0; i < 100; i++, n++) { snprintf(f, 300, "%s/f%d", dir, i); int d = open(f, O_CREAT | O_RDWR | O_CLOEXEC, 0600); if (d < 0 || write(d, f, 200) != 200) exit(1); close(d); struct stat st; stat(f, &st); unlink(f); }
	return n / (now() - s) / 1000;
}
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER; static long shared; static volatile int over;
static void *fight(void *x) { (void)x; while (!over) { pthread_mutex_lock(&lock); shared++; pthread_mutex_unlock(&lock); for (volatile int i = 0; i < 50; i++) ; } return 0; }
static double locks(void) { pthread_t t[8]; double s = now(); for (int i = 0; i < 8; i++) pthread_create(&t[i], 0, fight, 0); usleep(span * 1e6); over = 1; for (int i = 0; i < 8; i++) pthread_join(t[i], 0); return shared / (now() - s) / 1e6; }

/* ---- a pretend 144 Hz game while the PC is busy: 3 ms of work every 6.94 ms */
static int cmp(const void *a, const void *b) { double d = *(const double *)a - *(const double *)b; return d < 0 ? -1 : d > 0; }
static void game(int hogs) {
	double best = 1e9; uint64_t s = 1234567; for (int i = 0; i < 200; i++) { double t = now(); s = mix(s, 100000) | 1; sink = s; t = now() - t; if (t < best) best = t; }
	int work = 100000 * 0.003 / best, frames = span * 144, late = 0; pid_t p[1024];
	for (int i = 0; i < hogs; i++) if (!(p[i] = fork())) { prctl(PR_SET_PDEATHSIG, SIGKILL); setsid(); setpriority(PRIO_PROCESS, 0, 0); uint64_t h = i + 1; for (;;) sink = h = mix(h, 1000000) | 1; }
	usleep(700000);
	double *took = malloc(frames * sizeof *took), step = 1.0 / 144, due = now() + step;
	for (int i = 0; i < frames; i++, due += step) {
		double start = due - step, wait = start - now(); if (wait > 0) { struct timespec t = {0, wait * 1e9}; nanosleep(&t, 0); }
		sink = s = mix(s, work) | 1; double e = now(); took[i] = (e - start) * 1000; if (e > due) { late++; due = e; }
	}
	for (int i = 0; i < hogs; i++) kill(p[i], SIGKILL);
	for (int i = 0; i < hogs; i++) waitpid(p[i], 0, 0);
	qsort(took, frames, sizeof *took, cmp); printf("%.3f %.3f\n", took[frames * 99 / 100], 100.0 * late / frames);
}

int main(int c, char **v) {
	if (c > 1 && !strcmp(v[1], "nothing")) return 0;
	if (c < 3) return 64;
	span = atof(v[2]); int cores = sysconf(_SC_NPROCESSORS_ONLN); if (cores > 512) cores = 512; double r;
	if (!strcmp(v[1], "cpu1")) r = cpu(1); else if (!strcmp(v[1], "cpuall")) r = cpu(cores); else if (!strcmp(v[1], "pipes")) r = pipes();
	else if (!strcmp(v[1], "launch")) r = launch(); else if (!strcmp(v[1], "faults")) r = faults(); else if (!strcmp(v[1], "calls")) r = calls();
	else if (!strcmp(v[1], "files") && c > 3) r = files(v[3]); else if (!strcmp(v[1], "locks")) r = locks();
	else if (!strcmp(v[1], "game")) { game(cores * 2); return 0; } else return 64;
	printf("%.4f\n", r); return 0;
}
