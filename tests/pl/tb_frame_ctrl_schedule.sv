`timescale 1ns / 1ps

// Behavioural stand-ins for the two IPs frame_ctrl_v3 instantiates, so the
// controller can be simulated without the Vivado IP simulation libraries.
module fifo_generator_0 (
    input  wire        wr_rst,
    input  wire        wr_clk,
    input  wire        rd_rst,
    input  wire        rd_clk,
    input  wire        wr_en,
    input  wire [63:0] din,
    output wire        prog_full,
    output wire        full,
    input  wire        rd_en,
    output wire [63:0] dout,
    output wire        prog_empty,
    output wire        almost_empty,
    output wire        empty
);
    localparam integer DEPTH = 64;
    reg [63:0] mem [0:DEPTH-1];
    reg [6:0] wr_ptr = 7'd0;
    reg [6:0] rd_ptr = 7'd0;
    reg [6:0] count  = 7'd0;

    assign empty        = (count == 0);
    assign full         = (count == DEPTH);
    assign almost_empty = (count <= 7'd4);
    assign prog_empty   = (count <= 7'd8);
    assign prog_full    = (count >= DEPTH - 1);
    assign dout         = mem[rd_ptr[5:0]];

    always @(posedge rd_clk) begin
        if (rd_rst) begin
            wr_ptr <= 7'd0;
            rd_ptr <= 7'd0;
            count  <= 7'd0;
        end else begin
            if (wr_en && !full) begin
                mem[wr_ptr[5:0]] <= din;
                wr_ptr <= wr_ptr + 1'b1;
            end
            if (rd_en && !empty) begin
                rd_ptr <= rd_ptr + 1'b1;
            end
            case ({wr_en && !full, rd_en && !empty})
                2'b10: count <= count + 1'b1;
                2'b01: count <= count - 1'b1;
                default: ;
            endcase
        end
    end
endmodule

module blk_mem_gen_1 (
    input  wire        clka,
    input  wire        wea,
    input  wire [10:0] addra,
    input  wire [63:0] dina,
    input  wire        clkb,
    input  wire [10:0] addrb,
    output reg  [63:0] doutb
);
    reg [63:0] mem [0:2047];

    always @(posedge clka) begin
        if (wea)
            mem[addra] <= dina;
    end

    always @(posedge clkb)
        doutb <= mem[addrb];
endmodule

// ---------------------------------------------------------------------------
// Scenario A: CIC bypass, 0 % overlap, continuous 1 sample/cycle.
// Every 1024 samples a frame is due and the previous read ends on that same
// cycle.  Before the fix this dropped every other frame.
// Scenario B: narrowband, 75 % overlap, 1 sample every 32 cycles.  The read
// (1024 cycles) is much shorter than the hop period, so nothing may drop.
// ---------------------------------------------------------------------------
module tb_frame_ctrl;
    reg clk = 0;
    reg rst = 1;
    always #5 clk = ~clk;

    reg         in_valid = 0;
    reg  [63:0] data_in = 0;
    wire        out_valid;
    wire [63:0] data_out;
    wire        drop_pulse;
    wire [31:0] drop_count;

    reg  [15:0] width_cfg = 16'd1024;
    reg  [15:0] overlap_cfg = 16'd0;
    reg         can_accept = 1'b1;

    frame_ctrl_v3 dut (
        .w_rst(rst), .w_clk(clk), .r_rst(rst), .r_clk(clk),
        .frame_width_reg(width_cfg), .overlap_ratio_reg(overlap_cfg),
        .in_valid(in_valid), .data_in(data_in), .frame_can_accept(can_accept),
        .out_valid(out_valid), .data_out(data_out),
        .frame_drop_pulse(drop_pulse), .frame_drop_count(drop_count)
    );

    integer out_beats = 0;
    always @(posedge clk)
        if (out_valid)
            out_beats = out_beats + 1;

    integer i;
    integer fails = 0;

    task automatic run_scenario(input integer gap, input integer samples,
                                input [15:0] overlap);
        integer hop;
        integer expected;
        begin
            hop = 1024 - overlap;
            expected = (samples - 1024) / hop + 1;

            rst = 1;
            repeat (4) @(posedge clk);
            rst = 0;
            overlap_cfg = overlap;
            out_beats = 0;
            repeat (2) @(posedge clk);

            for (i = 0; i < samples; i = i + 1) begin
                in_valid = 1'b1;
                data_in  = i;
                @(posedge clk);
                in_valid = 1'b0;
                if (gap > 1)
                    repeat (gap - 1) @(posedge clk);
            end
            repeat (2048) @(posedge clk);

            $display("scenario gap=%0d overlap=%0d: frames=%0d drops=%0d beats=%0d",
                     gap, overlap, out_beats / 1024, drop_count, out_beats);
            if (drop_count != 0) begin
                $display("  FAIL: %0d frames dropped", drop_count);
                fails = fails + 1;
            end
            if ((out_beats / 1024) != expected) begin
                $display("  FAIL: expected %0d frames, got %0d",
                         expected, out_beats / 1024);
                fails = fails + 1;
            end
            if (out_beats % 1024 != 0) begin
                $display("  FAIL: output is not frame aligned (%0d beats)", out_beats);
                fails = fails + 1;
            end
        end
    endtask

    initial begin
        run_scenario(1, 8192, 16'd0);
        run_scenario(32, 8192, 16'd768);
        if (fails == 0)
            $display("PASS: no frame drops, frame count exact");
        else
            $display("FAIL: %0d checks failed", fails);
        $finish;
    end

    initial begin
        #5000000;
        $display("FAIL: timeout");
        $finish;
    end
endmodule
