/*
 * GT4.VOL reader. Format notes and how each constant was checked:
 * docs/VOL_FORMAT.md.
 */
#include "vol.h"

#include "inflate.h"
#include "mod_merge.h"
#include "mod_manifest.h"
#include "platform/platform.h"
#ifdef __SWITCH__
#include <stdio.h>
#endif

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>

#define PAGE 0x800u
#define RoFS_MAGIC 0xACB990ADu /* bitwise NOT of "RoFS" */
#define GT4_TOC_PAGE 0x2159u   /* real index; page 0 holds a decoy GT3 index */
#define OFFSET_KEY 0x14ac327au /* index page offsets: v ^ (i*KEY + KEY) */
#define TOC_XOR 0x55u          /* index pages: inflate, then XOR every byte */
#define DATA_MAGIC 0xFFF7EEC5u /* compressed file: magic, -size, raw deflate */

typedef struct {
    uint32_t parent; /* node ID of the parent directory */
    char *name;
    uint8_t type;   /* 0 directory, 1 file, 2 compressed file, 3 loose file (pc/) */
    uint32_t node;  /* directories: own node ID */
    uint32_t page;  /* files: first page, relative to the data area; a folder
                       copy's entries: the parent directory's index */
    uint32_t size;  /* files: real size */
    uint32_t csize; /* compressed files: size on disc */
} vol_entry;

struct gt4_vol {
    plat_file *f;
    char *source;
    uint64_t base;     /* offset of GT4.VOL inside the file */
    uint64_t data;     /* offset of the data area */
    uint32_t toc_page; /* which page carried the real index (see candidates in open) */
    vol_entry *e;
    size_t n, cap;
    /* a folder copy: shared by everyone who opens it, its names in blocks */
    int folder, users; /* folder: 1 vol, 2 movies */
    struct name_block *names;
    size_t name_left;
    gt4_vol *next;
};
typedef struct name_block {
    struct name_block *next;
    char text[16384 - sizeof(void *)];
} name_block;

/* ---- an extracted copy: `make assets` writes the disc out as a folder ----
   <dir>/vol     GT4.VOL's files, one per file
   <dir>/movies  GT4L1.VOL's (the second layer's movie volume)
   <dir>/root    the disc's other files (CORE.GT4, SYSTEM.CNF, IRX/...)
   Anywhere a disc image path is taken, that folder works too. */
static int is_dir(const char *path)
{
    struct stat st;
    return path && !stat(path, &st) && S_ISDIR(st.st_mode);
}

static uint8_t *read_host_file(const char *path, size_t *size)
{
    plat_file *f = plat_file_open(path);
    uint8_t *data = NULL;
    uint64_t n = f ? plat_file_size(f) : 0;
    if (f && n <= 64u << 20 && (data = malloc(n ? (size_t)n : 1)) &&
        plat_file_read_at(f, 0, data, (size_t)n) != (size_t)n) {
        free(data);
        data = NULL;
    }
    if (f)
        plat_file_close(f);
    if (data && size)
        *size = (size_t)n;
    return data;
}

static uint8_t *read_extracted_root(const char *dir, const char *name, size_t *size)
{
    char full[1400];
    snprintf(full, sizeof full, "%s/root/%s", dir, name);
    return read_host_file(full, size);
}

static uint32_t le32(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint16_t le16(const uint8_t *p)
{
    return (uint16_t)(p[0] | p[1] << 8);
}
static uint32_t be32(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static int read_at(gt4_vol *v, uint64_t off, void *dst, size_t n)
{
    return plat_file_read_at(v->f, v->base + off, dst, n) == n;
}

/* A file in the ISO 9660 root directory of the disc's first or second layer. */
static int find_in_iso(plat_file *f, int second_layer, const char *name, uint64_t *offset,
                       uint32_t *file_size)
{
    uint8_t pvd[2048], dir[2048 * 4];
    if (plat_file_read_at(f, 16 * 2048, pvd, sizeof pvd) != sizeof pvd ||
        memcmp(pvd + 1, "CD001", 5))
        return 0;
    uint64_t layer = 0;
    size_t name_len = strlen(name);
    if (second_layer) {
        uint32_t sectors = le32(pvd + 80);
        if (sectors < 16)
            return 0;
        layer = (uint64_t)sectors - 16;
        if (plat_file_read_at(f, (layer + 16) * 2048, pvd, sizeof pvd) != sizeof pvd ||
            memcmp(pvd + 1, "CD001", 5))
            return 0;
    }
    uint32_t lba = le32(pvd + 156 + 2), size = le32(pvd + 156 + 10);
    if (size > sizeof dir)
        size = sizeof dir;
    if (plat_file_read_at(f, (layer + lba) * 2048, dir, size) != size)
        return 0;
    for (uint32_t pos = 0; pos < size;) {
        uint8_t len = dir[pos];
        if (!len) {
            pos = (pos / 2048 + 1) * 2048;
            continue;
        }
        if (len >= 33 && pos + len <= size && dir[pos + 32] >= name_len && name_len <= len - 33 &&
            !memcmp(dir + pos + 33, name, name_len)) {
            *offset = (layer + le32(dir + pos + 2)) * 2048;
            *file_size = le32(dir + pos + 10);
            return 1;
        }
        pos += len;
    }
    return 0;
}

/* A disc image: find GT4.VOL in the ISO 9660 root directory. */
static int locate_in_iso(gt4_vol *v, int movies)
{
    uint32_t size;
    return find_in_iso(v->f, movies, movies ? "GT4L1.VOL" : "GT4.VOL", &v->base, &size);
}

uint8_t *gt4_disc_read_root(const char *path, const char *name, size_t *size)
{
    if (is_dir(path))
        return read_extracted_root(path, name, size);
    plat_file *f = plat_file_open(path);
    uint64_t offset = 0;
    uint32_t n = 0;
    uint8_t *data = NULL;
    if (f && find_in_iso(f, 0, name, &offset, &n) && n && n <= 64u << 20 && (data = malloc(n))) {
        if (plat_file_read_at(f, offset, data, n) != n) {
            free(data);
            data = NULL;
        }
    }
    if (f)
        plat_file_close(f);
    if (data && size)
        *size = n;
    return data;
}

/* A file in a directory of the ISO 9660 tree, "IRX/LIBSD.IRX": each
   component looked up in its directory's records, the file's version
   (";1") ignored. */
uint8_t *gt4_disc_read_file(const char *path, const char *name, size_t *size)
{
    if (is_dir(path))
        return read_extracted_root(path, name, size);
    plat_file *f = plat_file_open(path);
    uint8_t pvd[2048], *dir = NULL, *data = NULL;
    if (!f)
        return NULL;
    if (plat_file_read_at(f, 16 * 2048, pvd, sizeof pvd) != sizeof pvd ||
        memcmp(pvd + 1, "CD001", 5))
        goto done;
    uint32_t lba = le32(pvd + 156 + 2), length = le32(pvd + 156 + 10);
    for (const char *part = name; *part;) {
        const char *end = strchr(part, '/');
        size_t n = end ? (size_t)(end - part) : strlen(part);
        if (!length || length > 1u << 20 || !(dir = malloc(length)) ||
            plat_file_read_at(f, (uint64_t)lba * 2048, dir, length) != length)
            goto done;
        int found = 0;
        for (uint32_t pos = 0; pos < length;) {
            uint8_t len = dir[pos];
            if (!len) {
                pos = (pos / 2048 + 1) * 2048;
                continue;
            }
            if (len >= 33 && pos + len <= length && dir[pos + 32] >= n && n <= (size_t)len - 33 &&
                !memcmp(dir + pos + 33, part, n) &&
                (dir[pos + 32] == n || dir[pos + 33 + n] == ';')) {
                lba = le32(dir + pos + 2);
                length = le32(dir + pos + 10);
                found = 1;
                break;
            }
            pos += len;
        }
        free(dir);
        dir = NULL;
        if (!found)
            goto done;
        part += n + (end != NULL);
    }
    if (length && length <= 64u << 20 && (data = malloc(length)) &&
        plat_file_read_at(f, (uint64_t)lba * 2048, data, length) != length) {
        free(data);
        data = NULL;
    }
    if (data && size)
        *size = length;
done:
    free(dir);
    plat_file_close(f);
    return data;
}

static int add(gt4_vol *v, const vol_entry *e)
{
    if (v->n == v->cap) {
        size_t cap = v->cap ? v->cap * 2 : 1024;
        vol_entry *ne = realloc(v->e, cap * sizeof *ne);
        if (!ne)
            return 0;
        v->e = ne;
        v->cap = cap;
    }
    v->e[v->n++] = *e;
    return 1;
}

/* One decompressed index page: header, records, and at the page end a table of
   u32 (offset | length << 16) read backwards. Entry pages pair (value, key):
   key = parent node (big-endian u32) + name; value = type byte + little-endian fields. */
static int parse_page(gt4_vol *v, const uint8_t *p)
{
    int is_index = (int16_t)le16(p);
    unsigned count = le16(p + 2);
    if (is_index)
        return 1; /* index pages only speed up lookups */
    /* The low bit of the count field is a FLAG, not part of the count. Measured
       2026-10-13 across every page of both discs: retail v2.00 always has it clear,
       the Spec II / online-beta disc always has it set on leaf pages (575 of 582).
       The pair count is therefore count >> 1. With that rule both discs parse with
       zero failing pages -- 18,562 entries retail, 27,242 Spec II -- where the old
       `count % 2` rejection failed 5 pages and refused the whole volume. */
    unsigned pairs = count >> 1;
    if (pairs * 4 > PAGE)
        return 0;
    for (unsigned i = 0; i < pairs * 2; i += 2) {
        uint32_t dv = le32(p + PAGE - 4 * (i + 1)), dk = le32(p + PAGE - 4 * (i + 2));
        const uint8_t *val = p + (dv & 0xffff), *key = p + (dk & 0xffff);
        unsigned vlen = dv >> 16, klen = dk >> 16;
        if ((dv & 0xffff) + vlen > PAGE || (dk & 0xffff) + klen > PAGE || klen < 4 || vlen < 1)
            return 0;
        vol_entry e = {0};
        e.parent = be32(key);
        e.name = malloc(klen - 4 + 1);
        if (!e.name)
            return 0;
        memcpy(e.name, key + 4, klen - 4);
        e.name[klen - 4] = 0;
        e.type = val[0];
        if (e.type == 0 && vlen >= 5) {
            e.node = le32(val + 1);
        } else if (e.type == 1 && vlen >= 13) {
            e.page = le32(val + 1);
            e.size = le32(val + 9);
        } else if (e.type == 2 && vlen >= 17) {
            e.page = le32(val + 1);
            e.csize = le32(val + 9);
            e.size = le32(val + 13);
        } else {
            free(e.name);
            return 0;
        }
        if (!add(v, &e)) {
            free(e.name);
            return 0;
        }
    }
    return 1;
}

/* A folder written by `make assets`: the same entry table, built from the
   tree (root node 1, as on the disc), each file read whole when asked for. */
static char *keep_name(gt4_vol *v, const char *name)
{
    size_t n = strlen(name) + 1;
    if (n > sizeof v->names->text)
        return NULL;
    if (n > v->name_left) {
        name_block *b = malloc(sizeof *b);
        if (!b)
            return NULL;
        b->next = v->names;
        v->names = b;
        v->name_left = sizeof b->text;
    }
    char *at = v->names->text + sizeof v->names->text - v->name_left;
    v->name_left -= n;
    return memcpy(at, name, n);
}

static int scan_folder(gt4_vol *v, const char *dir, uint32_t parent, uint32_t *next_node)
{
    uint32_t above = (uint32_t)v->n - 1; /* the directory's own entry */
    DIR *d = opendir(dir);
    if (!d)
        return 0;
    struct dirent *de;
    int ok = 1;
    while (ok && (de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
            continue;
        char full[1400];
        struct stat st;
        if ((size_t)snprintf(full, sizeof full, "%s/%s", dir, de->d_name) >= sizeof full ||
            stat(full, &st))
            continue;
        vol_entry e = {0};
        e.parent = parent;
        e.page = above;
        e.name = keep_name(v, de->d_name);
        if (!e.name) {
            ok = 0;
            break;
        }
        if (S_ISDIR(st.st_mode)) {
            e.type = 0;
            e.node = (*next_node)++;
            ok = add(v, &e) && scan_folder(v, full, e.node, next_node);
        } else {
            e.type = 3;
            e.size = (uint32_t)st.st_size;
            ok = add(v, &e);
        }
    }
    closedir(d);
    return ok;
}

#ifdef MOON_DC
/* The same from pc/vol.lst (tools/assets/file_list.py): one file to read, where
   walking the folder is three questions to the PC for each of 5000 files. */
static int scan_list(gt4_vol *v, uint32_t *next_node)
{
    enum { DEEP = 16 };
    char path[1400];
    uint32_t above[DEEP + 1] = {0}; /* the entry of the folder open at each depth */
    size_t size = 0, first = v->n;
    snprintf(path, sizeof path, "%s/vol.lst", v->source);
    char *text = (char *)read_host_file(path, &size), *at = text, *end = text + size;
    unsigned long lines = 0, n = 0;
    int ok = text && size > 6 && end[-1] == '\n' && !memcmp(text, "files ", 6);
    if (ok) {
        lines = strtoul(text + 6, &at, 10);
        vol_entry *e = lines < 65536 ? realloc(v->e, (first + lines) * sizeof *e) : NULL;
        ok = e && *at++ == '\n';
        if (e)
            v->e = e, v->cap = first + lines;
    }
    for (; ok && at < end; n++) {
        char *line = memchr(at, '\n', (size_t)(end - at)), *rest;
        *line = 0;
        unsigned long depth = strtoul(at, &rest, 10);
        vol_entry e = {0};
        ok = n < lines && depth < DEEP && *rest == ' ' && (!depth || above[depth]);
        if (!ok)
            break;
        e.type = rest[1] == '-' ? 0 : 3;
        if (e.type)
            e.size = (uint32_t)strtoul(rest + 1, &rest, 10);
        else
            rest += 2;
        e.page = above[depth];
        e.parent = v->e[e.page].node;
        e.node = e.type ? 0 : (*next_node)++;
        ok = *rest == ' ' && (e.name = keep_name(v, rest + 1)) && add(v, &e);
        if (!e.type)
            above[depth + 1] = (uint32_t)v->n - 1;
        at = line + 1;
    }
    free(text);
    if (ok && n == lines)
        return 1;
    v->n = first;
    *next_node = 2;
    return 0;
}
#endif

/* The open folder copies. Workers open them too. */
static gt4_vol *folders;
static char folders_lock;
static void lock_folders(void)
{
    while (__atomic_test_and_set(&folders_lock, __ATOMIC_ACQUIRE))
        nanosleep(&(struct timespec){0, 1000000}, NULL); /* the tools link no platform layer */
}
static void unlock_folders(void)
{
    __atomic_clear(&folders_lock, __ATOMIC_RELEASE);
}

static gt4_vol *scan_new_folder(const char *path, const char **err, int movies);
static gt4_vol *open_folder(const char *path, const char **err, int movies)
{
    gt4_vol *v;
    lock_folders();
    for (v = folders; v; v = v->next)
        if (v->folder == movies + 1 && !strcmp(v->source, path))
            break;
    if (v)
        v->users++;
    else if ((v = scan_new_folder(path, err, movies))) {
        v->users = 1;
        v->next = folders;
        folders = v;
    }
    unlock_folders();
    return v;
}

static void free_volume(gt4_vol *v);
static gt4_vol *scan_new_folder(const char *path, const char **err, int movies)
{
    gt4_vol *v = calloc(1, sizeof *v);
    char dir[1400];
    snprintf(dir, sizeof dir, "%s/%s", path, movies ? "movies" : "vol");
    if (!v || !(v->source = malloc(strlen(path) + 1))) {
        *err = "out of memory";
        free_volume(v);
        return NULL;
    }
    strcpy(v->source, path);
    v->folder = movies + 1;
    vol_entry root = {0};
    root.parent = 0;
    root.node = 1;
    root.name = keep_name(v, ".");
    uint32_t next_node = 2;
    if (!root.name || !add(v, &root) || !is_dir(dir) ||
#ifdef MOON_DC
        (!(!movies && scan_list(v, &next_node)) &&
         (printf("files: no usable %s/vol.lst (make dc writes it), walking %s: slow on a console\n",
                 path, dir),
          !scan_folder(v, dir, 1, &next_node)))) {
#else
        !scan_folder(v, dir, 1, &next_node)) {
#endif
        *err = "not an extracted disc folder (run make assets)";
        free_volume(v);
        return NULL;
    }
    vol_entry *fit = realloc(v->e, v->n * sizeof *fit);
    if (fit)
        v->e = fit, v->cap = v->n;
#ifdef MOON_DC
    printf("files: %u in %s\n", (unsigned)v->n, dir);
#endif
    return v;
}

static gt4_vol *open_volume(const char *path, const char **err, int movies)
{
    static const char *dummy;
    uint8_t h[0x40];
    if (!err)
        err = &dummy;
    if (is_dir(path))
        return open_folder(path, err, movies);
    gt4_vol *v = calloc(1, sizeof *v);
    if (!v) {
        *err = "out of memory";
        return NULL;
    }
    v->f = plat_file_open(path);
    if (!v->f) {
        *err = "cannot open file";
        free(v);
        return NULL;
    }
    v->source = malloc(strlen(path) + 1);
    if (!v->source) {
        *err = "out of memory";
        gt4_vol_close(v);
        return NULL;
    }
    strcpy(v->source, path);
    int located = locate_in_iso(v, movies);
    if (!located)
        v->base = 0; /* assume a bare GT4.VOL */
    if (getenv("MOON_VOL_TRACE"))
        fprintf(stderr, "vol: locate_in_iso=%d base=0x%llx (%.1f MB into the file)\n", located,
                (unsigned long long)v->base, v->base / 1048576.0);

    /* Find the RoFS index page. It is NOT at the same page on every GT4 build --
       measured on both discs, 2026-10-13:
         retail v2.00  SCUS-97328 -- page 0x2159  (toc_pages 407, hdr_pages 179)
         Spec II v1.10 SCUS-97436 -- page 0x22b7  (toc_pages 582, hdr_pages 7497)
       Page 0 carries the magic on BOTH discs (page_size 0x2f41, toc_pages 0) and is
       not the index, so the discriminator is the declared page size, not the magic
       alone. Approach: try the known retail page first (one read, unchanged
       behaviour), then scan forward for the first page that validates. */
    uint64_t toc = (uint64_t)GT4_TOC_PAGE * PAGE;
    int toc_found = 0;
    if (read_at(v, toc, h, sizeof h) && le32(h) == RoFS_MAGIC && le16(h + 0x10) == PAGE) {
        toc_found = 1;
        v->toc_page = GT4_TOC_PAGE;
    } else {
        enum { SCAN_LIMIT = 128 * 1024 * 1024, SCAN_CHUNK = 1 << 20 };
        uint8_t *buf = malloc(SCAN_CHUNK);
        if (buf) {
            for (uint64_t off = 0; off < SCAN_LIMIT && !toc_found; off += SCAN_CHUNK) {
                /* read_at() reports success, not a byte count: a short read means EOF. */
                if (!read_at(v, off, buf, SCAN_CHUNK))
                    break;
                for (size_t p = 0; p + sizeof h <= (size_t)SCAN_CHUNK; p += PAGE) {
                    if (le32(buf + p) == RoFS_MAGIC && le16(buf + p + 0x10) == PAGE) {
                        toc = off + p;
                        toc_found = 1;
                        v->toc_page = (uint32_t)(toc / PAGE);
                        memcpy(h, buf + p, sizeof h);
                        break;
                    }
                }
            }
            free(buf);
        }
    }
    if (!toc_found) {
        *err = "no GT4 RoFS index page found (not a supported GT4 volume?)";
        gt4_vol_close(v);
        return NULL;
    }
    if (getenv("MOON_VOL_TRACE"))
        fprintf(stderr, "vol: index at page 0x%x (toc_pages %u), source %s\n", v->toc_page,
                (unsigned)le16(h + 0x12), v->source);
    uint32_t toc_pages = le16(h + 0x12), header_pages = le32(h + 0x0c);
    v->data = toc + (uint64_t)header_pages * PAGE;

    uint32_t *offs = malloc(4u * (toc_pages + 1));
    uint8_t *page = malloc(PAGE);
    if (!offs || !page || !read_at(v, toc + 0x40, offs, 4u * (toc_pages + 1))) {
        *err = "cannot read index offsets";
        free(offs);
        free(page);
        gt4_vol_close(v);
        return NULL;
    }
    for (uint32_t i = 0; i <= toc_pages; i++)
        offs[i] = le32((uint8_t *)&offs[i]) ^ (i * OFFSET_KEY + OFFSET_KEY);

    uint8_t *packed = NULL;
    for (uint32_t i = 0; i < toc_pages; i++) {
        uint32_t len = offs[i + 1] - offs[i];
        uint8_t *np = realloc(packed, len);
        if (offs[i + 1] < offs[i] || !np || !read_at(v, toc + offs[i], np, len) ||
            core_inflate_raw(np, len, page, PAGE) != PAGE) {
            if (np)
                packed = np;
            *err = "broken index page";
            free(packed);
            free(offs);
            free(page);
            gt4_vol_close(v);
            return NULL;
        }
        packed = np;
        for (uint32_t k = 0; k < PAGE; k++)
            page[k] ^= TOC_XOR;
        if (!parse_page(v, page)) {
            *err = "unexpected index page layout";
            free(packed);
            free(offs);
            free(page);
            gt4_vol_close(v);
            return NULL;
        }
    }
    free(packed);
    free(offs);
    free(page);
    return v;
}

void gt4_vol_close(gt4_vol *v)
{
    if (!v)
        return;
    if (v->folder) {
        lock_folders();
        int last = !--v->users;
        for (gt4_vol **at = &folders; last && *at; at = &(*at)->next)
            if (*at == v) {
                *at = v->next;
                break;
            }
        unlock_folders();
        if (!last)
            return;
    }
    free_volume(v);
}

static void free_volume(gt4_vol *v)
{
    if (!v)
        return;
    for (size_t i = 0; !v->folder && i < v->n; i++)
        free(v->e[i].name);
    for (name_block *b = v->names, *next; b; b = next) {
        next = b->next;
        free(b);
    }
    free(v->e);
    if (v->f)
        plat_file_close(v->f);
    free(v->source);
    free(v);
}

const char *gt4_vol_source(const gt4_vol *v)
{
    return v ? v->source : NULL;
}

size_t gt4_vol_count(const gt4_vol *v)
{
    return v->n;
}

static const vol_entry *child(const gt4_vol *v, uint32_t parent, const char *name, size_t len)
{
    for (size_t i = 0; i < v->n; i++)
        if (v->e[i].parent == parent && strlen(v->e[i].name) == len &&
            !memcmp(v->e[i].name, name, len))
            return &v->e[i];
    return NULL;
}

/* Root directory is node 1 (the "." entry under parent 0). */
static const vol_entry *lookup(const gt4_vol *v, const char *path, uint32_t *dir_node)
{
    uint32_t node = 1;
    const vol_entry *e = NULL;
    while (*path) {
        while (*path == '/')
            path++;
        if (!*path)
            break;
        const char *end = strchr(path, '/');
        size_t len = end ? (size_t)(end - path) : strlen(path);
        if (e && e->type != 0)
            return NULL;
        e = child(v, node, path, len);
        if (!e)
            return NULL;
        if (e->type == 0)
            node = e->node;
        path += len;
    }
    if (dir_node)
        *dir_node = node;
    return e;
}

/* ---- the second source: a mod folder shadows the disc ----------------------
   docs/vulcan4/MODS-DESIGN.md -- "files shadow, lists merge". Which folders are
   in force is one decision, made in one place (mod_manifest.c: the launcher's
   MOON_OVERLAY, else the ticked list in <prefs>/mods.ini). Unset and unticked
   means the disc is the only source and the game behaves exactly as the 2005
   original (LAW 12, off by default). */
#define OVERLAY_MAX (64u << 20) /* the same ceiling the disc reads use */

/* Relative path, no traversal. "/car/menu/x" is a disc path -- the leading slash
   is the volume's root, not the filesystem's, so it is stripped. ".." is refused
   outright: the folder list comes from the environment and a mod is not an
   invitation to read the rest of the disk. */
static int overlay_relative(const char *path, const char **rel)
{
    while (*path == '/')
        path++;
    if (!*path)
        return 0;
    for (const char *p = path; *p; p++) {
        if (p[0] != '.' || p[1] != '.')
            continue;
        if (p[2] == '/' || p[2] == 0)
            return 0; /* ".." standing alone */
    }
    *rel = path;
    return 1;
}

uint8_t *gt4_overlay_read(const char *path, size_t *size)
{
    const char *roots = moon_mod_roots(), *rel = NULL;
    if (!*roots || !path || !overlay_relative(path, &rel))
        return NULL;
    for (const char *r = roots; *r;) {
        const char *end = strchr(r, ';');
        size_t len = end ? (size_t)(end - r) : strlen(r), path_len = strlen(rel);
        char full[1400];
        if (len && len + 1 + path_len + 1 <= sizeof full) {
            memcpy(full, r, len);
            full[len] = '/';
            memcpy(full + len + 1, rel, path_len + 1);
            plat_file *f = plat_file_open(full);
            if (f) {
                uint64_t n = plat_file_size(f);
                uint8_t *out = n && n <= OVERLAY_MAX ? malloc((size_t)n) : NULL;
                if (out && plat_file_read_at(f, 0, out, (size_t)n) == (size_t)n) {
                    plat_file_close(f);
                    if (size)
                        *size = (size_t)n;
                    if (getenv("MOON_OVERLAY_TRACE"))
                        fprintf(stderr, "overlay: served %s from %s (%llu bytes)\n", path, full,
                                (unsigned long long)n);
                    return out;
                }
                free(out);
                plat_file_close(f); /* present but unusable: try the next folder */
            }
        }
        r = end ? end + 1 : r + len;
    }
    return NULL;
}

/* A folder copy's file on the host: the folder, then each name down to it. */
static int host_path(const gt4_vol *v, const vol_entry *e, char *out, size_t cap)
{
    char full[1400], *at = full + sizeof full - 1;
    *at = 0;
    for (const vol_entry *p = e; p != v->e; p = &v->e[p->page]) {
        size_t n = strlen(p->name);
        if ((size_t)(at - full) < n + 1)
            return 0;
        at -= n;
        memcpy(at, p->name, n);
        *--at = '/';
    }
    int n = snprintf(out, cap, "%s/%s%s", v->source, v->folder == 2 ? "movies" : "vol", at);
    return n > 0 && (size_t)n < cap;
}
int gt4_vol_host_path(gt4_vol *v, const char *path, char *out, size_t cap)
{
    const vol_entry *e = v ? lookup(v, path, NULL) : NULL;
    return e && e->type == 3 && host_path(v, e, out, cap);
}

/* The disc's own copy. Unchanged from before the mod source existed. */
static uint8_t *read_entry(gt4_vol *v, const vol_entry *e, size_t *size)
{
    if (e->type == 3) {
        char full[1400];
        return host_path(v, e, full, sizeof full) ? read_host_file(full, size) : NULL;
    }
    uint8_t *out = malloc(e->size ? e->size : 1);
    if (!out)
        return NULL;
    uint64_t at = v->data + (uint64_t)e->page * PAGE;
#ifdef __SWITCH__
    uint64_t read_started = plat_time_ns();
#endif
    if (e->type == 1) {
        if (!read_at(v, at, out, e->size)) {
            free(out);
            return NULL;
        }
    } else {
        uint8_t *packed = malloc(e->csize);
        if (!packed || e->csize < 8 || !read_at(v, at, packed, e->csize) ||
            le32(packed) != DATA_MAGIC || (uint32_t)(-(int32_t)le32(packed + 4)) != e->size ||
            core_inflate_raw(packed + 8, e->csize - 8, out, e->size) != e->size) {
            free(packed);
            free(out);
            return NULL;
        }
        free(packed);
    }
#ifdef __SWITCH__
    /* Jonhline's Switch timing, kept: a slow disc read had to be visible. `path` is
       not a parameter here any more, so the entry's own name is reported. */
    uint64_t read_ns = plat_time_ns() - read_started;
    if (read_ns >= 20000000ull)
        fprintf(stderr, "Switch disc: %s, %u bytes, read/inflate %.2f ms\n", e->name, e->size,
                read_ns / 1e6);
#endif
    if (size)
        *size = e->size;
    return out;
}

uint8_t *gt4_vol_read(gt4_vol *v, const char *path, size_t *size)
{
    /* The mod source is consulted before the disc: a file that exists there
       shadows the disc's copy, and with no overlay set this is one getenv(). */
    size_t mod_size = 0;
    uint8_t *mod = gt4_overlay_read(path, &mod_size);
    const vol_entry *e = v ? lookup(v, path, NULL) : NULL;
    if (!e || e->type == 0) {
        if (size)
            *size = mod ? mod_size : 0;
        return mod; /* a mod-only path needs no volume */
    }
    size_t disc_size = 0;
    uint8_t *disc = read_entry(v, e, &disc_size);
    if (!mod) {
        if (size)
            *size = disc_size;
        return disc;
    }
    if (!disc) { /* the disc's copy is unreadable: the mod's stands */
        if (size)
            *size = mod_size;
        return mod;
    }
    /* Both sources have it. A LIST merges -- the disc's rows are kept and the
       mod's are added, so its 722 cars do not vanish -- and an ordinary FILE
       shadows (docs/vulcan4/MODS-DESIGN.md). */
    if (moon_mod_is_table(disc, disc_size) && moon_mod_is_table(mod, mod_size)) {
        const char *why = NULL;
        size_t merged_size = 0;
        uint8_t *merged = moon_mod_merge_table(disc, disc_size, mod, mod_size, &merged_size, &why);
        free(mod);
        if (merged) {
            free(disc);
            if (size)
                *size = merged_size;
            return merged;
        }
        fprintf(stderr, "mod: %s: %s -- the disc's own table is used\n", path,
                why ? why : "cannot merge");
        if (size)
            *size = disc_size;
        return disc;
    }
    free(disc);
    if (size)
        *size = mod_size;
    return mod; /* a file: the mod's copy wins */
}

uint8_t *gt4_vol_read_course(gt4_vol *v, const char *name, size_t *size)
{
    char path[1400];
#ifdef MOON_DC
    if (v && v->folder) {
        snprintf(path, sizeof path, "%s/dc/crs/%s.crs", v->source, name);
        uint8_t *kept = read_host_file(path, size);
        if (kept)
            return kept;
    }
#endif
    snprintf(path, sizeof path, "/crs/%s", name);
    return gt4_vol_read(v, path, size);
}

uint8_t *gt4_vol_read_disc(gt4_vol *v, const char *path, size_t *size)
{
    const vol_entry *e = v ? lookup(v, path, NULL) : NULL;
    return e && e->type != 0 ? read_entry(v, e, size) : NULL;
}

int gt4_vol_list(gt4_vol *v, const char *dir, gt4_vol_list_fn fn, void *user)
{
    uint32_t node = 1;
    const vol_entry *d = lookup(v, dir, &node);
    if (d && d->type != 0)
        return 0;
    for (size_t i = 0; i < v->n; i++)
        if (v->e[i].parent == node && strcmp(v->e[i].name, "."))
            fn(user, v->e[i].name, v->e[i].type == 0, v->e[i].size);
    return 1;
}

gt4_vol *gt4_vol_open(const char *path, const char **err)
{
    return open_volume(path, err, 0);
}
gt4_vol *gt4_vol_open_movies(const char *path, const char **err)
{
    return open_volume(path, err, 1);
}
