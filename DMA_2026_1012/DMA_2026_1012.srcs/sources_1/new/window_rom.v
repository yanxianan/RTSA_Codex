`timescale 1ns / 1ps

// ============================================================================
// 可变点数（1024 / 4096）四项 Blackman-Harris 加窗模块
//
// 1. fft_4096_en = 0：1024 点，复用原有 rom_blackman_harris_1024；
// 2. fft_4096_en = 1：4096 点，使用对称 rom_blackman_harris_4096（1 RAMB36）；
// 3. 两个 ROM 均为 2 拍同步读延迟，乘法器与四舍五入流水线完全共享。
// ============================================================================
module window_rom (
    input  wire         clk,
    input  wire         rst,
    input  wire         fft_4096_en,

    input  wire [63:0]  data_in,
    input  wire         data_in_valid,

    output reg  [63:0]  data_out,
    output reg          data_out_valid,
    output reg          data_out_last
);

wire [11:0] last_sample_index = fft_4096_en ? 12'd4095 : 12'd1023;

reg [11:0] window_addr;

always @(posedge clk) begin
    if (rst) begin
        window_addr <= 12'd0;
    end
    else if (data_in_valid) begin
        if (window_addr == last_sample_index)
            window_addr <= 12'd0;
        else
            window_addr <= window_addr + 12'd1;
    end
end

wire [17:0] window_coeff_1024;
wire [17:0] window_coeff_4096;

rom_blackman_harris_1024 u_window_coeff_rom (
    .clka  (clk),
    .ena   (1'b1),
    .addra (window_addr[9:0]),
    .douta (window_coeff_1024)
);

rom_blackman_harris_4096 u_window_coeff_rom_4096 (
    .clka  (clk),
    .ena   (1'b1),
    .addra (window_addr),
    .douta (window_coeff_4096)
);

reg [63:0] data_s1;
reg [63:0] data_s2;
reg        valid_s1;
reg        valid_s2;
reg        last_s1;
reg        last_s2;
reg        mode4096_s1;
reg        mode4096_s2;
reg [11:0] sample_index_s1;
reg [11:0] sample_index_s2;

always @(posedge clk) begin
    if (rst) begin
        data_s1          <= 64'd0;
        data_s2          <= 64'd0;
        valid_s1         <= 1'b0;
        valid_s2         <= 1'b0;
        last_s1          <= 1'b0;
        last_s2          <= 1'b0;
        mode4096_s1      <= 1'b0;
        mode4096_s2      <= 1'b0;
        sample_index_s1  <= 12'd0;
        sample_index_s2  <= 12'd0;
    end
    else begin
        valid_s1    <= data_in_valid;
        valid_s2    <= valid_s1;
        mode4096_s1 <= fft_4096_en;
        mode4096_s2 <= mode4096_s1;

        last_s1 <= data_in_valid && (window_addr == last_sample_index);
        last_s2 <= last_s1;

        if (data_in_valid) begin
            data_s1         <= data_in;
            sample_index_s1 <= window_addr;
        end

        if (valid_s1) begin
            data_s2         <= data_s1;
            sample_index_s2 <= sample_index_s1;
        end
    end
end

wire [17:0] window_coeff = mode4096_s2 ? window_coeff_4096 : window_coeff_1024;

wire signed [31:0] data_i_s2 = data_s2[31:0];
wire signed [31:0] data_q_s2 = data_s2[63:32];
wire signed [49:0] product_i_mult;
wire signed [49:0] product_q_mult;

mult_window_32s_18u u_mult_window_i (
    .CLK (clk),
    .A   (data_i_s2),
    .B   (window_coeff),
    .P   (product_i_mult)
);

mult_window_32s_18u u_mult_window_q (
    .CLK (clk),
    .A   (data_q_s2),
    .B   (window_coeff),
    .P   (product_q_mult)
);

reg [3:0]  mult_valid_pipe;
reg [3:0]  mult_last_pipe;
reg [11:0] sample_index_mult_s1;
reg [11:0] sample_index_mult_s2;
reg [11:0] sample_index_mult_s3;
reg [11:0] sample_index_mult_s4;

always @(posedge clk) begin
    if (rst) begin
        mult_valid_pipe       <= 4'b0000;
        mult_last_pipe        <= 4'b0000;
        sample_index_mult_s1  <= 12'd0;
        sample_index_mult_s2  <= 12'd0;
        sample_index_mult_s3  <= 12'd0;
        sample_index_mult_s4  <= 12'd0;
    end
    else begin
        mult_valid_pipe      <= {mult_valid_pipe[2:0], valid_s2};
        mult_last_pipe       <= {mult_last_pipe[2:0],  last_s2};
        sample_index_mult_s1 <= sample_index_s2;
        sample_index_mult_s2 <= sample_index_mult_s1;
        sample_index_mult_s3 <= sample_index_mult_s2;
        sample_index_mult_s4 <= sample_index_mult_s3;
    end
end

function automatic signed [31:0] round_q17_to_s32;
    input signed [49:0] product;
    reg signed [50:0] product_ext;
    reg signed [50:0] magnitude;
    reg signed [50:0] rounded_value;
    begin
        product_ext = {product[49], product};
        if (product_ext >= 0) begin
            rounded_value = (product_ext + 51'sd65536) >>> 17;
        end else begin
            magnitude     = -product_ext;
            rounded_value = -((magnitude + 51'sd65536) >>> 17);
        end
        round_q17_to_s32 = rounded_value[31:0];
    end
endfunction

wire signed [31:0] rounded_i = round_q17_to_s32(product_i_mult);
wire signed [31:0] rounded_q = round_q17_to_s32(product_q_mult);

reg [11:0] sample_index_out;

always @(posedge clk) begin
    if (rst) begin
        data_out         <= 64'd0;
        data_out_valid   <= 1'b0;
        data_out_last    <= 1'b0;
        sample_index_out <= 12'd0;
    end
    else begin
        data_out_valid <= mult_valid_pipe[3];
        data_out_last  <= mult_valid_pipe[3] && mult_last_pipe[3];

        if (mult_valid_pipe[3]) begin
            data_out         <= {rounded_q, rounded_i};
            sample_index_out <= sample_index_mult_s4;
        end
    end
end

endmodule
