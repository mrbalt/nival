// Nival's own memory and text functions for musl. musl keeps these small and simple; on a CPU with AVX2 these are faster.
// Loaded in front of musl. On a CPU without AVX2 every call goes to the plain versions below.
#include <immintrin.h>
#include <stddef.h>
#include <stdint.h>
#define V __attribute__((target("avx2,bmi,bmi2")))
#define PUB __attribute__((visibility("default")))
#define L(p) _mm256_loadu_si256((const __m256i *)(p))
#define S(p, v) _mm256_storeu_si256((__m256i *)(p), v)
#define L16(p) _mm_loadu_si128((const __m128i *)(p))
#define S16(p, v) _mm_storeu_si128((__m128i *)(p), v)
typedef uint64_t u64 __attribute__((may_alias, aligned(1))); typedef uint32_t u32 __attribute__((may_alias, aligned(1))); typedef uint16_t u16 __attribute__((may_alias, aligned(1)));
static int level;                                 // 0 not asked yet, 1 plain, 2 AVX2
static __attribute__((noinline, cold)) int ask(void) { __builtin_cpu_init(); return level = __builtin_cpu_supports("avx2") && __builtin_cpu_supports("bmi2") ? 2 : 1; }
#define FAST __builtin_expect((level ? level : ask()) == 2, 1)

// both ends are read before anything is written, so this also works when the two places overlap
static V inline __attribute__((always_inline)) void *move(void *d0, const void *s0, size_t n) {
    char *d = d0; const char *s = s0;
    if (n <= 16) {
        if (n >= 8) { uint64_t a = *(u64 *)s, b = *(u64 *)(s + n - 8); *(u64 *)d = a; *(u64 *)(d + n - 8) = b; }
        else if (n >= 4) { uint32_t a = *(u32 *)s, b = *(u32 *)(s + n - 4); *(u32 *)d = a; *(u32 *)(d + n - 4) = b; }
        else if (n >= 2) { uint16_t a = *(u16 *)s, b = *(u16 *)(s + n - 2); *(u16 *)d = a; *(u16 *)(d + n - 2) = b; }
        else if (n) *d = *s;
        return d0;
    }
    if (n <= 32) { __m128i a = L16(s), b = L16(s + n - 16); S16(d, a); S16(d + n - 16, b); return d0; }
    if (n <= 64) { __m256i a = L(s), b = L(s + n - 32); S(d, a); S(d + n - 32, b); return d0; }
    if (n <= 128) { __m256i a = L(s), b = L(s + 32), c = L(s + n - 64), e = L(s + n - 32); S(d, a); S(d + 32, b); S(d + n - 64, c); S(d + n - 32, e); return d0; }
    __m256i h = L(s), t0 = L(s + n - 128), t1 = L(s + n - 96), t2 = L(s + n - 64), t3 = L(s + n - 32);
    if ((uintptr_t)d - (uintptr_t)s >= n) {          // forwards
        char *end = d + n; size_t k = 32 - ((uintptr_t)d & 31); char *p = d + k; const char *q = s + k;
        while (p < end - 128) { __m256i a = L(q), b = L(q + 32), c = L(q + 64), e = L(q + 96); _mm256_store_si256((__m256i *)p, a); _mm256_store_si256((__m256i *)(p + 32), b); _mm256_store_si256((__m256i *)(p + 64), c); _mm256_store_si256((__m256i *)(p + 96), e); p += 128; q += 128; }
        S(end - 128, t0); S(end - 96, t1); S(end - 64, t2); S(end - 32, t3); S(d, h); return d0;
    }
    __m256i h1 = L(s + 32), h2 = L(s + 64), h3 = L(s + 96); size_t k = n & ~(size_t)127; if (k == n) k -= 128;    // backwards
    char *p = d + n; const char *q = s + n;
    while (p - d > 128) { __m256i a = L(q - 32), b = L(q - 64), c = L(q - 96), e = L(q - 128); S(p - 32, a); S(p - 64, b); S(p - 96, c); S(p - 128, e); p -= 128; q -= 128; }
    S(d, h); S(d + 32, h1); S(d + 64, h2); S(d + 96, h3); return d0;
}
static void *plain_move(void *d0, const void *s0, size_t n) {
    void *d = d0; const void *s = s0;
    if ((uintptr_t)d - (uintptr_t)s >= n) __asm__ volatile("rep movsb" : "+D"(d), "+S"(s), "+c"(n) :: "memory");
    else { d = (char *)d + n - 1; s = (const char *)s + n - 1; __asm__ volatile("std; rep movsb; cld" : "+D"(d), "+S"(s), "+c"(n) :: "memory"); }
    return d0;
}
static V void *fast_move(void *d, const void *s, size_t n) { return move(d, s, n); }
PUB void *memcpy(void *restrict d, const void *restrict s, size_t n) { return FAST ? fast_move(d, s, n) : plain_move(d, s, n); }
PUB void *memmove(void *d, const void *s, size_t n) { return FAST ? fast_move(d, s, n) : plain_move(d, s, n); }

static V void *fast_set(void *d0, int c, size_t n) {
    char *d = d0;
    if (n < 16) { uint64_t v = (unsigned char)c * 0x0101010101010101ull; if (n >= 8) { *(u64 *)d = v; *(u64 *)(d + n - 8) = v; } else if (n >= 4) { *(u32 *)d = v; *(u32 *)(d + n - 4) = v; } else if (n >= 2) { *(u16 *)d = v; *(u16 *)(d + n - 2) = v; } else if (n) *d = c; return d0; }
    __m256i v = _mm256_set1_epi8((char)c);
    if (n <= 32) { S16(d, _mm256_castsi256_si128(v)); S16(d + n - 16, _mm256_castsi256_si128(v)); return d0; }
    S(d, v); S(d + n - 32, v); if (n <= 64) return d0;
    S(d + 32, v); S(d + n - 64, v); if (n <= 128) return d0;
    char *e = d + n, *p = (char *)(((uintptr_t)d + 32) & ~(uintptr_t)31);
    if (n >= 1 << 16) { size_t k = e - p; void *q = p; __asm__ volatile("rep stosb" : "+D"(q), "+c"(k) : "a"(c) : "memory"); return d0; }
    for (; p < e - 128; p += 128) { _mm256_store_si256((__m256i *)p, v); _mm256_store_si256((__m256i *)(p + 32), v); _mm256_store_si256((__m256i *)(p + 64), v); _mm256_store_si256((__m256i *)(p + 96), v); }
    S(e - 128, v); S(e - 96, v); S(e - 64, v); return d0;
}
PUB void *memset(void *d, int c, size_t n) { if (FAST) return fast_set(d, c, n); void *p = d; __asm__ volatile("rep stosb" : "+D"(p), "+c"(n) : "a"(c) : "memory"); return d; }

static V int fast_cmp(const void *a0, const void *b0, size_t n) {
    const unsigned char *a = a0, *b = b0;
    if (n >= 32) {
        size_t i = 0; unsigned m;
        for (; i + 128 <= n; i += 128) {
            __m256i x = _mm256_and_si256(_mm256_and_si256(_mm256_cmpeq_epi8(L(a + i), L(b + i)), _mm256_cmpeq_epi8(L(a + i + 32), L(b + i + 32))), _mm256_and_si256(_mm256_cmpeq_epi8(L(a + i + 64), L(b + i + 64)), _mm256_cmpeq_epi8(L(a + i + 96), L(b + i + 96))));
            if ((unsigned)_mm256_movemask_epi8(x) != ~0u) break;
        }
        for (; i + 32 <= n; i += 32) if ((m = ~(unsigned)_mm256_movemask_epi8(_mm256_cmpeq_epi8(L(a + i), L(b + i))))) { i += __builtin_ctz(m); return a[i] - b[i]; }
        if (i == n) return 0;
        i = n - 32; if ((m = ~(unsigned)_mm256_movemask_epi8(_mm256_cmpeq_epi8(L(a + i), L(b + i))))) { i += __builtin_ctz(m); return a[i] - b[i]; } return 0;
    }
    if (n >= 8) {
        for (size_t i = 0;;) { uint64_t x = *(u64 *)(a + i), y = *(u64 *)(b + i); if (x != y) { x = __builtin_bswap64(x); y = __builtin_bswap64(y); return x < y ? -1 : 1; } if (i + 8 == n) return 0; i += 8; if (i + 8 > n) i = n - 8; }
    }
    for (size_t i = 0; i < n; i++) if (a[i] != b[i]) return a[i] - b[i];
    return 0;
}
PUB int memcmp(const void *a, const void *b, size_t n) { if (FAST) return fast_cmp(a, b, n); const unsigned char *x = a, *y = b; for (; n && *x == *y; n--, x++, y++) __asm__ volatile(""); return n ? *x - *y : 0; }
PUB int bcmp(const void *a, const void *b, size_t n) { return memcmp(a, b, n); }

// text: whole aligned blocks never cross into memory that is not there
static V size_t fast_len(const char *s) {
    const __m256i z = _mm256_setzero_si256(); const char *p = (const char *)((uintptr_t)s & ~(uintptr_t)31);
    unsigned m = (unsigned)_mm256_movemask_epi8(_mm256_cmpeq_epi8(_mm256_load_si256((const __m256i *)p), z)) >> (s - p); if (m) return __builtin_ctz(m);
    for (;;) { p += 32; m = _mm256_movemask_epi8(_mm256_cmpeq_epi8(_mm256_load_si256((const __m256i *)p), z)); if (m) return p - s + __builtin_ctz(m); }
}
PUB size_t strlen(const char *s) { if (FAST) return fast_len(s); const char *p = s; while (*p) { p++; __asm__ volatile(""); } return p - s; }
static V void *fast_chr(const void *s0, int c, size_t n) {
    if (!n) return 0;
    const char *s = s0, *p = (const char *)((uintptr_t)s & ~(uintptr_t)31); const __m256i v = _mm256_set1_epi8((char)c); size_t skip = s - p;
    unsigned m = (unsigned)_mm256_movemask_epi8(_mm256_cmpeq_epi8(_mm256_load_si256((const __m256i *)p), v)) >> skip;
    if (m) { size_t i = __builtin_ctz(m); return i < n ? (void *)(s + i) : 0; }
    size_t done = 32 - skip;
    while (done < n) { p += 32; m = _mm256_movemask_epi8(_mm256_cmpeq_epi8(_mm256_load_si256((const __m256i *)p), v)); if (m) { size_t i = done + __builtin_ctz(m); return i < n ? (void *)(s + i) : 0; } done += 32; }
    return 0;
}
PUB void *memchr(const void *s, int c, size_t n) { if (FAST) return fast_chr(s, c, n); const unsigned char *p = s; for (; n; n--, p++) if (*p == (unsigned char)c) return (void *)p; return 0; }

// sorting: musl moves every element through a small copy loop; this moves whole words and splits by the middle value (heap sort if that goes badly)
typedef int (*Cmp)(const void *, const void *, void *);
static int two(const void *a, const void *b, void *f) { return ((int (*)(const void *, const void *))f)(a, b); }
static inline __attribute__((always_inline)) void swap(char *a, char *b, size_t w) {
    if (w == 8) { uint64_t t = *(u64 *)a; *(u64 *)a = *(u64 *)b; *(u64 *)b = t; return; }
    if (w == 4) { uint32_t t = *(u32 *)a; *(u32 *)a = *(u32 *)b; *(u32 *)b = t; return; }
    for (; w >= 8; w -= 8, a += 8, b += 8) { uint64_t t = *(u64 *)a; *(u64 *)a = *(u64 *)b; *(u64 *)b = t; }
    for (; w; w--, a++, b++) { char t = *a; *a = *b; *b = t; }
}
static inline __attribute__((always_inline)) void sort(char *v, size_t n, size_t w, Cmp c, void *x) {
    struct { char *v; size_t n; int deep; } todo[130]; int top = 0, deep = 2 * (64 - __builtin_clzll(n | 1));
    for (;;) {
        while (n > 12) {
            if (!deep--) {                        // heap sort
                for (size_t i = n / 2; i--;) for (size_t r = i, k; (k = 2 * r + 1) < n; r = k) { if (k + 1 < n && c(v + k * w, v + (k + 1) * w, x) < 0) k++; if (c(v + r * w, v + k * w, x) >= 0) break; swap(v + r * w, v + k * w, w); }
                for (size_t m = n; --m;) { swap(v, v + m * w, w); for (size_t r = 0, k; (k = 2 * r + 1) < m; r = k) { if (k + 1 < m && c(v + k * w, v + (k + 1) * w, x) < 0) k++; if (c(v + r * w, v + k * w, x) >= 0) break; swap(v + r * w, v + k * w, w); } }
                n = 0; break;
            }
            char *lo = v, *hi = v + (n - 1) * w, *mid = v + n / 2 * w;
            if (n > 200) { size_t s = n / 8 * w; char *q[3] = {lo + s, mid, hi - s}; for (int i = 0; i < 3; i++) { char *a = q[i] - w, *b = q[i], *e = q[i] + w; if (c(a, b, x) > 0) swap(a, b, w); if (c(b, e, x) > 0) { swap(b, e, w); if (c(a, b, x) > 0) swap(a, b, w); } } if (c(q[0], q[1], x) > 0) swap(q[0], q[1], w); if (c(q[1], q[2], x) > 0) { swap(q[1], q[2], w); if (c(q[0], q[1], x) > 0) swap(q[0], q[1], w); } }
            else { if (c(lo, mid, x) > 0) swap(lo, mid, w); if (c(mid, hi, x) > 0) { swap(mid, hi, w); if (c(lo, mid, x) > 0) swap(lo, mid, w); } }
            swap(lo, mid, w); char *i = lo, *j = hi + w;       // the middle value waits at the front
            for (;;) { do i += w; while (i <= hi && c(i, lo, x) < 0); do j -= w; while (j > lo && c(j, lo, x) > 0); if (i >= j) break; swap(i, j, w); }
            swap(lo, j, w); size_t left = (j - lo) / w, right = n - left - 1; char *rv = j + w;
            if (left < right) { todo[top].v = rv; todo[top].n = right; todo[top++].deep = deep; n = left; } else { todo[top].v = v; todo[top].n = left; todo[top++].deep = deep; v = rv; n = right; }
        }
        for (size_t i = 1; i < n; i++) for (char *p = v + i * w; p > v && c(p - w, p, x) > 0; p -= w) swap(p - w, p, w);
        if (!top--) return;
        v = todo[top].v; n = todo[top].n; deep = todo[top].deep;
    }
}
static void sort_any(void *v, size_t n, size_t w, Cmp c, void *x) { if (n < 2 || !w) return; if (w == 8) sort(v, n, 8, c, x); else if (w == 4) sort(v, n, 4, c, x); else if (w == 16) sort(v, n, 16, c, x); else sort(v, n, w, c, x); }
PUB void qsort(void *v, size_t n, size_t w, int (*c)(const void *, const void *)) { sort_any(v, n, w, two, (void *)c); }
PUB void qsort_r(void *v, size_t n, size_t w, Cmp c, void *x) { sort_any(v, n, w, c, x); }
