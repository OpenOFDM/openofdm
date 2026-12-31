/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The opening animations: every file is whole, starts covered or not, and ends as the list and nothing else.
 *   cc -O3 -Wall -Wextra -std=gnu11 -Iview -o /tmp/boot_anim_test test/boot_anim_test.c && /tmp/boot_anim_test assets/boot_*.oob
 * A last argument --ppm=<dir> writes every tenth frame. */
#include <time.h>
#include <unistd.h>
#include "boot_anim.h"

static int fails;
#define CHECK(c, what) do { if (!(c)) { printf("FAIL %s: %s\n", what, #c); fails++; } } while (0)
static double ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6; }

static void ppm(const char *path, const uint8_t *y, const uint8_t *uv, int stride) {
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", BA_W, BA_H);
    for (int r = 0; r < BA_H; r++) for (int x = 0; x < BA_W; x++) {
        const double l = 1.164 * (y[r * stride + x] - 16), u = uv[(r / 2) * stride + (x & ~1)] - 128, v = uv[(r / 2) * stride + (x | 1)] - 128;
        const double c[3] = { l + 1.793 * v, l - .213 * u - .533 * v, l + 2.112 * u };
        for (int k = 0; k < 3; k++) fputc(c[k] < 0 ? 0 : c[k] > 255 ? 255 : (int)c[k], f);
    }
    fclose(f);
}

int main(int argc, char **argv) {
    enum { STRIDE = 2048 };
    uint32_t *px = malloc((size_t)BA_W * BA_H * 4);
    uint8_t *list = malloc(BA_LIST_BYTES), *y = malloc((size_t)STRIDE * BA_H), *uv = malloc((size_t)STRIDE * BA_FH);
    const char *dir = NULL, *rgb = NULL;
    for (int i = 1; i < argc; i++) { if (!strncmp(argv[i], "--ppm=", 6)) dir = argv[i] + 6; if (!strncmp(argv[i], "--rgb=", 6)) rgb = argv[i] + 6; }
    for (size_t i = 0; i < (size_t)BA_W * BA_H; i++) px[i] = 0xff000000u | (uint32_t)(i * 2654435761u >> 8);
    if (rgb) { size_t n; uint8_t *b = ba_read(rgb, (size_t)BA_W * BA_H * 3, &n); if (b && n == (size_t)BA_W * BA_H * 3) for (size_t i = 0; i < n / 3; i++) px[i] = 0xff000000u | (uint32_t)b[3 * i] << 16 | (uint32_t)b[3 * i + 1] << 8 | b[3 * i + 2]; free(b); }
    ba_from_rgb(px, list);
    for (int i = 1; i < argc; i++) {
        if (!strncmp(argv[i], "--", 2)) continue;
        boot_anim_t a;
        CHECK(ba_open(&a, argv[i]) == 0, argv[i]);
        if (!a.file) continue;
        double td = 0, tw = 0, worst = 0;
        int n = 0, r;
        for (;;) {
            const double t0 = ms();
            if ((r = ba_step(&a)) <= 0) break;
            const double t1 = ms();
            ba_draw(&a, list, y, uv, STRIDE, 0, 500);
            ba_draw(&a, list, y, uv, STRIDE, 500, BA_H);
            const double t2 = ms();
            td += t1 - t0; tw += t2 - t1; if (t2 - t0 > worst) worst = t2 - t0;
            if (dir && n % 10 == 5) { const char *b = strrchr(argv[i], '/'); char p[600]; snprintf(p, sizeof p, "%s/%s-%02d.ppm", dir, b ? b + 1 : argv[i], n); ppm(p, y, uv, STRIDE); }
            n++;
        }
        CHECK(r == 0 && n == a.frames && a.at == a.size, argv[i]);
        int off = 0;
        for (int q = 0; q < BA_H; q++) for (int x = 0; x < BA_W; x++) { const int d = abs(y[q * STRIDE + x] - list[(size_t)q * BA_W + (size_t)x]); if (d > off) off = d; }
        for (int q = 0; q < BA_FH; q++) for (int x = 0; x < BA_W; x++) { const int d = abs(uv[q * STRIDE + x] - list[(size_t)BA_W * BA_H + (size_t)q * BA_W + (size_t)x]); if (d > off) off = d; }
        CHECK(off <= 1, argv[i]);
        printf("%s: %d frames, unpack %.1f ms, draw %.1f ms, worst %.1f ms, last frame off by %d\n", argv[i], n, td / n, tw / n, worst, off);
        ba_close(&a);
    }
    /* broken files */
    boot_anim_t a;
    FILE *f = fopen("/tmp/boot_anim_bad.oob", "wb");
    if (f) { const uint8_t h[24] = { 'O','O','B','1', 0xc0,3, 0x1c,2, 2,0, 30,0, 3,0, 0,0, 0xff,0xff,0xff,0x7f }; fwrite(h, 1, sizeof h, f); fclose(f); }
    CHECK(ba_open(&a, "/tmp/boot_anim_bad.oob") == 0 && ba_step(&a) == -1, "bad length");
    ba_close(&a); unlink("/tmp/boot_anim_bad.oob");
    CHECK(ba_open(&a, "/nowhere") == -1, "no file");
    /* spoiled streams: whatever comes out, nothing outside the buffers (build with -fsanitize=address,undefined) */
    for (int i = 1; i < argc; i++) {
        if (!strncmp(argv[i], "--", 2) || ba_open(&a, argv[i]) < 0) continue;
        const uint32_t n = ba_u32(a.file + 16) & 0x7fffffffu;
        uint8_t *bad = malloc(n);
        int refused = 0;
        for (unsigned k = 0; k < 60; k++) {
            memcpy(bad, a.file + 20, n);
            for (unsigned q = 0; q < 1 + k % 5; q++) bad[2 + (k * 7919u + q * 104729u) % (n - 2)] ^= (uint8_t)(1u << (k + q) % 8);
            refused += up_zlib(a.raw, BA_RAW, bad, n) < 0;
            refused += up_zlib(a.raw, BA_RAW, a.file + 20, n * k / 61) < 0;
        }
        CHECK(refused >= 60, "cut short");
        free(bad);
        ba_close(&a);
        break;
    }
    free(px); free(list); free(y); free(uv);
    printf("boot_anim: %s\n", fails ? "FAILED" : "ok");
    return fails != 0;
}
