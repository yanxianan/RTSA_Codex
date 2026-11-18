#!/usr/bin/env bash
# Verifies that the 24-bit config word hard-coded in xfft_1024.v selects a
# FORWARD transform.  A tone at bin +K must land on bin K, not N-K.
#
# Requires the generated IP simulation netlist, so run synthesis/regeneration
# at least once before using this script.
#
#   ./tests/pl/run_xfft_config.sh
set -euo pipefail

VIVADO_BIN=${VIVADO_BIN:-/d/Xilinx/Vivado/2023.2/bin}
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
WORK=${WORK:-$ROOT/build/pl_xfft}
NETLIST=$ROOT/DMA_2026_1012/DMA_2026_1012.gen/sources_1/ip/xfft_0/xfft_0_sim_netlist.v

if [ ! -f "$VIVADO_BIN/xvlog.bat" ]; then
    echo "xvlog not found under $VIVADO_BIN" >&2
    exit 2
fi
if [ ! -f "$NETLIST" ]; then
    echo "FFT simulation netlist missing: $NETLIST" >&2
    echo "Open the Vivado project once so the IP is generated." >&2
    exit 3
fi

mkdir -p "$WORK"
cd "$WORK"

"$VIVADO_BIN/xvlog.bat" -sv --work work \
    "$ROOT/tests/pl/tb_xfft_config.sv" "$NETLIST"

# glbl must be an explicit top-level unit, otherwise FDRE cannot resolve GSR.
"$VIVADO_BIN/xelab.bat" --timescale 1ns/1ps \
    work.tb_xfft_config work.glbl -s tb_xfft -L unisims_ver

"$VIVADO_BIN/xsim.bat" tb_xfft -R | tee xfft_config.log
