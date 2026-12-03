#!/usr/bin/env bash
# Verifies BOTH 24-bit runtime config words used by xfft_1024.v against the
# generated Xilinx xfft_0 IP simulation model (max 4096, runtime configurable):
#   - 1024-pt: 24'h02AB0A (NFFT=10, FWD=1, /32)  -> tone at +64 lands on bin 64
#   - 4096-pt: 24'h0AAD0C (NFFT=12, FWD=1, /128) -> tone at +256 lands on bin 256
#     with peak power matching 1024-pt within 2%.
#
#   ./tests/pl/run_xfft_config.sh
set -euo pipefail

VIVADO_BIN=${VIVADO_BIN:-/d/Xilinx/Vivado/2023.2/bin}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
WORK=${WORK:-$ROOT/build/pl_xfft}
SIM_VHD=$ROOT/DMA_2026_1012/DMA_2026_1012.gen/sources_1/ip/xfft_0/sim/xfft_0.vhd

if [ ! -f "$VIVADO_BIN/xvlog.bat" ]; then
    echo "xvlog not found under $VIVADO_BIN" >&2
    exit 2
fi
if [ ! -f "$SIM_VHD" ]; then
    echo "FFT simulation source missing: $SIM_VHD" >&2
    echo "Run scripts/upgrade_xfft_4096.tcl or regenerate xfft_0 IP first." >&2
    exit 3
fi

mkdir -p "$WORK"
cd "$WORK"

"$VIVADO_BIN/xvhdl.bat" --work work "$SIM_VHD"
"$VIVADO_BIN/xvlog.bat" -sv --work work "$ROOT/tests/pl/tb_xfft_config.sv"

"$VIVADO_BIN/xelab.bat" --timescale 1ns/1ps \
    -L xfft_v9_1_10 -L unisims_ver \
    work.tb_xfft_config -s tb_xfft

"$VIVADO_BIN/xsim.bat" tb_xfft -R | tee xfft_config.log
