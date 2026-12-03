`timescale 1ns / 1ps

//==============================================================================
// Reproduces the frame-builder deadlock seen on the ZU47DR board.
//
// Mechanism under test
// --------------------
// The log-magnitude pipeline is 12 cycles deep.  spectrum_frame_builder used to
// throttle the input side only at fifo_count >= 8, so during any downstream
// stall the 12 in-flight values pushed fifo_count past the 16-entry FIFO and
// (fifo_count < 16) silently discarded the excess.  The frame then held fewer
// than BIN_COUNT bins, the payload could no longer be split into whole 4-bin
// beats, and the FSM parked in ST_PAYLOAD with m_axis_tvalid low forever.
//
// On the board this is triggered every time the bitstream is loaded: the PL
// starts producing immediately, the 2048-beat AXIS FIFO fills before the DMA
// driver is loaded, and the builder stalls for milliseconds.
//
// The test stalls m_axis_tready mid-frame and then releases it.  A correct
// builder still emits a complete 264-beat frame with tlast on the last beat;
// the buggy one never finishes.
//==============================================================================
module tb_frame_builder_stall;

localparam integer BIN_COUNT   = 1024;
localparam integer FRAME_BYTES = 80 + BIN_COUNT * 2;
localparam integer BEAT_COUNT  = FRAME_BYTES / 8; // 266

reg clk = 1'b0;
always #2 clk = ~clk;

reg rst = 1'b1;

reg  [63:0] cfg_center_freq_hz    = 64'd1_000_000_000;
reg  [63:0] cfg_span_hz           = 64'd9_765_625;
reg  [7:0]  cfg_trace_mode        = 8'd1;
reg  [15:0] cfg_accum_frames      = 16'd1;
reg  [7:0]  cfg_window_type       = 8'd4;
reg  [31:0] cfg_cal_offset_q16_16 = -32'sd12_451_840;
reg  [15:0] cfg_config_epoch      = 16'd1;
reg         cfg_hold              = 1'b0;

reg  [63:0] s_tdata  = 64'd0;
reg         s_tvalid = 1'b1;
wire        s_tready;
reg         s_tlast  = 1'b0;

wire [63:0] m_tdata;
wire [7:0]  m_tkeep;
wire        m_tvalid;
reg         m_tready = 1'b1;
wire        m_tlast;
wire        frame_idle;
wire        frame_complete;

integer fails       = 0;
integer input_index = 0;

//------------------------------------------------------------------------------
// Frame monitor: runs continuously so a beat can never be missed, whatever the
// task happens to be doing.
//------------------------------------------------------------------------------
integer frame_beats      = 0;
integer last_frame_beats = 0;
integer frames_done      = 0;
integer dlast_beatcount  = 0;
integer dlast_fifo       = 0;
integer dlast_input      = 0;
integer max_fifo_seen    = 0;

always @(posedge clk) begin
    if (rst) begin
        frame_beats      <= 0;
        last_frame_beats <= 0;
        frames_done      <= 0;
        max_fifo_seen    <= 0;
    end
    else begin
        if (dut.fifo_count > max_fifo_seen)
            max_fifo_seen <= dut.fifo_count;

        if (m_tvalid && m_tready) begin
            frame_beats <= frame_beats + 1;
            if (m_tlast) begin
                last_frame_beats <= frame_beats + 1;
                dlast_beatcount  <= dut.beat_count;
                dlast_fifo       <= dut.fifo_count;
                dlast_input      <= dut.input_count;
                frame_beats      <= 0;
                frames_done      <= frames_done + 1;
            end
        end
    end
end

spectrum_frame_builder #(
    .BIN_COUNT (BIN_COUNT)
) dut (
    .clk                 (clk),
    .rst                 (rst),
    .cfg_center_freq_hz  (cfg_center_freq_hz),
    .cfg_span_hz         (cfg_span_hz),
    .cfg_trace_mode      (cfg_trace_mode),
    .cfg_accum_frames    (cfg_accum_frames),
    .cfg_window_type     (cfg_window_type),
    .cfg_cal_offset_q16_16 (cfg_cal_offset_q16_16),
    .cfg_config_epoch    (cfg_config_epoch),
    .cfg_hold            (cfg_hold),
    .cfg_bin_count       (16'd1024),
    .cfg_overlap_percent (16'd75),
    .cfg_gap_count       (32'd0),
    .s_frame_fft_count   (16'd1),
    .s_frame_peak_bin    (16'd0),
    .s_frame_peak_data   (64'd0),
    .s_axis_tdata        (s_tdata),
    .s_axis_tvalid       (s_tvalid),
    .s_axis_tready       (s_tready),
    .s_axis_tlast        (s_tlast),
    .m_axis_tdata        (m_tdata),
    .m_axis_tkeep        (m_tkeep),
    .m_axis_tvalid       (m_tvalid),
    .m_axis_tready       (m_tready),
    .m_axis_tlast        (m_tlast),
    .frame_idle          (frame_idle),
    .frame_complete      (frame_complete)
);

//------------------------------------------------------------------------------
// Continuous input: one bin per accepted beat, real = index + 1, imag = 0.
// The builder derives the frame length from its own counter, so no tlast.
//------------------------------------------------------------------------------
always @(negedge clk) begin
    if (rst) begin
        s_tvalid <= 1'b0;
        s_tdata  <= 64'd0;
        s_tlast  <= 1'b0;
    end
    else begin
        s_tvalid <= 1'b1;
        s_tdata  <= {32'd0, input_index[31:0]};
        if (s_tvalid && s_tready)
            input_index <= input_index + 1;
    end
end

//------------------------------------------------------------------------------
// One frame, optionally with a mid-payload stall on m_axis_tready.
//------------------------------------------------------------------------------
task automatic check_frame(input string name,
                           input integer stall_after,
                           input integer stall_len,
                           input integer timeout_cycles);
    integer cycles;
    integer stalled;
    integer base;
    begin
        base    = frames_done;
        cycles  = 0;
        stalled = 0;

        while ((frames_done == base) && (cycles < timeout_cycles)) begin
            @(negedge clk);
            cycles = cycles + 1;

            if ((stall_after > 0) && (frame_beats >= stall_after) &&
                (stalled < stall_len)) begin
                m_tready <= 1'b0;
                stalled   = stalled + 1;
            end
            else if (stalled >= stall_len) begin
                m_tready <= 1'b1;
            end
        end

        if (frames_done == base) begin
            $display("  FAIL %s: no tlast in %0d cycles (beats=%0d fifo=%0d state=%0d) -- deadlock",
                     name, timeout_cycles, frame_beats, dut.fifo_count, dut.state);
            fails = fails + 1;
        end
        else if (last_frame_beats != BEAT_COUNT) begin
            $display("  FAIL %s: %0d beats, expected %0d (beat_count=%0d fifo=%0d input=%0d)",
                     name, last_frame_beats, BEAT_COUNT,
                     dlast_beatcount, dlast_fifo, dlast_input);
            fails = fails + 1;
        end
        else begin
            $display("  PASS %s: %0d beats, stalled %0d cycles", name, last_frame_beats, stalled);
        end
    end
endtask

//------------------------------------------------------------------------------
// Stimulus
//------------------------------------------------------------------------------
initial begin
    m_tready = 1'b1;
    rst = 1'b1;
    repeat (6) @(posedge clk);
    rst = 1'b0;

    // A: nominal frame, no backpressure.
    check_frame("A nominal", 0, 0, 4000);

    // B: 40-cycle stall in the middle of the payload.  This is the shape of the
    //    board failure (AXIS FIFO full because the DMA is not reading yet).
    check_frame("B 40-cycle stall", 20, 40, 8000);

    // C: much longer stall, then release.
    check_frame("C 300-cycle stall", 30, 300, 15000);

    // D: nominal again, to prove the FSM returned to a clean state.
    check_frame("D nominal after stalls", 0, 0, 4000);

    // E: three consecutive stall frames, no recovery gaps.
    check_frame("E stall 1", 12, 60, 8000);
    check_frame("E stall 2", 12, 60, 8000);
    check_frame("E stall 3", 12, 60, 8000);

    // F: backpressure that starts right at the tail of the payload, where a
    //    lost bin is most likely to leave a 1..3 residue.
    check_frame("F tail stall", 250, 120, 9000);

    // G: backpressure during the header itself.
    check_frame("G header stall", 2, 90, 9000);

    // The log staging FIFO must never reach its hard limit, otherwise
    // fifo_write would silently discard a bin.
    if (max_fifo_seen > 63) begin
        $display("  FAIL staging FIFO reached %0d (hard limit 64)", max_fifo_seen);
        fails = fails + 1;
    end
    else begin
        $display("  PASS staging FIFO peak occupancy %0d / 64", max_fifo_seen);
    end

    if (fails == 0)
        $display("PASS: frame builder survives downstream stalls");
    else
        $display("FAIL: %0d checks failed", fails);
    $finish;
end

endmodule
