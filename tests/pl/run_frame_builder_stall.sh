#!/usr/bin/env bash
# Frame-builder back-pressure regression.
#
# Reproduces the board failure: the PL starts producing as soon as the bitstream
# is loaded, the 2048-beat AXIS FIFO fills before the DMA driver exists, and the
# builder stalls mid-frame.  The old implementation dropped log bins while
# stalled, could no longer split the payload into whole 4-bin beats, and parked
# in ST_PAYLOAD forever (config_busy stuck at 1, 100 % admission rejects).
#
#   ./tests/pl/run_frame_builder_stall.sh
set -euo pipefail

VIVADO_BIN=${VIVADO_BIN:-/d/Xilinx/Vivado/2023.2/bin}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
WORK=${WORK:-$ROOT/build/pl_frame_builder_stall}
RTL=$ROOT/DMA_2026_1012/DMA_2026_1012.srcs/sources_1/new

if [ ! -f "$VIVADO_BIN/xvlog.bat" ]; then
    echo "xvlog not found under $VIVADO_BIN" >&2
    exit 2
fi

mkdir -p "$WORK"
cd "$WORK"

# The RTL must not be parsed as SystemVerilog: it uses "sequence" as a reg name.
"$VIVADO_BIN/xvlog.bat" --work work "$RTL/spectrum_frame_builder.v" "$RTL/log_magnitude.v"
"$VIVADO_BIN/xvlog.bat" -sv --work work "$ROOT/tests/pl/tb_frame_builder_stall.sv"

"$VIVADO_BIN/xelab.bat" --timescale 1ns/1ps -s tb_frame_builder_stall \
    work.tb_frame_builder_stall

"$VIVADO_BIN/xsim.bat" tb_frame_builder_stall -R | tee frame_builder_stall.log
