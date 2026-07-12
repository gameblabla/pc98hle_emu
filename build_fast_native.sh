#!/bin/sh
set -eu
make clean
make -j"${JOBS:-2}" CFLAGS='-std=gnu11 -O3 -march=native -DNDEBUG -Wall -Wextra -Isrc -DUSE_LOCAL_SDL_STUB'
