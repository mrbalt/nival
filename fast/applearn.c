// nival-applearn: remembers which parts of which files your apps use, and loads them quietly after login, so the first start is as fast as the second.
//   nival-applearn            learn and warm in the background     nival-applearn learn PID    remember a running program now
//   nival-applearn now        load everything remembered now       nival-applearn list         what is remembered
// It only fills memory nobody uses; Linux takes it back the moment a program wants it.
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fiemap.h>
#include <linux/fs.h>
#include <limits.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#define GAP 16                                    // pages; a hole this small costs less to read than to skip
#define APPS 40
typedef struct { char *path; uint32_t from, len; uint64_t disk; } Part;
typedef struct { Part *p; size_t n, room; } Parts;
static char dir[PATH_MAX]; static volatile sig_atomic_t done;
static void stop(int s) { (void)s; done = 1; }
static void add(Parts *l, const char *path, uint32_t from, uint32_t len) {
    if (l->n == l->room) { l->room = l->room ? l->room * 2 : 256; l->p = realloc(l->p, l->room * sizeof *l->p); if (!l->p) exit(1); }
    l->p[l->n++] = (Part){strdup(path), from, len, 0};
}
static void clear(Parts *l) { for (size_t i = 0; i < l->n; i++) free(l->p[i].path); free(l->p); *l = (Parts){0}; }
static int by_file(const void *a, const void *b) { const Part *x = a, *y = b; int c = strcmp(x->path, y->path); return c ? c : x->from < y->from ? -1 : x->from > y->from; }
static int by_disk(const void *a, const void *b) { const Part *x = a, *y = b; return x->disk < y->disk ? -1 : x->disk > y->disk; }
static void tidy(Parts *l) {
    if (!l->n) return;
    qsort(l->p, l->n, sizeof *l->p, by_file); size_t w = 0;
    for (size_t i = 1; i < l->n; i++) {
        Part *a = &l->p[w], *b = &l->p[i];
        if (!strcmp(a->path, b->path) && b->from <= a->from + a->len + GAP) { uint32_t e = b->from + b->len; if (e > a->from + a->len) a->len = e - a->from; free(b->path); }
        else l->p[++w] = *b;
    }
    l->n = w + 1;
}
static void slurp(const char *f, char *b, size_t n) { int d = open(f, O_RDONLY | O_CLOEXEC); ssize_t r = d < 0 ? 0 : read(d, b, n - 1); if (d >= 0) close(d); b[r > 0 ? r : 0] = 0; }

// a program in a Flatpak box sees other folders than we do: find the same file from outside
typedef struct { char *at, *root; char dev[24]; } Mount; typedef struct { Mount *m; int n; } Mounts;
static Mounts mounts(const char *f) {
    Mounts l = {0}; FILE *h = fopen(f, "re"); char *line = 0; size_t z = 0; if (!h) return l;
    while (getline(&line, &z, h) > 0) { char dev[24], root[PATH_MAX], at[PATH_MAX]; if (sscanf(line, "%*s %*s %23s %4095s %4095s", dev, root, at) != 3) continue; l.m = realloc(l.m, (l.n + 1) * sizeof *l.m); if (!l.m) exit(1); l.m[l.n].at = strdup(at); l.m[l.n].root = strdup(root); strcpy(l.m[l.n++].dev, dev); }
    free(line); fclose(h); return l;
}
static void forget(Mounts *l) { for (int i = 0; i < l->n; i++) free(l->m[i].at), free(l->m[i].root); free(l->m); }
static const char *below(const char *p, const char *top) { size_t n = strlen(top); if (n == 1) return p; return !strncmp(p, top, n) && (p[n] == '/' || !p[n]) ? p + n : 0; }
static int outside(Mounts *box, Mounts *us, const char *path, unsigned long ino, char *out) {
    struct stat s; if (!stat(path, &s) && s.st_ino == ino) { snprintf(out, PATH_MAX, "%s", path); return 1; }
    Mount *best = 0; const char *rest = 0; for (int i = 0; i < box->n; i++) { const char *r = below(path, box->m[i].at); if (r && (!best || strlen(box->m[i].at) >= strlen(best->at))) best = &box->m[i], rest = r; }
    if (!best) return 0;
    char full[PATH_MAX * 2]; snprintf(full, sizeof full, "%s%s", strcmp(best->root, "/") ? best->root : "", rest);
    for (int i = 0; i < us->n; i++) { const char *r; if (strcmp(us->m[i].dev, best->dev) || !(r = below(full, us->m[i].root))) continue; if (snprintf(out, PATH_MAX, "%s%s", strcmp(us->m[i].at, "/") ? us->m[i].at : "", r) < PATH_MAX && !stat(out, &s) && s.st_ino == ino) return 1; }
    return 0;
}

static int learn(int pid, char *name) {           // which pages of its files does this program really have in use?
    char f[64], *line = 0; size_t z = 0; Parts l = {0};
    snprintf(f, sizeof f, "/proc/%d/comm", pid); slurp(f, name, 64); name[strcspn(name, "\n")] = 0; for (char *c = name; *c; c++) if (!isalnum((unsigned char)*c) && !strchr("-_.", *c)) *c = '_';
    if (!*name || *name == '.') return 0;
    snprintf(f, sizeof f, "/proc/%d/maps", pid); FILE *m = fopen(f, "re"); snprintf(f, sizeof f, "/proc/%d/pagemap", pid); int pm = open(f, O_RDONLY | O_CLOEXEC); if (!m || pm < 0) { if (m) fclose(m); if (pm >= 0) close(pm); return 0; }
    snprintf(f, sizeof f, "/proc/%d/mountinfo", pid); Mounts box = mounts(f), us = mounts("/proc/self/mountinfo"); static uint64_t bits[4096]; uint64_t total = 0;
    while (getline(&line, &z, m) > 0) {
        unsigned long a, b, off, ino; char perm[8], out[PATH_MAX]; int at = 0; if (sscanf(line, "%lx-%lx %7s %lx %*s %lu %n", &a, &b, perm, &off, &ino, &at) < 5 || !ino || line[at] != '/') continue;
        line[strcspn(line, "\n")] = 0; const char *p = line + at; if (strstr(p, " (deleted)") || !strncmp(p, "/dev/", 5) || !strncmp(p, "/memfd", 6) || !strncmp(p, "/tmp/", 5) || !strncmp(p, "/run/", 5) || !outside(&box, &us, p, ino, out)) continue;
        struct stat s; if (stat(out, &s) || !S_ISREG(s.st_mode)) continue; uint64_t pages = ((uint64_t)s.st_size + 4095) / 4096;
        for (unsigned long va = a; va < b;) {
            size_t want = (b - va) / 4096; if (want > 4096) want = 4096; ssize_t got = pread(pm, bits, want * 8, va / 4096 * 8); if (got <= 0) break;
            for (ssize_t i = 0; i < got / 8;) { if (!(bits[i] >> 61 & 5)) { i++; continue; } ssize_t j = i; while (j < got / 8 && bits[j] >> 61 & 5) j++; uint64_t from = (va - a + off) / 4096 + i, len = j - i; if (from < pages) { if (from + len > pages) len = pages - from; add(&l, out, from, len); } i = j; }
            va += got / 8 * 4096;
        }
    }
    free(line); fclose(m); close(pm); forget(&box); forget(&us); tidy(&l); for (size_t i = 0; i < l.n; i++) total += l.p[i].len;
    int ok = 0;
    if (total >= 1024) {                          // under 4 MB it starts at once anyway
        char to[PATH_MAX + 80], tmp[PATH_MAX + 90]; int uses = 0; snprintf(to, sizeof to, "%s/%s", dir, name); snprintf(tmp, sizeof tmp, "%s/.new", dir); FILE *o = fopen(to, "re"); if (o) { if (fscanf(o, "uses %d", &uses) != 1) uses = 0; fclose(o); }
        if ((o = fopen(tmp, "we"))) { fprintf(o, "uses %d\n", uses < 1000 ? uses + 1 : uses); for (size_t i = 0; i < l.n; i++) if (!strchr(l.p[i].path, '\n')) fprintf(o, "%u %u %s\n", l.p[i].from, l.p[i].len, l.p[i].path); ok = !fclose(o) && !rename(tmp, to); }
    }
    clear(&l); return ok;
}

typedef struct { char name[NAME_MAX + 1]; double score; int uses; } App;
static int by_score(const void *a, const void *b) { double x = ((App *)a)->score, y = ((App *)b)->score; return x < y ? 1 : x > y ? -1 : 0; }
static int apps(App *l) {                         // used often and used lately come first; what was not used for two months is forgotten
    DIR *d = opendir(dir); struct dirent *e; int n = 0; if (!d) return 0;
    App *all = 0; while ((e = readdir(d))) { if (e->d_name[0] == '.') continue; char f[PATH_MAX + 300]; struct stat s; int uses = 1; snprintf(f, sizeof f, "%s/%s", dir, e->d_name); if (stat(f, &s)) continue; double days = difftime(time(0), s.st_mtime) / 86400; if (days > 60) { unlink(f); continue; }
        FILE *o = fopen(f, "re"); if (!o) continue; if (fscanf(o, "uses %d", &uses) != 1) uses = 1; fclose(o); all = realloc(all, (n + 1) * sizeof *all); if (!all) exit(1); strcpy(all[n].name, e->d_name); all[n].uses = uses; all[n++].score = uses / (1 + (days > 0 ? days : 0) / 7); }
    closedir(d); if (n) qsort(all, n, sizeof *all, by_score); if (n > APPS) n = APPS; if (n) memcpy(l, all, n * sizeof *l); free(all); return n;
}
static uint64_t place(int d, uint64_t from) {     // where on the drive it really is
    struct { struct fiemap m; struct fiemap_extent e; } q; memset(&q, 0, sizeof q); q.m.fm_start = from * 4096; q.m.fm_length = 4096; q.m.fm_extent_count = 1;
    return ioctl(d, FS_IOC_FIEMAP, &q.m) || !q.m.fm_mapped_extents ? 0 : q.e.fe_physical + (from * 4096 - q.e.fe_logical);
}
static double busy(const char *f) { char b[256]; slurp(f, b, sizeof b); char *p = strstr(b, "avg10="); return p ? atof(p + 6) : 0; }
static long meminfo(const char *k) { char b[4096], *p; slurp("/proc/meminfo", b, sizeof b); p = strstr(b, k); return p ? atol(p + strlen(k)) : 0; }
static void warm(int polite) {
    App l[APPS]; int n = apps(l); int64_t room = (int64_t)meminfo("MemAvailable:") / 4 / 4; if (room > 1536 * 256) room = 1536 * 256; const int64_t most = room; Parts all = {0};
    for (int i = 0; i < n && room > 0; i++) { char f[PATH_MAX + 300], *line = 0; size_t z = 0; snprintf(f, sizeof f, "%s/%s", dir, l[i].name); FILE *o = fopen(f, "re"); if (!o) continue; while (getline(&line, &z, o) > 0) { unsigned a, b; int at = 0; if (sscanf(line, "%u %u %n", &a, &b, &at) < 2 || line[at] != '/') continue; line[strcspn(line, "\n")] = 0; add(&all, line + at, a, b); } free(line); fclose(o); tidy(&all); int64_t sum = 0; for (size_t k = 0; k < all.n; k++) sum += all.p[k].len; room = most - sum; }
    int fd = -1; const char *open_ = "";
    for (size_t i = 0; i < all.n; i++) { Part *p = &all.p[i]; if (strcmp(open_, p->path)) { if (fd >= 0) close(fd); fd = open(open_ = p->path, O_RDONLY | O_CLOEXEC | O_NOATIME); if (fd < 0) fd = open(p->path, O_RDONLY | O_CLOEXEC); } p->disk = fd < 0 ? 0 : place(fd, p->from); }
    if (fd >= 0) close(fd);
    if (all.n) qsort(all.p, all.n, sizeof *all.p, by_disk);
    if (polite) syscall(SYS_ioprio_set, 1, 0, 3 << 13);              // only when nobody else needs the drive
    for (size_t i = 0; i < all.n && !done; i++) {
        Part *p = &all.p[i]; int d = open(p->path, O_RDONLY | O_CLOEXEC); if (d < 0) continue;
        for (uint32_t k = 0; k < p->len; k += 256) posix_fadvise(d, ((off_t)p->from + k) * 4096, (off_t)(p->len - k < 256 ? p->len - k : 256) * 4096, POSIX_FADV_WILLNEED);
        close(d); if (polite && i % 16 == 15) for (int w = 0; w < 60 && !done && (busy("/proc/pressure/io") > 40 || busy("/proc/pressure/cpu") > 40); w++) sleep(1);
    }
    clear(&all);
}
int main(int c, char **v) {
    const char *h = getenv("XDG_CACHE_HOME"); if (h && *h == '/') snprintf(dir, sizeof dir, "%s", h); else snprintf(dir, sizeof dir, "%s/.cache", getenv("HOME") ? getenv("HOME") : "/tmp"); mkdir(dir, 0700); strncat(dir, "/nival-applearn", sizeof dir - strlen(dir) - 1); mkdir(dir, 0700); char name[64];
    if (c > 2 && !strcmp(v[1], "learn")) { if (!learn(atoi(v[2]), name)) return 1; puts(name); return 0; }
    if (c > 1 && !strcmp(v[1], "now")) { warm(0); return 0; }
    if (c > 1 && !strcmp(v[1], "list")) { App l[APPS]; int n = apps(l); for (int i = 0; i < n; i++) printf("%-24s started %d times\n", l[i].name, l[i].uses); return 0; }
    if (c > 1) { fputs("nival-applearn [now | list | learn PID]\n", stderr); return 1; }
    char lock[PATH_MAX + 10]; snprintf(lock, sizeof lock, "%s/.lock", dir); int k = open(lock, O_RDWR | O_CREAT | O_CLOEXEC, 0600); if (k < 0) return 0;
    for (int i = 0; flock(k, LOCK_EX | LOCK_NB); i++) { if (i == 20) return 0; usleep(100000); }      // the one from the last login may still be leaving
    struct sigaction sa = {.sa_handler = stop}; sigaction(SIGTERM, &sa, 0); sigaction(SIGINT, &sa, 0); char now[64]; slurp("/proc/uptime", now, sizeof now); const double begin = atof(now) + 15; nice(10); sleep(20); warm(1);
    static struct { int pid; unsigned long long born; } seen[512]; int at = 0; uid_t me = getuid(); double tick = sysconf(_SC_CLK_TCK);
    while (!done) {                               // a program is remembered once, 10 to 40 seconds after it started
        char b[1024]; slurp("/proc/uptime", b, sizeof b); double up = atof(b); DIR *d = opendir("/proc"); struct dirent *e;
        while (d && (e = readdir(d)) && !done) {
            if (!isdigit((unsigned char)e->d_name[0])) continue;
            char f[300]; struct stat s; snprintf(f, sizeof f, "/proc/%s", e->d_name); if (stat(f, &s) || s.st_uid != me) continue; int pid = atoi(e->d_name); if (pid == getpid()) continue;
            snprintf(f, sizeof f, "/proc/%d/stat", pid); slurp(f, b, sizeof b); char *p = strrchr(b, ')'); if (!p) continue; unsigned long long born; if (sscanf(p + 1, " %*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %*u %*u %*d %*d %*d %*d %*d %*d %llu", &born) != 1 || up - born / tick < 10 || born / tick < begin) continue;       // what starts with the desktop itself is no app
            int known = 0; for (int i = 0; i < 512 && !known; i++) known = seen[i].pid == pid && seen[i].born == born; if (known) continue;
            seen[at].pid = pid; seen[at].born = born; at = (at + 1) % 512; learn(pid, name);
        }
        if (d) closedir(d);
        sleep(30);
    }
    return 0;
}
