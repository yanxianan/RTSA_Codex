#!/bin/sh
# Build dma_benchmark for the target.
#
# Picks a cross compiler when one is available, otherwise falls back to the
# native gcc (run this on the board). Set CC to override.
#
#   ./build_benchmark.sh
#   CC=aarch64-linux-gnu-gcc ./build_benchmark.sh
set -eu

DIR=$(cd "$(dirname "$0")" && pwd)
OUT=${OUT:-$DIR/dma_benchmark}

if [ -n "${CC:-}" ]; then
    :
elif command -v aarch64-linux-gnu-gcc >/dev/null 2>&1; then
    CC=aarch64-linux-gnu-gcc
elif [ -x /d/Xilinx/Vitis/2023.2/gnu/aarch64/nt/aarch64-linux/bin/aarch64-linux-gnu-gcc ]; then
    CC=/d/Xilinx/Vitis/2023.2/gnu/aarch64/nt/aarch64-linux/bin/aarch64-linux-gnu-gcc
else
    CC=gcc
fi

echo "CC   = $CC"
echo "OUT  = $OUT"

"$CC" -O2 -static -Wall -Wextra -Werror \
    -o "$OUT" "$DIR/dma_benchmark.c" -lm

echo "built: $OUT"
