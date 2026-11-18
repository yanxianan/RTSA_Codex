#!/usr/bin/env bash
# Frame-scheduler regression: with 0 % overlap (CIC bypass) a new frame becomes
# due on the same cycle the previous read finishes.  The controller must admit
# it instead of dropping every other frame.
#
#   ./tests/pl/run_frame_ctrl_schedule.sh
#
# The tb provides behavioural stand-ins for fifo_generator_0 and blk_mem_gen_1,
# so no Vivado project or IP simulation libraries are needed.
set -euo pipefail

VIVADO_BIN=${VIVADO_BIN:-/d/Xilinx/Vivado/2023.2/bin}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
WORK=${WORK:-$ROOT/build/pl_frame_ctrl}
RTL=$ROOT/DMA_2026_1012/DMA_2026_1012.srcs/sources_1/new

if [ ! -f "$VIVADO_BIN/xvlog.bat" ]; then
    echo "xvlog not found under $VIVADO_BIN" >&2
    exit 2
fi

mkdir -p "$WORK"
cd "$WORK"

"$VIVADO_BIN/xvlog.bat" --work work "$RTL/frame_ctrl_v3.v"
"$VIVADO_BIN/xvlog.bat" -sv --work work "$ROOT/tests/pl/tb_frame_ctrl_schedule.sv"

"$VIVADO_BIN/xelab.bat" --timescale 1ns/1ps -s tb_frame_ctrl work.tb_frame_ctrl

"$VIVADO_BIN/xsim.bat" tb_frame_ctrl -R | tee frame_ctrl.log
