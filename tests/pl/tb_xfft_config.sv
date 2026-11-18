`timescale 1ns / 1ps

// Checks the config word used by xfft_1024.v: a forward FFT of a tone at bin +64
// must put the peak at bin 64, an inverse FFT at bin 960.
module tb_xfft_config;
    localparam integer N = 1024;
    localparam integer K0 = 64;
    localparam integer AMP = 1 << 20;
    localparam [23:0] CONFIG_WORD = 24'h02AB0A; // same constant as xfft_1024.v

    reg clk = 0;
    reg aresetn = 0;
    always #5 clk = ~clk;

    reg  [23:0] cfg_tdata = CONFIG_WORD;
    reg         cfg_tvalid = 1'b1;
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
    integer i;
    real ang;
    integer signed_re;
    integer signed_im;

    // Capture and locate the peak.
    always @(posedge clk) begin
        if (m_tvalid && m_tready) begin
            begin : capture
                reg signed [31:0] re;
                reg signed [31:0] im;
                reg signed [63:0] p;
                re = m_tdata[31:0];
                im = m_tdata[63:32];
                p = re * re + im * im;
                if (p > peak_power) begin
                    peak_power = p;
                    peak_index = out_index;
                end
            end
            out_index = out_index + 1;
        end
    end

    initial begin
        repeat (10) @(posedge clk);
        aresetn = 1;
        wait (cfg_tready);
        @(posedge clk);
        cfg_tvalid = 1'b0;
        repeat (5) @(posedge clk);

        for (i = 0; i < N; i = i + 1) begin
            ang = 2.0 * 3.14159265358979 * K0 * i / N;
            signed_re = $rtoi(AMP * $cos(ang));
            signed_im = $rtoi(AMP * $sin(ang));
            s_tdata  = {signed_im[31:0], signed_re[31:0]};
            s_tvalid = 1'b1;
            s_tlast  = (i == N - 1);
            @(posedge clk);
            while (!s_tready) @(posedge clk);
        end
        s_tvalid = 1'b0;
        s_tlast  = 1'b0;

        wait (m_tlast);
        repeat (10) @(posedge clk);

        $display("RESULT bins=%0d peak_index=%0d peak_power=%0d", out_index, peak_index, peak_power);
        if (peak_index == K0)
            $display("VERDICT FORWARD");
        else if (peak_index == N - K0)
            $display("VERDICT INVERSE");
        else
            $display("VERDICT UNKNOWN");
        $finish;
    end

    initial begin
        #2000000;
        $display("RESULT timeout bins=%0d peak_index=%0d", out_index, peak_index);
        $display("VERDICT TIMEOUT");
        $finish;
    end
endmodule
