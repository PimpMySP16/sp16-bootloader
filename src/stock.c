/* The unit's own software: stopping it, starting the DJS-1000's again, and hiding the pointer that its X server shows.
 * From EMBER16's boot menu (boot/ember16boot.c, Copyright (C) 2026 the EMBER16 authors, AGPL-3.0). The start is from the
 * freesp16 boot menu 1.3.0 (`bootmenu --exec`, GPL-3.0-or-later). */
#include "boot.h"

#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define QUIET_S 0.5   /* no file is open for writing: a save of several files has short gaps */
#define STILL_S 3     /* or some are, and nothing happens to them: files that it always keeps open */
#define MOST_S 10     /* and then in any case */

static int stock_pids(int *pids, int max)
{
    DIR *d = opendir("/proc");
    struct dirent *e;
    int n = 0;
    if (!d) return 0;
    while ((e = readdir(d)) != NULL && n < max) {
        char path[64], comm[64] = "", st[256] = "";
        FILE *f;
        const int pid = atoi(e->d_name);
        if (pid <= 1) continue;
        snprintf(path, sizeof path, "/proc/%d/comm", pid);
        if (!(f = fopen(path, "r"))) continue;
        if (fgets(comm, sizeof comm, f)) comm[strcspn(comm, "\n")] = 0;
        fclose(f);
        if (strcmp(comm, unit()->comm)) continue;
        snprintf(path, sizeof path, "/proc/%d/stat", pid);
        if ((f = fopen(path, "r"))) {
            if (fgets(st, sizeof st, f)) { const char *p = strrchr(st, ')'); if (p && p[1] == ' ' && p[2] == 'Z') { fclose(f); continue; } }
            fclose(f);
        }
        pids[n++] = pid;
    }
    closedir(d);
    return n;
}

int stock_running(void)
{
    int pid;
    return stock_pids(&pid, 1) > 0;
}

/* The files that it has open for writing where a user's work is. `sum` changes when one is opened, written or closed. */
static int files_written(const int *pids, int n, unsigned *sum)
{
    static const char *const work[] = {"/mnt/emmc/", "/media/", "/root/data/"};
    int i, count = 0;
    *sum = 2166136261u;
    for (i = 0; i < n; i++) {
        char path[80], at[PATH_LEN], all[PATH_LEN + 100];
        struct dirent *e;
        DIR *d;
        snprintf(path, sizeof path, "/proc/%d/fd", pids[i]);
        if (!(d = opendir(path))) continue;
        while ((e = readdir(d)) != NULL) {
            const int fd = atoi(e->d_name);
            long long pos = 0;
            unsigned flags = 0, k;
            struct stat st;
            const char *c;
            FILE *f;
            snprintf(path, sizeof path, "/proc/%d/fd/%d", pids[i], fd);
            const ssize_t len = readlink(path, at, sizeof at - 1);
            if (e->d_name[0] == '.' || len <= 0) continue;
            at[len] = 0;
            for (k = 0; k < 3 && strncmp(at, work[k], strlen(work[k])); k++) {}
            if (k == 3) continue;
            if (stat(path, &st)) st.st_size = 0;
            snprintf(path, sizeof path, "/proc/%d/fdinfo/%d", pids[i], fd);
            if (!(f = fopen(path, "r"))) continue;
            if (fscanf(f, "pos: %lld flags: %o", &pos, &flags) == 2 && (flags & O_ACCMODE) != O_RDONLY) {
                count++;
                snprintf(all, sizeof all, "%d %d %s %lld %lld;", pids[i], fd, at, pos, (long long)st.st_size);
                for (c = all; *c; c++) *sum = (*sum ^ (unsigned char)*c) * 16777619u;
            }
            fclose(f);
        }
        closedir(d);
    }
    return count;
}

/* A save takes the place of the old file from its first byte on: cut off there, both are gone. The stick can come in just
 * then. */
static void let_it_save(const int *pids, int n)
{
    const double from = boot_now();
    double since = from, now = from;
    unsigned sum, last;
    int open_ones = files_written(pids, n, &last);
    while (now - since < (open_ones ? STILL_S : QUIET_S) && now - from < MOST_S) {
        usleep(50000);
        open_ones = files_written(pids, n, &sum);
        now = boot_now();
        if (sum != last) last = sum, since = now;
    }
    if (now - from > 1) boot_log("stock: waited %.1f s for its files, %d still open", now - from, open_ones);
}

/* ---- the DJS-1000's, started as the unit did it ----
 * It behaves differently with what udev gives to a start menu: its variables, and its blocked signals, which a shell cannot
 * set. So what the unit gave it is noted before it is stopped for the first time. */
#define MOST_ENV 65536
static const char *noted(const char *name)
{
    static char path[PATH_LEN];
    snprintf(path, sizeof path, "%s/%s", session_folder(), name);
    return path;
}

static size_t read_whole(const char *path, char *to, size_t size) /* with a 0 behind it */
{
    FILE *f = fopen(path, "rb");
    const size_t n = f ? fread(to, 1, size - 1, f) : 0;
    if (f) fclose(f);
    to[n] = 0;
    return n;
}

static void note_start(int pid)
{
    static const char *const from[] = {"status", "environ"}, *const to[] = {"stock.status", "stock.env"};
    static char text[MOST_ENV];
    if (unit()->id != UNIT_DJS1000 || access(noted(to[1]), F_OK) == 0) return;
    for (int i = 0; i < 2; i++) {
        char path[64];
        FILE *f;
        snprintf(path, sizeof path, "/proc/%d/%s", pid, from[i]);
        const size_t n = read_whole(path, text, sizeof text);
        if (n == 0 || n == sizeof text - 1 || !(f = fopen(noted(to[i]), "wb"))) continue;
        const int whole = fwrite(text, 1, n, f) == n;
        if (fclose(f) != 0 || !whole) unlink(noted(to[i]));
    }
    boot_log("stock: how the unit started it is %s", access(noted(to[1]), F_OK) == 0 ? "noted" : "not readable");
}

/* Whether `variable` is one of `names`, which are separated by spaces. A * at the end of one stands for any rest. */
static int is_one_of(const char *variable, const char *names)
{
    const size_t n = strcspn(variable, "=");
    while (names && *(names += strspn(names, " "))) {
        const size_t w = strcspn(names, " ");
        if (names[w - 1] == '*' ? n >= w - 1 && !strncmp(variable, names, w - 1) : n == w && !strncmp(variable, names, w)) return 1;
        names += w;
    }
    return 0;
}

static void signals_as_noted(void)
{
    static char text[8192];
    const char *blocked, *ignored;
    sigset_t set;
    if (!read_whole(noted("stock.status"), text, sizeof text)) return;
    blocked = strstr(text, "\nSigBlk:"), ignored = strstr(text, "\nSigIgn:");
    if (!blocked || !ignored) return;
    const unsigned long long block = strtoull(blocked + 8, NULL, 16), ignore = strtoull(ignored + 8, NULL, 16);
    sigemptyset(&set);
    for (int sig = 1; sig <= 64; sig++) {
        if (sig == SIGKILL || sig == SIGSTOP || sig == 32 || sig == 33) continue; /* the last two are the C library's */
        signal(sig, ignore >> (sig - 1) & 1 ? SIG_IGN : SIG_DFL);
        if (block >> (sig - 1) & 1) sigaddset(&set, sig);
    }
    sigprocmask(SIG_SETMASK, &set, NULL);
}

/* `library` for LD_PRELOAD, or "". $BM_KEEP names the variables that a program with exe=official adds. */
int stock_start(const char *library)
{
    extern char **environ;
    static const char menus[] = "LD_PRELOAD BM_* BOOTMENU_* DJS1000_MODS_*"; /* what a start menu had given it */
    static char text[MOST_ENV], preload[PATH_LEN + 16], *env[1024];
    const size_t size = read_whole(noted("stock.env"), text, sizeof text);
    char *const args[] = {(char *)unit()->exe, NULL};
    size_t n = 0, i;
    if (size) {
        for (i = 0; i < size && n < 500; i += strlen(text + i) + 1)
            if (!is_one_of(text + i, menus)) env[n++] = text + i;
    } else {
        for (char **now = environ; *now && n < 500; now++)
            if (!is_one_of(*now, menus)) env[n++] = *now;
    }
    for (char **now = environ; *now && n < 1000; now++) {
        const size_t name = strcspn(*now, "=") + 1;
        if (!is_one_of(*now, getenv("BM_KEEP"))) continue;
        for (i = 0; i < n && strncmp(env[i], *now, name); i++) {}
        env[i] = *now, n += i == n;
    }
    if (*library) snprintf(preload, sizeof preload, "LD_PRELOAD=%s", library), env[n++] = preload;
    env[n] = NULL;
    signals_as_noted();
    if (chdir("/root/pdj") == 0) execve(args[0], args, env);
    boot_log("stock: %s does not start: %s", args[0], strerror(errno));
    return 127;
}

/* Which of these still run. Another one can have come up since: when a mod of it ends, the session starts the unit's own at
 * once, and that one stays. */
static int still_there(int *pids, int n)
{
    int now[16], left = 0;
    const int running = stock_pids(now, 16);
    for (int i = 0; i < n; i++)
        for (int k = 0; k < running; k++)
            if (now[k] == pids[i]) { pids[left++] = now[k]; break; }
    return left;
}

/* The SP-16's X server starts over when its last client goes, and sets the display's mode again. The driver takes both
 * planes off for that and puts the main one back first: Pioneer's picture showed for a moment in place of the menu
 * (hardware, launcher 5, 2026-12-31). One more client, which leaves what it has to the server, keeps that running. */
int server_keep(void)
{
#ifdef BM_HOST /* never a PC's own */
    const char *display = getenv("BOOTMENU_DISPLAY");
    if (!display) return 1;
#else
    const char *display = ":0";
#endif
    void *lib, *d; void *(*open_)(const char *); int (*mode_)(void *, int); int (*sync_)(void *, int);
    char go;
    alarm(20);
    if (!(lib = dlopen("libX11.so.6", RTLD_NOW))) return 1;
    open_ = dlsym(lib, "XOpenDisplay"); mode_ = dlsym(lib, "XSetCloseDownMode"); sync_ = dlsym(lib, "XSync");
    if (!open_ || !mode_ || !sync_ || !(d = open_(display))) return 1;
    mode_(d, 1); /* RetainPermanent: the server does not start over when this client goes as the last one */
    sync_(d, 0);
    if (write(1, "", 1) != 1) return 1;
    while (read(0, &go, 1) < 0 && errno == EINTR) {}
    for (int i = 0; i < 3; i++) sync_(d, 0), usleep(15000); /* so it has seen that the others are gone */
    return 0;
}

/* A process of its own: Xlib ends its program when the server goes, and a server that hangs holds it. */
static pid_t keeper_start(int *line)
{
    int ends[2];
    if (unit()->id == UNIT_DJS1000 || socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends)) return -1;
    const pid_t pid = fork();
    if (pid == 0) {
        dup2(ends[1], 0), dup2(ends[1], 1);
        execl("/proc/self/exe", "bootmenu", "keep-server", (char *)NULL);
        _exit(127);
    }
    close(ends[1]);
    if (pid < 0) close(ends[0]);
    else *line = ends[0];
    return pid;
}

static void keeper_is_there(int line)
{
    struct pollfd p = {line, POLLIN, 0};
    char ready;
    if (poll(&p, 1, 1000) != 1 || read(line, &ready, 1) != 1) boot_log("stock: its X server is not kept, so the picture can flash");
}

static void keeper_end(pid_t pid, int line)
{
    int t;
    close(line);
    for (t = 0; t < 50 && waitpid(pid, NULL, WNOHANG) == 0; t++) usleep(10000);
    if (t < 50) return;
    kill(pid, SIGKILL);
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
}

int stock_stop(void)
{
    int pids[16], n = stock_pids(pids, 16), i, t, line = -1;
    if (n == 0) return 0;
    note_start(pids[0]);
    const pid_t keeper = keeper_start(&line);
    let_it_save(pids, n);
    if (keeper > 0) keeper_is_there(line);
    n = still_there(pids, n); /* a number can belong to something else by now */
    if (unit()->id == UNIT_DJS1000) { /* it is asked, as the freesp16 boot menu does it there, and ends by itself */
        for (i = 0; i < n; i++) { boot_log("stock: SIGTERM pid %d", pids[i]); kill(pids[i], SIGTERM); }
        for (t = 0; t < 160 && (n = still_there(pids, n)) > 0; t++) usleep(50000); /* 8 s */
    }
    for (i = 0; i < n; i++) { boot_log("stock: SIGKILL pid %d", pids[i]); kill(pids[i], SIGKILL); }   /* never SIGTERM on an SP-16 */
    for (t = 0; t < 200 && (n = still_there(pids, n)) > 0; t++) usleep(10000);
    if (keeper > 0) keeper_end(keeper, line);
    if (n > 0) { boot_log("stock: still there after 2 s"); return -1; }
    return 1;
}

typedef struct { unsigned long pixel; unsigned short red, green, blue; char flags, pad; } XColour;

int cursor_hide(int seconds)
{
    void *lib = dlopen("libX11.so.6", RTLD_NOW);
    void *(*open_)(const char *); int (*screen_)(void *); unsigned long (*root_)(void *, int);
    unsigned long (*pixmap_)(void *, unsigned long, unsigned, unsigned, unsigned);
    unsigned long (*pcursor_)(void *, unsigned long, unsigned long, XColour *, XColour *, unsigned, unsigned);
    int (*define_)(void *, unsigned long, unsigned long); int (*flush_)(void *); int (*close_)(void *); int (*mode_)(void *, int);
    int (*tree_)(void *, unsigned long, unsigned long *, unsigned long *, unsigned long **, unsigned *); int (*free_)(void *);
    void *d; unsigned long root, pix, cur; XColour black; double t0;
    int n = 0;
    if (!lib) { boot_log("cursor: no libX11"); return 1; }
    open_ = dlsym(lib, "XOpenDisplay"); screen_ = dlsym(lib, "XDefaultScreen"); root_ = dlsym(lib, "XRootWindow");
    pixmap_ = dlsym(lib, "XCreatePixmap"); pcursor_ = dlsym(lib, "XCreatePixmapCursor"); define_ = dlsym(lib, "XDefineCursor");
    flush_ = dlsym(lib, "XFlush"); close_ = dlsym(lib, "XCloseDisplay"); mode_ = dlsym(lib, "XSetCloseDownMode");
    tree_ = dlsym(lib, "XQueryTree"); free_ = dlsym(lib, "XFree");
    if (!open_ || !screen_ || !root_ || !pixmap_ || !pcursor_ || !define_ || !flush_ || !close_ || !mode_ || !tree_ || !free_) return 1;
    if (!(d = open_(":0"))) { boot_log("cursor: no X display"); return 1; }
    root = root_(d, screen_(d));
    pix = pixmap_(d, root, 1, 1, 1);
    memset(&black, 0, sizeof black);
    cur = pcursor_(d, pix, pix, &black, &black, 0, 0);
    mode_(d, 1);                                       /* RetainPermanent: the blank cursor outlives this client */
    t0 = boot_now();
    do {                                               /* the root + every top-level window (the app's appears later) */
        unsigned long r2, par, *kids = NULL; unsigned nk = 0, i;
        define_(d, root, cur);
        if (tree_(d, root, &r2, &par, &kids, &nk)) { for (i = 0; i < nk; i++) define_(d, kids[i], cur); if (kids) free_(kids); }
        flush_(d); n++;
        if (boot_now() - t0 < seconds) usleep(500000);
    } while (boot_now() - t0 < seconds);
    close_(d);
    boot_log("cursor: hidden (%d passes)", n);
    return 0;
}
