# Host `fe_seq` & `bad_carriers` (`bc`) Offload Evaluation (Ticket `#qqn`)

## 1. Executive Summary & Decision

We evaluated offloading per-symbol sequence correlation (`fe_seq`: `SEQ_FILL` / `SEQ_SYNC`) and bad-carrier detection (`bc`: `fe_bc_row`, `ofdm_luma_odd`, `bc_block`, `bc_look`) off Eagle3T Cortex-A55 Core 3 (`~94%` busy in `DSP ultra` when `dec_split=0`) onto idle Sparrow2 Cortex-M7 cores (L1C / AP / CP), using exact Cortex-A55 (`-O3 -ffast-math -mcpu=cortex-a55+fp16+dotprod`) disassembly, `llvm-mca -mcpu=cortex-a55` cycle modeling, and `qemu-aarch64` bit-exact verification.

| Component | Baseline Core 3 Cost (1.2 GHz A55, 720p60) | Sparrow2 M7 Offload Verdict | Action Taken / Recommended |
|---|---|---|---|
| **`fe_seq`** (`SEQ_FILL`/`SEQ_SYNC`, 25,568 sym/s) | **~964 cycles/sym** (`0.80 µs/sym`, `342 µs/frame`, **`2.05%`** Core 3) + 656 B vector stack spills | **NO-GO** — breaks USB packet `flags` ABI (only 1 free bit for 2 signals), costs ~25% of scalar CM7 AP or extra CEVA-XC DMEM, and only `0.69%` Core 3 remains after host NEON fusion | **DONE (Host NEON fusion in `view/ofdm_rx_dsp.c`):** Fused `fe_seq` directly into the AArch64 nibble-unpack loop (`-669` cycles/sym, **`-1.42%` Core 3**, **`-69.4%` of `fe_seq` cost**, zero stack spills, zero ABI change, 100% IEEE-754 bit-exact) |
| **`fe_bc_row`** (`ofdm_luma_odd` + `bc_block`, 22.5 rows/frame = 2,700 blocks/frame) | **~516 µs/frame** (`~23 µs`/scanned row, **`3.10%`** Core 3) | **NO-GO (Architecturally Host-Only)** — consumes descrambled HDZero VLC luma blocks spanning 823.25-cell symbol boundaries (`ofdm_luma_odd`), which requires the host framer, mode tables, and VLC syntax checker | **EXISTING (`dev.conf bc_defer=1`, A4):** Shifts 100% of `fe_bc_row` out of the active `on_row` hot path into the 665 µs inter-frame VBI gap (**`0.0 µs` active-row jitter**, 100% bit-exact via `test/a4_bc_defer_test.c`) |
| **`bc_look`** (once per 32 frames = 1.875 Hz) | **~0.23%** Core 3 amortized (~1.1 ms spike once per 0.53 s in VBI) | **NO-GO** — runs strictly at frame boundary (VBI) after `fe_start_frame` | Leave on host |

**Key takeaway:** Combined `fe_seq` + `bc` accounts for only **`~5.4%`** of Eagle3T Core 3 (`~2.05%` + `~3.33%`) — **not** the dominant cause of Core 3's ~94% utilization in Ultra (the remaining ~88% is synchronous row VLC decode + 8×8 IDCT + concealment + sparkle + NV12 blit, already addressed by `dec_split=1`, `conceal_fast=1`, `screen_noclean=1`). Host-side NEON unpack+`fe_seq` fusion + `bc_defer=1` captures virtually all of the latency and CPU benefit with zero Sparrow2 firmware/USB protocol risk.

---

## 2. Quantitative Cortex-A55 Measurements

Compiled with NDK r28 `aarch64-linux-android29-clang -O3 -ffast-math -mcpu=cortex-a55+fp16+dotprod` (exact `mod.json` flags) and analyzed via `llvm-mca -mtriple=aarch64-linux-android -mcpu=cortex-a55` (Eagle3T Core 3 = 1.2 GHz Cortex-A55, 720p60 = 426.1 sym/frame = 25,568 sym/s, 90 rows/frame, 22.5 `bc`-scanned rows/frame):

| Path | Static Insns | Stack Spills | Est. A55 Cycles / Sym | µs / Sym @ 1.2 GHz | µs / Frame (426 syms) | Core 3 % | QEMU-aarch64 Relative Speed |
|---|---|---|---|---|---|---|---|
| `unpack_orig` alone | 378 | 10 sp ops | ~923 | 0.77 µs | 328 µs | 1.97% | — |
| `fe_seq_orig` alone (2 passes × 2 halves) | 598 | **656 B (70 sp ops)** | ~964 | 0.80 µs | 342 µs | 2.05% | 1.00× (33.60 ms / 1s) |
| **`unpack_orig + fe_seq_orig` (Baseline)** | **976** | **80 sp ops** | **~1,887** | **1.57 µs** | **670 µs** | **4.02%** | **1.00× (83.77 ms / 1s)** |
| `fe_seq_fused` standalone (1-pass dual-acc) | 366 (-38.8%) | 0 vector spills | ~770 (-20.1%) | 0.64 µs | 273 µs | 1.64% | 1.27× faster (26.55 ms / 1s) |
| **`unpack_and_seq_neon` (Implemented)** | **571 (-41.5%)** | **0 vector spills** | **~1,218 (-35.5%)** | **1.02 µs** | **433 µs** | **2.60%** | **1.32× faster (63.43 ms / 1s)** |
| Hypothetical Sparrow2 M7 `fe_seq` offload | 378 | 10 sp ops | ~923 | 0.77 µs | 328 µs | 1.97% | Only **0.63%** Core 3 left over fused NEON |

### Why Baseline `fe_seq_orig` Spilled 656 Bytes Per Symbol
In `fe_seq_orig`, Clang `-O3` unrolled `seq_same()` across 28 NEON vectors and cached `q[i] & g_seq_d[i]` for reuse between `k=0` (`SEQ_FILL`) and `k=1` (`SEQ_SYNC`), exhausting the 32 NEON registers and emitting `sub sp, sp, #0x290` with 30 vector stack stores + reloads on every symbol (`25,568/s`). Furthermore, `vandq_u8(..., one)` was redundant because `g_seq_d[i]` and `g_seq_t[k][i]` are already constrained to `{0, 1}`.

Fusing `SEQ_FILL` + `SEQ_SYNC` into `ofdm_dsp_push_doubts()`'s nibble-unpack pass:
1. Reuses `z.val[0]`, `z.val[1]` (unpacked nibbles) and `d0`, `d1` (`g_lay.all_data`) directly from NEON registers — zero reloads of `eq_qcode` or `g_seq_d`.
2. Handles the `j = 444` half boundary (`OFDM_EQ_NB / 2`) inside block `j = 416..447` via two 16-byte constant masks (`HALF0_MASK` / `HALF1_MASK`), avoiding any mid-loop scalar fallback.
3. Preserves exact bit-for-bit IEEE-754 parity with `fe_seq_ref` (`test/seq_bc_test.c` verified under both x86 and `qemu-aarch64` across 10,000 random symbols) because `ofdm_dsp_doubt_cells` only modifies bit 4 (`0x10`) and never bit 0.

---

## 3. Why Sparrow2 M7 Offload Is Rejected

1. **USB Symbol Packet ABI Collision (`fe_seq`):** `s2_ofdm_sym_pkt_t.flags` has only **1** unused bit (`bit 7`; bits `0..6` are `GOOD`, `SYNC`, `LOCK_RESET`, `PIL_PHASE`, `AXES`, `DOUBT`, `EXT`). Carrying `SEQ_FILL` and `SEQ_SYNC` (or their correlation scores) would either collide with `pkt->reserved` (`S2_AP_LEVEL`, `S2_RXLOG`, `S2_DIAG_MAGIC`) or force a breaking USB packet version bump across all AP images.
2. **Sparrow2 AP M7 ITCM & Scalar Cost (`fe_seq`):** AP ITCM is already 89.4–99.8% full (`ap_ofdm4s8h.bin` = 196,248 / 196,608 B). Cortex-M7 lacks 128-bit NEON; correlating 889 bytes × 2 sequences in scalar Thumb-2 costs ~4,500 cycles/sym (~10 µs/sym = ~25% of 416–450 MHz AP M7) to save just **0.63%** of Eagle3T Core 3 beyond host NEON fusion.
3. **Architectural Host Dependency (`bc`):** `fe_bc_row` evaluates `ofdm_luma_odd()` on 22-cell descrambled HDZero luma blocks in `fe->cells`, which cross 823.25-cell symbol boundaries and depend on `vm_mode`, `fe_take_cells`, and `fe_gap`. Sparrow2 never sees framed HDZero rows. Meanwhile, `dev.conf bc_defer=1` (`A4`) already moves 100% of `fe_bc_row` into VBI with `0.0 µs` active-row jitter.
