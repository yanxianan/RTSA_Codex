`timescale 1ns / 1ps

// Verifies BOTH runtime config words used by xfft_1024.v against the real
// Xilinx xfft_0 IP core (max 4096, runtime configurable):
//   1) 1024-pt: CONFIG_1024 = 24'h02AB0A (NFFT=10, FWD=1, /32)
//      tone at bin +64 must land at bin 64.
//   2) 4096-pt: CONFIG_4096 = 24'h0AAD0C (NFFT=12, FWD=1, /128)
//      tone at bin +256 must land at bin 256 with matching peak amplitude
//      (since N increases 4x and scale increases 4x from /32 to /128).
module tb_xfft_config;
    localparam integer AMP = 1 << 20;
    localparam [23:0] CONFIG_1024 = {3'b000, 12'b00_01_01_01_01_01, 1'b1, 3'b000, 5'd10}; // 24'h02AB0A
    localparam [23:0] CONFIG_4096 = {3'b000, 12'b01_01_01_01_01_10, 1'b1, 3'b000, 5'd12}; // 24'h0AAD0C

    reg clk = 0;
    reg aresetn = 0;
    always #5 clk = ~clk;

    reg  [23:0] cfg_tdata = CONFIG_1024;
    reg         cfg_tvalid = 1'b0;
    wire        cfg_tready;
    reg  [63:0] s_tdata = 64'd0;
    reg         s_tvalid = 1'b0;
    reg         s_tlast = 1'b0;
    wire        s_tready;
    wire [63:0] m_tdata;
    wire        m_tvalid;
    reg         m_tready = 1'b1;
    wire        m_tlast;

    xfft_0 dut (
        .aclk(clk),
        .aresetn(aresetn),
        .s_axis_config_tdata(cfg_tdata),
        .s_axis_config_tvalid(cfg_tvalid),
        .s_axis_config_tready(cfg_tready),
        .s_axis_data_tdata(s_tdata),
        .s_axis_data_tvalid(s_tvalid),
        .s_axis_data_tready(s_tready),
        .s_axis_data_tlast(s_tlast),
        .m_axis_data_tdata(m_tdata),
        .m_axis_data_tvalid(m_tvalid),
        .m_axis_data_tready(m_tready),
        .m_axis_data_tlast(m_tlast)
    );

    integer out_index = 0;
    integer peak_index = -1;
    reg signed [63:0] peak_power = -1;
    reg signed [63:0] peak_1024 = 0;
    reg signed [63:0] peak_4096 = 0;
    reg frame_done = 1'b0;

    always @(posedge clk) begin
        if (!aresetn) begin
            out_index  <= 0;
            peak_index <= -1;
            peak_power <= -1;
            frame_done <= 1'b0;
        end else if (m_tvalid && m_tready) begin
            begin : capture
                reg signed [31:0] re;
                reg signed [31:0] im;
                reg signed [63:0] p;
                re = m_tdata[31:0];
                im = m_tdata[63:32];
                p = re * re + im * im;
                if (p > peak_power) begin
                    peak_power <= p;
                    peak_index <= out_index;
                end
            end
            out_index <= out_index + 1;
            if (m_tlast) begin
                frame_done <= 1'b1;
            end
        end
    end

    task run_one_mode(
        input [23:0] cfg_word,
        input integer N,
        input integer K0,
        output reg signed [63:0] captured_peak
    );
        integer i;
        real ang;
        integer signed_re;
        integer signed_im;
        begin
            // Hard reset between modes, matching pl_config_latch hard_change behavior
            @(negedge clk);
            aresetn    = 1'b0;
            cfg_tvalid = 1'b0;
            s_tvalid   = 1'b0;
            s_tlast    = 1'b0;
            repeat (16) @(posedge clk);
            @(negedge clk);
            aresetn    = 1'b1;
            repeat (4) @(negedge clk);

            // Handshake config word
            cfg_tdata  = cfg_word;
            cfg_tvalid = 1'b1;
            @(posedge clk);
            while (!cfg_tready) @(posedge clk);
            @(negedge clk);
            cfg_tvalid = 1'b0;
            repeat (4) @(negedge clk);

            // Stream N complex samples of exp(+j 2 pi K0 i / N)
            for (i = 0; i < N; i = i + 1) begin
                ang       = 2.0 * 3.14159265358979323846 * K0 * i / N;
                signed_re = $rtoi(AMP * $cos(ang));
                signed_im = $rtoi(AMP * $sin(ang));
                s_tdata   = {signed_im[31:0], signed_re[31:0]};
                s_tvalid  = 1'b1;
                s_tlast   = (i == N - 1);
                @(posedge clk);
                while (!s_tready) @(posedge clk);
                @(negedge clk);
            end
            s_tvalid = 1'b0;
            s_tlast  = 1'b0;

            wait (frame_done);
            repeat (10) @(posedge clk);

            captured_peak = peak_power;
            $display("MODE N=%0d cfg=0x%06h -> bins=%0d peak_index=%0d (expect %0d) peak_power=%0d",
                     N, cfg_word, out_index, peak_index, K0, peak_power);

            if (out_index !== N) begin
                $error("FAIL: N=%0d output bin count mismatch: got %0d", N, out_index);
                $fatal(1);
            end
            if (peak_index !== K0) begin
                $error("FAIL: N=%0d peak_index=%0d != expected %0d (wrong direction or length)",
                       N, peak_index, K0);
                $fatal(1);
            end
            if (peak_power <= 0) begin
                $error("FAIL: N=%0d non-positive peak_power=%0d", N, peak_power);
                $fatal(1);
            end
        end
    endtask

    real ratio;

    initial begin
        run_one_mode(CONFIG_1024, 1024, 64,  peak_1024);
        run_one_mode(CONFIG_4096, 4096, 256, peak_4096);

        // Because 4096-pt integrates 4x more samples and scales by 4x (/128 vs /32),
        // the hardware FFT output peak power must match 1024-pt within ~1%.
        ratio = (1.0 * peak_4096) / (1.0 * peak_1024);
        $display("PEAK_RATIO (4096 / 1024) = %0.6f", ratio);
        if (ratio < 0.98 || ratio > 1.02) begin
            $error("FAIL: 4096/1024 peak power ratio out of range: %0.6f", ratio);
            $fatal(1);
        end

        $display("VERDICT FORWARD 1024+4096 PASS");
        $finish;
    end

    initial begin
        #5000000;
        $display("RESULT timeout bins=%0d peak_index=%0d", out_index, peak_index);
        $fatal(1, "VERDICT TIMEOUT");
    end
endmodule
