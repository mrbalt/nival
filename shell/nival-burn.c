/* nival-burn SECONDS: keep every processor thread doing heavy vector maths, print millions of operations per second.
 * Build: gcc -O2 -pthread -o nival-burn nival-burn.c */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

static volatile int stop;
static volatile float sink;

static double now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

typedef float v8 __attribute__((vector_size(32)));
typedef float v16 __attribute__((vector_size(64)));

/* ten independent chains of multiply-add keep every vector unit busy; values settle near 1, never overflow */
#define BODY(V, WIDE, CHAINS)                                                                         \
    V a[CHAINS], mul = {0}, add = {0};                                                                \
    for (int k = 0; k < WIDE; k++) mul[k] = 0.999f, add[k] = 0.001f;                                  \
    for (int i = 0; i < CHAINS; i++)                                                                  \
        for (int k = 0; k < WIDE; k++) a[i][k] = 0.5f + 0.01f * (i + k);                              \
    uint64_t rounds = 0;                                                                              \
    while (!stop) {                                                                                   \
        for (int n = 0; n < 2000; n++)                                                                \
            for (int i = 0; i < CHAINS; i++) a[i] = a[i] * mul + add;                                 \
        rounds++;                                                                                     \
    }                                                                                                 \
    float total = 0;                                                                                  \
    for (int i = 0; i < CHAINS; i++)                                                                  \
        for (int k = 0; k < WIDE; k++) total += a[i][k];                                              \
    sink = total;                                                                                     \
    return (void *)(uintptr_t)(rounds * CHAINS * WIDE);    /* multiply-adds, in thousands of 2000 */

#if defined(__x86_64__)
__attribute__((target("avx512f"), optimize("unroll-loops"))) static void *wider(void *arg) { (void)arg; BODY(v16, 16, 24) }
__attribute__((target("avx2,fma"), optimize("unroll-loops"))) static void *heavy(void *arg) { (void)arg; BODY(v8, 8, 10) }
#endif
__attribute__((optimize("unroll-loops"))) static void *plain(void *arg) { (void)arg; BODY(v8, 8, 10) }

int main(int argc, char **argv) {
    double seconds = argc > 1 ? atof(argv[1]) : 10;
    if (!(seconds > 0 && seconds <= 120)) return 64;      /* never runs on for long */
    long threads = sysconf(_SC_NPROCESSORS_ONLN);
    if (threads < 1) threads = 1;
    if (threads > 512) threads = 512;
    void *(*work)(void *) = plain;
#if defined(__x86_64__)
    if (__builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma")) work = heavy;
    if (__builtin_cpu_supports("avx512f")) work = wider;
#endif
    pthread_t id[512];
    long started = 0;
    double begin = now();
    while (started < threads && !pthread_create(&id[started], NULL, work, NULL)) started++;
    pid_t parent = getppid();
    while (now() - begin < seconds && getppid() == parent) usleep(50000);      /* stop if the app goes away */
    stop = 1;
    uint64_t total = 0;
    for (long i = 0; i < started; i++) {
        void *r;
        pthread_join(id[i], &r);
        total += (uintptr_t)r;
    }
    printf("%.0f\n", total * 2000.0 * 2 / (now() - begin) / 1e6);
    return 0;
}
