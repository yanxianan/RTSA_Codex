`timescale 1ns / 1ps

//==============================================================================
// P3 variable-FFT (1024 / 4096) end-to-end RTL verification:
//   fft_max_hold (4096-cap Ping-Pong) -> spectrum_frame_builder (V2 80 B)
//
// Verifies:
//   1. 1024-pt mode: frame_bytes=2128 (266 beats), cal_offset unchanged,
//      exact peak_bin & peak_log at bin 123, zero stall cycles.
//   2. 4096-pt mode: frame_bytes=8272 (1034 beats), cal_offset compensated by
//      +789131 (+12.0412 dB in Q16.16), exact peak_bin & peak_log at bin 3456
//      and boundary bin 4095, zero stall cycles across Ping-Pong swap.
//==============================================================================
module tb_p3_variable_fft;

localparam integer MAX_BINS     = 4096;
localparam integer HEADER_BEATS = 10;
localparam [31:0]  MAGIC        = 32'h52545341;
localparam signed [31:0] CAL_BASE = -32'sd12_451_840;
localparam signed [31:0] CAL_4096 = CAL_BASE + 32'sd789_131;

reg clk = 1'b0;
always #2 clk = ~clk;

reg rst = 1'b1;

reg  [63:0] fft_tdata  = 64'd0;
reg         fft_tvalid = 1'b0;
wire        fft_tready;
reg         fft_tlast  = 1'b0;
reg  [15:0] hold_frames_cfg = 16'd2;
reg  [15:0] fft_points_cfg  = 16'd1024;

wire [63:0] mh_tdata;
wire        mh_tvalid;
wire        mh_tready;
wire        mh_tlast;
wire [15:0] mh_fft_count;
wire [15:0] mh_peak_bin;
wire [63:0] mh_peak_data;
wire [31:0] total_fft_count;

wire [63:0] out_tdata;
wire [7:0]  out_tkeep;
wire        out_tvalid;
reg         out_tready = 1'b1;
wire        out_tlast;
wire        frame_idle;
wire        frame_complete;

fft_max_hold #(
    .FFT_POINTS (MAX_BINS)
) u_max_hold (
    .clk               (clk),
    .rst               (rst),
    .s_axis_tdata      (fft_tdata),
    .s_axis_tvalid     (fft_tvalid),
    .s_axis_tready     (fft_tready),
    .s_axis_tlast      (fft_tlast),
    .hold_frames_cfg   (hold_frames_cfg),
    .fft_points_cfg    (fft_points_cfg),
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
    .BIN_COUNT (1024)
) u_builder (
    .clk                   (clk),
    .rst                   (rst),
    .cfg_center_freq_hz    (64'd1_700_000_000),
    .cfg_span_hz           (64'd9_765_625),
    .cfg_trace_mode        (8'd1),
    .cfg_accum_frames      (16'd2),
    .cfg_window_type       (8'd4),
    .cfg_cal_offset_q16_16 (CAL_BASE),
    .cfg_config_epoch      (16'd7),
    .cfg_hold              (1'b0),
    .cfg_bin_count         (fft_points_cfg),
    .cfg_overlap_percent   (16'd75),
    .cfg_gap_count         (32'd0),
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

integer fails = 0;
integer out_beat = 0;
integer frames_received = 0;
integer stall_cycles = 0;
reg     track_stall = 1'b0;

reg [63:0] hdr [0:9];
reg signed [15:0] payload_bins [0:MAX_BINS-1];

integer exp_bins [0:2];
integer exp_peak [0:2];
reg [31:0] exp_fbytes [0:2];
reg signed [31:0] exp_cal [0:2];

always @(posedge clk) begin
    if (!rst && track_stall && fft_tvalid && !fft_tready)
        stall_cycles <= stall_cycles + 1;
end

always @(posedge clk) begin
    if (rst) begin
        out_beat <= 0;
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
            integer expected_beats;
            reg [31:0] got_fbytes;
            reg [31:0] got_bins;
            reg signed [31:0] got_cal;
            reg [15:0] got_peak_bin;
            reg signed [15:0] got_peak_log;

            expected_beats = HEADER_BEATS + exp_bins[frames_received] / 4;
            got_fbytes     = hdr[1][31:0];
            got_bins       = hdr[6][31:0];
            got_cal        = hdr[7][31:0];
            got_peak_bin   = hdr[8][63:48];
            got_peak_log   = hdr[9][47:32];

            if (out_beat != expected_beats - 1) begin
                $display("FAIL frame %0d: beats=%0d expected=%0d",
                         frames_received, out_beat + 1, expected_beats);
                fails = fails + 1;
            end
            if (got_fbytes !== exp_fbytes[frames_received]) begin
                $display("FAIL frame %0d: frame_bytes=%0d expected=%0d",
                         frames_received, got_fbytes, exp_fbytes[frames_received]);
                fails = fails + 1;
            end
            if (got_bins !== exp_bins[frames_received]) begin
                $display("FAIL frame %0d: bin_count=%0d expected=%0d",
                         frames_received, got_bins, exp_bins[frames_received]);
                fails = fails + 1;
            end
            if (got_cal !== exp_cal[frames_received]) begin
                $display("FAIL frame %0d: cal=%0d expected=%0d",
                         frames_received, got_cal, exp_cal[frames_received]);
                fails = fails + 1;
            end
            if (got_peak_bin !== exp_peak[frames_received]) begin
                $display("FAIL frame %0d: peak_bin=%0d expected=%0d",
                         frames_received, got_peak_bin, exp_peak[frames_received]);
                fails = fails + 1;
            end
            if (got_peak_log !== payload_bins[got_peak_bin] || got_peak_log !== 16'sd13806) begin
                $display("FAIL frame %0d: peak_log=%0d payload=%0d expected=13806",
                         frames_received, got_peak_log, payload_bins[got_peak_bin]);
                fails = fails + 1;
            end

            $display("INFO P3 frame %0d: bins=%0d bytes=%0d cal=%0d peak_bin=%0d peak_log=%0d",
                     frames_received, got_bins, got_fbytes, got_cal, got_peak_bin, got_peak_log);
            frames_received <= frames_received + 1;
            out_beat        <= 0;
        end else begin
            out_beat <= out_beat + 1;
        end
    end
end

task automatic send_fft(input integer n_bins, input integer pulse_en, input integer pulse_bin);
    integer b;
    begin
        for (b = 0; b < n_bins; b = b + 1) begin
            @(negedge clk);
            fft_tvalid = 1'b1;
            fft_tlast  = (b == n_bins - 1);
            fft_tdata  = (pulse_en && b == pulse_bin)
                         ? {32'sd0, 32'sd8_000_000}
                         : {32'sd0, 32'sd1000};
            @(posedge clk);
            while (!fft_tready) @(posedge clk);
        end
    end
endtask

initial begin
    exp_bins[0]   = 1024; exp_fbytes[0] = 32'd2128; exp_cal[0] = CAL_BASE; exp_peak[0] = 123;
    exp_bins[1]   = 4096; exp_fbytes[1] = 32'd8272; exp_cal[1] = CAL_4096; exp_peak[1] = 3456;
    exp_bins[2]   = 4096; exp_fbytes[2] = 32'd8272; exp_cal[2] = CAL_4096; exp_peak[2] = 4095;

    // Phase 1: 1024-pt mode
    fft_points_cfg = 16'd1024;
    rst = 1'b1;
    repeat (8) @(posedge clk);
    rst = 1'b0;
    repeat (4) @(posedge clk);

    track_stall = 1'b1;
    send_fft(1024, 1, 123);
    send_fft(1024, 0, 0);
    @(negedge clk); fft_tvalid = 1'b0; fft_tlast = 1'b0;
    track_stall = 1'b0;

    wait (frames_received == 1);
    repeat (10) @(posedge clk);

    // Phase 2: datapath reset + switch to 4096-pt mode, two back-to-back groups
    fft_points_cfg = 16'd4096;
    rst = 1'b1;
    repeat (8) @(posedge clk);
    rst = 1'b0;
    repeat (4) @(posedge clk);

    track_stall = 1'b1;
    send_fft(4096, 1, 3456);
    send_fft(4096, 0, 0);
    send_fft(4096, 0, 0);
    send_fft(4096, 1, 4095);
    @(negedge clk); fft_tvalid = 1'b0; fft_tlast = 1'b0;
    track_stall = 1'b0;

    wait (frames_received == 3);
    repeat (10) @(posedge clk);

    if (stall_cycles != 0) begin
        $display("FAIL: Ping-Pong stalled %0d cycles", stall_cycles);
        fails = fails + 1;
    end

    if (fails == 0)
        $display("PASS: P3 variable FFT (1024 & 4096) + cal_comp + 0 stall cycles over %0d frames", frames_received);
    else
        $display("FAIL: %0d error(s)", fails);
    $finish;
end

initial begin
    #4_000_000;
    $display("FAIL: timeout (frames=%0d)", frames_received);
    $finish;
end

endmodule
