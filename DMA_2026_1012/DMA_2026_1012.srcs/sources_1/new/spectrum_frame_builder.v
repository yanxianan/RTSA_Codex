`timescale 1ns / 1ps

// Converts the complex FFT max-hold stream into the PL-PS V2 spectrum frame:
//   80-byte versioned header (10 beats) + BIN_COUNT x int16 log-magnitude bins.
// Four int16 bins are packed into each 64-bit AXI4-Stream beat.
//
// V2 layout keeps bytes 0x00..0x3F identical to V1 and appends two 64-bit words:
//   0x40..0x43 : uint32 fft_count       (actual FFT frames accumulated)
//   0x44..0x45 : uint16 overlap_percent (effective overlap: 0 / 50 / 75)
//   0x46..0x47 : uint16 peak_bin        (raw natural-order peak bin index)
//   0x48..0x4B : uint32 gap_count       (latched frame_ctrl drop count)
//   0x4C..0x4D : int16  peak_log_db001  (raw log magnitude of peak_bin, 0.01 dB/LSB)
//   0x4E..0x4F : uint16 reserved        (0)
module spectrum_frame_builder #(
    parameter integer BIN_COUNT = 1024
)(
    input  wire        clk,
    input  wire        rst,

    // Header configuration, stable before a frame begins.
    input  wire [63:0] cfg_center_freq_hz,
    input  wire [63:0] cfg_span_hz,
    input  wire [7:0]  cfg_trace_mode,
    input  wire [15:0] cfg_accum_frames,
    input  wire [7:0]  cfg_window_type,
    input  wire [31:0] cfg_cal_offset_q16_16,
    input  wire [15:0] cfg_config_epoch,
    input  wire        cfg_hold,

    // P2 real-time metadata inputs.
    input  wire [15:0] cfg_overlap_percent,
    input  wire [31:0] cfg_gap_count,
    input  wire [15:0] s_frame_fft_count,
    input  wire [15:0] s_frame_peak_bin,
    input  wire [63:0] s_frame_peak_data,

    // Complex FFT bins: [31:0] real, [63:32] imag
    input  wire [63:0] s_axis_tdata,
    input  wire        s_axis_tvalid,
    output wire        s_axis_tready,
    input  wire        s_axis_tlast,

    // Formatted spectrum frame
    output wire [63:0] m_axis_tdata,
    output wire [7:0]  m_axis_tkeep,
    output wire        m_axis_tvalid,
    input  wire        m_axis_tready,
    output wire        m_axis_tlast,
    output wire        frame_idle,
    output wire        frame_complete
);

localparam integer HEADER_BYTES  = 80;
localparam integer HEADER_BEATS  = 10;
localparam integer FRAME_BYTES   = HEADER_BYTES + BIN_COUNT * 2;
localparam integer BEAT_COUNT    = BIN_COUNT / 4;

// Log-bin staging FIFO.
// Depth must absorb the 13-stage log_magnitude pipeline after the throttle
// closes, so fifo_write never drops a bin under downstream back-pressure.
localparam integer LOG_FIFO_DEPTH   = 64;
localparam integer LOG_PIPE_LATENCY = 13;
localparam integer LOG_READY_LIMIT  = LOG_FIFO_DEPTH - 2 * LOG_PIPE_LATENCY;
localparam integer PTR_WIDTH        = 6; // $clog2(LOG_FIFO_DEPTH)
localparam integer COUNT_WIDTH      = 7; // 0..LOG_FIFO_DEPTH

localparam [31:0] MAGIC          = 32'h52545341;
localparam [15:0] VERSION        = 16'd2;
localparam [15:0] HEADER_WORDS   = 16'd80;
localparam [31:0] FLAGS          = 32'h00000101; // LOG_FORMAT | FRAME_VALID
localparam [7:0]  DATA_FORMAT    = 8'd0;         // int16 log 0.01 dB
localparam [7:0]  UNIT           = 8'd0;         // dBFS

localparam [2:0] ST_IDLE    = 3'd0;
localparam [2:0] ST_PEAK    = 3'd1;
localparam [2:0] ST_HEADER  = 3'd2;
localparam [2:0] ST_PAYLOAD = 3'd3;
localparam [2:0] ST_DONE    = 3'd4;

reg [2:0]  state;
reg [3:0]  header_index;
reg [16:0] input_count;
reg        input_done;
reg [15:0] beat_count;
reg        peak_fed;

reg [63:0] sequence;
reg [63:0] sequence_latched;
reg [63:0] timestamp_counter;
reg [63:0] timestamp_latched;

reg [63:0] center_latched;
reg [63:0] span_latched;
reg [7:0]  trace_latched;
reg [15:0] accum_latched;
reg [7:0]  window_latched;
reg [31:0] cal_latched;
reg [15:0] epoch_latched;

// V2 per-frame real-time metadata latched at frame start.
reg [31:0] fft_count_latched;
reg [15:0] overlap_latched;
reg [15:0] peak_bin_latched;
reg [31:0] gap_count_latched;
reg [63:0] peak_data_latched;
reg signed [15:0] peak_log_latched;

reg [15:0] fifo_mem [0:LOG_FIFO_DEPTH-1];
reg [PTR_WIDTH-1:0]   fifo_wr_ptr;
reg [PTR_WIDTH-1:0]   fifo_rd_ptr;
reg [COUNT_WIDTH-1:0] fifo_count;
reg [4:0]             tail_wait;

wire signed [15:0] log_value;
wire               log_valid;
wire               log_ready = (fifo_count <= LOG_READY_LIMIT);

// Reuse the single log_magnitude pipeline:
//   - ST_PEAK: 1 beat of peak_data_latched (13 cycles) before ST_HEADER
//   - ST_PAYLOAD: streaming BIN_COUNT bins from s_axis
wire log_feed_peak    = (state == ST_PEAK) && !peak_fed;
wire log_feed_payload = (state == ST_PAYLOAD) && s_axis_tvalid && s_axis_tready;
wire [63:0] log_in_data = log_feed_peak ? peak_data_latched : s_axis_tdata;
wire        log_in_valid = log_feed_peak || log_feed_payload;

wire fifo_write = (state == ST_PAYLOAD) && log_valid && (fifo_count < LOG_FIFO_DEPTH);
wire [PTR_WIDTH-1:0] rd0 = fifo_rd_ptr;
wire [PTR_WIDTH-1:0] rd1 = rd0 + 1'b1;
wire [PTR_WIDTH-1:0] rd2 = rd0 + 2'd2;
wire [PTR_WIDTH-1:0] rd3 = rd0 + 2'd3;

wire [15:0] beat_bin0 = (fifo_count > 0) ? fifo_mem[rd0] : 16'sd0;
wire [15:0] beat_bin1 = (fifo_count > 1) ? fifo_mem[rd1] : 16'sd0;
wire [15:0] beat_bin2 = (fifo_count > 2) ? fifo_mem[rd2] : 16'sd0;
wire [15:0] beat_bin3 = (fifo_count > 3) ? fifo_mem[rd3] : 16'sd0;

wire tail_settled = input_done && (tail_wait == 5'h1F);

wire payload_phase = (state == ST_PAYLOAD) &&
                     ((fifo_count >= 4) || (tail_settled && (fifo_count > 0)));
wire header_phase  = (state == ST_HEADER);
wire payload_last  = (beat_count == BEAT_COUNT - 1);
wire payload_transfer = payload_phase && m_axis_tready;

assign s_axis_tready  = (state == ST_PAYLOAD) && !input_done && log_ready;
assign m_axis_tvalid  = header_phase || payload_phase;
assign m_axis_tkeep   = 8'hFF;
assign m_axis_tlast   = payload_phase && payload_last;
assign frame_idle     = (state == ST_IDLE);
assign frame_complete = (state == ST_DONE);

wire [15:0] effective_fft_count = (s_frame_fft_count != 16'd0)
                                  ? s_frame_fft_count
                                  : ((cfg_accum_frames != 16'd0) ? cfg_accum_frames : 16'd1);

function [63:0] header_word;
    input [3:0] index;
    begin
        case (index)
            4'd0: header_word = {HEADER_WORDS, VERSION, MAGIC};
            4'd1: header_word = {FLAGS, FRAME_BYTES[31:0]};
            4'd2: header_word = sequence_latched;
            4'd3: header_word = timestamp_latched;
            4'd4: header_word = center_latched;
            4'd5: header_word = span_latched;
            4'd6: header_word = {window_latched, accum_latched, trace_latched,
                                 BIN_COUNT[31:0]};
            4'd7: header_word = {epoch_latched, UNIT, DATA_FORMAT,
                                 cal_latched};
            4'd8: header_word = {peak_bin_latched, overlap_latched,
                                 fft_count_latched};
            4'd9: header_word = {16'd0, peak_log_latched,
                                 gap_count_latched};
            default: header_word = 64'd0;
        endcase
    end
endfunction

assign m_axis_tdata = header_phase
    ? header_word(header_index)
    : {beat_bin3, beat_bin2, beat_bin1, beat_bin0};

// ---------------------------------------------------------------------------
// Log magnitude pipeline
// ---------------------------------------------------------------------------
log_magnitude u_log_magnitude (
    .clk       (clk),
    .rst       (rst),
    .s_real    (log_in_data[31:0]),
    .s_imag    (log_in_data[63:32]),
    .s_valid   (log_in_valid),
    .m_value   (log_value),
    .m_valid   (log_valid)
);

// ---------------------------------------------------------------------------
// Control
// ---------------------------------------------------------------------------
always @(posedge clk) begin
    if (rst) begin
        state              <= ST_IDLE;
        header_index       <= 4'd0;
        input_count        <= 17'd0;
        input_done         <= 1'b0;
        beat_count         <= 16'd0;
        peak_fed           <= 1'b0;
        sequence           <= 64'd0;
        sequence_latched   <= 64'd0;
        timestamp_counter  <= 64'd0;
        timestamp_latched  <= 64'd0;
        center_latched     <= 64'd0;
        span_latched       <= 64'd9765625;
        trace_latched      <= 8'd1;
        accum_latched      <= 16'd80;
        window_latched     <= 8'd4;
        cal_latched        <= -32'sd12451840;
        epoch_latched      <= 16'd1;
        fft_count_latched  <= 32'd80;
        overlap_latched    <= 16'd75;
        peak_bin_latched   <= 16'd0;
        gap_count_latched  <= 32'd0;
        peak_data_latched  <= 64'd0;
        peak_log_latched   <= 16'sd0;
        fifo_wr_ptr        <= {PTR_WIDTH{1'b0}};
        fifo_rd_ptr        <= {PTR_WIDTH{1'b0}};
        fifo_count         <= {COUNT_WIDTH{1'b0}};
        tail_wait          <= 5'd0;
    end else begin
        timestamp_counter <= timestamp_counter + 1'b1;

        if ((state != ST_PAYLOAD) || !input_done)
            tail_wait <= 5'd0;
        else if (tail_wait != 5'h1F)
            tail_wait <= tail_wait + 1'b1;

        case (state)
            ST_IDLE: begin
                if (s_axis_tvalid && !cfg_hold) begin
                    sequence_latched  <= sequence;
                    timestamp_latched <= timestamp_counter;
                    center_latched    <= cfg_center_freq_hz;
                    span_latched      <= cfg_span_hz;
                    trace_latched     <= cfg_trace_mode;
                    accum_latched     <= effective_fft_count;
                    window_latched    <= cfg_window_type;
                    cal_latched       <= cfg_cal_offset_q16_16;
                    epoch_latched     <= cfg_config_epoch;
                    fft_count_latched <= {16'd0, effective_fft_count};
                    overlap_latched   <= cfg_overlap_percent;
                    peak_bin_latched  <= s_frame_peak_bin;
                    gap_count_latched <= cfg_gap_count;
                    peak_data_latched <= s_frame_peak_data;
                    peak_log_latched  <= 16'sd0;
                    peak_fed          <= 1'b0;
                    header_index      <= 4'd0;
                    input_count       <= 17'd0;
                    input_done        <= 1'b0;
                    beat_count        <= 16'd0;
                    fifo_wr_ptr       <= {PTR_WIDTH{1'b0}};
                    fifo_rd_ptr       <= {PTR_WIDTH{1'b0}};
                    fifo_count        <= {COUNT_WIDTH{1'b0}};
                    state             <= ST_PEAK;
                end
            end

            ST_PEAK: begin
                if (!peak_fed) begin
                    peak_fed <= 1'b1;
                end
                if (log_valid) begin
                    peak_log_latched <= log_value;
                    header_index     <= 4'd0;
                    state            <= ST_HEADER;
                end
            end

            ST_HEADER: begin
                if (m_axis_tready) begin
                    if (header_index == HEADER_BEATS - 1) begin
                        header_index <= 4'd0;
                        state        <= ST_PAYLOAD;
                    end else begin
                        header_index <= header_index + 1'b1;
                    end
                end
            end

            ST_PAYLOAD: begin
                if (s_axis_tvalid && s_axis_tready) begin
                    if (input_count == BIN_COUNT - 1) begin
                        input_done <= 1'b1;
                    end
                    input_count <= input_count + 1'b1;
                end

                if (payload_transfer) begin
                    fifo_rd_ptr <= fifo_rd_ptr + 5'd4;
                    if (payload_last) begin
                        state <= ST_DONE;
                    end else begin
                        beat_count <= beat_count + 1'b1;
                    end
                end
            end

            ST_DONE: begin
                sequence <= sequence + 1'b1;
                state    <= ST_IDLE;
            end

            default: state <= ST_IDLE;
        endcase

        if (fifo_write) begin
            fifo_mem[fifo_wr_ptr] <= log_value;
            fifo_wr_ptr <= fifo_wr_ptr + 1'b1;
        end

        if (fifo_write && payload_transfer) begin
            fifo_count <= (fifo_count > 3) ? (fifo_count - 3'd3)
                                           : {COUNT_WIDTH{1'b0}};
        end else if (fifo_write) begin
            fifo_count <= fifo_count + 1'b1;
        end else if (payload_transfer) begin
            fifo_count <= (fifo_count > 3) ? (fifo_count - 3'd4)
                                           : {COUNT_WIDTH{1'b0}};
        end
    end
end

endmodule
