/* many threads allocating and freeing mixed sizes, like a game or browser; prints seconds */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
static void *work(void *a) {
    unsigned s = (unsigned)(size_t)a * 2654435761u + 1;
    void *keep[512] = {0};
    for (int i = 0; i < 400000; i++) {
        s = s * 1103515245u + 12345u;
        int slot = (s >> 8) & 511;
        size_t n = 16 + ((s >> 17) % ((s & 63) ? 512 : 65536));
        free(keep[slot]);
        keep[slot] = malloc(n);
        memset(keep[slot], 1, n < 64 ? n : 64);
    }
    for (int i = 0; i < 512; i++) free(keep[i]);
    return 0;
}
int main(int argc, char **argv) {
    int n = argc > 1 ? atoi(argv[1]) : 4;
    pthread_t t[64];
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    for (int i = 0; i < n; i++) pthread_create(&t[i], 0, work, (void *)(size_t)i);
    for (int i = 0; i < n; i++) pthread_join(t[i], 0);
    clock_gettime(CLOCK_MONOTONIC, &b);
    printf("%.3f\n", b.tv_sec - a.tv_sec + (b.tv_nsec - a.tv_nsec) / 1e9);
    return 0;
}
