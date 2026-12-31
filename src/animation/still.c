/* A program's own picture, still, over a loading bar: splash= in its app.ini, or splash.bmp or splash.png in its folder.
 * The key and its 800 x 480 BMP with 24 or 32 bits are from the boot contract that EMBER16 wrote; smaller ones are
 * centred, and a PNG will do. DriftOS, AGPL-3.0-only. */
#include "animation.h"
#include "../install/install.h"

static Picture* picture;
static int drawn_permille;
static char drawn_text;

static void close_still(void)
{
    picture_free(picture), picture = NULL;
}

static int open_still(const Program* p)
{
    Path path;
    picture = join(path, p->dir, p->splash) == 0 ? picture_load(path) : NULL;
    if (! picture)
        return -1;
    drawn_permille = -1;
    return 0;
}

static void draw(const Moment* m)
{
    if (m->permille == drawn_permille && *m->text == drawn_text)
        return;
    drawn_permille = m->permille, drawn_text = *m->text;
    draw_fill(0, 0, SCREEN_W, SCREEN_H, 0xff101010);
    draw_picture(picture, (SCREEN_W - picture->w) / 2, (SCREEN_H - picture->h) / 2, picture->w, picture->h);
    draw_bar(424, m->permille, m->text);
    screen_present();
}

const Animation still_animation = {open_still, draw, NULL, close_still};
