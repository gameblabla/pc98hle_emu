#!/usr/bin/env python3
"""Fail if a 640x400 LR=2 capture contains unequal adjacent raster pairs."""
import argparse
from pathlib import Path
from PIL import Image
import numpy as np

parser = argparse.ArgumentParser()
parser.add_argument("frames", type=Path, help="directory containing BMP/PNG frames")
args = parser.parse_args()
files = sorted([*args.frames.glob("*.bmp"), *args.frames.glob("*.png")])
if not files:
    raise SystemExit("no frames found")
failures = []
for path in files:
    rgb = np.asarray(Image.open(path).convert("RGB"))
    if rgb.shape[:2] != (400, 640):
        continue
    diff = np.any(rgb[0::2] != rgb[1::2], axis=2)
    count = int(diff.sum())
    if count:
        ys, xs = np.where(diff)
        failures.append((path.name, count, int(ys.min()), int(ys.max()), int(xs.min()), int(xs.max())))
for item in failures:
    print("FAIL %s pixels=%d pair_y=%d..%d x=%d..%d" % item)
print(f"checked={len(files)} failures={len(failures)}")
raise SystemExit(1 if failures else 0)
