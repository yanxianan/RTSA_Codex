#!/usr/bin/env bash
# Runs the P3 variable-FFT (1024 / 4096) datapath regression under Vivado xsim.
set -euo pipefail

VIVADO_BIN=${VIVADO_BIN:-/d/Xilinx/Vivado/2023.2/bin}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
WORK=${WORK:-$ROOT/build/pl_p3_variable_fft}
SRC=$ROOT/DMA_2026_1012/DMA_2026_1012.srcs/sources_1/new

mkdir -p "$WORK"
cd "$WORK"

"$VIVADO_BIN/xvlog.bat" -sv --work work \
    "$SRC/log_magnitude.v" \
    "$SRC/fft_max_hold.v" \
    "$SRC/spectrum_frame_builder.v" \
    "$ROOT/tests/pl/tb_p3_variable_fft.sv"

"$VIVADO_BIN/xelab.bat" --timescale 1ns/1ps \
    work.tb_p3_variable_fft -s tb_p3_variable_fft

"$VIVADO_BIN/xsim.bat" tb_p3_variable_fft -R | tee p3_variable_fft.log
