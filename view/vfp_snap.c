/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "vfp_snap.h"
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#if defined(__has_include)
#if __has_include("../gen/tg_open_ofdm_contract.h")
#include "../gen/tg_open_ofdm_contract.h"
#endif
#endif

#ifndef TG_PANEL_FIXED
#define TG_PANEL_FIXED 0
#endif

enum {
    W_OUT_EN   = 0x0000 / 4,
    W_FMT0     = 0x0004 / 4,
    W_FMT2     = 0x000c / 4,
    W_FMT3     = 0x0010 / 4,
    W_FMT4     = 0x0014 / 4,
    W_CFG_DONE = 0x0020 / 4,
};

static struct {
    volatile uint32_t *reg;   /* set last, cleared first for crash handler */
    void              *map;
    size_t             size;
    int                owned_map;
    int                minus1;
    uint32_t           base_fmt2;
    uint32_t           base_fmt3;
    uint32_t           base_fmt4;
    uint32_t           last_fmt3;
    uint32_t           last_fmt4;
    int                base_vfp;
    int                base_vbp;
    int                base_vsw;
    int                base_vtot;
    int                max_dv;
    int                cur_dv;
    int                state;
    int                crashed;
    char               mark[300];
    int                marked;
} V;

static int read_boot_id(char *out, size_t n) {
    out[0] = 0;
    FILE *f = fopen("/proc/sys/kernel/random/boot_id", "r");
    if (!f) return 0;
    if (!fgets(out, (int)n, f)) { fclose(f); out[0] = 0; return 0; }
    fclose(f);
    size_t len = strlen(out);
    while (len > 0 && (out[len - 1] == '\n' || out[len - 1] == '\r' || out[len - 1] == ' ')) out[--len] = 0;
    return len > 0;
}

static void mark_write(uint32_t fmt2, uint32_t fmt3, uint32_t fmt4, uint32_t moved3, uint32_t moved4) {
    if (!V.mark[0]) return;
    char bid[64];
    if (!read_boot_id(bid, sizeof bid)) snprintf(bid, sizeof bid, "nobootid");
    FILE *f = fopen(V.mark, "w");
    if (!f) return;
    fprintf(f, "%s %08x %08x %08x %08x %08x\n", bid, fmt2, fmt3, fmt4, moved3, moved4);
    fclose(f);
    V.marked = 1;
}

static void mark_clear(void) {
    if (V.mark[0] && V.marked) unlink(V.mark);
    V.marked = 0;
}

const char *vfp_snap_state_name(int st) {
    switch (st) {
    case VFP_STATE_OFF:          return "off";
    case VFP_STATE_IDLE:         return "idle";
    case VFP_STATE_ACTIVE:       return "active";
    case VFP_STATE_DONE:         return "done";
    case VFP_STATE_FALLBACK_PLL: return "fallback_pll";
    case VFP_STATE_UNSUPPORTED:  return "unsupported";
    default:                     return "unknown";
    }
}

static inline void write_fmt_locked(volatile uint32_t *r, uint32_t fmt3, uint32_t fmt4) {
    r[W_FMT3] = fmt3;
    r[W_FMT4] = fmt4;
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    r[W_CFG_DONE] = 1u;
}

void vfp_snap_start(const char *mark_path) {
    V.mark[0] = 0;
    V.marked = 0;
    if (!mark_path || !*mark_path) return;
    snprintf(V.mark, sizeof V.mark, "%s", mark_path);
    FILE *f = fopen(V.mark, "r");
    if (!f) return;
    char saved_bid[64] = { 0 };
    uint32_t f2 = 0, f3 = 0, f4 = 0, m3 = 0, m4 = 0;
    const int ok = fscanf(f, "%63s %x %x %x %x %x", saved_bid, &f2, &f3, &f4, &m3, &m4) == 6;
    fclose(f);
    char cur_bid[64] = { 0 };
    const int same_boot = ok && read_boot_id(cur_bid, sizeof cur_bid) && strcmp(saved_bid, cur_bid) == 0;
    if (ok && !same_boot) {
        fprintf(stderr, "open_ofdm: vfp_snap: ignoring stale mark from prior boot (saved=%s cur=%s)\n",
                saved_bid, cur_bid[0] ? cur_bid : "none");
    } else if (ok && same_boot && !TG_PANEL_FIXED) {
        const int fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC);
        if (fd >= 0) {
            void *m = mmap(NULL, VFP_SNAP_MAP_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)VFP_SNAP_PHYS_BASE);
            close(fd);
            if (m != MAP_FAILED) {
                volatile uint32_t *r = (volatile uint32_t *)m;
                const uint32_t out_en = r[W_OUT_EN], fmt0 = r[W_FMT0], fmt2 = r[W_FMT2], cur3 = r[W_FMT3], cur4 = r[W_FMT4];
                const int hact = (int)(fmt0 & 0xffffu), vact = (int)((fmt0 >> 16) & 0xffffu);
                const int cur_vtot = (int)(cur4 & 0xffffu), base_vtot = (int)(f4 & 0xffffu);
                const int vtot_extended = (cur3 == m3 && cur4 == m4) ||
                                          (cur4 != f4 && cur_vtot > base_vtot && cur_vtot <= VFP_SNAP_V_MAX);
                if ((out_en & 1u) == 1u && (hact == 1920 || hact == 1919) && (vact == 1080 || vact == 1079) &&
                    fmt2 == f2 && vtot_extended) {
                    write_fmt_locked(r, f3, f4);
                    fprintf(stderr, "open_ofdm: vfp_snap: recovered VOP0 FMT3=%08x FMT4=%08x (FMT2=%08x) after prior SIGKILL\n", f3, f4, f2);
                } else {
                    fprintf(stderr, "open_ofdm: vfp_snap: skipping recovery (mode changed: fmt2=%08x want=%08x fmt4=%08x base=%08x)\n",
                            fmt2, f2, cur4, f4);
                }
                munmap(m, VFP_SNAP_MAP_SIZE);
            }
        }
    }
    unlink(V.mark);
}

static int bind_regs(volatile uint32_t *r, void *map, size_t size, int owned_map, int expected_h, int expected_v) {
    const uint32_t out_en = r[W_OUT_EN];
    const uint32_t fmt0   = r[W_FMT0];
    const uint32_t fmt2   = r[W_FMT2];
    const uint32_t fmt3   = r[W_FMT3];
    const uint32_t fmt4   = r[W_FMT4];

    const int hact = (int)(fmt0 & 0xffffu);
    const int vact = (int)((fmt0 >> 16) & 0xffffu);
    const int htot = (int)(fmt2 & 0xffffu);
    const int vfp  = (int)((fmt3 >> 16) & 0xffffu);
    const int vbp  = (int)(fmt3 & 0xffffu);
    const int vsw  = (int)((fmt4 >> 16) & 0xffffu);
    const int vtot = (int)(fmt4 & 0xffffu);

    int minus1 = -1;
    if ((out_en & 1u) == 1u && hact == 1920 && vact == 1080) {
        if (htot == expected_h && vtot == expected_v) minus1 = 0;
        else if (htot == expected_h - 1 && vtot == expected_v - 1) minus1 = 1;
    } else if ((out_en & 1u) == 1u && hact == 1919 && vact == 1079) {
        if (htot == expected_h - 1 && vtot == expected_v - 1) minus1 = 1;
    }

    const int eff_vtot = vtot + (minus1 == 1 ? 1 : 0);
    if (minus1 < 0 || vfp < 4 || vfp > 250 || eff_vtot < 1100 || eff_vtot > 1320) {
        fprintf(stderr, "open_ofdm: vfp_snap: VOP0 mismatch (en=%u fmt0=%08x fmt2=%08x fmt3=%08x fmt4=%08x want=%dx%d) -> fallback to media0_pll\n",
                out_en, fmt0, fmt2, fmt3, fmt4, expected_h, expected_v);
        V.state = VFP_STATE_UNSUPPORTED;
        return -1;
    }

    const int max_dv = VFP_SNAP_V_MAX - eff_vtot;
    if (max_dv < VFP_SNAP_STEP_MIN) {
        fprintf(stderr, "open_ofdm: vfp_snap: no VFP headroom (vtot=%d, cap=%d) -> fallback to media0_pll\n", eff_vtot, VFP_SNAP_V_MAX);
        V.state = VFP_STATE_UNSUPPORTED;
        return -1;
    }

    V.map       = map;
    V.size      = size;
    V.owned_map = owned_map;
    V.minus1    = minus1;
    V.base_fmt2 = fmt2;
    V.base_fmt3 = fmt3;
    V.base_fmt4 = fmt4;
    V.last_fmt3 = fmt3;
    V.last_fmt4 = fmt4;
    V.base_vfp  = vfp;
    V.base_vbp  = vbp;
    V.base_vsw  = vsw;
    V.base_vtot = vtot;
    V.max_dv    = max_dv;
    V.cur_dv    = 0;
    V.state     = VFP_STATE_IDLE;
    __atomic_store_n(&V.reg, r, __ATOMIC_RELEASE);

    fprintf(stderr, "open_ofdm: vfp_snap: VOP0 verified (%dx%d, minus1=%d, base_vfp=%d, base_vtot=%d, headroom=+%d lines)\n",
            expected_h, expected_v, minus1, vfp, eff_vtot, max_dv);
    return 0;
}

int vfp_snap_open(int expected_h, int expected_v) {
    if (TG_PANEL_FIXED) {
        V.state = VFP_STATE_UNSUPPORTED;
        return -1;
    }
    if (__atomic_load_n(&V.reg, __ATOMIC_ACQUIRE)) vfp_snap_close();
    if (__atomic_load_n(&V.crashed, __ATOMIC_SEQ_CST)) return -1;

    const int fd = open("/dev/mem", O_RDWR | O_SYNC | O_CLOEXEC);
    if (fd < 0) {
        V.state = VFP_STATE_UNSUPPORTED;
        return -2;
    }
    void *m = mmap(NULL, VFP_SNAP_MAP_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, (off_t)VFP_SNAP_PHYS_BASE);
    close(fd);
    if (m == MAP_FAILED) {
        V.state = VFP_STATE_UNSUPPORTED;
        return -2;
    }
    if (bind_regs((volatile uint32_t *)m, m, VFP_SNAP_MAP_SIZE, 1, expected_h, expected_v) < 0) {
        munmap(m, VFP_SNAP_MAP_SIZE);
        return -1;
    }
    return 0;
}

int vfp_snap_open_mem(volatile uint32_t *regs, int expected_h, int expected_v) {
    if (__atomic_load_n(&V.reg, __ATOMIC_ACQUIRE)) vfp_snap_close();
    V.crashed = 0;
    if (!regs) {
        V.state = VFP_STATE_UNSUPPORTED;
        return -1;
    }
    return bind_regs(regs, NULL, 0, 0, expected_h, expected_v);
}

int vfp_snap_is_open(void) {
    return __atomic_load_n(&V.reg, __ATOMIC_ACQUIRE) != NULL && !__atomic_load_n(&V.crashed, __ATOMIC_SEQ_CST);
}

int vfp_snap_check_intact(void) {
    volatile uint32_t *r = __atomic_load_n(&V.reg, __ATOMIC_ACQUIRE);
    if (!r) return -1;
    if (r[W_FMT3] != V.last_fmt3 || r[W_FMT4] != V.last_fmt4) return -1;
    return 0;
}

int vfp_snap_set_delta(int dv_lines) {
    volatile uint32_t *r = __atomic_load_n(&V.reg, __ATOMIC_ACQUIRE);
    if (!r || __atomic_load_n(&V.crashed, __ATOMIC_SEQ_CST)) return -1;
    if (dv_lines < 0) dv_lines = 0;
    if (dv_lines > V.max_dv) dv_lines = V.max_dv;
    if (dv_lines > VFP_SNAP_STEP_MAX) dv_lines = VFP_SNAP_STEP_MAX;

    /* Before extending, verify the kernel hasn't changed the mode behind our back */
    if (dv_lines > 0 && vfp_snap_check_intact() < 0) {
        V.cur_dv = 0;
        V.state = VFP_STATE_FALLBACK_PLL;
        return -1;
    }

    const uint32_t fmt3 = ((uint32_t)(V.base_vfp + dv_lines) << 16) | ((uint32_t)V.base_vbp & 0xffffu);
    const uint32_t fmt4 = ((uint32_t)V.base_vsw << 16) | ((uint32_t)(V.base_vtot + dv_lines) & 0xffffu);
    if (dv_lines > 0) mark_write(V.base_fmt2, V.base_fmt3, V.base_fmt4, fmt3, fmt4);
    if (fmt3 != V.last_fmt3 || fmt4 != V.last_fmt4) {
        write_fmt_locked(r, fmt3, fmt4);
        V.last_fmt3 = fmt3;
        V.last_fmt4 = fmt4;
    }
    if (dv_lines == 0) mark_clear();
    V.cur_dv = dv_lines;
    V.state = dv_lines > 0 ? VFP_STATE_ACTIVE : VFP_STATE_IDLE;
    if (__atomic_load_n(&V.crashed, __ATOMIC_SEQ_CST)) {
        write_fmt_locked(r, V.base_fmt3, V.base_fmt4);
        return -1;
    }
    return dv_lines;
}

void vfp_snap_restore(void) {
    volatile uint32_t *r = __atomic_load_n(&V.reg, __ATOMIC_ACQUIRE);
    if (!r) return;
    if (V.cur_dv != 0 || V.last_fmt3 != V.base_fmt3 || V.last_fmt4 != V.base_fmt4) {
        write_fmt_locked(r, V.base_fmt3, V.base_fmt4);
        V.last_fmt3 = V.base_fmt3;
        V.last_fmt4 = V.base_fmt4;
        V.cur_dv = 0;
    }
    mark_clear();
}

void vfp_snap_close(void) {
    volatile uint32_t *r = __atomic_load_n(&V.reg, __ATOMIC_ACQUIRE);
    if (!r) return;
    vfp_snap_restore();
    __atomic_store_n(&V.reg, NULL, __ATOMIC_SEQ_CST);
    if (V.owned_map && V.map) munmap(V.map, V.size);
    V.map = NULL;
    V.size = 0;
    V.owned_map = 0;
}

void vfp_snap_crash(void) {
    __atomic_store_n(&V.crashed, 1, __ATOMIC_SEQ_CST);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    volatile uint32_t *r = __atomic_load_n(&V.reg, __ATOMIC_ACQUIRE);
    if (r) write_fmt_locked(r, V.base_fmt3, V.base_fmt4);
}

void vfp_snap_get_info(vfp_snap_info_t *out) {
    if (!out) return;
    memset(out, 0, sizeof *out);
    out->open      = vfp_snap_is_open();
    out->state     = V.state;
    out->minus1    = V.minus1;
    out->base_fmt3 = V.base_fmt3;
    out->base_fmt4 = V.base_fmt4;
    out->base_vfp  = V.base_vfp;
    out->base_vbp  = V.base_vbp;
    out->base_vsw  = V.base_vsw;
    out->base_vtot = V.base_vtot;
    out->max_dv    = V.max_dv;
    out->cur_dv    = V.cur_dv;
}
