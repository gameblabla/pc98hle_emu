#!/bin/sh
set -eu
HDI=${1:?usage: $0 variable_geo_2.hdi [frames] [output-dir]}
FRAMES=${2:-14501}
OUT=${3:-opening_validation}
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
mkdir -p "$OUT/frames"
SDL_VIDEODRIVER=dummy PC98_FAST=1 PC98_INSN_BUDGET=18000 \
PC98_PROGRESS_INTERVAL=500 PC98_RENDER_START=10800 \
PC98_DUMP_FRAMES_DIR="$OUT/frames" PC98_DUMP_START=10800 \
PC98_DUMP_END="$FRAMES" PC98_DUMP_FRAME_INTERVAL=100 \
"$ROOT/pc98_hle_linux_x86_64_native_tested" --hdi "$HDI" --frames "$FRAMES" \
  >"$OUT/stdout.log" 2>"$OUT/stderr.log"
