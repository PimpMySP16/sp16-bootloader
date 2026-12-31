/* The menu's look from the stick: THEME_FOLDER with a theme.ini, a picture behind the menu and one for each program. All of
 * it is data that is read into the process, and the files are closed again. Nothing in a theme runs, a part that is damaged
 * or does not fit is left out, and what the menu has to tell is always shown. DriftOS, AGPL-3.0-only. */
#include "install/install.h"

#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

const Theme usual_theme = {
    .title = "Choose a program",
    .help = "SELECT or a tap starts a program.  HOME looks at the stick again.  BACK twice starts the Pioneer DJ software.",
    .x = 24, .y = 74, .w = 752, .row_h = 58, .rows = 6, .gap = 6, .icon = 40,
    .title_x = 32, .title_y = 48, .countdown_x = 768, .countdown_y = 46, .bottom = 452,
    .background = 0xff101010, .row = 0xff1a1d22, .selected = 0xffe6e8ec, .text = 0xffe6e8ec, .dim = 0xff8b9099,
    .selected_text = 0xff15171b, .selected_dim = 0xff4a4f58,
};
Theme theme;

static Path folder;
static Picture* behind;
static struct
{
    char id[48]; /* whose it is: an update can move the places. "" for one that was not looked for yet */
    Picture* picture;
} of_program[MAX_PROGRAMS + 1];

/* A program's picture is read on a thread of its own, one at a time. The menu has to see POWER, and a stick that stalls
 * would hold it up. */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER; /* job.state and job.picture */
static struct
{
    enum { NO_JOB, READING, READ } state;
    int place; /* in of_program, -1 when nobody wants it any more. Only the menu uses it */
    char id[48];
    Path folder;
    Picture* picture;
} job;
#define SHORT_WAIT_MS 400 /* for a stick that answers, so that the menu is not drawn twice */

typedef struct
{
    int list[4], rows, icons, title[2], countdown[2];
} Places; /* as they are written. Together they make sense or not */

/* #rrggbb, #rrggbbaa for one that lets the picture through, or none */
static int colour(uint32_t* to, const char* v)
{
    const size_t n = strlen(v);
    if (! strcmp(v, "none"))
        return *to = 0, 1;
    if (*v != '#' || (n != 7 && n != 9) || strspn(v + 1, "0123456789abcdefABCDEF") != n - 1)
        return 0;
    const uint32_t c = (uint32_t) strtoul(v + 1, NULL, 16);
    *to = n == 7 ? 0xff000000 | c : c << 24 | c >> 8;
    return 1;
}

static int numbers(int* to, int count, const char* v)
{
    int read[4];
    for (int i = 0; i < count; i++)
    {
        char* end;
        const long n = strtol(v, &end, 10);
        if (end == v || n < 0 || n > SCREEN_W)
            return 0;
        for (v = end; isspace((unsigned char) *v); v++)
            ;
        if (*v++ != (i + 1 < count ? ',' : 0))
            return 0;
        read[i] = (int) n;
    }
    memcpy(to, read, (size_t) count * sizeof *to);
    return 1;
}

static void line(void* to, const char* k, const char* v)
{
    Places* p = to;
    const struct
    {
        const char* key;
        uint32_t* colour;
        int *number, count;
    } keys[] = {
        {"background", &theme.background, NULL, 0},       {"row", &theme.row, NULL, 0},
        {"selected", &theme.selected, NULL, 0},           {"text", &theme.text, NULL, 0},
        {"dim", &theme.dim, NULL, 0},                     {"selected_text", &theme.selected_text, NULL, 0},
        {"selected_dim", &theme.selected_dim, NULL, 0},   {"list", NULL, p->list, 4},
        {"rows", NULL, &p->rows, 1},                      {"gap", NULL, &theme.gap, 1},
        {"icons", NULL, &p->icons, 1},                    {"title_at", NULL, p->title, 2},
        {"countdown_at", NULL, p->countdown, 2},          {"bottom", NULL, &theme.bottom, 1},
    };
    if (! strcmp(k, "title"))
        snprintf(theme.title, sizeof theme.title, "%s", v);
    else if (! strcmp(k, "help"))
        snprintf(theme.help, sizeof theme.help, "%s", v);
    for (size_t i = 0; i < sizeof keys / sizeof *keys; i++)
        if (! strcmp(k, keys[i].key) && ! (keys[i].colour ? colour(keys[i].colour, v) : numbers(keys[i].number, keys[i].count, v)))
            boot_log("theme.ini: %s=%s is not understood", k, v);
}

/* A finger has to hit a row, and its name has to fit in it. */
static int places_fit(const Places* p)
{
    const int *l = p->list, row = p->rows > 0 ? l[3] / p->rows : 0;
    return l[0] + l[2] <= SCREEN_W && l[1] + l[3] <= SCREEN_H && l[2] >= 160 && p->rows <= MAX_PROGRAMS && theme.gap <= row &&
           row - theme.gap >= 28;
}

static Picture* picture_named(const char* from, const char* name)
{
    static const char* const ends[] = {"png", "bmp"};
    for (int i = 0; i < 2; i++)
    {
        char file[64];
        Path path;
        snprintf(file, sizeof file, "%.48s.%s", name, ends[i]);
        Picture* p = join(path, from, file) == 0 && is_file(path) ? picture_load(path) : NULL;
        if (p)
            return p;
    }
    return NULL;
}

/* Where letters stand. Off the screen nobody would see them: title= without a value is the way to have none. */
static void put_letters(int* x, int* y, const int* at, const char* key)
{
    if (at[0] < SCREEN_W && at[1] >= 8 && at[1] <= SCREEN_H)
        *x = at[0], *y = at[1];
    else
        boot_log("theme.ini: %s is not on the screen: the usual place is used", key);
}

static void* read_picture(void* unused)
{
#ifdef BM_HOST
    const char* stalls = getenv("BOOTMENU_STALLS"); /* ID=SECONDS: a stick that does not answer */
    const size_t n = strlen(job.id);
    if (stalls && ! strncmp(stalls, job.id, n) && stalls[n] == '=')
        sleep((unsigned) atoi(stalls + n + 1));
#endif
    Picture* p = picture_named(job.folder, job.id);
    pthread_mutex_lock(&lock);
    job.picture = p, job.state = READ;
    pthread_mutex_unlock(&lock);
    return unused;
}

static int job_is(int state)
{
    pthread_mutex_lock(&lock);
    const int is = (int) job.state == state;
    pthread_mutex_unlock(&lock);
    return is;
}

int theme_reads(void) { return job_is(READING); }
int theme_has_news(void) { return job_is(READ); }

static void take_picture(void)
{
    if (! job_is(READ))
        return;
    if (job.place < 0)
        picture_free(job.picture);
    else
    {
        picture_free(of_program[job.place].picture);
        of_program[job.place].picture = job.picture;
        memcpy(of_program[job.place].id, job.id, sizeof job.id);
    }
    job.picture = NULL, job.state = NO_JOB; /* no thread is left that looks at it */
}

void theme_load(const char* stick)
{
    const Theme* own = &usual_theme;
    Places p = {{own->x, own->y, own->w, own->row_h * own->rows}, own->rows, 1,
                {own->title_x, own->title_y}, {own->countdown_x, own->countdown_y}};
    Path ini;
    picture_free(behind), behind = NULL;
    job.place = -1;
    for (int i = 0; i <= MAX_PROGRAMS; i++)
        picture_free(of_program[i].picture), of_program[i].picture = NULL, *of_program[i].id = 0;
    theme = *own;
    if (join(folder, stick, THEME_FOLDER) != 0 || ! is_folder(folder))
    {
        *folder = 0;
        return;
    }
    theme.from_stick = 1;
    if (join(ini, folder, "theme.ini") == 0 && ini_read(ini, line, &p) != 0)
        boot_log("theme.ini: a line is too long and left out");
    if (places_fit(&p))
    {
        const int most = 64;
        theme.x = p.list[0], theme.y = p.list[1], theme.w = p.list[2], theme.rows = p.rows, theme.row_h = p.list[3] / p.rows;
        theme.icon = ! p.icons ? 0 : theme.row_h - theme.gap - 12 > most ? most : theme.row_h - theme.gap - 12;
    }
    else
    {
        boot_log("theme.ini: list, rows and gap do not fit together or on the screen: the usual ones are used");
        theme.gap = own->gap;
    }
    put_letters(&theme.title_x, &theme.title_y, p.title, "title_at");
    put_letters(&theme.countdown_x, &theme.countdown_y, p.countdown, "countdown_at");
    if (theme.bottom < 20 || theme.bottom > SCREEN_H - 8)
    {
        boot_log("theme.ini: bottom=%d is not from 20 to %d: the usual one is used", theme.bottom, SCREEN_H - 8);
        theme.bottom = own->bottom;
    }
    behind = picture_named(folder, "menu");
    boot_log("the menu has a theme%s", behind ? " with a picture" : "");
}

/* Each is read when it is first needed, so that a stick with many programs does not hold the menu up. One that takes longer
 * than a moment is left out, and theme_has_news() says when it is there. */
const Picture* theme_picture(int place, const char* id, int* its_own)
{
    *its_own = 0;
    take_picture();
    if (! *folder || place < 0 || place > MAX_PROGRAMS)
        return behind;
    if (strcmp(of_program[place].id, id) != 0 && ! theme_reads())
    {
        pthread_t thread;
        job.place = place, job.state = READING;
        snprintf(job.id, sizeof job.id, "%s", id);
        memcpy(job.folder, folder, sizeof job.folder);
        if (pthread_create(&thread, NULL, read_picture, NULL) == 0)
            pthread_detach(thread);
        else
            read_picture(NULL);
        for (int ms = 0; ms < SHORT_WAIT_MS && theme_reads(); ms += 5)
            usleep(5000);
        take_picture();
    }
    *its_own = ! strcmp(of_program[place].id, id) && of_program[place].picture;
    return *its_own ? of_program[place].picture : behind;
}
