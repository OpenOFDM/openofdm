/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Unit test for MOV_HEVC (hvc1 + hvcC with 00 00 03 EPB stripping + VPS/SPS/PPS + IDR/P + stss) (#123.3). */
#include "mov_write.h"
#include "venc.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int find_tag(const uint8_t *buf, size_t n, const char tag[4]) {
    for (size_t i = 0; i + 4 <= n; i++)
        if (!memcmp(buf + i, tag, 4)) return (int)i;
    return -1;
}

int main(void) {
    const char *path = "/tmp/test_hevc_out.mp4";
    unlink(path);

    /* Exact Main Level 4.0 SPS WITH 00 00 03 emulation-prevention bytes (#123.3b):
     * Raw:  42 01 01 01 60 00 00 03 00 90 00 00 03 00 00 03 00 78
     * RBSP: 42 01 01 01 60 00 00 00 90 00 00 00 00 00 78
     *   rbsp[3]    = 0x01 (Main)
     *   rbsp[4..7] = 60 00 00 00 (compat)
     *   rbsp[8..13]= 90 00 00 00 00 00 (constraint)
     *   rbsp[14]   = 0x78 = 120 (Level 4.0) */
    const uint8_t ps_and_idr[] = {
        0,0,0,1, 0x40,0x01, 0x0c,0x01,0xff,0xff,0x01,0x60,0x00,0x00,0x03,0x00,0x90,0x00,
        0,0,0,1, 0x42,0x01, 0x01,0x01,0x60,0x00,0x00,0x03,0x00,0x90,0x00,0x00,0x03,0x00,0x00,0x03,0x00,0x78,
        0,0,0,1, 0x44,0x01, 0xc1,0x73,0xd1,0x89,
        0,0,0,1, 0x26,0x01, 0xaf,0x08,0x40,0x11,0x22,0x33
    };
    const uint8_t p_frame[] = {
        0,0,0,1, 0x02,0x01, 0xd0,0x01,0x22,0x33,0x44,0x55
    };

    assert(mov_hevc_key(ps_and_idr, sizeof ps_and_idr) == 1);
    assert(mov_hevc_key(p_frame, sizeof p_frame) == 0);

    mov_t m;
    assert(mov_begin(&m, path, MOV_HEVC, 1280, 720, 60000) == 0);
    assert(mov_picture(&m, ps_and_idr, sizeof ps_and_idr) == 1);
    assert(mov_picture(&m, p_frame, sizeof p_frame) == 1);
    assert(mov_end(&m) == 0);

    FILE *f = fopen(path, "rb");
    assert(f != NULL);
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    assert(sz > 200);
    rewind(f);
    uint8_t *buf = malloc((size_t)sz);
    assert(fread(buf, 1, (size_t)sz, f) == (size_t)sz);
    fclose(f);
    unlink(path);

    assert(find_tag(buf, (size_t)sz, "hvc1") >= 0);
    assert(find_tag(buf, (size_t)sz, "avc1") < 0);
    int hvcc = find_tag(buf, (size_t)sz, "hvcC");
    assert(hvcc > 0 && (size_t)(hvcc + 27) < (size_t)sz);
    const uint8_t *r = buf + hvcc + 4; /* start of HEVCDecoderConfigurationRecord */
    const uint8_t want_compat[4] = { 0x60, 0x00, 0x00, 0x00 };
    const uint8_t want_constr[6] = { 0x90, 0x00, 0x00, 0x00, 0x00, 0x00 };
    assert(r[0] == 1);                           /* configurationVersion */
    assert(r[1] == 0x01);                        /* Main profile */
    assert(memcmp(r + 2, want_compat, 4) == 0);  /* profile_compatibility_flags = 60000000 */
    assert(memcmp(r + 6, want_constr, 6) == 0);  /* constraint_indicator_flags = 900000000000 */
    assert(r[12] == 120);                        /* general_level_idc = 120 (Level 4.0) */
    assert(r[22] == 3);                          /* numOfArrays = 3 (VPS/SPS/PPS) */
    free(buf);
    printf("mov_hevc_test: PASS (hvcC compat=60000000 constraint=900000000000 level=120 arrays=3, %ld bytes)\n", sz);
    return 0;
}
