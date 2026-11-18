# PL standalone tests

Run the control-plane tests from a shell with Vivado on `PATH`:

```powershell
xvlog.bat tests/pl/tb_reg_config.v `
  DMA_2026_1012/DMA_2026_1012.srcs/sources_1/new/axi_bram_ctrl.v `
  DMA_2026_1012/DMA_2026_1012.srcs/sources_1/new/bram_ctrl_intf.v `
  DMA_2026_1012/DMA_2026_1012.srcs/sources_1/new/reg_ctrl.v
xelab.bat work.tb_reg_config -s tb_reg_config_sim
xsim.bat tb_reg_config_sim -runall

xvlog.bat tests/pl/tb_config_latch.v `
  DMA_2026_1012/DMA_2026_1012.srcs/sources_1/new/pl_config_latch.v
xelab.bat work.tb_config_latch -s tb_config_latch_sim
xsim.bat tb_config_latch_sim -runall

xvlog.bat tests/pl/tb_config_pipeline.v `
  DMA_2026_1012/DMA_2026_1012.srcs/sources_1/new/axi_bram_ctrl.v `
  DMA_2026_1012/DMA_2026_1012.srcs/sources_1/new/bram_ctrl_intf.v `
  DMA_2026_1012/DMA_2026_1012.srcs/sources_1/new/reg_ctrl.v `
  DMA_2026_1012/DMA_2026_1012.srcs/sources_1/new/pl_config_latch.v
xelab.bat work.tb_config_pipeline -s tb_config_pipeline_sim
xsim.bat tb_config_pipeline_sim -runall
```

Expected outputs:

```text
PASS: reg_ctrl shadow/commit/status path passed
PASS: pl_config_latch frame-boundary sequencing passed
PASS: reg_ctrl -> commit snapshot -> frame-boundary pipeline passed
```

Tests:

- `tb_reg_config`: staging registers, atomic commit snapshot, `CONFIG_BUSY` /
  `ACTIVE_EPOCH` readback, and reserved `0x208` / `0x21C` rejection.
- `tb_config_latch`: frame-in-progress commit, soft/DDS/hard classification,
  single-cycle CIC/DDS commands, and latest-commit-wins behavior.
- `tb_config_pipeline`: the exact `reg_ctrl -> pl_config_latch` wiring used by
  `logic_top`, without DMA/FFT/RFDC.
- `DDS_RESYNC` and `CIC_VALID` are PL-owned. The PS must never write them.

The tests stub `ila_bram_ctrl_intf`; they do not replace the real ILA in the
Vivado project.

## Frame formatter / config boundary contract

Pure Verilog (no IP, no Vivado project). Runs in a few seconds:

```sh
./tests/pl/run_frame_builder_contract.sh
# or manually:
xvlog.bat DMA_2026_1012/DMA_2026_1012.srcs/sources_1/new/spectrum_frame_builder.v \
          DMA_2026_1012/DMA_2026_1012.srcs/sources_1/new/log_magnitude.v \
          DMA_2026_1012/DMA_2026_1012.srcs/sources_1/new/pl_config_latch.v
xvlog.bat -sv tests/pl/tb_frame_builder_contract.sv
xelab.bat --timescale 1ns/1ps work.tb_frame_builder_contract -s tb_frame_builder
xsim.bat tb_frame_builder -R
```

Note the two `xvlog` invocations: the RTL uses `sequence` as a register name,
which is legal Verilog-2001 but a SystemVerilog keyword, so the RTL must not be
parsed with `-sv`.

Expected:

```text
PASS: 35 checks, 6 frames, busy_cycles=... hold_cycles=...
```

Covers:

- A: default configuration emits one complete 2112-byte frame (magic, flags,
  frame_bytes, sequence, centre, span, window/accum/trace/bins, epoch/unit/format/cal,
  tkeep, tlast position, payload non-zero).
- B: commit while the formatter is idle is applied before the next frame.
- C: commit during an active frame waits for the frame boundary; `cfg_hold`
  blocks the next frame and the in-flight frame keeps its old epoch.
- D: **a stalled downstream (`m_axis_tready=0`) keeps `config_busy` asserted**
  until the frame finally completes. This is the mechanism behind the board
  symptom "commit 一直停在 config_busy=1".

## FFT configuration check

`xfft_1024.v` drives a fixed 24-bit config word (`24'h02AB0A`). If that word
selected an inverse transform, every spectrum would be mirrored and nothing in
the PS would notice. The testbench feeds a tone at bin +64 and checks where the
peak lands:

```sh
./tests/pl/run_xfft_config.sh
```

Expected:

```text
RESULT bins=1024 peak_index=64 peak_power=...
VERDICT FORWARD
```

This one needs the generated IP netlist
(`DMA_2026_1012.gen/sources_1/ip/xfft_0/xfft_0_sim_netlist.v`), so open the
Vivado project once before running it. `glbl` must be given as an extra top
unit, hence the two-name `xelab` call in the script.

## Frame scheduler regression

`tb_frame_ctrl_schedule.sv` drives `frame_ctrl_v3` with behavioural stand-ins
for `fifo_generator_0` and `blk_mem_gen_1`, so it needs neither the Vivado
project nor the IP simulation libraries:

```sh
./tests/pl/run_frame_ctrl_schedule.sh
```

Expected:

```text
scenario gap=1 overlap=0: frames=8 drops=0 beats=8192
scenario gap=32 overlap=768: frames=29 drops=0 beats=29696
PASS: no frame drops, frame count exact
```

It covers the two real operating points:

- `gap=1, overlap=0` — CIC bypass at 312.5 MSPS. The next frame becomes due on
  the same cycle the previous read finishes; the controller must admit it.
  Running the pre-fix RTL through the same test yields `frames=5 drops=3`.
- `gap=32, overlap=768` — narrowband at 9.765625 MSPS. The read (1024 cycles)
  is far shorter than the hop period (8192 cycles), so nothing may drop.

## Frame-builder back-pressure regression

`tb_frame_builder_stall.sv` reproduces the board failure of 2026-11-18. The PL
starts producing as soon as the bitstream is loaded, the 2048-beat AXIS FIFO
fills before the DMA driver exists, and `m_axis_tready` stays low for
milliseconds while the builder is mid-frame.

```sh
./tests/pl/run_frame_builder_stall.sh
```

Expected:

```text
PASS A nominal: 264 beats, stalled 0 cycles
PASS B 40-cycle stall: 264 beats, stalled 40 cycles
...
PASS staging FIFO peak occupancy 52 / 64
PASS: frame builder survives downstream stalls
```

Run against the pre-fix RTL, the same testbench reports
`no tlast ... (beats=262 fifo=3 state=2) -- deadlock` and never recovers.

Root cause it pins down: `log_magnitude` is 13 pipeline stages deep, but the
input throttle used to close only at `fifo_count >= 8` on a 16-entry staging
FIFO, so `fifo_write` silently discarded bins while stalled. A frame whose bin
count is no longer a multiple of four can never be split into whole 4-bin beats,
so the FSM parked in `ST_PAYLOAD` with `m_axis_tvalid` low. That in turn froze
`pl_config_latch` (`config_busy` stuck at 1) and the FFT input FIFO (100 %
admission rejects, ~38.1 k drops/s).

## Max-hold alignment

`fft_max_hold` reads `max_data_dout` through a register. This test drives
`real = (bin + 1) * 8` and checks that every output frame reproduces bins
0..1023 in order, so a one-bin slip fails on the spot.

```sh
./tests/pl/run_max_hold_alignment.sh
```

Expected: `PASS: max-hold output is bin-aligned over 3 frames`.

## Wideband CIC bypass tests

These tests use the real Poly/CIC/HB/FFT IP blocks and must be run through the
Vivado project:

```text
tests/pl/tb_dec_bypass.v           CIC=1 bypass valid rate, CIC=4 normal rate
tests/pl/tb_wideband_fft_smoke.v   312.5 MSPS continuous FFT/组帧 smoke
```

Expected:

```text
PASS: CIC bypass valid rate 512/512
PASS: CIC=4 valid rate ~125/512
PASS: wideband FFT throughput, ... frames>=2
```

The smoke test keeps `m_axis_data_tready=1` and checks
`fft_fifo_overflow_sticky=0`. At 312.5 MSPS the design uses 0% overlap because
the single 1024-point FFT cannot read a new 75%-overlap frame every 256 clocks.
