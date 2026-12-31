/* Where the launcher draws (src/screen.c) on a unit whose overlay plane is not there, does not do as it is told, or is held
 * by another command. The planes are files in RAM, never a real display. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fb.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define W 800
#define H 480
static int plane_there, refuses, held, depth;
static char folder[] = "/tmp/screen-test-XXXXXX", files[2][64];
static struct fb_var_screeninfo modes[2];

static int test_open(const char *path, int flags) {
    const int n = !strcmp(path, "/dev/fb1");
    if (n && !plane_there) return errno = ENODEV, -1;
    return open(files[n], flags);
}
static int test_flock(int fd, int how) { return (void)fd, (void)how, held ? (errno = EWOULDBLOCK, -1) : 0; }
static int test_ioctl(int fd, unsigned long req, ...) {
    struct stat a, b;
    va_list args;
    va_start(args, req);
    void *arg = va_arg(args, void *);
    va_end(args);
    assert(fstat(fd, &a) == 0 && stat(files[1], &b) == 0);
    const int n = a.st_ino == b.st_ino;
    if (req == FBIOGET_VSCREENINFO) memcpy(arg, &modes[n], sizeof modes[n]);
    else if (req == FBIOGET_FSCREENINFO) {
        struct fb_fix_screeninfo *fix = arg;
        memset(fix, 0, sizeof *fix);
        strcpy(fix->id, n ? "DISP3 FG" : "DISP3 BG");
        fix->line_length = W * (modes[n].bits_per_pixel / 8);
        fix->smem_len = 2 * H * fix->line_length;
    } else if (req == FBIOPUT_VSCREENINFO) {
        if (n && refuses && ((struct fb_var_screeninfo *)arg)->yres == H) return errno = EINVAL, -1; /* its own it takes back */
        memcpy(&modes[n], arg, sizeof modes[n]);
        modes[n].red.offset = 11, modes[n].green.offset = 5;
    }
    return 0;
}
#define open test_open
#define ioctl test_ioctl
#define flock(fd, how) test_flock(fd, how)
#include "screen.c"
#undef open
#undef ioctl
#undef flock

uint32_t canvas[SCREEN_W * SCREEN_H];
static double now;
double boot_now(void) { return now; }
void boot_log(const char *fmt, ...) { (void)fmt; }
const char *session_folder(void) { return folder; }

static uint32_t shown(int n, int x, int y) { /* on this plane, as it shows it */
    uint32_t p = 0;
    const int fd = open(files[n], O_RDONLY), bytes = (int)modes[n].bits_per_pixel / 8;
    assert(fd >= 0 && pread(fd, &p, (size_t)bytes, (((long)modes[n].yoffset + y) * W + x) * bytes) == bytes);
    close(fd);
    return p;
}
static void unit_shows(int colour) { /* the unit's own software draws */
    const int fd = open(files[0], O_RDWR);
    char *all = malloc(2 * W * H * 4);
    assert(fd >= 0 && all);
    memset(all, colour, 2 * W * H * 4);
    assert(write(fd, all, 2 * W * H * 4) == 2 * W * H * 4);
    close(fd), free(all);
}
/* One command of the launcher. Returns what screen_open() did. */
static int begin(int there, int refusing, int taken, int bits) {
    plane_there = there, refuses = refusing, held = taken, depth = bits;
    memset(modes, 0, sizeof modes);
    for (int n = 0; n < 2; n++) {
        modes[n].xres = W, modes[n].yres = n ? 100 : H, modes[n].yres_virtual = 2 * H, modes[n].yoffset = n ? 0 : H;
        modes[n].bits_per_pixel = (uint32_t)bits;
        modes[n].red.length = modes[n].blue.length = bits == 16 ? 5 : 8, modes[n].green.length = bits == 16 ? 6 : 8;
        modes[n].red.offset = bits == 16 ? 11 : 16, modes[n].green.offset = bits == 16 ? 5 : 8;
        if (bits == 32) modes[n].transp.length = 8, modes[n].transp.offset = 24;
    }
    unit_shows(0x55);
    free(picture);
    picture = NULL, plane = NULL, plane_fd = -1, was_up = 0, now = 0;
    for (int i = 0; i < W * H; i++) canvas[i] = 0xff8040;
    return screen_open();
}

int main(void) {
    assert(mkdtemp(folder));
    for (int n = 0; n < 2; n++) {
        snprintf(files[n], sizeof files[n], "%s/fb%d", folder, n);
        const int fd = open(files[n], O_CREAT | O_RDWR, 0600);
        assert(fd >= 0 && ftruncate(fd, 2 * W * H * 4) == 0);
        close(fd);
    }
    /* As on the SP-16: over what the unit shows, which stays as it is */
    assert(begin(1, 0, 0, 32) == 0 && !screen_is_main());
    screen_present();
    now = 5, screen_keep();
    assert(shown(0, 400, 240) == 0x55555555 && (uint16_t)shown(1, 400, 240 + (front ? H : 0)) == 0xfc08);
    /* What the unit shows when ours goes is the last picture, and not one that is only begun */
    canvas[240 * W + 400] = 0;
    screen_paint_under();
    assert(shown(0, 400, 240) == 0xfff88040 && shown(0, 0, 0) == 0xfff88040);
    screen_close(1);

    static const int without[][3] = {{0, 0, 32}, {0, 0, 16}, {1, 1, 32}};
    for (int i = 0; i < 3; i++) {
        assert(begin(without[i][0], without[i][1], 0, without[i][2]) == -1 && screen_is_main());
        const uint32_t ours = without[i][2] == 32 ? 0xfff88040 : 0xfc08;
        screen_present();
        assert(shown(0, 0, 0) == ours && shown(0, 799, 479) == ours);
        unit_shows(0x55); /* it is still there and draws */
        now = 0.5, screen_keep();
        assert(shown(0, 400, 240) != ours);
        now = 1.1, screen_keep();
        assert(shown(0, 400, 240) == ours);
        screen_close(1);
        assert(access(session_file("plane.saved"), F_OK) != 0);
    }
    /* Another command has its picture on the plane, so this one keeps away from both */
    assert(begin(1, 0, 1, 32) == -1 && !screen_is_main());
    screen_present();
    now = 5, screen_keep();
    assert(shown(0, 400, 240) == 0x55555555);
    for (int n = 0; n < 2; n++) unlink(files[n]);
    rmdir(folder);
    puts("PASS the screen: on its own plane, on the main one without it, and not at all beside another command");
    return 0;
}
