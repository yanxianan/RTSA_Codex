#!/usr/bin/env bash
set -euo pipefail

VIVADO_BIN=${VIVADO_BIN:-/d/Xilinx/Vivado/2023.2/bin}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
WORK=${WORK:-$ROOT/build/pl_p2_pingpong_v2}
RTL=$ROOT/DMA_2026_1012/DMA_2026_1012.srcs/sources_1/new

mkdir -p "$WORK"
cd "$WORK"

"$VIVADO_BIN/xvlog.bat" --work work \
    "$RTL/fft_max_hold.v" \
    "$RTL/log_magnitude.v" \
    "$RTL/spectrum_frame_builder.v"

"$VIVADO_BIN/xvlog.bat" -sv --work work \
    "$ROOT/tests/pl/tb_p2_pingpong_v2.sv"

"$VIVADO_BIN/xelab.bat" --timescale 1ns/1ps -s tb_p2_pingpong_v2 work.tb_p2_pingpong_v2
"$VIVADO_BIN/xsim.bat" tb_p2_pingpong_v2 -R
