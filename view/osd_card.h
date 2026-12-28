/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* osd_card — the fonts' folders, for the viewer (osd_skin.c), the converter (osd_burn.h) and the settings page
 * (../osd_page.c): fonts/ in the mod's data folder, beside osd.conf, where openofdm.org puts them over the cable; then
 * OpenOFDM/fonts on the SD card. The data folder's first: while the cable is in, the card is the computer's */
#ifndef OFDM_OSD_CARD_H
#define OFDM_OSD_CARD_H
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>
#include "osd_font_file.h"

#define OSD_CARD  "/mnt/media_rw/sdcard0"
#define OSD_FONTS "OpenOFDM/fonts"
#define OSD_DATA_FONTS "fonts"                          /* in the mod's data folder */
#define OSD_FONT_PLACES 2                               /* the data folder's, the card's */

/* Where the font `name` may be: place 0 the data folder's fonts/ (data: that folder; NULL or "": none), 1 the card's
 * (card: NULL when it is not there). 0 and the path in out, or -1: not at this place */
static inline int osd_font_path(char *out, size_t n, const char *data, const char *card, const char *name, int place) {
    const int k = place == 0 && data && *data ? snprintf(out, n, "%s/%s/%s", data, OSD_DATA_FONTS, name)
                : place == 1 && card       ? snprintf(out, n, "%s/%s/%s", card, OSD_FONTS, name) : -1;
    return k > 0 && (size_t)k < n ? 0 : -1;
}
/* The data folder of a file in it (osd.conf's path): all before the last '/', "" if none */
static inline void osd_dir_of(char *out, size_t n, const char *file) {
    const char *slash = file ? strrchr(file, '/') : NULL;
    snprintf(out, n, "%.*s", slash ? (int)(slash - file) : 0, slash ? file : "");
}

#define OSD_COLOUR_ASSET "assets/osd.bmp"               /* made by tools/make_osd_colour_font.py */
#define OSD_COLOUR_ENV   "OPEN_OFDM_OSD_COLOUR"       /* its full path, set by the viewer (view.c) */

/* The card's folder, not the empty directory that stays when it is not mounted: as cells_rec.c's */
static inline int osd_card_there(const char *card) {
    struct stat a, b;
    char up[220];
    snprintf(up, sizeof up, "%s/..", card);
    return stat(card, &a) == 0 && stat(up, &b) == 0 && a.st_dev != b.st_dev;
}

/* A whole file, opened no longer than it takes: an open one would keep the card from being lent to a computer. NULL: errno */
static inline uint8_t *osd_read_whole(const char *path, size_t *n) {
    struct stat st;
    const int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) return NULL;
    uint8_t *b = NULL;
    if (fstat(fd, &st) == 0) {
        if (!S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > (off_t)OSD_FILE_MAX) errno = EFBIG;
        else b = (uint8_t *)malloc((size_t)st.st_size);
    }
    size_t at = 0;
    while (b && at < (size_t)st.st_size) {
        const ssize_t r = read(fd, b + at, (size_t)st.st_size - at);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) { if (!r) errno = EIO; free(b); b = NULL; break; }
        at += (size_t)r;
    }
    const int e = errno;
    close(fd);
    errno = e;
    *n = at;
    return b;
}
/* The mod's colour font at path as a source. text_only as for osd_src_builtin: its symbols are Betaflight's. 0 or -1 */
static inline int osd_colour_src(osd_src_t *s, const char *path, int text_only) {
    size_t n = 0;
    const char *why = NULL;
    uint8_t *b = path ? osd_read_whole(path, &n) : NULL;
    const int ok = b && osd_bmp_parse(b, n, s, &why) == 0;
    free(b);
    if (!ok) return -1;
    if (text_only) for (int v = 0; v < OSD_CHARS; v++) if (v < ' ' || v > '_') s->at[v] = -1;
    return 0;
}
#endif /* OFDM_OSD_CARD_H */
