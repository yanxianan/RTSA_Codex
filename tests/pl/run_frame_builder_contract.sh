#!/usr/bin/env bash
# Run the frame-builder / config-latch contract test with Xilinx xsim.
# Both RTL modules are plain Verilog, so no Vivado project or IP is involved.
#
#   ./tests/pl/run_frame_builder_contract.sh
#
# Override VIVADO_BIN if Vivado lives elsewhere.
set -euo pipefail

VIVADO_BIN=${VIVADO_BIN:-/d/Xilinx/Vivado/2023.2/bin}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
WORK=${WORK:-$ROOT/build/pl_frame_builder}
RTL=$ROOT/DMA_2026_1012/DMA_2026_1012.srcs/sources_1/new

if [ ! -f "$VIVADO_BIN/xvlog.bat" ]; then
    echo "xvlog not found under $VIVADO_BIN" >&2
    exit 2
fi

mkdir -p "$WORK"
cd "$WORK"

# Plain Verilog for the RTL: "sequence" is a legal reg name in Verilog-2001 but
# a SystemVerilog keyword, so the RTL must not be parsed as SV.
"$VIVADO_BIN/xvlog.bat" --work work \
    "$RTL/spectrum_frame_builder.v" \
    "$RTL/log_magnitude.v" \
    "$RTL/pl_config_latch.v"

"$VIVADO_BIN/xvlog.bat" -sv --work work \
    "$ROOT/tests/pl/tb_frame_builder_contract.sv"

"$VIVADO_BIN/xelab.bat" --timescale 1ns/1ps -s tb_frame_builder work.tb_frame_builder_contract

"$VIVADO_BIN/xsim.bat" tb_frame_builder -R
