#!/bin/sh
set -eu
HDI=${1:?usage: $0 variable_geo_2.hdi fight.state [output-dir]}
STATE=${2:?usage: $0 variable_geo_2.hdi fight.state [output-dir]}
OUT=${3:-fight_validation}
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
mkdir -p "$OUT/frames"
SCRIPT='0:P1RIGHT:90,18:Z:6,42:X:6,65:P1UP:12,105:P1LEFT:100,125:Z:6,150:X:6,180:P1DOWN:18,225:P1RIGHT:110,245:Z:6,275:X:6,305:P1UP:12,350:P1LEFT:100,375:Z:6,405:X:6,450:P1DOWN:18,500:P1RIGHT:100,525:Z:6,555:X:6,590:P1UP:12,625:P1LEFT:70,650:Z:6,680:X:6'
SDL_VIDEODRIVER=dummy PC98_FAST=1 \
PC98_LOAD_STATE="$STATE" PC98_AUTOKEY_SCRIPT="$SCRIPT" \
PC98_RENDER_EVERY=1 PC98_DUMP_FRAMES_DIR="$OUT/frames" \
PC98_DUMP_FRAME_INTERVAL=10 PC98_DUMP_START=0 PC98_DUMP_END=700 \
PC98_PROGRESS_INTERVAL=100 \
"$ROOT/pc98_hle_linux_x86_64" --hdi "$HDI" --frames 701 \
  >"$OUT/stdout.log" 2>"$OUT/stderr.log"
python3 "$ROOT/tools/check_lr_pairs.py" "$OUT/frames"
