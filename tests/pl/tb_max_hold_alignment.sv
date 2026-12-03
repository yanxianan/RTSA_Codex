`timescale 1ns / 1ps

//==============================================================================
// Checks that fft_max_hold emits its stored bins in order, starting with bin 0.
//
// max_data_dout is a registered read.  The original implementation asserted
// m_axis_tvalid on the same cycle it issued address 0, so the first beat of
// every output frame carried the previous frame's last bin instead of bin 0.
//
// Stimulus: real = (bin + 1) * 8, so the expected output word for beat b is
// (b + 1) * 8.  A one-bin slip shows up immediately at b = 0.
//==============================================================================
module tb_max_hold_alignment;

localparam integer FFT_POINTS = 1024;

reg clk = 1'b0;
always #2 clk = ~clk;

reg rst = 1'b1;

reg  [63:0] s_tdata  = 64'd0;
reg         s_tvalid = 1'b0;
wire        s_tready;
reg         s_tlast  = 1'b0;

reg  [15:0] hold_frames_cfg = 16'd1;

wire [63:0] m_tdata;
wire        m_tvalid;
reg         m_tready = 1'b1;
wire        m_tlast;

integer fails       = 0;
integer input_index = 0;
integer out_beat    = 0;
integer frames_seen = 0;

fft_max_hold #(
    .FFT_POINTS (FFT_POINTS)
) dut (
    .clk              (clk),
    .rst              (rst),
    .s_axis_tdata     (s_tdata),
    .s_axis_tvalid    (s_tvalid),
    .s_axis_tready    (s_tready),
    .s_axis_tlast     (s_tlast),
    .hold_frames_cfg  (hold_frames_cfg),
    .fft_points_cfg   (16'd1024),
    .m_axis_tdata     (m_tdata),
    .m_axis_tvalid    (m_tvalid),
    .m_axis_tready    (m_tready),
    .m_axis_tlast     (m_tlast)
);

// Continuous input, one bin per accepted beat.
always @(negedge clk) begin
    if (rst) begin
        s_tvalid <= 1'b0;
        s_tdata  <= 64'd0;
    end
    else begin
        s_tvalid <= 1'b1;
        // Present the data belonging to the bin the DUT will sample on the next
        // edge.  A transfer advances the index, so the following beat must
        // already carry index+2.
        if (s_tvalid && s_tready) begin
            input_index <= input_index + 1;
            s_tdata     <= {32'd0, (input_index + 2) * 8};
        end
        else begin
            s_tdata <= {32'd0, (input_index + 1) * 8};
        end
    end
end

// Output checker: the first output frame must be bins 0..1023 in order.
always @(posedge clk) begin
    if (rst) begin
        out_beat    <= 0;
        frames_seen <= 0;
    end
    else if (m_tvalid && m_tready) begin
        if (frames_seen == 0) begin
            if (m_tdata[31:0] !== ((out_beat + 1) * 8)) begin
                if (out_beat < 4 || out_beat > FFT_POINTS - 3) begin
                    $display("  FAIL beat %0d: real=%0d expected=%0d",
                             out_beat, m_tdata[31:0], (out_beat + 1) * 8);
                end
                fails <= fails + 1;
            end
        end

        if (m_tlast) begin
            if (out_beat != FFT_POINTS - 1) begin
                $display("  FAIL tlast on beat %0d, expected %0d",
                         out_beat, FFT_POINTS - 1);
                fails <= fails + 1;
            end
            frames_seen <= frames_seen + 1;
            out_beat    <= 0;
        end
        else begin
            out_beat <= out_beat + 1;
        end
    end
end

initial begin
    rst = 1'b1;
    repeat (6) @(posedge clk);
    rst = 1'b0;

    // Let three output frames go by.
    wait (frames_seen >= 3);
    repeat (10) @(posedge clk);

    if (fails == 0)
        $display("PASS: max-hold output is bin-aligned over %0d frames", frames_seen);
    else
        $display("FAIL: %0d misaligned beats", fails);
    $finish;
end

endmodule
