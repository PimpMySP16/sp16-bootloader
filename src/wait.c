/* The wait: why a stick can stay in when the SP-16 is switched on.
 *
 * At power-on the SP-16's own start and the stick race. The unit looks for autoexec.bin once, when it has mounted the
 * stick, and needs a loop device for it. At about every second start the stick is faster than those are made: then no menu
 * comes up, and nothing tries again. No file on the stick can change that.
 *
 * But before the partition, the unit looks at the whole drive, and its vol_id follows a FAT32 root folder there, up to
 * 100 clusters of it. So the empty space before the partition gets one that is scattered over the drive, in
 * a circle. Reading it takes the unit longer than making its loop devices. On an SP-16 ten starts of ten
 * came up with an earlier form of this, which makes it read the same; without, five of nine did (2026-12-31).
 *
 * Nothing else takes the drive for FAT32: the sectors of this one have 8192 bytes, and Linux, macOS and Windows take at
 * most 4096. The partition and its files are not touched. What is written: the first sector's bytes 0 to 89 (a PC's start
 * code, or nothing), and up to 512 KB of empty space behind it. In this order, so that a cut leaves the stick as it was or
 * with the whole wait: the old first sector goes to FIRST_SECTOR on the stick, then the space, then the first sector.
 *
 * DriftOS, AGPL-3.0-only. */
#include "install/install.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#define FIRST_SECTOR OWN "/first-sector.bin"
#define MARK "SP16WAIT"
#define SECTOR 512
#define UNIT 16    /* sectors: what this FAT32 calls one */
#define CLUSTER 8  /* units */
#define STEPS 110  /* clusters in the circle */
#define UNITS 65   /* of the space, with the first sector's */
#define SIGNATURE 121 /* the entry where vol_id wants to see "rrAa" */

static uint32_t get32(const uint8_t* from) { return from[0] | from[1] << 8 | from[2] << 16 | (uint32_t) from[3] << 24; }
static void put16(uint8_t* to, unsigned value) { to[0] = (uint8_t) value, to[1] = (uint8_t) (value >> 8); }
static void put32(uint8_t* to, uint32_t value) { put16(to, value & 0xffff), put16(to + 2, value >> 16); }

static int is_empty(const uint8_t* from, size_t size)
{
    while (size && ! *from)
        from++, size--;
    return ! size;
}

/* The stick's only partition, or why there is none for this */
static const char* find_partition(const uint8_t* first, uint32_t* start, uint32_t* count)
{
    static const uint8_t fat[] = {0x01, 0x04, 0x06, 0x0b, 0x0c, 0x0e};
    int found = 0;
    if (first[510] != 0x55 || first[511] != 0xaa)
        return "the stick has no partition table";
    for (const uint8_t* entry = first + 446; entry < first + 510; entry += 16)
    {
        if (is_empty(entry, 16))
            continue;
        if (found++)
            return "the stick has more than one partition";
        if ((entry[0] & 0x7f) || ! memchr(fat, entry[4], sizeof fat))
            return "the stick has another kind of partition table";
        *start = get32(entry + 8), *count = get32(entry + 12);
    }
    return found ? NULL : "the stick has no partition table";
}

/* Puts the wait into `first`, a copy of the first sector, and `space`, UNITS units of zeros from the start of the drive.
 * Returns how many of those it takes, or 0 when there is no room. */
static uint32_t make_wait(uint8_t* first, uint8_t* space, uint32_t start, uint32_t count)
{
    const uint32_t units = start / UNIT < UNITS ? start / UNIT : UNITS, end = (uint32_t) (((uint64_t) start + count) / UNIT);
    uint8_t* const table = space + UNIT * SECTOR;
    if (units < 2 || end < units + 2 * CLUSTER)
        return 0;
    const uint32_t entries = (units - 1) * UNIT * SECTOR / 4, clusters = (end - units) / CLUSTER;
    const uint32_t step = ((clusters < entries ? clusters : entries) - 1) / STEPS;
    if (! step)
        return 0;
    for (uint32_t i = 0; i < STEPS; i++)
    {
        const uint32_t at = 2 + i * step, next = 2 + (i + 1) % STEPS * step;
        put32(table + 4 * (at + (at == SIGNATURE)), next + (next == SIGNATURE));
    }
    memcpy(table, "RRaA", 4), memcpy(table + 4 * SIGNATURE, "rrAa", 4);

    if (! is_empty(first, 3)) /* a PC's start code: what is left of it makes the PC try its next drive (INT 18h) */
        memcpy(first, "\xcd\x18\xf4", 3);
    memset(first + 3, 0, 87);
    memcpy(first + 3, MARK, 8);
    put16(first + 11, UNIT * SECTOR), first[13] = CLUSTER;
    put16(first + 14, 1), first[16] = 1, first[21] = 0xf8; /* one unit, then one table */
    put32(first + 32, end), put32(first + 36, units - 1);
    put32(first + 44, 2), put16(first + 48, 1);
    memcpy(first + 82, "FAT32   ", 8);
    return units;
}

/* ---- the drive ---- */
/* From and to the drive itself. Through the kernel's memory for the whole drive, the partition's first sector could be
 * written again with what it once was. */
static int drive_open(const char* path)
{
    const int fd = open(path, O_RDWR | O_DIRECT | O_CLOEXEC);
#ifdef BM_HOST
    if (fd < 0 && errno == EINVAL) /* a picture of a stick, in RAM */
        return open(path, O_RDWR | O_CLOEXEC);
#endif
    return fd;
}
static int drive_read(int fd, void* to, uint32_t sector, uint32_t sectors)
{
    size_t done = 0;
    while (done < (size_t) sectors * SECTOR)
    {
        const ssize_t n = pread(fd, (char*) to + done, (size_t) sectors * SECTOR - done, (off_t) sector * SECTOR + (off_t) done);
        if (n <= 0 || n % SECTOR)
            return -1;
        done += (size_t) n;
    }
    return 0;
}
/* 0: it is on the drive. `check`, as large as `from`, gets what the drive says. */
static int drive_write(int fd, const void* from, uint32_t sector, uint32_t sectors, void* check)
{
    size_t done = 0;
#ifdef BM_HOST
    static int writes; /* the tests cut the power: in the middle of this one, or right before it */
    const char* cut = getenv("BM_WAIT_CUT");
    if (cut && atoi(cut) == ++writes)
    {
        const char* part = strchr(cut, ':');
        if (part && pwrite(fd, from, (size_t) atoi(part + 1) * SECTOR, (off_t) sector * SECTOR) < 0)
            perror("cut");
        _exit(9);
    }
#endif
    while (done < (size_t) sectors * SECTOR)
    {
        const ssize_t n = pwrite(fd, (const char*) from + done, (size_t) sectors * SECTOR - done, (off_t) sector * SECTOR + (off_t) done);
        if (n <= 0 || n % SECTOR)
            return -1;
        done += (size_t) n;
    }
    return fsync(fd) != 0 || drive_read(fd, check, sector, sectors) != 0 || memcmp(from, check, (size_t) sectors * SECTOR) != 0 ? -1 : 0;
}

/* The whole drive of the partition that the stick's folder is on, and where that begins. Only a USB stick's: this launcher
 * can also run from the storage inside the unit. */
static int find_drive(const char* stick, char* drive, size_t size, uint32_t* start)
{
#ifdef BM_HOST
    const char *picture = getenv("BM_DISK"), *at = getenv("BM_START");
    (void) stick, *start = at ? (uint32_t) atoi(at) : 0;
    return picture ? snprintf(drive, size, "%s", picture) < (int) size ? 0 : -1 : -1;
#else
    char line[1024], device[128], folder[PATH_LEN], name[64] = "", *slash;
    Path path, real;
    unsigned at;
    FILE* f = fopen("/proc/mounts", "r");
    while (f && fgets(line, sizeof line, f))
        if (sscanf(line, "%127s %511s", device, folder) == 2 && ! strcmp(folder, stick)) /* the last one is on top */
            snprintf(name, sizeof name, "%.63s", ! strncmp(device, "/dev/", 5) ? device + 5 : "");
    if (f)
        fclose(f);
    if (strncmp(name, "sd", 2) != 0 || strchr(name, '/'))
        return -1;
    snprintf(path, sizeof path, "/sys/class/block/%s", name);
    char* const found = realpath(path, NULL); /* .../usb1/.../block/sda/sda1 */
    snprintf(real, sizeof real, "%s", found ? found : "");
    free(found);
    snprintf(path, sizeof path, "/sys/class/block/%s/start", name);
    f = fopen(path, "r");
    const int is_partition = f && fscanf(f, "%u", &at) == 1;
    if (f)
        fclose(f);
    if (! strstr(real, "/usb"))
        return -1;
    *start = is_partition ? at : 0;
    if (is_partition && (slash = strrchr(real, '/')) != NULL)
        *slash = 0;
    return snprintf(drive, size, "/dev/%s", base_name(real)) < (int) size ? 0 : -1;
#endif
}

/* What makes a PC start from the stick, and would not do so any more */
static int starts_a_pc(const char* stick)
{
    static const char* const names[] = {"bootmgr", "ntldr", "io.sys", "kernel.sys", "ldlinux.sys", "grldr", "syslinux", "isolinux"};
    Path path;
    for (size_t i = 0; i < sizeof names / sizeof *names; i++)
        if (join(path, stick, names[i]) == 0 && exists(path))
            return 1;
    return 0;
}

static int save_first_sector(const char* stick, const uint8_t* first)
{
    Path folder, path;
    return join(folder, stick, OWN) != 0 || join(path, stick, FIRST_SECTOR) != 0 || make_folders(folder) != 0 ||
                   replace_file(path, first, SECTOR) != 0
               ? -1
               : 0;
}

/* wait=no: bytes 0 to 89 as they were, then the space empty */
static const char* take_away(int fd, const char* stick, uint8_t* first, uint8_t* space, uint8_t* check, uint32_t units)
{
    Path path;
    size_t size = 0;
    char* before = join(path, stick, FIRST_SECTOR) == 0 ? read_text(path, SECTOR, &size) : NULL;
    if (before && size == SECTOR && memcmp(before + 3, MARK, 8) != 0)
        memcpy(first, before, 90);
    else
        memset(first, 0, 90);
    free(before);
    memset(space, 0, (size_t) UNITS * UNIT * SECTOR);
    if (drive_write(fd, first, 0, 1, check) != 0 || (units > 1 && drive_write(fd, space + SECTOR, 1, units * UNIT - 1, check) != 0))
        return "the stick does not take it";
    return NULL;
}

/* Why the stick cannot have the wait, or NULL when it has it. `later`: only this time. */
static const char* add(const char* stick, int fd, uint32_t mounted, int wanted, int* later, int* changed)
{
    const size_t size = (size_t) UNITS * UNIT * SECTOR;
    void* memory = NULL;
    uint32_t start = 0, count = 0;
    uint64_t bytes = 0;
    struct stat st;
    int sector = SECTOR;
    const char* why = NULL;
    *later = 1;
    if (posix_memalign(&memory, 4096, 3 * size + 2 * 4096) != 0)
        return "no memory";
    uint8_t *const first = memory, *const before = first + 4096, *const space = before + 4096, *const there = space + size, *const check = there + size;
    memset(memory, 0, 3 * size + 2 * 4096);
    if (fstat(fd, &st) != 0 || (S_ISBLK(st.st_mode) && (ioctl(fd, BLKSSZGET, &sector) != 0 || ioctl(fd, BLKGETSIZE64, &bytes) != 0)))
        why = "the stick does not say how large it is";
    else if (sector != SECTOR)
        *later = 0, why = "the stick has other sectors";
    else if (drive_read(fd, first, 0, 1) != 0)
        why = "the stick cannot be read";
    else if ((why = mounted ? find_partition(first, &start, &count) : "the stick has no partition table") != NULL)
        *later = 0;
    else if (mounted != start)
        *later = 0, why = "the stick has another kind of partition table";
    else if (((uint64_t) start + count) * SECTOR > (S_ISBLK(st.st_mode) ? bytes : (uint64_t) st.st_size))
        *later = 0, why = "the partition is larger than the stick";
    if (why)
    {
        free(memory);
        return why;
    }

    memcpy(before, first, SECTOR);
    const int own_start = is_empty(first, 3) || ! memcmp(first, "\xcd\x18\xf4", 3);
    const int ours = own_start && ! memcmp(first + 3, MARK, 8); /* of this launcher or another one: so is the space */
    const uint32_t units = make_wait(first, space, start, count), rest = units * UNIT - 1; /* sectors behind the first */
    if (! wanted && ours)
        why = take_away(fd, stick, first, space, check, units), *changed = ! why;
    else if (! wanted)
        why = NULL;
    else if (! units)
        *later = 0, why = "there is no room before the partition";
    else if (! memcmp(before, first, SECTOR))
        why = NULL; /* it is there, whole: this sector was the last */
    else if (! ours && ! is_empty(before, 90) && starts_a_pc(stick))
        *later = 0, why = "a PC can start from this stick";
    else if (drive_read(fd, there, 0, units * UNIT) != 0)
        why = "the stick cannot be read";
    else
    {
        for (uint32_t i = 1; i <= rest && ! ours && ! why; i++) /* what a cut left is from here, too */
            if (! is_empty(there + i * SECTOR, SECTOR) && memcmp(there + i * SECTOR, space + i * SECTOR, SECTOR) != 0)
                *later = 0, why = "something else is before the partition";
        if (why)
            ;
        else if (! ours && save_first_sector(stick, before) != 0)
            why = "the first sector could not be saved on the stick";
        else if (drive_write(fd, space + SECTOR, 1, rest, check) != 0)
            why = "the stick does not take it";
        else if (drive_write(fd, first, 0, 1, check) != 0)
        {
            why = "the stick does not take it";
            (void) drive_write(fd, before, 0, 1, check);
        }
        else
            *changed = 1;
    }
    free(memory);
    return why;
}

int stick_wait(const char* stick, int wanted) /* after use_stick() */
{
    Path drive;
    uint32_t start = 0;
    int later = 1, changed = 0;
    if (unit()->id != UNIT_SP16 || find_drive(stick, drive, sizeof drive, &start) != 0)
        return 1;
    const int closed = stick_is_closed(), fd = closed ? -1 : drive_open(drive);
    const char* why = closed ? "the stick is read-only" : fd < 0 ? strerror(errno) : add(stick, fd, start, wanted, &later, &changed);
    if (fd >= 0)
        close(fd);
    if (why)
        boot_log("the wait at power-on is not %s: %s", wanted ? "on this stick" : "taken away", why);
    else
        boot_log("the wait at power-on %s", ! wanted ? changed ? "is taken away (wait=no)" : "is off (wait=no)" : changed ? "is added to this stick" : "is on this stick");
    return ! wanted || ! why || later;
}
