`timescale 1ns / 1ps

// Drives one RFDC fine-mixer NCO through the "NCO real-time signal" ports.
//
// The NCO RTS ports are sampled in the ADC clock domain (clk_adc) while the
// configuration latch runs on the PL clock.  A request/acknowledge toggle
// handshake moves the 48 bit frequency word across, then a single-cycle
// update pulse makes the RFDC latch it.
//
// The word is held stable in the source domain from the moment the request
// toggle is raised until the acknowledge comes back, so the destination only
// ever samples a settled value (quasi-static multi-bit CDC).
module nco_port_driver (
    input  wire        clk,        // PL configuration clock
    input  wire        rst,        // synchronous to clk
    input  wire        clk_adc,    // RFDC clk_adc output
    input  wire [47:0] nco_word,   // latched configuration value

    output wire [47:0] nco_freq_out,
    output reg         nco_update_en,
    output wire        busy,
    output reg         timeout
);

// 1.7 GHz at 5 GSPS, used until the PS programs something else.
localparam [47:0] DEFAULT_WORD  = 48'h570A_3D70_A3D7;
localparam [19:0] TIMEOUT_COUNT = 20'hFFFFF;

// ---------------------------------------------------------------------------
// Declarations
// ---------------------------------------------------------------------------
reg [2:0]  rst_adc_pipe;

// source domain
reg [47:0] sent_word;
reg [47:0] pending_word;
reg        req_toggle;
reg        busy_r;
reg [19:0] wait_count;
(* ASYNC_REG = "TRUE" *) reg ack_meta;
(* ASYNC_REG = "TRUE" *) reg ack_sync;

// destination domain
(* ASYNC_REG = "TRUE" *) reg req_meta;
(* ASYNC_REG = "TRUE" *) reg req_sync;
reg        req_seen;
reg [47:0] word_adc;
reg        ack_toggle;
reg [2:0]  update_pipe;

wire rst_adc = rst_adc_pipe[2];

assign busy         = busy_r;
assign nco_freq_out = word_adc;

// ---------------------------------------------------------------------------
// ADC clock domain reset: async assert, 3-cycle synchronous release.
// ---------------------------------------------------------------------------
always @(posedge clk_adc or posedge rst) begin
    if (rst) begin
        rst_adc_pipe <= 3'b111;
    end else begin
        rst_adc_pipe <= {rst_adc_pipe[1:0], 1'b0};
    end
end

// ---------------------------------------------------------------------------
// Source domain
// ---------------------------------------------------------------------------
always @(posedge clk) begin
    if (rst) begin
        sent_word    <= DEFAULT_WORD;
        pending_word <= DEFAULT_WORD;
        req_toggle   <= 1'b0;
        busy_r       <= 1'b0;
        timeout      <= 1'b0;
        wait_count   <= 20'd0;
        ack_meta     <= 1'b0;
        ack_sync     <= 1'b0;
    end else begin
        ack_meta <= ack_toggle;
        ack_sync <= ack_meta;

        if (!busy_r && (nco_word != sent_word)) begin
            pending_word <= nco_word;
            req_toggle   <= ~req_toggle;
            busy_r       <= 1'b1;
            wait_count   <= 20'd0;
        end

        if (busy_r) begin
            if (ack_sync == req_toggle) begin
                busy_r     <= 1'b0;
                sent_word  <= pending_word;
                timeout    <= 1'b0;
            end else if (wait_count == TIMEOUT_COUNT) begin
                timeout <= 1'b1;
            end else begin
                wait_count <= wait_count + 20'd1;
            end
        end
    end
end

// ---------------------------------------------------------------------------
// ADC clock domain
// ---------------------------------------------------------------------------
always @(posedge clk_adc) begin
    if (rst_adc) begin
        req_meta      <= 1'b0;
        req_sync      <= 1'b0;
        req_seen      <= 1'b0;
        word_adc      <= DEFAULT_WORD;
        ack_toggle    <= 1'b0;
        update_pipe   <= 3'b000;
        nco_update_en <= 1'b0;
    end else begin
        req_meta <= req_toggle;
        req_sync <= req_meta;

        if (req_sync != req_seen) begin
            // nco_word has been stable since req_toggle changed, and will stay
            // stable until the acknowledge returns.
            word_adc      <= nco_word;
            req_seen      <= req_sync;
            ack_toggle    <= req_sync;
            update_pipe   <= 3'b001;
            nco_update_en <= 1'b0;
        end else begin
            update_pipe   <= {update_pipe[1:0], 1'b0};
            // Pulse two cycles after the word is captured, so the RFDC sees a
            // settled frequency word when it latches it.
            nco_update_en <= update_pipe[2];
        end
    end
end

endmodule
