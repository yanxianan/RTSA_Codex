`timescale 1ns / 1ps

//==============================================================================
// FFT逐频点最大保持（Ping-Pong 双缓冲无间隙 + 可变点数 1024/4096 版）
//
// 1. 最大支持 FFT_POINTS（默认 4096）点，运行时通过 fft_points_cfg（1024/4096）
//    选择当前有效点数；fft_points_cfg=0 时回退参数 FFT_POINTS 保持向后兼容。
// 2. 双 Bank Ping-Pong 结构：Bank A 输出给成帧器期间，Bank B 同时接收下一组
//    FFT，消除输出死区。
// 3. 在每组最后一帧提取整组最大功率对应的 peak_bin 与 peak_data，并随本组
//    有效点数一起锁存输出给 spectrum_frame_builder 写入 V2 帧头。
//==============================================================================
module fft_max_hold #(
    parameter integer FFT_POINTS = 4096
)(
    input  wire         clk,
    input  wire         rst,

    input  wire [63:0]  s_axis_tdata,
    input  wire         s_axis_tvalid,
    output wire         s_axis_tready,
    input  wire         s_axis_tlast,

    input  wire [15:0]  hold_frames_cfg,
    input  wire [15:0]  fft_points_cfg,

    output wire [63:0]  m_axis_tdata,
    output reg          m_axis_tvalid,
    input  wire         m_axis_tready,
    output reg          m_axis_tlast,

    // 与当前输出帧严格对齐的元数据（m_axis_tvalid 有效期间保持稳定）。
    output reg  [15:0]  m_frame_fft_count,
    output reg  [15:0]  m_frame_peak_bin,
    output reg  [63:0]  m_frame_peak_data,

    // 累计完成的 FFT 输入帧数。
    output reg  [31:0]  total_fft_count
);

localparam integer BIN_WIDTH = (FFT_POINTS <= 2) ? 1 : $clog2(FFT_POINTS);

(* ram_style = "block" *) reg [63:0] max_power_mem0 [0:FFT_POINTS-1];
(* ram_style = "block" *) reg [63:0] max_power_mem1 [0:FFT_POINTS-1];
(* ram_style = "block" *) reg [63:0] max_data_mem0  [0:FFT_POINTS-1];
(* ram_style = "block" *) reg [63:0] max_data_mem1  [0:FFT_POINTS-1];

reg                   in_bank;
reg [BIN_WIDTH-1:0]   input_bin;
reg [15:0]            input_frame;
reg [15:0]            active_hold_frames;
reg [BIN_WIDTH-1:0]   active_last_bin;
reg                   input_blocked;

reg                   out_bank;
reg                   output_active;
reg [BIN_WIDTH-1:0]   output_bin;
reg [BIN_WIDTH-1:0]   out_last_bin;
reg                   out_pending;

reg                   queued_valid;
reg                   queued_bank;
reg [15:0]            queued_fft_count;
reg [15:0]            queued_peak_bin;
reg [63:0]            queued_peak_data;
reg [BIN_WIDTH-1:0]   queued_last_bin;

reg [63:0]            bank0_data_dout;
reg [63:0]            bank1_data_dout;
reg                   out_data_sel;

wire [15:0] requested_fft_points =
    (fft_points_cfg == 16'd0 || fft_points_cfg > FFT_POINTS[15:0])
    ? FFT_POINTS[15:0]
    : fft_points_cfg;
wire [BIN_WIDTH-1:0] requested_last_bin = requested_fft_points[BIN_WIDTH-1:0] - 1'b1;

wire input_transfer    = s_axis_tvalid && s_axis_tready;
wire input_group_start = (input_frame == 16'd0) && (input_bin == {BIN_WIDTH{1'b0}});
wire [BIN_WIDTH-1:0] current_last_bin = input_group_start
                                        ? requested_last_bin
                                        : active_last_bin;
wire input_frame_end   = s_axis_tlast || (input_bin == current_last_bin);
wire input_first_frame = (input_frame == 16'd0);
wire [15:0] requested_hold_frames = (hold_frames_cfg == 16'd0) ?
                                    16'd1 : hold_frames_cfg;
wire [15:0] current_hold_frames   = input_group_start ?
                                    requested_hold_frames :
                                    active_hold_frames;
wire input_last_frame  = (input_frame == current_hold_frames - 16'd1);

assign s_axis_tready = !rst && !input_blocked;
assign m_axis_tdata  = out_data_sel ? bank1_data_dout : bank0_data_dout;

// -----------------------------------------------------------------------------
// Stage 1: 锁存复数数据、读取当前 Bank 历史最大功率及复数
// -----------------------------------------------------------------------------
reg signed [31:0]     real_s1;
reg signed [31:0]     imag_s1;
reg        [63:0]     data_s1;
reg        [63:0]     old_power_s1;
reg [BIN_WIDTH-1:0]   bin_s1;
reg [BIN_WIDTH-1:0]   last_bin_s1;
reg                   bank_s1;
reg                   first_s1;
reg                   last_frame_s1;
reg                   group_end_s1;
reg [15:0]            hold_cnt_s1;
reg                   valid_s1;

// Stage 2: 计算实部/虚部平方
(* use_dsp = "yes" *) reg [63:0] real_square_s2;
(* use_dsp = "yes" *) reg [63:0] imag_square_s2;
reg [63:0]            data_s2;
reg [63:0]            old_power_s2;
reg [63:0]            old_data_s2;
reg [BIN_WIDTH-1:0]   bin_s2;
reg [BIN_WIDTH-1:0]   last_bin_s2;
reg                   bank_s2;
reg                   first_s2;
reg                   last_frame_s2;
reg                   group_end_s2;
reg [15:0]            hold_cnt_s2;
reg                   valid_s2;

// Stage 3: 比较并写回对应 Bank，同时在最后一帧追踪整组峰值
reg [63:0]            power_s3;
reg [63:0]            data_s3;
reg [63:0]            old_power_s3;
reg [63:0]            old_data_s3;
reg [BIN_WIDTH-1:0]   bin_s3;
reg [BIN_WIDTH-1:0]   last_bin_s3;
reg                   bank_s3;
reg                   first_s3;
reg                   last_frame_s3;
reg                   group_end_s3;
reg [15:0]            hold_cnt_s3;
reg                   valid_s3;

wire take_new_s3     = first_s3 || (power_s3 > old_power_s3);
wire update_max_s3   = !rst && valid_s3 && take_new_s3;
wire [63:0] win_power_s3 = take_new_s3 ? power_s3 : old_power_s3;
wire [63:0] win_data_s3  = take_new_s3 ? data_s3  : old_data_s3;

// Stage 4: 注册当前 bin 胜出结果与峰值比较，拆开 64-bit 级联比较器以提升 WNS 裕量
reg [63:0]            win_power_s4;
reg [63:0]            win_data_s4;
reg [BIN_WIDTH-1:0]   bin_s4;
reg [BIN_WIDTH-1:0]   last_bin_s4;
reg                   bank_s4;
reg                   last_frame_s4;
reg                   group_end_s4;
reg [15:0]            hold_cnt_s4;
reg                   valid_s4;

reg [63:0]            run_peak_power;
reg [BIN_WIDTH-1:0]   run_peak_bin;
reg [63:0]            run_peak_data;

wire peak_reset_s4   = (bin_s4 == {BIN_WIDTH{1'b0}});
wire peak_better_s4  = peak_reset_s4 || (win_power_s4 > run_peak_power);
wire [63:0]          cand_peak_power = peak_better_s4 ? win_power_s4 : run_peak_power;
wire [BIN_WIDTH-1:0] cand_peak_bin   = peak_better_s4 ? bin_s4       : run_peak_bin;
wire [63:0]          cand_peak_data  = peak_better_s4 ? win_data_s4  : run_peak_data;
wire [15:0]          cand_peak_bin_ext = {{(16 - BIN_WIDTH){1'b0}}, cand_peak_bin};

wire group_done_s4   = valid_s4 && group_end_s4;
wire output_transfer = output_active && m_axis_tvalid && m_axis_tready;
wire output_last_xfer = output_transfer && (output_bin == out_last_bin);
wire output_next_xfer = output_transfer && (output_bin != out_last_bin);

wire start_from_queue  = output_last_xfer && queued_valid;
wire start_from_s4     = group_done_s4 && (!output_active || (output_last_xfer && !queued_valid));
wire enqueue_from_s4   = group_done_s4 && output_active && (!output_last_xfer || queued_valid);

wire next_out_start    = start_from_queue || start_from_s4;
wire next_out_bank     = start_from_queue ? queued_bank : bank_s4;

wire out_rd_en         = next_out_start || output_next_xfer;
wire out_rd_bank       = next_out_start ? next_out_bank : out_bank;
wire [BIN_WIDTH-1:0] out_rd_addr = next_out_start
                                   ? {BIN_WIDTH{1'b0}}
                                   : (output_bin + 1'b1);

wire bank0_rd_is_out   = out_rd_en && (out_rd_bank == 1'b0);
wire bank1_rd_is_out   = out_rd_en && (out_rd_bank == 1'b1);
wire [BIN_WIDTH-1:0] bank0_rd_addr = bank0_rd_is_out ? out_rd_addr : input_bin;
wire [BIN_WIDTH-1:0] bank1_rd_addr = bank1_rd_is_out ? out_rd_addr : input_bin;

// -----------------------------------------------------------------------------
// Stage 1
// -----------------------------------------------------------------------------
always @(posedge clk) begin
    if (rst) begin
        real_s1       <= 32'sd0;
        imag_s1       <= 32'sd0;
        data_s1       <= 64'd0;
        old_power_s1  <= 64'd0;
        bin_s1        <= {BIN_WIDTH{1'b0}};
        last_bin_s1   <= {BIN_WIDTH{1'b1}};
        bank_s1       <= 1'b0;
        first_s1      <= 1'b0;
        last_frame_s1 <= 1'b0;
        group_end_s1  <= 1'b0;
        hold_cnt_s1   <= 16'd1;
        valid_s1      <= 1'b0;
    end else begin
        valid_s1 <= input_transfer;
        if (input_transfer) begin
            real_s1       <= $signed(s_axis_tdata[31:0]);
            imag_s1       <= $signed(s_axis_tdata[63:32]);
            data_s1       <= s_axis_tdata;
            old_power_s1  <= in_bank ? max_power_mem1[input_bin]
                                     : max_power_mem0[input_bin];
            bin_s1        <= input_bin;
            last_bin_s1   <= current_last_bin;
            bank_s1       <= in_bank;
            first_s1      <= input_first_frame;
            last_frame_s1 <= input_last_frame;
            group_end_s1  <= input_frame_end && input_last_frame;
            hold_cnt_s1   <= current_hold_frames;
        end
    end
end

always @(posedge clk) begin
    if (update_max_s3 && (bank_s3 == 1'b0))
        max_power_mem0[bin_s3] <= power_s3;
    if (update_max_s3 && (bank_s3 == 1'b1))
        max_power_mem1[bin_s3] <= power_s3;
end

always @(posedge clk) begin
    if (update_max_s3 && (bank_s3 == 1'b0))
        max_data_mem0[bin_s3] <= data_s3;
    if (bank0_rd_is_out || (input_transfer && (in_bank == 1'b0)))
        bank0_data_dout <= max_data_mem0[bank0_rd_addr];
end

always @(posedge clk) begin
    if (update_max_s3 && (bank_s3 == 1'b1))
        max_data_mem1[bin_s3] <= data_s3;
    if (bank1_rd_is_out || (input_transfer && (in_bank == 1'b1)))
        bank1_data_dout <= max_data_mem1[bank1_rd_addr];
end

// -----------------------------------------------------------------------------
// Stage 2
// -----------------------------------------------------------------------------
always @(posedge clk) begin
    if (rst) begin
        real_square_s2 <= 64'd0;
        imag_square_s2 <= 64'd0;
        data_s2        <= 64'd0;
        old_power_s2   <= 64'd0;
        old_data_s2    <= 64'd0;
        bin_s2         <= {BIN_WIDTH{1'b0}};
        last_bin_s2    <= {BIN_WIDTH{1'b1}};
        bank_s2        <= 1'b0;
        first_s2       <= 1'b0;
        last_frame_s2  <= 1'b0;
        group_end_s2   <= 1'b0;
        hold_cnt_s2    <= 16'd1;
        valid_s2       <= 1'b0;
    end else begin
        valid_s2 <= valid_s1;
        if (valid_s1) begin
            real_square_s2 <= real_s1 * real_s1;
            imag_square_s2 <= imag_s1 * imag_s1;
            data_s2        <= data_s1;
            old_power_s2   <= old_power_s1;
            old_data_s2    <= bank_s1 ? bank1_data_dout : bank0_data_dout;
            bin_s2         <= bin_s1;
            last_bin_s2    <= last_bin_s1;
            bank_s2        <= bank_s1;
            first_s2       <= first_s1;
            last_frame_s2  <= last_frame_s1;
            group_end_s2   <= group_end_s1;
            hold_cnt_s2    <= hold_cnt_s1;
        end
    end
end

// -----------------------------------------------------------------------------
// Stage 3 & Stage 4 (timing-friendly split between bin-max and group-peak)
// -----------------------------------------------------------------------------
always @(posedge clk) begin
    if (rst) begin
        power_s3       <= 64'd0;
        data_s3        <= 64'd0;
        old_power_s3   <= 64'd0;
        old_data_s3    <= 64'd0;
        bin_s3         <= {BIN_WIDTH{1'b0}};
        last_bin_s3    <= {BIN_WIDTH{1'b1}};
        bank_s3        <= 1'b0;
        first_s3       <= 1'b0;
        last_frame_s3  <= 1'b0;
        group_end_s3   <= 1'b0;
        hold_cnt_s3    <= 16'd1;
        valid_s3       <= 1'b0;

        win_power_s4   <= 64'd0;
        win_data_s4    <= 64'd0;
        bin_s4         <= {BIN_WIDTH{1'b0}};
        last_bin_s4    <= {BIN_WIDTH{1'b1}};
        bank_s4        <= 1'b0;
        last_frame_s4  <= 1'b0;
        group_end_s4   <= 1'b0;
        hold_cnt_s4    <= 16'd1;
        valid_s4       <= 1'b0;

        run_peak_power <= 64'd0;
        run_peak_bin   <= {BIN_WIDTH{1'b0}};
        run_peak_data  <= 64'd0;
    end else begin
        valid_s3 <= valid_s2;
        if (valid_s2) begin
            power_s3      <= real_square_s2 + imag_square_s2;
            data_s3       <= data_s2;
            old_power_s3  <= old_power_s2;
            old_data_s3   <= old_data_s2;
            bin_s3        <= bin_s2;
            last_bin_s3   <= last_bin_s2;
            bank_s3       <= bank_s2;
            first_s3      <= first_s2;
            last_frame_s3 <= last_frame_s2;
            group_end_s3  <= group_end_s2;
            hold_cnt_s3   <= hold_cnt_s2;
        end

        valid_s4 <= valid_s3;
        if (valid_s3) begin
            win_power_s4  <= win_power_s3;
            win_data_s4   <= win_data_s3;
            bin_s4        <= bin_s3;
            last_bin_s4   <= last_bin_s3;
            bank_s4       <= bank_s3;
            last_frame_s4 <= last_frame_s3;
            group_end_s4  <= group_end_s3;
            hold_cnt_s4   <= hold_cnt_s3;
        end

        if (valid_s4 && last_frame_s4) begin
            run_peak_power <= cand_peak_power;
            run_peak_bin   <= cand_peak_bin;
            run_peak_data  <= cand_peak_data;
        end
    end
end

// -----------------------------------------------------------------------------
// Ping-Pong Bank 调度、输入计数与输出 AXI4-Stream 控制
// -----------------------------------------------------------------------------
always @(posedge clk) begin
    if (rst) begin
        in_bank            <= 1'b0;
        input_bin          <= {BIN_WIDTH{1'b0}};
        input_frame        <= 16'd0;
        active_hold_frames <= 16'd1;
        active_last_bin    <= {BIN_WIDTH{1'b1}};
        input_blocked      <= 1'b0;
        out_bank           <= 1'b0;
        output_active      <= 1'b0;
        output_bin         <= {BIN_WIDTH{1'b0}};
        out_last_bin       <= {BIN_WIDTH{1'b1}};
        out_pending        <= 1'b0;
        out_data_sel       <= 1'b0;
        m_axis_tvalid      <= 1'b0;
        m_axis_tlast       <= 1'b0;
        m_frame_fft_count  <= 16'd1;
        m_frame_peak_bin   <= 16'd0;
        m_frame_peak_data  <= 64'd0;
        queued_valid       <= 1'b0;
        queued_bank        <= 1'b0;
        queued_fft_count   <= 16'd1;
        queued_peak_bin    <= 16'd0;
        queued_peak_data   <= 64'd0;
        queued_last_bin    <= {BIN_WIDTH{1'b1}};
        total_fft_count    <= 32'd0;
    end else begin
        if (group_done_s4) begin
            out_pending <= 1'b0;
        end

        if (input_transfer) begin
            if (input_group_start) begin
                active_hold_frames <= requested_hold_frames;
                active_last_bin    <= requested_last_bin;
            end

            if (input_frame_end) begin
                total_fft_count <= total_fft_count + 32'd1;
                input_bin       <= {BIN_WIDTH{1'b0}};

                if (input_last_frame) begin
                    if (!output_active && !out_pending && !queued_valid) begin
                        in_bank     <= ~in_bank;
                        input_frame <= 16'd0;
                        out_pending <= 1'b1;
                    end else begin
                        input_blocked <= 1'b1;
                        out_pending   <= 1'b1;
                    end
                end else begin
                    input_frame <= input_frame + 16'd1;
                end
            end else begin
                input_bin <= input_bin + 1'b1;
            end
        end

        if (enqueue_from_s4) begin
            queued_valid     <= 1'b1;
            queued_bank      <= bank_s4;
            queued_fft_count <= hold_cnt_s4;
            queued_peak_bin  <= cand_peak_bin_ext;
            queued_peak_data <= cand_peak_data;
            queued_last_bin  <= last_bin_s4;
        end

        if (start_from_queue) begin
            out_bank          <= queued_bank;
            out_data_sel      <= queued_bank;
            output_active     <= 1'b1;
            output_bin        <= {BIN_WIDTH{1'b0}};
            out_last_bin      <= queued_last_bin;
            m_axis_tvalid     <= 1'b1;
            m_axis_tlast      <= (queued_last_bin == {BIN_WIDTH{1'b0}});
            m_frame_fft_count <= queued_fft_count;
            m_frame_peak_bin  <= queued_peak_bin;
            m_frame_peak_data <= queued_peak_data;
            queued_valid      <= 1'b0;

            if (input_blocked) begin
                in_bank       <= out_bank;
                input_frame   <= 16'd0;
                input_bin     <= {BIN_WIDTH{1'b0}};
                input_blocked <= 1'b0;
            end
        end else if (start_from_s4) begin
            out_bank          <= bank_s4;
            out_data_sel      <= bank_s4;
            output_active     <= 1'b1;
            output_bin        <= {BIN_WIDTH{1'b0}};
            out_last_bin      <= last_bin_s4;
            m_axis_tvalid     <= 1'b1;
            m_axis_tlast      <= (last_bin_s4 == {BIN_WIDTH{1'b0}});
            m_frame_fft_count <= hold_cnt_s4;
            m_frame_peak_bin  <= cand_peak_bin_ext;
            m_frame_peak_data <= cand_peak_data;

            if (input_blocked) begin
                in_bank       <= ~bank_s4;
                input_frame   <= 16'd0;
                input_bin     <= {BIN_WIDTH{1'b0}};
                input_blocked <= 1'b0;
            end
        end else if (output_transfer) begin
            if (output_bin == out_last_bin) begin
                output_active <= 1'b0;
                m_axis_tvalid <= 1'b0;
                m_axis_tlast  <= 1'b0;
            end else begin
                output_bin    <= output_bin + 1'b1;
                m_axis_tlast  <= ((output_bin + 1'b1) == out_last_bin);
            end
        end
    end
end

endmodule
