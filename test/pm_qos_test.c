/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Host unit test for #keu PM QoS (/dev/cpu_dma_latency) guard and dev.conf lat_pmqos parsing. */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "dev_conf.h"
#include "pm_qos.h"
#include "settings.h"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); return 1; } } while (0)

int main(void) {
    /* 1. pm_qos_open_path writes exact 4-byte int32_t 0 with FD_CLOEXEC and closes cleanly */
    const char *tmp = "/tmp/pm_qos_test_dev";
    FILE *f = fopen(tmp, "wb");
    CHECK(f != NULL);
    fclose(f);

    pm_qos_t q;
    pm_qos_init(&q);
    CHECK(q.fd == -1 && !q.active);

    CHECK(pm_qos_set_path(&q, tmp, 1, 0) == 0);
    CHECK(q.active == 1 && q.fd >= 0 && q.target_us == 0);
    const int fd1 = q.fd;
    CHECK((fcntl(fd1, F_GETFD) & FD_CLOEXEC) != 0);

    /* Verify exact 4-byte 0 written */
    int32_t val = -1;
    f = fopen(tmp, "rb");
    CHECK(f != NULL);
    CHECK(fread(&val, 1, sizeof val, f) == sizeof val);
    fclose(f);
    CHECK(val == 0);

    /* Idempotent re-enable must keep the exact same fd (no fd leak) */
    CHECK(pm_qos_set_path(&q, tmp, 1, 0) == 0);
    CHECK(q.fd == fd1 && q.active == 1);

    /* Disable releases fd cleanly */
    CHECK(pm_qos_set_path(&q, tmp, 0, 0) == 0);
    CHECK(q.fd == -1 && q.active == 0);
    remove(tmp);

    /* Missing path fails gracefully and suppresses repeated log spam until disabled */
    CHECK(pm_qos_set_path(&q, "/tmp/pm_qos_nonexistent_device_xyz", 1, 0) < 0);
    CHECK(!q.active && q.failed == 1 && q.fd == -1);
    CHECK(pm_qos_set_path(&q, "/tmp/pm_qos_nonexistent_device_xyz", 0, 0) == 0);
    CHECK(q.failed == 0);

    /* 2. dev.conf parsing for lat_pmqos=0|1|2|on|off */
    CHECK(ofdm_dev_key("lat_pmqos") == 1);
    const char *cfg = "/tmp/pm_qos_cfg.conf";
    const char *dev = "/tmp/pm_qos_dev.conf";
    ofdm_settings_dev_path = dev;
    f = fopen(cfg, "w"); CHECK(f); fprintf(f, "engine=DSP ultra\n"); fclose(f);

    ofdm_settings_t s;
    f = fopen(dev, "w"); CHECK(f); fprintf(f, "profile=racing\n"); fclose(f);
    ofdm_settings_read(cfg, &s);
    CHECK(s.lat_pmqos == 0); /* opt-in default 0 */

    f = fopen(dev, "w"); CHECK(f); fprintf(f, "profile=racing\nlat_pmqos=1\n"); fclose(f);
    ofdm_settings_read(cfg, &s);
    CHECK(s.lat_pmqos == 1);

    f = fopen(dev, "w"); CHECK(f); fprintf(f, "profile=racing\nlat_pmqos=2\n"); fclose(f);
    ofdm_settings_read(cfg, &s);
    CHECK(s.lat_pmqos == 2);

    f = fopen(dev, "w"); CHECK(f); fprintf(f, "profile=racing\nlat_pmqos=9\n"); fclose(f);
    ofdm_settings_read(cfg, &s);
    CHECK(s.lat_pmqos == 0);

    f = fopen(dev, "w"); CHECK(f); fprintf(f, "profile=racing\nlat_pmqos=0\n"); fclose(f);
    ofdm_settings_read(cfg, &s);
    CHECK(s.lat_pmqos == 0);

    remove(cfg);
    remove(dev);
    printf("pm_qos_test: ALL PASS\n");
    return 0;
}
