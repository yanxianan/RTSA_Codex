#!/usr/bin/env bash
# Max-hold output alignment regression.
#
# fft_max_hold uses a registered read for max_data_dout.  This test drives
# real = (bin + 1) * 8 and checks that the output stream reproduces bins
# 0..1023 in order for every frame, so any one-bin slip fails immediately.
#
#   ./tests/pl/run_max_hold_alignment.sh
set -euo pipefail

VIVADO_BIN=${VIVADO_BIN:-/d/Xilinx/Vivado/2023.2/bin}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
WORK=${WORK:-$ROOT/build/pl_max_hold_alignment}
RTL=$ROOT/DMA_2026_1012/DMA_2026_1012.srcs/sources_1/new

if [ ! -f "$VIVADO_BIN/xvlog.bat" ]; then
    echo "xvlog not found under $VIVADO_BIN" >&2
    exit 2
fi

mkdir -p "$WORK"
cd "$WORK"

"$VIVADO_BIN/xvlog.bat" --work work "$RTL/fft_max_hold.v"
"$VIVADO_BIN/xvlog.bat" -sv --work work "$ROOT/tests/pl/tb_max_hold_alignment.sv"

"$VIVADO_BIN/xelab.bat" --timescale 1ns/1ps -s tb_max_hold_alignment \
    work.tb_max_hold_alignment

"$VIVADO_BIN/xsim.bat" tb_max_hold_alignment -R | tee max_hold_alignment.log
