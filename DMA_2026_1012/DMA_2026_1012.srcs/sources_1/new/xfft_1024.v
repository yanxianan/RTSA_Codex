`timescale 1ns / 1ps

// Variable-length (1024 / 4096) FFT wrapper with whole-frame admission control.
//
// 1. Replaces the legacy 2048-entry locked fifo_generator_1 with a pure-Verilog
//    8192x64 synchronous FWFT BRAM FIFO so a complete 4096-point frame can be
//    admitted and buffered cleanly.
// 2. Drives xfft_0 (configured with max transform_length = 4096 and
//    run_time_configurable_transform_length = true) via its 24-bit config word:
//      - 1024 pt: NFFT=10, FWD=1, SCALE_SCH=12'b00_01_01_01_01_01 (/32, shift 5)
//      - 4096 pt: NFFT=12, FWD=1, SCALE_SCH=12'b01_01_01_01_01_10 (/128, shift 7)
//    Config is handshaked immediately after reset before any data beat is sent.
module xfft_1024 #(
    parameter integer FFT_POINTS = 1024
)(
    input  wire         rst,
    input  wire         clk,
    input  wire         fft_4096_en,

    input  wire         overlap_wen,
    input  wire [63:0]  overlap_data,

    input  wire         m_axis_data_tready,
    output reg          fft_result_wen,
    output reg  [63:0]  fft_result_data,
    output wire [63:0]  m_axis_data_tdata,
    output wire         m_axis_data_tvalid,
    output wire         m_axis_data_tlast,

    // High only when the complete next input frame can be buffered.
    output wire         frame_can_accept,

    // Sticky overflow flag (should remain 0).
    output reg          fifo_overflow_sticky
);

localparam integer FIFO_DEPTH = 8192;
localparam integer PTR_WIDTH  = 13;

wire [15:0] active_fft_points = fft_4096_en ? 16'd4096 : 16'd1024;

// ---------------------------------------------------------------------------
// 8192x64 synchronous FWFT BRAM FIFO (1-word skid/output register)
// ---------------------------------------------------------------------------
(* ram_style = "block" *) reg [63:0] fifo_mem [0:FIFO_DEPTH-1];
reg [PTR_WIDTH-1:0] wr_ptr;
reg [PTR_WIDTH-1:0] rd_ptr;
reg [PTR_WIDTH:0]   mem_count; // 0..8192

reg [63:0]          out_reg;
reg                 out_valid;

// Total buffered words = mem_count + out_valid.
wire [PTR_WIDTH:0]  total_occupancy = mem_count + {{PTR_WIDTH{1'b0}}, out_valid};
wire                fifo_full       = (mem_count == FIFO_DEPTH[PTR_WIDTH:0]);
wire                fifo_wr_en      = overlap_wen && !fifo_full;

// Handshake config word once after reset before streaming data into xfft_0.
reg                 config_done;
wire                s_axis_config_tready;
wire                s_axis_config_tvalid = !rst && !config_done;
wire [23:0]         s_axis_config_tdata  = fft_4096_en
                                           ? {3'b000, 12'b01_01_01_01_01_10, 1'b1, 3'b000, 5'd12}
                                           : {3'b000, 12'b00_01_01_01_01_01, 1'b1, 3'b000, 5'd10};

always @(posedge clk) begin
    if (rst) begin
        config_done <= 1'b0;
    end else if (s_axis_config_tvalid && s_axis_config_tready) begin
        config_done <= 1'b1;
    end
end

wire s_axis_data_tready;
wire s_axis_data_tvalid = config_done && out_valid;
wire data_transfer      = s_axis_data_tvalid && s_axis_data_tready;

// Refill out_reg from BRAM whenever out_reg is empty or being consumed this cycle.
wire need_refill = !out_valid || data_transfer;
wire mem_rd_en   = need_refill && (mem_count != {(PTR_WIDTH+1){1'b0}});

always @(posedge clk) begin
    if (fifo_wr_en) begin
        fifo_mem[wr_ptr] <= overlap_data;
    end
    if (mem_rd_en) begin
        out_reg <= fifo_mem[rd_ptr];
    end
end

always @(posedge clk) begin
    if (rst) begin
        wr_ptr    <= {PTR_WIDTH{1'b0}};
        rd_ptr    <= {PTR_WIDTH{1'b0}};
        mem_count <= {(PTR_WIDTH+1){1'b0}};
        out_valid <= 1'b0;
    end else begin
        if (fifo_wr_en)
            wr_ptr <= wr_ptr + 1'b1;
        if (mem_rd_en)
            rd_ptr <= rd_ptr + 1'b1;

        case ({fifo_wr_en, mem_rd_en})
            2'b10:   mem_count <= mem_count + 1'b1;
            2'b01:   mem_count <= mem_count - 1'b1;
            default: mem_count <= mem_count;
        endcase

        if (mem_rd_en)
            out_valid <= 1'b1;
        else if (data_transfer)
            out_valid <= 1'b0;
    end
end

assign frame_can_accept = !rst && !fifo_full &&
                          (total_occupancy <= (FIFO_DEPTH[PTR_WIDTH:0] - active_fft_points[PTR_WIDTH:0]));

always @(posedge clk) begin
    if (rst)
        fifo_overflow_sticky <= 1'b0;
    else if (overlap_wen && fifo_full)
        fifo_overflow_sticky <= 1'b1;
end

// ---------------------------------------------------------------------------
// FFT input TLAST generation and xfft_0 instance
// ---------------------------------------------------------------------------
reg [15:0] fft_input_count;
wire s_axis_data_tlast = s_axis_data_tvalid &&
                         (fft_input_count == (active_fft_points - 16'd1));

always @(posedge clk) begin
    if (rst)
        fft_input_count <= 16'd0;
    else if (data_transfer) begin
        if (fft_input_count == (active_fft_points - 16'd1))
            fft_input_count <= 16'd0;
        else
            fft_input_count <= fft_input_count + 16'd1;
    end
end

xfft_0 u1_xfft_0 (
    .aclk                     (clk),
    .aresetn                  (!rst),
    .s_axis_config_tdata      (s_axis_config_tdata),
    .s_axis_config_tvalid     (s_axis_config_tvalid),
    .s_axis_config_tready     (s_axis_config_tready),
    .s_axis_data_tdata        (out_reg),
    .s_axis_data_tvalid       (s_axis_data_tvalid),
    .s_axis_data_tready       (s_axis_data_tready),
    .s_axis_data_tlast        (s_axis_data_tlast),
    .m_axis_data_tdata        (m_axis_data_tdata),
    .m_axis_data_tvalid       (m_axis_data_tvalid),
    .m_axis_data_tready       (m_axis_data_tready),
    .m_axis_data_tlast        (m_axis_data_tlast)
);

wire fft_output_transfer = m_axis_data_tvalid && m_axis_data_tready;

always @(posedge clk) begin
    if (rst) begin
        fft_result_wen  <= 1'b0;
        fft_result_data <= 64'd0;
    end else begin
        fft_result_wen <= fft_output_transfer;
        if (fft_output_transfer)
            fft_result_data <= m_axis_data_tdata;
    end
end

reg [31:0] fft_in_frame_num;
reg [31:0] fft_out_frame_num;

always @(posedge clk) begin
    if (rst)
        fft_in_frame_num <= 32'd0;
    else if (s_axis_data_tlast && data_transfer)
        fft_in_frame_num <= fft_in_frame_num + 1'b1;
end

always @(posedge clk) begin
    if (rst)
        fft_out_frame_num <= 32'd0;
    else if (m_axis_data_tlast && m_axis_data_tvalid && m_axis_data_tready)
        fft_out_frame_num <= fft_out_frame_num + 1'b1;
end

endmodule
