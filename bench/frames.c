/* A pretend game: fixed work every 1/60 s. Counts frames that finish late.
 * frames calibrate          prints the work amount that takes about 6 ms
 * frames WORK SECONDS       prints: late% median_ms worst1%_ms */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
static volatile double sink;
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static volatile double seed = 1;      /* volatile in and out: the loop cannot be skipped or moved */
__attribute__((noinline)) static void work(long n) { double x = seed; for (long i = 0; i < n; i++) x = x * 0.999999 + 0.000001; sink = x; }
static int cmp(const void *a, const void *b) { double d = *(const double *)a - *(const double *)b; return d < 0 ? -1 : d > 0; }
int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "calibrate")) {
        double best = 1e9;
        for (int i = 0; i < 100; i++) { double t = now(); work(1000000); t = now() - t; if (t < best) best = t; }
        printf("%ld\n", (long)(1000000 * 0.006 / best));
        return 0;
    }
    if (argc < 3) return 64;
    long n = atol(argv[1]);
    int frames = atoi(argv[2]) * 60, late = 0;
    if (frames < 60 || frames > 36000) return 64;
    double *took = malloc(frames * sizeof *took), due = now();
    for (int i = 0; i < frames; i++) {
        due += 1.0 / 60;
        double wait = due - 1.0 / 60 - now();
        if (wait > 0) { struct timespec s = {0, (long)(wait * 1e9)}; nanosleep(&s, 0); }
        work(n);
        double end = now();
        took[i] = (end - (due - 1.0 / 60)) * 1000;       /* from when the frame should have started */
        if (end > due) { late++; due = end; }
    }
    qsort(took, frames, sizeof *took, cmp);
    printf("%.1f %.1f %.1f\n", 100.0 * late / frames, took[frames / 2], took[frames * 99 / 100]);
    return 0;
}
