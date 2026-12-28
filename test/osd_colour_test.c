/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* cc -O1 -Wall -Wextra -Iview -o t test/osd_colour_test.c -lm && ./t : the colours of a coloured OSD font */
#include <stdio.h>
#include <stdlib.h>
#include "../view/osd_burn.h"
#include "../view/osd_font_file.h"
static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)
#define W 1920
#define H 1080
static uint8_t y1[H][W], c1[H / 2][W], y2[H][W], c2[H / 2][W];

/* 24x36 without lines: '0' and 'A' are white blocks, character 0x90 red, 0x91 grey */
static size_t font(uint8_t **out, int with_red) {
    const int w = 16 * 24, h = 32 * 36, stride = w * 3;
    const size_t n = 54 + (size_t)stride * (size_t)h;
    uint8_t *f = calloc(1, n);
    memset(f + 54, 127, n - 54);
    memcpy(f, "BM", 2);
    const uint32_t head[][2] = { {10, 54}, {14, 40}, {18, (uint32_t)w}, {22, (uint32_t)h} };
    for (int i = 0; i < 4; i++) for (int k = 0; k < 4; k++) f[head[i][0] + k] = (uint8_t)(head[i][1] >> 8 * k);
    f[26] = 1; f[28] = 24;
    const int at[4] = { '0', 'A', 0x90, 0x91 };
    const uint8_t bgr[4][3] = { {255, 255, 255}, {246, 240, 236}, {40, 45, 225}, {128 + 40, 168, 168} };
    for (int i = 0; i < 4; i++) {
        const int v = at[i];
        for (int y = 4; y < 32; y++)
            for (int x = 4; x < 20; x++) {
                const int row = v / 16 * 36 + y, col = v % 16 * 24 + x;
                const uint8_t *px = i == 2 && !with_red ? bgr[0] : bgr[i];
                memcpy(f + 54 + (size_t)(h - 1 - row) * (size_t)stride + 3u * (size_t)col, px, 3);
            }
    }
    *out = f;
    return n;
}

static void clear(void) {
    memset(y1, 60, sizeof y1); memset(c1, 99, sizeof c1);
    memset(y2, 60, sizeof y2); memset(c2, 99, sizeof c2);
}

int main(void) {
    uint8_t *f;
    const char *why;
    osd_src_t src;
    static osd_skin_t k;
    static ofdm_osd_t o;
    o.cols = 53; o.rows = 20;

    size_t n = font(&f, 0);                                     /* no colour in it: nothing new at all */
    CHECK(!osd_bmp_parse(f, n, &src, &why));
    CHECK(!src.rgb);
    k.look = OSD_LOOK_DEFAULT; k.chars = OSD_FONT_FILE;
    const osd_geom_t g = osd_geom(W, H, o.cols, o.rows, &k.look);
    CHECK(!osd_sheet_make(&k.sheet, &src, g.cw, g.ch, osd_luma(&k.look), k.look.outline));
    CHECK(!k.sheet.uv);
    clear();
    o.cell[1][1] = 0x90;
    osd_colour_rows(&c1[0][0], W, W, H, &o, &k, 0, H);
    CHECK(!memcmp(c1, c2, sizeof c1));
    osd_src_free(&src); osd_sheet_free(&k.sheet); free(f);

    n = font(&f, 1);
    CHECK(!osd_bmp_parse(f, n, &src, &why));
    CHECK(src.rgb && src.colour[src.at[0x90]] && src.colour[src.at['A']]);
    CHECK(!osd_sheet_make(&k.sheet, &src, g.cw, g.ch, osd_luma(&k.look), k.look.outline));
    CHECK(k.sheet.uv && k.sheet.uv_at[k.sheet.at[0x90]] >= 0 && k.sheet.uv_at[k.sheet.at['A']] >= 0);

    memset(o.cell, 0, sizeof o.cell);                           /* empty cells leave the colour alone */
    o.cell[1][1] = 3;
    clear();
    osd_colour_rows(&c1[0][0], W, W, H, &o, &k, 0, H);
    CHECK(!memcmp(c1, c2, sizeof c1));

    o.cell[1][1] = 'A';                                         /* a white letter of a coloured font is white */
    clear();
    osd_colour_rows(&c1[0][0], W, W, H, &o, &k, 0, H);
    const int mid = (g.y0 + g.ch + g.ch / 2) / 2, x = (g.x0 + g.cw + g.cw / 2) & ~1;
    CHECK(abs(c1[mid][x] - 128) <= 6 && abs(c1[mid][x + 1] - 128) <= 6);
    o.cell[1][1] = 0;

    for (int r = 0; r < 20; r++) o.cell[r][r + 3] = 0x90;       /* red, on rows of every parity */
    clear();
    osd_draw_rows(&y1[0][0], W, W, H, &o, &k, 0, H, 1);
    osd_colour_rows(&c1[0][0], W, W, H, &o, &k, 0, H);
    int inside = 0, outside = 0, red = 0;
    for (int l = 0; l < H / 2; l++)
        for (int x = 0; x < W; x += 2) {
            if (c1[l][x] == 99 && c1[l][x + 1] == 99) continue;
            const int r = (2 * l + 1 - g.y0) / g.ch, col = r + 3, left = g.x0 + col * g.cw;
            if (x + 1 >= left && x < left + g.cw) inside++; else outside++;
            red += c1[l][x + 1] > 200 && c1[l][x] < 110;
        }
    CHECK(inside > 1000 && !outside && red > inside * 9 / 10);
    for (int top = 0; top < H; top += 16) {                     /* drawn a band at a time: the same */
        const int lines = top + 16 <= H ? 16 : H - top;
        osd_colour_rows(&c2[top / 2][0], W, W, H, &o, &k, top, lines);
    }
    CHECK(!memcmp(c1, c2, sizeof c1));
    osd_src_free(&src); osd_sheet_free(&k.sheet); free(f);
    n = font(&f, 1);                                            /* 32 bits a dot: a half solid dot is half drawn */
    {
        const int w = 16 * 24, h = 32 * 36;
        const size_t m = 54 + 4u * (size_t)w * (size_t)h;
        uint8_t *g4 = calloc(1, m);
        memcpy(g4, f, 54);
        g4[28] = 32;
        for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
            const uint8_t *p = f + 54 + 3 * i;
            uint8_t *q = g4 + 54 + 4 * i;
            if (p[0] == 127 && p[1] == 127 && p[2] == 127) continue;
            memcpy(q, p, 3);
            q[3] = 128;
        }
        CHECK(!osd_bmp_parse(g4, m, &src, &why));
        const size_t at = (size_t)src.at['A'] * 24 * 36 + 18 * 24 + 12;
        CHECK(src.ink[at] == 128 && src.lum[at] > 110 && src.lum[at] < 130 && src.colour[src.at[0x90]]);
        osd_src_free(&src); free(g4);
    }
    {                                                           /* 8 bits a dot, a table of colours */
        const int w = 16 * 24, h = 32 * 36;
        const size_t from = 54 + 4u * 4u, m = from + (size_t)w * (size_t)h;
        uint8_t *g8 = calloc(1, m);
        memcpy(g8, f, 54);
        g8[10] = (uint8_t)from; g8[28] = 8; g8[46] = 4;
        const uint8_t table[4][4] = { {127, 127, 127, 0}, {255, 255, 255, 0}, {40, 45, 225, 0}, {168, 168, 168, 0} };
        memcpy(g8 + 54, table, sizeof table);
        for (size_t i = 0; i < (size_t)w * (size_t)h; i++) {
            const uint8_t *p = f + 54 + 3 * i;
            g8[from + i] = p[0] == 127 && p[1] == 127 && p[2] == 127 ? 0 : p[0] == 40 ? 2 : p[0] == 168 ? 3 : 1;
        }
        CHECK(!osd_bmp_parse(g8, m, &src, &why));               /* the table says nothing of how solid: 127 is clear */
        const size_t at = (size_t)src.at[0x90] * 24 * 36 + 18 * 24 + 12;
        CHECK(src.gw == 24 && src.at[' '] < 0 && src.ink[at] == 255 && src.rgb[3 * at] == 225 && src.colour[src.at[0x90]]);
        osd_src_free(&src);
        g8[54 + 4 * 1 + 3] = 255; g8[54 + 4 * 2 + 3] = 128; g8[54 + 4 * 3 + 3] = 255;   /* it does: taken as said */
        CHECK(!osd_bmp_parse(g8, m, &src, &why));
        CHECK(src.ink[at] == 128 && src.rgb[3 * at] == 225);
        osd_src_free(&src);
        {                                                       /* the same, run-length coded */
            uint8_t *r = calloc(1, 2 * m);
            memcpy(r, g8, from);
            r[30] = 1;
            size_t o8 = from;
            for (int y = 0; y < h; y++) {
                const uint8_t *row = g8 + from + (size_t)y * (size_t)w;
                for (int i = 0; i < w;) {
                    if (i == 0) { r[o8++] = 0; r[o8++] = 4; memcpy(r + o8, row, 4); o8 += 4; i = 4; continue; }  /* as they are */
                    int run = 1;
                    while (i + run < w && run < 255 && row[i + run] == row[i]) run++;
                    r[o8++] = (uint8_t)run; r[o8++] = row[i];
                    i += run;
                }
                r[o8++] = 0; r[o8++] = 0;
            }
            r[o8++] = 0; r[o8++] = 1;
            osd_src_t plain_src;
            CHECK(!osd_bmp_parse(g8, m, &plain_src, &why));
            CHECK(!osd_bmp_parse(r, o8, &src, &why));
            const size_t all = (size_t)src.n * 24 * 36;
            CHECK(src.n == plain_src.n && !memcmp(src.lum, plain_src.lum, all) && !memcmp(src.ink, plain_src.ink, all) &&
                  !memcmp(src.rgb, plain_src.rgb, 3 * all) && !memcmp(src.at, plain_src.at, sizeof src.at));
            osd_src_free(&src); osd_src_free(&plain_src);
            for (size_t cut = from; cut < o8; cut += 37) {      /* cut short anywhere: refused */
                uint8_t *t = malloc(cut);
                memcpy(t, r, cut);
                CHECK(osd_bmp_parse(t, cut, &src, &why) < 0 && !src.lum);
                free(t);
            }
            uint8_t *t = malloc(o8);                            /* any bytes: nothing outside the file or the picture */
            srand(1);
            for (int i = 0; i < 4000; i++) {
                memcpy(t, r, o8);
                for (int j = 0; j < 8; j++) t[from + (size_t)rand() % (i & 1 ? 64 : o8 - from)] = (uint8_t)rand();
                if (!osd_bmp_parse(t, o8, &src, &why)) osd_src_free(&src);
            }
            r[30] = 2;                                          /* another coding */
            CHECK(osd_bmp_parse(r, o8, &src, &why) < 0);
            free(t); free(r);
        }
        CHECK(osd_bmp_parse(g8, m - 1, &src, &why) < 0 && !src.lum);
        g8[46] = 0;                                             /* 256 colours said, room for 4 */
        CHECK(osd_bmp_parse(g8, m, &src, &why) < 0 && !src.lum);
        g8[46] = 4; g8[15] = 255;                               /* a header longer than the file */
        CHECK(osd_bmp_parse(g8, m, &src, &why) < 0 && !src.lum);
        free(g8);
    }
    free(f);

    /* where a font may be: the data folder's fonts/ (put there over the cable), then the card's */
    char p[400], dir[300], conf[340];
    CHECK(!osd_font_path(p, sizeof p, "/data/x", "/card", "a.bmp", 0) && !strcmp(p, "/data/x/fonts/a.bmp"));
    CHECK(!osd_font_path(p, sizeof p, "/data/x", "/card", "a.bmp", 1) && !strcmp(p, "/card/OpenOFDM/fonts/a.bmp"));
    CHECK(osd_font_path(p, sizeof p, "", "/card", "a.bmp", 0) && osd_font_path(p, sizeof p, NULL, NULL, "a.bmp", 0));
    CHECK(osd_font_path(p, sizeof p, "/data/x", NULL, "a.bmp", 1) && osd_font_path(p, sizeof p, "/d", "/c", "a.bmp", 2));
    CHECK(osd_font_path(p, 12, "/data/x", NULL, "a.bmp", 0));          /* too long: not cut */
    osd_dir_of(p, sizeof p, "/data/x/osd.conf"); CHECK(!strcmp(p, "/data/x"));
    osd_dir_of(p, sizeof p, "osd.conf"); CHECK(!p[0]);
    osd_dir_of(p, sizeof p, NULL); CHECK(!p[0]);

    /* the converter: a font of the data folder, named in osd.conf, without a card */
    const char *tmp = getenv("TMPDIR");
    snprintf(dir, sizeof dir, "%s/osd_colour_XXXXXX", tmp && *tmp ? tmp : "/tmp");
    CHECK(mkdtemp(dir) != NULL);
    snprintf(conf, sizeof conf, "%s/%s", dir, OSD_CONF_FILE);
    FILE *w = fopen(conf, "w"); fputs("font=mine.bmp\n", w); fclose(w);
    osd_burn_t *b = calloc(1, sizeof *b);
    osd_burn_make(b, W, H, 53, 20, OSD_FONT_FILE, conf);                  /* not there yet: the built-in one, grey */
    CHECK(b->skin.sheet.px && !b->skin.sheet.uv && !strcmp(b->skin.look.font, "mine.bmp"));
    snprintf(p, sizeof p, "%s/%s", dir, OSD_DATA_FONTS); mkdir(p, 0755);
    snprintf(p, sizeof p, "%s/%s/mine.bmp", dir, OSD_DATA_FONTS);
    n = font(&f, 1);
    w = fopen(p, "wb"); fwrite(f, 1, n, w); fclose(w); free(f);
    osd_burn_make(b, W, H, 53, 20, OSD_FONT_FILE, conf);                  /* there: its colours */
    CHECK(b->skin.sheet.px && b->skin.sheet.uv);
    osd_burn_free(b);
    remove(p); remove(conf);
    snprintf(p, sizeof p, "%s/%s", dir, OSD_DATA_FONTS); rmdir(p); rmdir(dir);
    printf("osd_colour: %s\n", fails ? "FAILED" : "ok");
    return !!fails;
}
