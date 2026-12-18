/*
 * make assets: the disc image written out as a folder the game runs from.
 *
 *   gt4_extract <disc.iso> <out dir>
 *
 *   <out>/vol     every file in GT4.VOL (inflated), one host file each
 *   <out>/movies  every file in GT4L1.VOL, the second layer's movie volume
 *   <out>/root    the disc's other ISO 9660 files (CORE.GT4, SYSTEM.CNF,
 *                 IRX/...), the two volumes left out
 *
 * The disc image is only read. Mods are not applied (gt4_vol_read_disc).
 * Later conversion steps (PVR textures, ADPCM, ...) read from and write to
 * the same folder.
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

/* ---- a volume, walked with gt4_vol_list ---------------------------------- */

typedef struct {
    gt4_vol *vol;
    const char *out; /* <out>/vol or <out>/movies */
    char dir[1024];  /* volume path of the directory being listed */
} walk;

static void walk_dir(walk *w);

static void on_entry(void *user, const char *name, int is_dir, uint32_t size)
{
    walk *w = user;
    char path[1024], host[1400];
    snprintf(path, sizeof path, "%s/%s", strcmp(w->dir, "/") ? w->dir : "", name);
    snprintf(host, sizeof host, "%s%s", w->out, path);
    if (is_dir) {
        if (!make_dirs(host)) {
            fprintf(stderr, "extract: cannot make %s\n", host);
            failures++;
            return;
        }
        walk sub = *w;
        snprintf(sub.dir, sizeof sub.dir, "%s", path);
        walk_dir(&sub);
        return;
    }
    size_t n = 0;
    uint8_t *data = gt4_vol_read_disc(w->vol, path, &n);
    if (!data && size) {
        fprintf(stderr, "extract: cannot read %s\n", path);
        failures++;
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

static int extract_volume(gt4_vol *vol, const char *out)
{
    walk w = {vol, out, "/"};
    if (!make_dirs(out))
        return 0;
    walk_dir(&w);
    return 1;
}

/* ---- the ISO 9660 tree (first layer), the volumes left out --------------- */

static uint32_t le32(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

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
        if (flags & 2) {
            if (make_dirs(path))
                iso_dir(iso, at, size, path);
            continue;
        }
        if (!strcmp(name, "GT4.VOL") || !strcmp(name, "GT4L1.VOL"))
            continue; /* unpacked into vol/ and movies/ */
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
        snprintf(dir, sizeof dir, "%s/movies", out);
        fprintf(stderr, "extract: GT4L1.VOL (%zu entries) -> %s\n", gt4_vol_count(movies), dir);
        extract_volume(movies, dir);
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
    return failures ? 1 : 0;
}
