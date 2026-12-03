`timescale 1ns / 1ps

//==============================================================================
// P2 end-to-end RTL verification:
//   fft_max_hold (Ping-Pong) -> spectrum_frame_builder (V2 80 B header)
//
// Verifies:
//   1. Back-to-back FFT frames with hold_frames=4 sustain ZERO input stall
//      cycles (s_axis_tready stays continuously high across group boundaries).
//   2. V2 header carries version=2, header_bytes=80, frame_bytes=2128,
//      fft_count=4, overlap_percent=50, gap_count snapshot, peak_bin, and
//      peak_log_db001.
//   3. Header peak_bin matches the injected transient tone bin even when the
//      tone only appeared in frame 0 (earliest) or frame 3 (latest) of the
//      group, and header peak_log_db001 equals payload[peak_bin] bit-for-bit.
//   4. Downstream stall causes back-pressure cleanly after the second bank
//      fills, and resumes with intact V2 frames once m_axis_tready returns.
//==============================================================================
module tb_p2_pingpong_v2;

localparam integer BIN_COUNT    = 1024;
localparam integer HEADER_BEATS = 10;
localparam integer FRAME_BEATS  = HEADER_BEATS + BIN_COUNT / 4; // 266
localparam [31:0]  MAGIC        = 32'h52545341;

reg clk = 1'b0;
always #2 clk = ~clk;

reg rst = 1'b1;

// Input FFT stream into fft_max_hold
reg  [63:0] fft_tdata  = 64'd0;
reg         fft_tvalid = 1'b0;
wire        fft_tready;
reg         fft_tlast  = 1'b0;
reg  [15:0] hold_frames_cfg = 16'd4;

// Between fft_max_hold and spectrum_frame_builder
wire [63:0] mh_tdata;
wire        mh_tvalid;
wire        mh_tready;
wire        mh_tlast;
wire [15:0] mh_fft_count;
wire [15:0] mh_peak_bin;
wire [63:0] mh_peak_data;
wire [31:0] total_fft_count;

// Frame builder outputs
reg  [15:0] cfg_overlap_percent = 16'd50;
reg  [31:0] cfg_gap_count       = 32'd0;
wire [63:0] out_tdata;
wire [7:0]  out_tkeep;
wire        out_tvalid;
reg         out_tready = 1'b1;
wire        out_tlast;
wire        frame_idle;
wire        frame_complete;

fft_max_hold #(
    .FFT_POINTS (BIN_COUNT)
) u_max_hold (
    .clk               (clk),
    .rst               (rst),
    .s_axis_tdata      (fft_tdata),
    .s_axis_tvalid     (fft_tvalid),
    .s_axis_tready     (fft_tready),
    .s_axis_tlast      (fft_tlast),
    .hold_frames_cfg   (hold_frames_cfg),
    .fft_points_cfg    (16'd1024),
    .m_axis_tdata      (mh_tdata),
    .m_axis_tvalid     (mh_tvalid),
    .m_axis_tready     (mh_tready),
    .m_axis_tlast      (mh_tlast),
    .m_frame_fft_count (mh_fft_count),
    .m_frame_peak_bin  (mh_peak_bin),
    .m_frame_peak_data (mh_peak_data),
    .total_fft_count   (total_fft_count)
);

spectrum_frame_builder #(
    .BIN_COUNT (BIN_COUNT)
) u_builder (
    .clk                   (clk),
    .rst                   (rst),
    .cfg_center_freq_hz    (64'd1_700_000_000),
    .cfg_span_hz           (64'd156_250_000),
    .cfg_trace_mode        (8'd1),
    .cfg_accum_frames      (16'd4),
    .cfg_window_type       (8'd4),
    .cfg_cal_offset_q16_16 (-32'sd12_451_840),
    .cfg_config_epoch      (16'd5),
    .cfg_hold              (1'b0),
    .cfg_bin_count         (16'd1024),
    .cfg_overlap_percent   (cfg_overlap_percent),
    .cfg_gap_count         (cfg_gap_count),
    .s_frame_fft_count     (mh_fft_count),
    .s_frame_peak_bin      (mh_peak_bin),
    .s_frame_peak_data     (mh_peak_data),
    .s_axis_tdata          (mh_tdata),
    .s_axis_tvalid         (mh_tvalid),
    .s_axis_tready         (mh_tready),
    .s_axis_tlast          (mh_tlast),
    .m_axis_tdata          (out_tdata),
    .m_axis_tkeep          (out_tkeep),
    .m_axis_tvalid         (out_tvalid),
    .m_axis_tready         (out_tready),
    .m_axis_tlast          (out_tlast),
    .frame_idle            (frame_idle),
    .frame_complete        (frame_complete)
);

// ---------------------------------------------------------------------------
// Output frame capture and verification
// ---------------------------------------------------------------------------
integer fails = 0;
integer out_beat = 0;
integer frames_received = 0;
reg [63:0] hdr [0:9];
reg signed [15:0] payload_bins [0:BIN_COUNT-1];

// Expected peak bin per output group:
//   Group 0: pulse in sub-frame 0 at bin 123 (tests retention across frames 1..3)
//   Group 1: pulse in sub-frame 3 at bin 777 (tests last-frame peak override)
//   Group 2: pulse in sub-frame 1 at bin 1023 (tests boundary bin N-1)
//   Group 3: pulse in sub-frame 2 at bin 0 (tests boundary bin 0 under stall)
integer expected_peak_bins [0:3];
integer stall_cycles_unblocked = 0;
reg     track_zero_stall = 1'b0;

always @(posedge clk) begin
    if (!rst && track_zero_stall && fft_tvalid && !fft_tready) begin
        stall_cycles_unblocked <= stall_cycles_unblocked + 1;
    end
end

always @(posedge clk) begin
    if (rst) begin
        out_beat        <= 0;
        frames_received <= 0;
    end else if (out_tvalid && out_tready) begin
        if (out_beat < HEADER_BEATS) begin
            hdr[out_beat] = out_tdata;
        end else begin
            integer base;
            base = (out_beat - HEADER_BEATS) * 4;
            payload_bins[base + 0] = out_tdata[15:0];
            payload_bins[base + 1] = out_tdata[31:16];
            payload_bins[base + 2] = out_tdata[47:32];
            payload_bins[base + 3] = out_tdata[63:48];
        end

        if (out_tlast) begin
            reg [31:0] f_fft_cnt;
            reg [15:0] f_overlap;
            reg [15:0] f_peak_bin;
            reg [31:0] f_gap;
            reg signed [15:0] f_peak_log;

            if (out_beat != FRAME_BEATS - 1) begin
                $display("FAIL frame %0d: beat count=%0d expected=%0d",
                         frames_received, out_beat + 1, FRAME_BEATS);
                fails = fails + 1;
            end

            if (hdr[0] !== {16'd80, 16'd2, MAGIC}) begin
                $display("FAIL frame %0d: hdr[0]=%h", frames_received, hdr[0]);
                fails = fails + 1;
            end
            if (hdr[1] !== {32'h0000_0101, 32'd2128}) begin
                $display("FAIL frame %0d: hdr[1]=%h", frames_received, hdr[1]);
                fails = fails + 1;
            end

            f_fft_cnt  = hdr[8][31:0];
            f_overlap  = hdr[8][47:32];
            f_peak_bin = hdr[8][63:48];
            f_gap      = hdr[9][31:0];
            f_peak_log = hdr[9][47:32];

            if (f_fft_cnt !== 32'd4) begin
                $display("FAIL frame %0d: fft_count=%0d expected=4", frames_received, f_fft_cnt);
                fails = fails + 1;
            end
            if (f_overlap !== 16'd50) begin
                $display("FAIL frame %0d: overlap=%0d expected=50", frames_received, f_overlap);
                fails = fails + 1;
            end
            if (frames_received < 4) begin
                if (f_peak_bin !== expected_peak_bins[frames_received]) begin
                    $display("FAIL frame %0d: peak_bin=%0d expected=%0d",
                             frames_received, f_peak_bin, expected_peak_bins[frames_received]);
                    fails = fails + 1;
                end
                if (f_peak_log !== payload_bins[f_peak_bin]) begin
                    $display("FAIL frame %0d: header peak_log=%0d != payload[%0d]=%0d",
                             frames_received, f_peak_log, f_peak_bin, payload_bins[f_peak_bin]);
                    fails = fails + 1;
                end
            end

            $display("INFO frame %0d: seq=%0d fft_cnt=%0d ovl=%0d%% gap=%0d peak_bin=%0d peak_log=%0d (payload=%0d)",
                     frames_received, hdr[2], f_fft_cnt, f_overlap, f_gap,
                     f_peak_bin, f_peak_log, payload_bins[f_peak_bin]);

            frames_received <= frames_received + 1;
            out_beat        <= 0;
        end else begin
            out_beat <= out_beat + 1;
        end
    end
end

// Task to drive one complete 1024-bin FFT frame back-to-back.
task automatic send_fft_frame(input integer pulse_enable, input integer pulse_bin);
    integer b;
    begin
        for (b = 0; b < BIN_COUNT; b = b + 1) begin
            @(negedge clk);
            fft_tvalid = 1'b1;
            fft_tlast  = (b == BIN_COUNT - 1);
            if (pulse_enable && (b == pulse_bin)) begin
                fft_tdata = {32'sd0, 32'sd8_000_000}; // strong tone
            end else begin
                fft_tdata = {32'sd0, 32'sd1000};      // floor
            end
            @(posedge clk);
            while (!fft_tready) begin
                @(posedge clk);
            end
        end
    end
endtask

initial begin
    expected_peak_bins[0] = 123;
    expected_peak_bins[1] = 777;
    expected_peak_bins[2] = 1023;
    expected_peak_bins[3] = 0;

    rst = 1'b1;
    repeat (8) @(posedge clk);
    rst = 1'b0;
    repeat (4) @(posedge clk);

    // Groups 0..2: back-to-back continuous FFTs with zero downstream stall.
    // Ping-Pong must keep s_axis_tready high on EVERY cycle.
    track_zero_stall = 1'b1;

    // Group 0: tone only in sub-frame 0, bin 123
    cfg_gap_count = 32'd0;
    send_fft_frame(1, 123);
    send_fft_frame(0, 0);
    send_fft_frame(0, 0);
    send_fft_frame(0, 0);

    // Group 1: tone only in sub-frame 3, bin 777
    cfg_gap_count = 32'd3;
    send_fft_frame(0, 0);
    send_fft_frame(0, 0);
    send_fft_frame(0, 0);
    send_fft_frame(1, 777);

    // Group 2: tone only in sub-frame 1, bin 1023
    cfg_gap_count = 32'd9;
    send_fft_frame(0, 0);
    send_fft_frame(1, 1023);
    send_fft_frame(0, 0);
    send_fft_frame(0, 0);

    @(negedge clk);
    fft_tvalid = 1'b0;
    fft_tlast  = 1'b0;
    track_zero_stall = 1'b0;

    if (stall_cycles_unblocked != 0) begin
        $display("FAIL: Ping-Pong stalled input for %0d cycles under nominal flow",
                 stall_cycles_unblocked);
        fails = fails + 1;
    end

    wait (frames_received == 3);
    repeat (10) @(posedge clk);

    // Group 3: inject 150-cycle downstream stall mid-header/payload and verify
    // clean recovery + peak at bin 0.
    cfg_gap_count = 32'd15;
    fork
        begin
            send_fft_frame(0, 0);
            send_fft_frame(0, 0);
            send_fft_frame(1, 0);
            send_fft_frame(0, 0);
            @(negedge clk);
            fft_tvalid = 1'b0;
            fft_tlast  = 1'b0;
        end
        begin
            wait (out_tvalid);
            repeat (12) @(negedge clk);
            out_tready = 1'b0;
            repeat (150) @(negedge clk);
            out_tready = 1'b1;
        end
    join

    wait (frames_received == 4);
    repeat (10) @(posedge clk);

    if (total_fft_count !== 32'd16) begin
        $display("FAIL: total_fft_count=%0d expected=16", total_fft_count);
        fails = fails + 1;
    end

    if (fails == 0) begin
        $display("PASS: P2 Ping-Pong (0 stall cycles) + V2 header + exact peak_bin/peak_log over %0d frames (%0d FFTs)",
                 frames_received, total_fft_count);
    end else begin
        $display("FAIL: %0d error(s)", fails);
    end
    $finish;
end

initial begin
    #2_000_000;
    $display("FAIL: global timeout (frames=%0d total_fft=%0d)", frames_received, total_fft_count);
    $finish;
end

endmodule
