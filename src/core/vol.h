/*
 * GT4.VOL reader: the game's data volume ("RoFS"), read directly from the
 * user's disc image or from a copied GT4.VOL. Replaces the PS2 path
 * (fileio/CDVD over the IOP) with plain file reads. Format: docs/VOL_FORMAT.md.
 */
#ifndef MOON_VOL_H
#define MOON_VOL_H

#include <stddef.h>
#include <stdint.h>

typedef struct gt4_vol gt4_vol;

/* path: a disc image (.iso) or a GT4.VOL file. NULL on error; *err says why. */
gt4_vol *gt4_vol_open(const char *path, const char **err);
gt4_vol *gt4_vol_open_movies(const char *path, const char **err);
void gt4_vol_close(gt4_vol *v);
/* Borrowed source filename, for assets stored outside GT4.VOL (CORE.GT4). */
const char *gt4_vol_source(const gt4_vol *v);

/* Number of entries (files and directories) in the volume. */
size_t gt4_vol_count(const gt4_vol *v);

/* Reads a whole file, e.g. "/advertise/us/main.img". Returns a malloc'd
   buffer (free with free()) and its size, or NULL if not found or broken. */
uint8_t *gt4_vol_read(gt4_vol *v, const char *path, size_t *size);
/* /crs/<name>. On the Dreamcast make assets' copy without the models, its
   blocks moved together: the header, runway, HUD map and logo, and cones. */
uint8_t *gt4_vol_read_course(gt4_vol *v, const char *name, size_t *size);
/* The volume's own copy, no mod overlay (make assets). */
uint8_t *gt4_vol_read_disc(gt4_vol *v, const char *path, size_t *size);
/* The file the loaders of CORE.GT4's tables unpack. The Dreamcast has not the
   8 MB for that: CORE.TAB, from make assets (unpack_tables, gt4_dcmesh.c), is
   the same format with the code left out but for the pages those loaders read. */
#ifdef MOON_DC
#define GT4_CORE_TABLES "CORE.TAB"
#else
#define GT4_CORE_TABLES "CORE.GT4"
#endif
/* Where a folder copy's file is on the host, to read parts of it; 0 when the
   volume is a disc image. */
int gt4_vol_host_path(gt4_vol *v, const char *path, char *out, size_t cap);

/* The mod source (docs/vulcan4/MODS-DESIGN.md): with MOON_OVERLAY set to a
   ';'-separated list of folders, the first folder holding <path> is served
   instead of the disc. NULL when the variable is unset, the file is absent, or
   the path is unusable. Exposed so the lookup can be tested with no disc in
   reach -- it never touches the volume. Free the result with free(). */
uint8_t *gt4_overlay_read(const char *path, size_t *size);

/* Reads a file from the ISO 9660 root of a disc image, outside GT4.VOL
   (e.g. "SCUS_973.28", the boot executable). NULL if the path is not a
   disc image or the file is missing. Free with free(). */
uint8_t *gt4_disc_read_root(const char *path, const char *name, size_t *size);
/* The same for a file in a directory of the disc, e.g. "IRX/LIBSD.IRX". */
uint8_t *gt4_disc_read_file(const char *path, const char *name, size_t *size);

/* Calls fn for each entry under directory `dir` ("/" for the root). */
typedef void (*gt4_vol_list_fn)(void *user, const char *name, int is_dir, uint32_t size);
int gt4_vol_list(gt4_vol *v, const char *dir, gt4_vol_list_fn fn, void *user);

#endif /* MOON_VOL_H */
