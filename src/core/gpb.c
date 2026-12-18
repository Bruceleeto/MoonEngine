#include "gpb.h"

#include "inflate.h"
#include "platform/platform.h"

#include <stdlib.h>
#include <string.h>

static uint32_t le32(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

/* An index: the file up to its first asset, the (unused) word at 4 set to that
   length, and the file's path after it. */
uint8_t *gpb_open_index(const char *path, size_t *size)
{
    uint8_t h[16], *out = NULL;
    plat_file *f = plat_file_open(path);
    if (!f)
        return NULL;
    uint64_t total = plat_file_size(f);
    uint32_t n = plat_file_read_at(f, 0, h, 16) == 16 && !memcmp(h, "gpb2", 4) ? le32(h + 12) : 0;
    if (n && total < (64u << 20) && 16 + 16ull * n <= total) {
        uint8_t *pairs = malloc(16 * (size_t)n);
        uint32_t head = (uint32_t)total;
        if (pairs && plat_file_read_at(f, 16, pairs, 16 * (size_t)n) == 16 * (size_t)n) {
            for (uint32_t i = 0; i < n; i++)
                if (le32(pairs + 16 * i + 4) < head)
                    head = le32(pairs + 16 * i + 4);
            for (uint32_t i = 0; i < n; i++)
                if (le32(pairs + 16 * i) >= head)
                    head = 0; /* names among the assets: not laid out this way */
        } else
            head = 0;
        free(pairs);
        if (head >= 16 + 16 * n && (out = malloc(head + strlen(path) + 1))) {
            int ok = plat_file_read_at(f, 0, out, head) == head;
            for (uint32_t i = 0; ok && i < n; i++) { /* every name ends in here */
                uint32_t at = le32(out + 16 + 16 * i);
                ok = memchr(out + at, 0, head - at) != NULL;
            }
            if (ok) {
                for (int i = 0; i < 4; i++)
                    out[4 + i] = (uint8_t)(head >> (8 * i));
                strcpy((char *)out + head, path);
                *size = (size_t)total;
            } else {
                free(out);
                out = NULL;
            }
        }
    }
    plat_file_close(f);
    return out;
}

int gpb_count(const uint8_t *pkg, size_t size)
{
    if (size < 0x10 || memcmp(pkg, "gpb2", 4))
        return 0;
    uint32_t n = le32(pkg + 0x0c);
    if ((uint64_t)0x10 + 16ull * n > size)
        return 0;
    return (int)n;
}

/* Name of pair i, NUL-terminated inside the package, or NULL. */
const char *gpb_name(const uint8_t *pkg, size_t size, int i)
{
    if (i < 0 || i >= gpb_count(pkg, size))
        return NULL;
    uint32_t off = le32(pkg + 0x10 + 16 * (size_t)i);
    if (off >= size || !memchr(pkg + off, 0, size - off))
        return NULL;
    return (const char *)pkg + off;
}

const uint8_t *gpb_find(const uint8_t *pkg, size_t size, const char *name, size_t *out_size)
{
    int n = gpb_count(pkg, size);
    for (int i = 0; i < n; i++) {
        const char *nm = gpb_name(pkg, size, i);
        if (!nm || strcmp(nm, name))
            continue;
        const uint8_t *pair = pkg + 0x10 + 16 * (size_t)i;
        uint32_t off = le32(pair + 4), len = le32(pair + 8);
        if (off > size || len > size - off)
            return NULL;
        if (out_size)
            *out_size = len;
        return pkg + off;
    }
    return NULL;
}

/* Some assets are stored compressed inside the package, in the same form as
   GT4.VOL files: magic C5 EE F7 FF, the negated size, raw deflate
   (MakerRoot.gpb's NL/ES/BE/AU flags on the US disc). */
#define GPB_PACKED 0xFFF7EEC5u
uint8_t *gpb_load(const uint8_t *pkg, size_t pkg_size, const char *name, size_t *size)
{
    size_t n = 0;
    const uint8_t *data = gpb_find(pkg, pkg_size, name, &n);
    if (!data)
        return NULL;
    uint8_t *out = NULL, *part = NULL;
    uint32_t head = le32(pkg + 4);
    if (head) { /* an index */
        plat_file *f = plat_file_open((const char *)pkg + head);
        part = f ? malloc(n ? n : 1) : NULL;
        int ok = part && plat_file_read_at(f, (uint64_t)(data - pkg), part, n) == n;
        if (f)
            plat_file_close(f);
        if (!ok) {
            free(part);
            return NULL;
        }
        data = part;
    }
    if (n >= 8 && le32(data) == GPB_PACKED) {
        uint32_t full = (uint32_t)(-(int32_t)le32(data + 4));
        out = full && full <= (64u << 20) ? malloc(full) : NULL;
        int ok = out && core_inflate_raw(data + 8, n - 8, out, full) == full;
        free(part);
        if (!ok) {
            free(out);
            return NULL;
        }
        n = full;
    } else if (part) {
        out = part;
    } else {
        out = malloc(n ? n : 1);
        if (!out)
            return NULL;
        memcpy(out, data, n);
    }
    *size = n;
    return out;
}
