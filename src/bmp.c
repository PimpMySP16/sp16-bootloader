/* A picture that somebody else made, from a file on the stick: a program's start screen or a part of the menu's theme. It is
 * read into the process and the file is closed again, so nothing of it is in a RAM disk or keeps the stick busy.
 * DriftOS, AGPL-3.0-only. */
#include "install/install.h"

#include <stdlib.h>
#include <string.h>

#define MOST_BYTES (4 << 20)

static uint32_t u32(const uint8_t* p) { return p[0] | (uint32_t) p[1] << 8 | (uint32_t) p[2] << 16 | (uint32_t) p[3] << 24; }

static Picture* bmp_decode(const uint8_t* file, size_t size)
{
    if (size < 54 || memcmp(file, "BM", 2) != 0 || u32(file + 14) < 40 || u32(file + 30) != 0)
        return NULL;
    const int bits = file[28] | file[29] << 8;
    if (bits != 24 && bits != 32)
        return NULL;
    const int32_t w = (int32_t) u32(file + 18), rows = (int32_t) u32(file + 22); /* fewer than 0 rows: the first is on top */
    if (w <= 0 || w > SCREEN_W || rows == 0 || rows > SCREEN_H || rows < -SCREEN_H)
        return NULL;
    const int h = rows < 0 ? -rows : rows;
    const size_t start = u32(file + 10), line = ((size_t) w * (size_t) bits / 8 + 3) & ~(size_t) 3;
    if (start > size || line * (size_t) h > size - start)
        return NULL;
    Picture* p = malloc(sizeof *p);
    uint32_t* px = malloc((size_t) w * (size_t) h * 4);
    if (! p || ! px)
    {
        free(p), free(px);
        return NULL;
    }
    p->w = w, p->h = h, p->px = px;
    for (int y = 0; y < h; y++)
    {
        const uint8_t* from = file + start + line * (size_t) (rows < 0 ? y : h - 1 - y);
        for (int x = 0; x < w; x++, from += bits / 8) /* a fourth byte says nothing in this format */
            *px++ = 0xff000000 | (uint32_t) from[2] << 16 | (uint32_t) from[1] << 8 | from[0];
    }
    return p;
}

static int png_fits(const uint8_t* file, size_t size) /* before the pixels, which could be many, are unpacked */
{
    return size > 24 && ! memcmp(file + 12, "IHDR", 4) && ! file[16] && ! file[17] && ! file[20] && ! file[21] &&
           (file[18] << 8 | file[19]) <= SCREEN_W && (file[22] << 8 | file[23]) <= SCREEN_H;
}

Picture* picture_load(const char* path)
{
    size_t size = 0;
    Picture* p = NULL;
    uint8_t* file = (uint8_t*) read_text(path, MOST_BYTES, &size);
    if (file && size > 1 && ! memcmp(file, "BM", 2))
        p = bmp_decode(file, size);
    else if (file && png_fits(file, size))
        p = png_decode(file, size);
    free(file);
    if (! p)
        boot_log("%s is not shown: it is no BMP with 24 or 32 bits, and no PNG, of up to 800 x 480", path);
    return p;
}
