`timescale 1ns / 1ps

// Contract test for spectrum_frame_builder + pl_config_latch.
//
// Covers the part of the PL that the board bring-up is currently stuck on:
// whether a formatted frame is ever emitted, and whether a PS commit can be
// applied at a frame boundary.
//
// Scenarios
//   A. default configuration emits one complete 2112-byte frame
//   B. commit while idle is applied before the next frame starts
//   C. commit during an active frame waits for the boundary (cfg_hold seen)
//   D. a stalled downstream (m_axis_tready low) keeps config_busy asserted
//      until the frame finally completes -- this is the mechanism that shows
//      up on the board as "config_busy 一直为 1"
//
// Both RTL modules are plain Verilog, so this runs under plain xsim without
// the Vivado project:
//   xvlog spectrum_frame_builder.v log_magnitude.v pl_config_latch.v tb_*.sv
//   xelab -debug typical tb_frame_builder_contract -s sim
//   xsim sim -R

module tb_frame_builder_contract;

// ---------------------------------------------------------------------------
// Clock and reset
// ---------------------------------------------------------------------------
reg clk = 1'b0;
reg rst = 1'b1;
always #5 clk = ~clk;

localparam integer BIN_COUNT   = 1024;
localparam integer FRAME_BEATS = 10 + BIN_COUNT / 4;  // 266 (80 B V2 header)
localparam [31:0]  MAGIC       = 32'h52545341;
localparam [31:0]  CAL_DEFAULT = -32'sd12451840;

integer error_count = 0;
integer check_count = 0;

task automatic fail(input [1023:0] message);
    begin
        error_count = error_count + 1;
        $display("ERROR t=%0t : %0s", $time, message);
    end
endtask

task automatic check_equal64(input [63:0] actual,
                             input [63:0] expected,
                             input [1023:0] what);
    begin
        check_count = check_count + 1;
        if (actual !== expected) begin
            error_count = error_count + 1;
            $display("ERROR t=%0t : %0s expected %h got %h", $time, what, expected, actual);
        end
    end
endtask

// ---------------------------------------------------------------------------
// DUT wiring
// ---------------------------------------------------------------------------
reg  [63:0] shadow_center = 64'd1_000_000_000;
reg  [63:0] shadow_span   = 64'd9_765_625;
reg  [7:0]  shadow_trace  = 8'd1;
reg  [15:0] shadow_accum  = 16'd80;
reg  [7:0]  shadow_window = 8'd4;
reg  [31:0] shadow_cal    = CAL_DEFAULT;
reg  [15:0] shadow_epoch  = 16'd1;
reg  [3:0]  shadow_dma_mode = 4'd1;
reg  [31:0] shadow_dds_step = 32'h004EA4A9;
reg  [15:0] shadow_cic_rate = 16'd8;
reg  [7:0]  shadow_cic_trunc = 8'd31;
reg  [2:0]  shadow_hb_level = 3'd2;
reg  [15:0] shadow_max_hold = 16'd80;

reg commit_pulse = 1'b0;
reg cic_busy = 1'b0;

wire [63:0] active_center;
wire [63:0] active_span;
wire [7:0]  active_trace;
wire [15:0] active_accum;
wire [7:0]  active_window;
wire [31:0] active_cal;
wire [15:0] active_epoch;
wire [3:0]  active_dma_mode;
wire [31:0] active_dds_step;
wire [15:0] active_cic_rate;
wire [7:0]  active_cic_trunc;
wire [2:0]  active_hb_level;
wire [15:0] active_max_hold;
wire        cfg_hold;
wire        datapath_reset;
wire        cic_cfg_valid;
wire        dds_resync;
wire        config_busy;

wire        frame_idle;
wire        frame_complete;
wire [63:0] m_tdata;
wire [7:0]  m_tkeep;
wire        m_tvalid;
wire        m_tlast;
reg         m_tready = 1'b1;

wire [63:0] s_tdata;
wire        s_tvalid;
wire        s_tready;
wire        s_tlast = 1'b0;

pl_config_latch u_latch (
    .clk(clk),
    .rst(rst),
    .commit_pulse(commit_pulse),
    .frame_idle(frame_idle),
    .frame_complete(frame_complete),
    .cic_busy(cic_busy),
    .shadow_center_freq_hz(shadow_center),
    .shadow_span_hz(shadow_span),
    .shadow_trace_mode(shadow_trace),
    .shadow_accum_frames(shadow_accum),
    .shadow_window_type(shadow_window),
    .shadow_cal_offset_q16_16(shadow_cal),
    .shadow_config_epoch(shadow_epoch),
    .shadow_dma_mode(shadow_dma_mode),
    .shadow_dds_phase_step(shadow_dds_step),
    .shadow_cic_rate(shadow_cic_rate),
    .shadow_cic_trunc(shadow_cic_trunc),
    .shadow_hb_level(shadow_hb_level),
    .shadow_max_hold_frames(shadow_max_hold),
    .shadow_nco_word(48'h570A_3D70_A3D7),
    .shadow_overlap_mode(2'd0),
    .shadow_fft_size_mode(2'd0),
    .active_center_freq_hz(active_center),
    .active_span_hz(active_span),
    .active_trace_mode(active_trace),
    .active_accum_frames(active_accum),
    .active_window_type(active_window),
    .active_cal_offset_q16_16(active_cal),
    .active_config_epoch(active_epoch),
    .active_dma_mode(active_dma_mode),
    .active_dds_phase_step(active_dds_step),
    .active_cic_rate(active_cic_rate),
    .active_cic_trunc(active_cic_trunc),
    .active_hb_level(active_hb_level),
    .active_max_hold_frames(active_max_hold),
    .cfg_hold(cfg_hold),
    .datapath_reset(datapath_reset),
    .cic_cfg_valid(cic_cfg_valid),
    .dds_resync(dds_resync),
    .config_busy(config_busy)
);

spectrum_frame_builder u_builder (
    .clk(clk),
    .rst(rst),
    .cfg_center_freq_hz(active_center),
    .cfg_span_hz(active_span),
    .cfg_trace_mode(active_trace),
    .cfg_accum_frames(active_accum),
    .cfg_window_type(active_window),
    .cfg_cal_offset_q16_16(active_cal),
    .cfg_config_epoch(active_epoch),
    .cfg_hold(cfg_hold),
    .cfg_bin_count(16'd1024),
    .cfg_overlap_percent(16'd75),
    .cfg_gap_count(32'd7),
    .s_frame_fft_count(16'd80),
    .s_frame_peak_bin(16'd157),
    .s_frame_peak_data({32'sd0, 32'sh00100000}),
    .s_axis_tdata(s_tdata),
    .s_axis_tvalid(s_tvalid),
    .s_axis_tready(s_tready),
    .s_axis_tlast(s_tlast),
    .m_axis_tdata(m_tdata),
    .m_axis_tkeep(m_tkeep),
    .m_axis_tvalid(m_tvalid),
    .m_axis_tready(m_tready),
    .m_axis_tlast(m_tlast),
    .frame_idle(frame_idle),
    .frame_complete(frame_complete)
);

// ---------------------------------------------------------------------------
// FFT bin producer: holds tvalid until the builder accepts the beat.
// ---------------------------------------------------------------------------
reg [10:0] tx_index = 11'd0;
reg        tx_active = 1'b0;

assign s_tvalid = tx_active;
assign s_tdata  = {32'sd0, 32'sh00100000}; // real = 2^20, imag = 0

always @(posedge clk) begin
    if (rst) begin
        tx_active <= 1'b0;
        tx_index  <= 11'd0;
    end else if (tx_active && s_tready) begin
        if (tx_index == BIN_COUNT - 1) begin
            tx_active <= 1'b0;
            tx_index  <= 11'd0;
        end else begin
            tx_index <= tx_index + 1'b1;
        end
    end
end

// Stimulus is driven on the falling edge so every DUT input is stable when the
// next rising edge samples it; driving at posedge races the checker.
task automatic start_frame;
    begin
        @(negedge clk);
        tx_index  = 11'd0;
        tx_active = 1'b1;
    end
endtask

// ---------------------------------------------------------------------------
// Output checker
// ---------------------------------------------------------------------------
reg [63:0] header_words [0:9];
integer out_beat = 0;
integer frames_done = 0;
integer payload_nonzero = 0;

always @(posedge clk) begin
    if (!rst && m_tvalid && m_tready) begin
        if (out_beat < 10) begin
            header_words[out_beat] = m_tdata;
        end else if (m_tdata !== 64'd0) begin
            payload_nonzero = payload_nonzero + 1;
        end

        if (m_tkeep !== 8'hFF) begin
            fail("tkeep must be 8'hFF on every beat");
        end
        if (m_tlast !== (out_beat == FRAME_BEATS - 1)) begin
            fail("tlast asserted at the wrong beat");
        end

        out_beat = out_beat + 1;
        if (m_tlast) begin
            if (out_beat != FRAME_BEATS) begin
                fail("frame length mismatch");
            end
            frames_done = frames_done + 1;
            out_beat = 0;
        end
    end
end

task automatic wait_frames(input integer target);
    integer guard;
    begin
        guard = 0;
        while (frames_done < target && guard < 400000) begin
            @(posedge clk);
            guard = guard + 1;
        end
        if (frames_done < target) begin
            fail("timeout waiting for a formatted frame");
        end
    end
endtask

task automatic do_commit(input [15:0] epoch, input [63:0] center);
    begin
        shadow_epoch  = epoch;
        shadow_center = center;
        @(posedge clk);
        commit_pulse = 1'b1;
        @(posedge clk);
        commit_pulse = 1'b0;
        @(posedge clk);
    end
endtask

// Header field expectations
task automatic check_header(input [15:0] expected_epoch,
                            input [63:0] expected_center,
                            input [63:0] expected_sequence);
    begin
        check_equal64(header_words[0], {16'd80, 16'd2, MAGIC}, "header word 0 (magic/version/len)");
        check_equal64(header_words[1], {32'h0000_0101, 32'd2128}, "header word 1 (flags/frame_bytes)");
        check_equal64(header_words[2], expected_sequence, "header word 2 (sequence)");
        check_equal64(header_words[4], expected_center, "header word 4 (center)");
        check_equal64(header_words[5], 64'd9_765_625, "header word 5 (span)");
        check_equal64(header_words[6], {8'd4, 16'd80, 8'd1, 32'd1024}, "header word 6 (window/accum/trace/bins)");
        check_equal64(header_words[7], {expected_epoch, 8'd0, 8'd0, CAL_DEFAULT},
                      "header word 7 (epoch/unit/format/cal)");
        check_equal64(header_words[8], {16'd157, 16'd75, 32'd80},
                      "header word 8 (peak_bin/overlap/fft_count)");
        check_equal64({32'd0, header_words[9][31:0]}, 64'd7,
                      "header word 9 low (gap_count)");
    end
endtask

// ---------------------------------------------------------------------------
// Stimulus
// ---------------------------------------------------------------------------
integer busy_seen = 0;
integer hold_seen = 0;
integer stalled_cycles = 0;

always @(posedge clk) begin
    if (!rst) begin
        if (config_busy) busy_seen = busy_seen + 1;
        if (cfg_hold)    hold_seen = hold_seen + 1;
    end
end

initial begin
    repeat (5) @(posedge clk);
    rst = 1'b0;
    repeat (3) @(posedge clk);

    // The PS always writes and commits a configuration before starting the
    // DMA; without it the active registers keep their reset values.
    do_commit(16'd1, 64'd1_000_000_000);
    repeat (5) @(posedge clk);
    if (config_busy !== 1'b0) begin
        fail("commit while idle did not complete");
    end

    // ---- A: default configuration -----------------------------------------
    $display("---- A: default configuration emits one frame ----");
    start_frame;
    wait_frames(1);
    check_header(16'd1, 64'd1_000_000_000, 64'd0);
    if (payload_nonzero == 0) begin
        fail("payload is all zero: log_magnitude produced nothing");
    end
    $display("A done: frames=%0d payload_nonzero_beats=%0d", frames_done, payload_nonzero);

    // ---- B: commit while idle ---------------------------------------------
    $display("---- B: commit while idle applies before the next frame ----");
    do_commit(16'd2, 64'd1_200_000_000);
    if (config_busy !== 1'b0) begin
        // The idle boundary may already have closed the transaction; only the
        // data matters.
        repeat (10) @(posedge clk);
    end
    start_frame;
    wait_frames(2);
    check_header(16'd2, 64'd1_200_000_000, 64'd1);
    $display("B done: active epoch=%0d", active_epoch);

    // ---- C: commit during an active frame ---------------------------------
    $display("---- C: commit during a frame waits for the boundary ----");
    @(negedge clk);
    m_tready = 1'b0;          // start slowly so the commit lands mid-frame
    start_frame;
    repeat (4) @(negedge clk);
    m_tready = 1'b1;
    wait (out_beat > 10);
    do_commit(16'd3, 64'd1_300_000_000);
    repeat (3) @(posedge clk);
    if (config_busy !== 1'b1) begin
        fail("config_busy should be asserted while waiting for the boundary");
    end
    if (cfg_hold !== 1'b1) begin
        fail("cfg_hold should block new frames while waiting");
    end
    wait_frames(3);
    check_header(16'd2, 64'd1_200_000_000, 64'd2); // in-flight frame keeps epoch 2
    repeat (5) @(posedge clk);
    if (config_busy !== 1'b0) begin
        fail("config_busy should clear after the boundary");
    end
    start_frame;
    wait_frames(4);
    check_header(16'd3, 64'd1_300_000_000, 64'd3);
    $display("C done: epoch applied at boundary");

    // ---- D: stalled downstream keeps config_busy asserted -----------------
    $display("---- D: stalled downstream reproduces the board symptom ----");
    @(negedge clk);
    m_tready = 1'b0;
    start_frame;
    repeat (20) @(posedge clk);
    if (frame_idle !== 1'b0) begin
        fail("builder should be mid-frame while waiting for downstream");
    end
    do_commit(16'd4, 64'd1_400_000_000);
    stalled_cycles = 0;
    while (config_busy && stalled_cycles < 200) begin
        @(posedge clk);
        stalled_cycles = stalled_cycles + 1;
    end
    if (config_busy !== 1'b1) begin
        fail("config_busy unexpectedly cleared while downstream was stalled");
    end
    $display("NOTE: config_busy stayed high for %0d cycles with m_axis_tready=0;", stalled_cycles);
    $display("      this is what the PS sees as a stuck commit when DMA is not draining.");

    @(negedge clk);
    m_tready = 1'b1;          // let the frame finish
    wait_frames(5);
    repeat (10) @(posedge clk);
    if (config_busy !== 1'b0) begin
        fail("config_busy should clear once the frame completes");
    end
    start_frame;
    wait_frames(6);
    check_header(16'd4, 64'd1_400_000_000, 64'd5);
    $display("D done: recovered after downstream resumed");

    // ---- summary ----------------------------------------------------------
    $display("-----------------------------------------------------------");
    if (error_count == 0) begin
        $display("PASS: %0d checks, 6 frames, busy_cycles=%0d hold_cycles=%0d",
                 check_count, busy_seen, hold_seen);
    end else begin
        $display("FAIL: %0d error(s) out of %0d checks", error_count, check_count);
    end
    $finish;
end

initial begin
    #5_000_000; // 5 ms of simulated time is far beyond any legal frame
    $display("FAIL: global timeout (frames=%0d out_beat=%0d state_idle=%0d busy=%0d hold=%0d)",
             frames_done, out_beat, frame_idle, config_busy, cfg_hold);
    $finish;
end

endmodule
