/* Which unit this is: the TORAIZ SP-16 or the DJS-1000. They have the same board and display, and run the same kind of
 * autoexec.bin with the same key, so one image is for both. Their own software tells them apart, and runner.sh goes by the
 * same file. The panel is another one (panel.c), and the DJS-1000's software is started again in another way (stock.c).
 *
 * From the freesp16 boot menu 1.3.0 (src/unit.c, GPL-3.0-or-later), with its list of releases: the size of the program
 * tells which one is installed, because no two are the same. */
#include "boot.h"

#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const Unit units[] = {
    {UNIT_SP16, "sp16", "SP-16", "EP085_Main_R", "/root/pdj/EP085_Main_R"},
    {UNIT_DJS1000, "djs1000", "DJS-1000", "EP113_Main_R", "/root/pdj/EP113_Main_R"},
};
static const struct
{
    int unit;
    long size;
    const char* release;
} releases[] = {
    {UNIT_SP16, 10724172, "1.20"}, {UNIT_SP16, 11172172, "1.30"}, {UNIT_SP16, 11171172, "1.31"}, {UNIT_SP16, 11676132, "1.40"},
    {UNIT_SP16, 11993612, "1.50"}, {UNIT_SP16, 12000396, "1.60"}, {UNIT_DJS1000, 12225388, "1.22"},
};

const Unit* unit(void)
{
    static const Unit* found;
    if (! found)
    {
        found = &units[access(units[1].exe, F_OK) == 0];
#ifdef BM_HOST
        if (getenv("BM_UNIT"))
            found = &units[! strcmp(getenv("BM_UNIT"), units[1].key)];
#endif
    }
    return found;
}

int unit_named(const char* key, size_t length)
{
    for (int i = 0; i < 2; i++)
        if (strlen(units[i].key) == length && ! strncasecmp(units[i].key, key, length))
            return units[i].id;
    return 0;
}

const char* unit_release(void)
{
    struct stat st;
    long size = stat(unit()->exe, &st) == 0 ? (long) st.st_size : 0;
#ifdef BM_HOST
    if (getenv("BM_STOCK_SIZE"))
        size = atol(getenv("BM_STOCK_SIZE"));
#endif
    for (size_t i = 0; i < sizeof releases / sizeof *releases; i++)
        if (releases[i].unit == unit()->id && releases[i].size == size)
            return releases[i].release;
    return "";
}

int unit_of_release(const char* release)
{
    for (size_t i = 0; i < sizeof releases / sizeof *releases; i++)
        if (! strcmp(releases[i].release, release))
            return releases[i].unit;
    return 0;
}
