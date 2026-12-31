#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""An opening animation for the goggles (view/boot_anim.h): frames.npy -> assets/boot_NN.oob

  tools/make_boot.py frames.npy assets/boot_NN.oob [step of luma: 3; 1 where a dark gradient shows bands]

frames.npy: uint8, (frames, 1080, 1920, 4), RGB already multiplied by the cover A, 30 frames a second. A = 0 shows the channel
list, and the last frame should be all of it. Needs numpy.
"""
import struct
import sys
import zlib

import numpy as np

FPS = 30


def smaller(p, f):
    n, h, w = p.shape
    return p.reshape(n, h // f, f, w // f, f).mean((2, 4))


def main():
    if len(sys.argv) not in (3, 4):
        sys.exit(__doc__)
    step = int(sys.argv[3]) if len(sys.argv) > 3 else 3
    a = np.load(sys.argv[1]).astype(np.float32)
    if a.ndim != 4 or a.shape[1:] != (1080, 1920, 4):
        sys.exit(f"frames of 1920x1080 RGBA wanted, not {a.shape}")
    n = len(a)
    r, g, b, cover = (a[..., k] for k in range(4))
    luma = (47 * r + 157 * g + 16 * b) / 256
    chroma = (-26 * r - 87 * g + 112 * b) / 256, (112 * r - 102 * g - 10 * b) / 256
    planes = [np.clip(np.round(smaller(luma, 2) / step), 0, 255).astype(np.uint8),
              np.round(smaller(cover, 2) * 85 / 255).astype(np.uint8)]
    planes += [np.clip(np.round(smaller(c, 4) / 2), -127, 127).astype(np.int8).view(np.uint8) for c in chroma]
    whole = np.concatenate([p.reshape(n, -1) for p in planes], 1)
    delta = whole.copy()
    delta[1:] -= whole[:-1]
    out = b"OOB1" + struct.pack("<6H", 960, 540, n, FPS, step, 0)
    for k in range(n):
        data, added = min(((zlib.compress(p[k].tobytes(), 9), i) for i, p in enumerate((whole, delta))), key=lambda x: len(x[0]))
        out += struct.pack("<I", len(data) | added << 31) + data
    with open(sys.argv[2], "wb") as f:
        f.write(out)
    print(f"{sys.argv[2]}: {n} frames, {len(out) // 1024} KB")


if __name__ == "__main__":
    main()
