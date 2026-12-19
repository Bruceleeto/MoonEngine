/*
 * make assets: the disc's files that the Dreamcast build reads as they are.
 *
 *   gt4_extract <disc.iso> <out dir>
 *
 *   <out>/vol     files of GT4.VOL (inflated), one host file each
 *   <out>/root    the disc's other ISO 9660 files that are read
 *
 * What gt4_dcmesh converts it takes from the disc image itself, so those
 * originals are never written out; nor are those nothing can use yet. Both
 * are in left_out[] below. The disc image is only read. Mods are not applied
 * (gt4_vol_read_disc).
 */
#include "vol.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static unsigned long long files, bytes;
static int failures;

static int make_dirs(const char *path)
{
    char tmp[1400];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 1; *p; p++)
        if (*p == '/') {
            *p = 0;
            if (mkdir(tmp, 0755) && errno != EEXIST)
                return 0;
            *p = '/';
        }
    return !mkdir(tmp, 0755) || errno == EEXIST;
}

static int write_file(const char *path, const void *data, size_t n)
{
    FILE *f = fopen(path, "wb");
    int ok = f && fwrite(data, 1, n, f) == n;
    if (f && fclose(f))
        ok = 0;
    if (!ok)
        fprintf(stderr, "extract: cannot write %s\n", path);
    return ok;
}

/* ---- what stays on the disc image ---------------------------------------- */

static struct {
    const char *path, *end; /* a path's start, and its end if only such files */
    const char *todo;       /* still to be converted: what it is */
    unsigned long long bytes;
} left_out[] = {
    /* converted: see gt4_dcmesh.c */
    {"/car/", "", NULL, 0}, /* but see driver_only() */
    {"/piece/", ".img", NULL, 0},
    {"/wheel/", "", NULL, 0},
    {"/wing/", "", NULL, 0},
    /* TO DO: the Dreamcast has no use for these until they are converted too.
       When one is, its converter reads it from the disc image as well. */
    {"/bgm/", "", "music, to ADPCM", 0},
    {"/narration/", "", "voices, to ADPCM", 0},
    {"/sound/", "", "engine and effect sounds, to ADPCM", 0},
};
static unsigned long long movie_bytes;

static int stays_on_disc(const char *path, uint32_t size)
{
    size_t n = strlen(path);
    if (!strcmp(path, "/bgm/us/ads.inf")) /* the list of the music, for the menus */
        return 0;
    /* tracks: <name> is converted, <name>.ad and bestline/ are read */
    if (!strncmp(path, "/crs/", 5) && !strchr(path + 5, '/'))
        return n < 3 || strcmp(path + n - 3, ".ad");
    for (size_t i = 0; i < sizeof left_out / sizeof *left_out; i++) {
        size_t e = strlen(left_out[i].end);
        if (!strncmp(path, left_out[i].path, strlen(left_out[i].path)) && n >= e &&
            !strcmp(path + n - e, left_out[i].end)) {
            left_out[i].bytes += size;
            return 1;
        }
    }
    return 0;
}

static uint32_t le32(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

/* A car without its models: the CAR4 header, its info block and where the
   driver sits (gt4_driver_car_read), which places the licence tests' scene
   (car_model_race_driver). 0: not such a file. */
static size_t driver_only(const uint8_t *d, size_t n, uint8_t out[0x180])
{
    enum { HEAD = 0x40, INFO = 0x54, GEOMETRY = 0xc4, AT = HEAD + INFO };
    if (n < HEAD || memcmp(d, "CAR4", 4))
        return 0;
    size_t info = le32(d + 16);
    if (!info || info > n || n - info < INFO)
        return 0;
    size_t g = le32(d + info + 0x50), len = g && g < n ? n - g : 0;
    if (len > GEOMETRY)
        len = GEOMETRY;
    memset(out, 0, 0x180);
    memcpy(out, "CAR4", 4);
    out[16] = HEAD;
    memcpy(out + HEAD, d + info, INFO);
    memset(out + HEAD + 0x50, 0, 4);
    if (len)
        out[HEAD + 0x50] = AT;
    memcpy(out + AT, d + g, len);
    return AT + len;
}

/* ---- a volume, walked with gt4_vol_list ---------------------------------- */

typedef struct {
    gt4_vol *vol;
    const char *out; /* <out>/vol; NULL: count the bytes */
    char dir[1024];  /* volume path of the directory being listed */
    char made[1400];
} walk;

static void walk_dir(walk *w);

static void on_entry(void *user, const char *name, int is_dir, uint32_t size)
{
    walk *w = user;
    char path[1024], host[1400];
    snprintf(path, sizeof path, "%s/%s", strcmp(w->dir, "/") ? w->dir : "", name);
    snprintf(host, sizeof host, "%s%s", w->out, path);
    if (is_dir) {
        walk sub = *w;
        snprintf(sub.dir, sizeof sub.dir, "%s", path);
        walk_dir(&sub);
        return;
    }
    if (!w->out) { /* only counted */
        movie_bytes += size;
        return;
    }
    int driver = !strncmp(path, "/car/lod/", 9) || !strncmp(path, "/car/open/", 10);
    if (!driver && stays_on_disc(path, size))
        return;
    size_t n = 0;
    uint8_t *data = gt4_vol_read_disc(w->vol, path, &n), small[0x180];
    if (driver && data) {
        n = driver_only(data, n, small);
        if (!n) { /* not a car */
            free(data);
            return;
        }
        memcpy(data, small, n); /* a CAR4 is longer than this */
    }
    if (!data && size) {
        fprintf(stderr, "extract: cannot read %s\n", path);
        failures++;
        return;
    }
    snprintf(w->made, sizeof w->made, "%s%s", w->out, strcmp(w->dir, "/") ? w->dir : "");
    if (!make_dirs(w->made)) {
        fprintf(stderr, "extract: cannot make %s\n", w->made);
        failures++;
        free(data);
        return;
    }
    if (!write_file(host, data ? data : (const uint8_t *)"", data ? n : 0))
        failures++;
    files++;
    bytes += n;
    if (files % 2000 == 0)
        fprintf(stderr, "extract: %llu files, %.0f MB\n", files, bytes / 1048576.0);
    free(data);
}

static void walk_dir(walk *w)
{
    gt4_vol_list(w->vol, w->dir, on_entry, w);
}

static void extract_volume(gt4_vol *vol, const char *out)
{
    walk w = {vol, out, "/", ""};
    walk_dir(&w);
}

/* ---- the ISO 9660 tree (first layer), the volumes left out --------------- */

static void iso_dir(FILE *iso, uint32_t lba, uint32_t length, const char *host)
{
    uint8_t *dir = length && length <= (1u << 20) ? malloc(length) : NULL;
    if (!dir || fseeko(iso, (off_t)lba * 2048, SEEK_SET) || fread(dir, 1, length, iso) != length) {
        free(dir);
        failures++;
        return;
    }
    for (uint32_t pos = 0; pos < length;) {
        uint8_t len = dir[pos];
        if (!len) {
            pos = (pos / 2048 + 1) * 2048;
            continue;
        }
        if (len < 34 || pos + len > length)
            break;
        uint8_t name_len = dir[pos + 32], flags = dir[pos + 25];
        const char *raw = (const char *)dir + pos + 33;
        uint32_t at = le32(dir + pos + 2), size = le32(dir + pos + 10);
        pos += len;
        if (name_len == 1 && (raw[0] == 0 || raw[0] == 1))
            continue; /* "." and ".." */
        char name[256];
        size_t n = 0;
        while (n < name_len && raw[n] != ';' && n < sizeof name - 1) {
            name[n] = raw[n];
            n++;
        }
        name[n] = 0;
        char path[1400];
        snprintf(path, sizeof path, "%s/%s", host, name);
        /* the PS2's drivers and printers are in the folders; the volumes are
           vol/ and the movies; CORE.GT4 is CORE.BIN (gt4_dcmesh --core) */
        if (flags & 2 || (strcmp(name, "SYSTEM.CNF") && strcmp(name, "SCUS_973.28")))
            continue;
        uint8_t *data = malloc(size ? size : 1);
        if (!data || fseeko(iso, (off_t)at * 2048, SEEK_SET) ||
            fread(data, 1, size, iso) != size || !write_file(path, data, size)) {
            fprintf(stderr, "extract: cannot copy %s\n", path);
            failures++;
        } else {
            files++;
            bytes += size;
        }
        free(data);
    }
    free(dir);
}

static int extract_root(const char *disc, const char *out)
{
    FILE *iso = fopen(disc, "rb");
    uint8_t pvd[2048];
    if (!iso || fseeko(iso, 16 * 2048, SEEK_SET) || fread(pvd, 1, sizeof pvd, iso) != sizeof pvd ||
        memcmp(pvd + 1, "CD001", 5)) {
        if (iso)
            fclose(iso);
        return 0;
    }
    if (make_dirs(out))
        iso_dir(iso, le32(pvd + 156 + 2), le32(pvd + 156 + 10), out);
    fclose(iso);
    return 1;
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s <disc.iso> <out dir>\n", argv[0]);
        return 2;
    }
    const char *disc = argv[1], *out = argv[2], *err = NULL;
    char dir[1400];

    gt4_vol *vol = gt4_vol_open(disc, &err);
    if (!vol) {
        fprintf(stderr, "extract: %s: %s\n", disc, err ? err : "cannot open");
        return 1;
    }
    snprintf(dir, sizeof dir, "%s/vol", out);
    fprintf(stderr, "extract: GT4.VOL (%zu entries) -> %s\n", gt4_vol_count(vol), dir);
    extract_volume(vol, dir);
    gt4_vol_close(vol);

    gt4_vol *movies = gt4_vol_open_movies(disc, &err);
    if (movies) {
        extract_volume(movies, NULL);
        gt4_vol_close(movies);
    } else {
        fprintf(stderr, "extract: no movie volume (%s)\n", err ? err : "?");
    }

    snprintf(dir, sizeof dir, "%s/root", out);
    fprintf(stderr, "extract: disc files -> %s\n", dir);
    if (!extract_root(disc, dir)) {
        fprintf(stderr, "extract: %s: not an ISO 9660 image\n", disc);
        failures++;
    }

    fprintf(stderr, "extract: %llu files, %.1f MB, %d failures\n", files, bytes / 1048576.0,
            failures);
    printf("Left on the disc image, STILL TO CONVERT for the Dreamcast:\n");
    printf("  %5.0f MB  movies\n", movie_bytes / 1048576.0);
    for (size_t i = 0; i < sizeof left_out / sizeof *left_out; i++)
        if (left_out[i].todo)
            printf("  %5.0f MB  %s\n", left_out[i].bytes / 1048576.0, left_out[i].todo);
    return failures ? 1 : 0;
}
