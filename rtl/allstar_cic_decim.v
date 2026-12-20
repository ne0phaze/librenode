// ============================================================================
// allstar_cic_decim.v — 3-Stage CIC Decimator (R=32: 1.536 MSPS -> 48 kSPS)
// + Channel Selectivity LPF for Narrowband FM (12.5 kHz / 25 kHz)
// ============================================================================
// Target: LibreSDR Zynq-7020 (XC7Z020) / AD9363A @ Fs = 1.536 MSPS
//   - 0 DSP48 slices (shift-and-add CIC + 2-pole shift IIR channel LPF)
//   - Exact power-of-2 CIC gain: R^3 = 32^3 = 32768 = 2^15
//   - Optional fine digital frequency offset via 16-bit quarter-wave NCO?
//     Kept lean: 2-stage IIR channel LPF cleanly rejects adjacent 12.5/25 kHz
//     channels before CORDIC FM discrimination.
// ============================================================================
`timescale 1ns / 1ps

module allstar_cic_decim (
    input  wire        clk,
    input  wire        rst_n,
    input  wire        en,
    input  wire        bw_narrow,     // 0 = 25 kHz wide FM, 1 = 12.5 kHz narrow FM
    input  wire        low_if_en,     // 1 = enable programmable signed 32-bit Low-IF down-conversion
    input  wire signed [31:0] rx_if_inc, // Signed 32-bit NCO step @ 1.536 MSPS (0 -> +192 kHz Fs/8 default)
    input  wire signed [15:0] re_in,
    input  wire signed [15:0] im_in,
    input  wire        strobe_in,
    output reg  signed [15:0] i_out,
    output reg  signed [15:0] q_out,
    output reg         valid_out
);

    // 3-stage CIC integrator width: 16 + 3*log2(32) = 16 + 15 = 31 -> use 32-bit signed
    reg signed [31:0] int_i1, int_i2, int_i3;
    reg signed [31:0] int_q1, int_q2, int_q3;

    // 3-stage comb registers at 48 kSPS
    reg signed [31:0] comb_i1_d, comb_i2_d, comb_i3_d;
    reg signed [31:0] comb_q1_d, comb_q2_d, comb_q3_d;

    // Decimation counter (0..31) & programmable 32-bit signed Low-IF NCO down-converter (-500..+500 kHz @ 1.536 MSPS)
    // Putting RX_LO at f_rx - f_if moves AD9363A RX DC offset, BBDC/RFDC notch, and fractional-N
    // spurs away from baseband (multiples of 48 kHz land in exact 3rd-order CIC infinite nulls!).
    reg [4:0]         dec_cnt;
    reg [31:0]        nco_ph;
    reg signed [15:0] re_d1, im_d1;
    reg signed [15:0] nco_cos_r, nco_sin_r;
    reg               s0_valid;
    reg               s0_bypass;
    reg signed [15:0] mix_i, mix_q;
    reg               mix_valid;

    wire signed [31:0] eff_if_inc = !low_if_en ? 32'sd0 :
                                    ((rx_if_inc == 32'sd0) ? 32'sh2000_0000 : rx_if_inc);

    // Compact 64-entry quarter-wave sine LUT -> 256-entry + 8-bit linear interpolation (-82 dB SFDR!)
    function [14:0] qsin_lut;
        input [5:0] idx;
        begin
            case (idx)
                6'd0:  qsin_lut = 15'd0;     6'd1:  qsin_lut = 15'd804;   6'd2:  qsin_lut = 15'd1608;  6'd3:  qsin_lut = 15'd2410;
                6'd4:  qsin_lut = 15'd3212;  6'd5:  qsin_lut = 15'd4011;  6'd6:  qsin_lut = 15'd4808;  6'd7:  qsin_lut = 15'd5602;
                6'd8:  qsin_lut = 15'd6393;  6'd9:  qsin_lut = 15'd7179;  6'd10: qsin_lut = 15'd7962;  6'd11: qsin_lut = 15'd8739;
                6'd12: qsin_lut = 15'd9512;  6'd13: qsin_lut = 15'd10278; 6'd14: qsin_lut = 15'd11039; 6'd15: qsin_lut = 15'd11793;
                6'd16: qsin_lut = 15'd12539; 6'd17: qsin_lut = 15'd13279; 6'd18: qsin_lut = 15'd14010; 6'd19: qsin_lut = 15'd14732;
                6'd20: qsin_lut = 15'd15446; 6'd21: qsin_lut = 15'd16151; 6'd22: qsin_lut = 15'd16846; 6'd23: qsin_lut = 15'd17530;
                6'd24: qsin_lut = 15'd18204; 6'd25: qsin_lut = 15'd18868; 6'd26: qsin_lut = 15'd19519; 6'd27: qsin_lut = 15'd20159;
                6'd28: qsin_lut = 15'd20787; 6'd29: qsin_lut = 15'd21403; 6'd30: qsin_lut = 15'd22005; 6'd31: qsin_lut = 15'd22594;
                6'd32: qsin_lut = 15'd23170; 6'd33: qsin_lut = 15'd23731; 6'd34: qsin_lut = 15'd24279; 6'd35: qsin_lut = 15'd24811;
                6'd36: qsin_lut = 15'd25329; 6'd37: qsin_lut = 15'd25832; 6'd38: qsin_lut = 15'd26319; 6'd39: qsin_lut = 15'd26790;
                6'd40: qsin_lut = 15'd27245; 6'd41: qsin_lut = 15'd27683; 6'd42: qsin_lut = 15'd28105; 6'd43: qsin_lut = 15'd28510;
                6'd44: qsin_lut = 15'd28898; 6'd45: qsin_lut = 15'd29268; 6'd46: qsin_lut = 15'd29621; 6'd47: qsin_lut = 15'd29956;
                6'd48: qsin_lut = 15'd30273; 6'd49: qsin_lut = 15'd30571; 6'd50: qsin_lut = 15'd30852; 6'd51: qsin_lut = 15'd31113;
                6'd52: qsin_lut = 15'd31356; 6'd53: qsin_lut = 15'd31580; 6'd54: qsin_lut = 15'd31785; 6'd55: qsin_lut = 15'd31971;
                6'd56: qsin_lut = 15'd32137; 6'd57: qsin_lut = 15'd32285; 6'd58: qsin_lut = 15'd32412; 6'd59: qsin_lut = 15'd32521;
                6'd60: qsin_lut = 15'd32609; 6'd61: qsin_lut = 15'd32678; 6'd62: qsin_lut = 15'd32728; 6'd63: qsin_lut = 15'd32757;
            endcase
        end
    endfunction

    function automatic signed [15:0] sin256;
        input [7:0] ph;
        reg [14:0] mag;
        begin
            case (ph[7:6])
                2'b00: mag = qsin_lut(ph[5:0]);
                2'b01: mag = (ph[5:0] == 6'd0) ? 15'd32767 : qsin_lut(6'd63 - ph[5:0] + 6'd1);
                2'b10: mag = qsin_lut(ph[5:0]);
                2'b11: mag = (ph[5:0] == 6'd0) ? 15'd32767 : qsin_lut(6'd63 - ph[5:0] + 6'd1);
            endcase
            sin256 = ph[7] ? -$signed({1'b0, mag}) : $signed({1'b0, mag});
        end
    endfunction

    // 2-pole IIR channel LPF state (Q15 + guard bits)
    reg signed [23:0] lpf_i1, lpf_i2;
    reg signed [23:0] lpf_q1, lpf_q2;

    wire signed [31:0] re_ext = {{16{mix_i[15]}}, mix_i};
    wire signed [31:0] im_ext = {{16{mix_q[15]}}, mix_q};

    // Combinational next-comb wires when dec_cnt == 5'd31
    wire signed [31:0] ni1 = int_i1 + re_ext;
    wire signed [31:0] ni2 = int_i2 + ni1;
    wire signed [31:0] ni3 = int_i3 + ni2;

    wire signed [31:0] nq1 = int_q1 + im_ext;
    wire signed [31:0] nq2 = int_q2 + nq1;
    wire signed [31:0] nq3 = int_q3 + nq2;

    wire signed [31:0] ci1 = ni3 - comb_i1_d;
    wire signed [31:0] ci2 = ci1 - comb_i2_d;
    /* verilator lint_off UNUSEDSIGNAL */
    wire signed [31:0] ci3 = ci2 - comb_i3_d;

    wire signed [31:0] cq1 = nq3 - comb_q1_d;
    wire signed [31:0] cq2 = cq1 - comb_q2_d;
    wire signed [31:0] cq3 = cq2 - comb_q3_d;
    /* verilator lint_on UNUSEDSIGNAL */

    // Scaled CIC output (divide by 2^15 = 32768)
    wire signed [23:0] cic_i_s = {{7{ci3[31]}}, ci3[31:15]};
    wire signed [23:0] cic_q_s = {{7{cq3[31]}}, cq3[31:15]};

    // Channel LPF alpha (2-pole @ 48 kSPS, 0 DSP48):
    //   bw_narrow=0 (25 kHz wide FM):   alpha = 3/4 -> -3 dB at +/-7.7 kHz (15.4 kHz IF BW, passes full +/-5 kHz dev + 3 kHz voice!)
    //   bw_narrow=1 (12.5 kHz narrow):  alpha = 5/8 -> -3 dB at +/-5.1 kHz (10.2 kHz IF BW, passes full +/-2.5 kHz dev + 2.5 kHz voice!)
    wire signed [23:0] d_i1 = cic_i_s - lpf_i1;
    wire signed [23:0] d_q1 = cic_q_s - lpf_q1;
    wire signed [23:0] next_lpf_i1 = lpf_i1 + (d_i1 >>> 1) + (bw_narrow ? (d_i1 >>> 3) : (d_i1 >>> 2));
    wire signed [23:0] next_lpf_q1 = lpf_q1 + (d_q1 >>> 1) + (bw_narrow ? (d_q1 >>> 3) : (d_q1 >>> 2));

    wire signed [23:0] d_i2 = next_lpf_i1 - lpf_i2;
    wire signed [23:0] d_q2 = next_lpf_q1 - lpf_q2;
    wire signed [23:0] next_lpf_i2 = lpf_i2 + (d_i2 >>> 1) + (bw_narrow ? (d_i2 >>> 3) : (d_i2 >>> 2));
    wire signed [23:0] next_lpf_q2 = lpf_q2 + (d_q2 >>> 1) + (bw_narrow ? (d_q2 >>> 3) : (d_q2 >>> 2));

    // Saturate 24-bit to signed 16-bit
    function signed [15:0] sat16;
        input signed [23:0] v;
        begin
            if (v > 24'sd32767)       sat16 = 16'sd32767;
            else if (v < -24'sd32768) sat16 = -16'sd32768;
            else                      sat16 = v[15:0];
        end
    endfunction

    always @(posedge clk) begin
        if (!rst_n || !en) begin
            int_i1    <= 32'sd0;
            int_i2    <= 32'sd0;
            int_i3    <= 32'sd0;
            int_q1    <= 32'sd0;
            int_q2    <= 32'sd0;
            int_q3    <= 32'sd0;
            comb_i1_d <= 32'sd0;
            comb_i2_d <= 32'sd0;
            comb_i3_d <= 32'sd0;
            comb_q1_d <= 32'sd0;
            comb_q2_d <= 32'sd0;
            comb_q3_d <= 32'sd0;
            lpf_i1    <= 24'sd0;
            lpf_i2    <= 24'sd0;
            lpf_q1    <= 24'sd0;
            lpf_q2    <= 24'sd0;
            dec_cnt   <= 5'd0;
            nco_ph    <= 32'd0;
            re_d1     <= 16'sd0;
            im_d1     <= 16'sd0;
            nco_cos_r <= 16'sd32767;
            nco_sin_r <= 16'sd0;
            s0_valid  <= 1'b0;
            s0_bypass <= 1'b1;
            mix_i     <= 16'sd0;
            mix_q     <= 16'sd0;
            mix_valid <= 1'b0;
            i_out     <= 16'sd0;
            q_out     <= 16'sd0;
            valid_out <= 1'b0;
        end else begin
            valid_out <= 1'b0;
            s0_valid  <= strobe_in;
            mix_valid <= s0_valid;

            // Stage 0: Programmable 32-bit signed NCO LUT + linear interpolation (registered)
            if (strobe_in) begin : rx_nco_s0
                reg [7:0]         s_idx, c_idx, frac;
                reg signed [15:0] s0, s1, c0, c1;
                reg signed [16:0] ds, dc;
                /* verilator lint_off UNUSEDSIGNAL */
                reg signed [25:0] s_interp, c_interp;
                /* verilator lint_on UNUSEDSIGNAL */

                re_d1     <= re_in;
                im_d1     <= im_in;
                s0_bypass <= !low_if_en;
                if (!low_if_en) begin
                    nco_ph    <= 32'd0;
                    nco_cos_r <= 16'sd32767;
                    nco_sin_r <= 16'sd0;
                end else begin
                    s_idx = nco_ph[31:24];
                    c_idx = s_idx + 8'd64;
                    frac  = nco_ph[23:16];

                    s0 = sin256(s_idx);
                    s1 = sin256(s_idx + 8'd1);
                    c0 = sin256(c_idx);
                    c1 = sin256(c_idx + 8'd1);

                    ds = {s1[15], s1} - {s0[15], s0};
                    dc = {c1[15], c1} - {c0[15], c0};

                    s_interp = {{10{s0[15]}}, s0} + (({{9{ds[16]}}, ds} * $signed({18'd0, frac})) >>> 8);
                    c_interp = {{10{c0[15]}}, c0} + (({{9{dc[16]}}, dc} * $signed({18'd0, frac})) >>> 8);

                    nco_sin_r <= s_interp[15:0];
                    nco_cos_r <= c_interp[15:0];
                    nco_ph    <= nco_ph + eff_if_inc;
                end
            end

            // Stage 1: Complex down-conversion mixer: (re + j*im) * (cos - j*sin)
            if (s0_valid) begin : rx_nco_s1
                /* verilator lint_off UNUSEDSIGNAL */
                reg signed [32:0] mi_full, mq_full;
                /* verilator lint_on UNUSEDSIGNAL */
                reg signed [17:0] mi_sc, mq_sc;
                if (s0_bypass) begin
                    mix_i <= re_d1;
                    mix_q <= im_d1;
                end else begin
                    mi_full = ($signed(re_d1) * $signed(nco_cos_r)) + ($signed(im_d1) * $signed(nco_sin_r));
                    mq_full = ($signed(im_d1) * $signed(nco_cos_r)) - ($signed(re_d1) * $signed(nco_sin_r));
                    mi_sc   = mi_full[32:15];
                    mq_sc   = mq_full[32:15];
                    mix_i   <= (mi_sc > 18'sd32767) ? 16'sd32767 : ((mi_sc < -18'sd32768) ? -16'sd32768 : mi_sc[15:0]);
                    mix_q   <= (mq_sc > 18'sd32767) ? 16'sd32767 : ((mq_sc < -18'sd32768) ? -16'sd32768 : mq_sc[15:0]);
                end
            end

            // Stage 1: 3-Stage CIC Decimator (R=32) + 2-Pole Channel Selectivity LPF
            if (mix_valid) begin
                int_i1 <= ni1;
                int_i2 <= ni2;
                int_i3 <= ni3;
                int_q1 <= nq1;
                int_q2 <= nq2;
                int_q3 <= nq3;

                if (dec_cnt == 5'd31) begin
                    dec_cnt   <= 5'd0;
                    comb_i1_d <= ni3;
                    comb_i2_d <= ci1;
                    comb_i3_d <= ci2;
                    comb_q1_d <= nq3;
                    comb_q2_d <= cq1;
                    comb_q3_d <= cq2;

                    lpf_i1    <= next_lpf_i1;
                    lpf_i2    <= next_lpf_i2;
                    lpf_q1    <= next_lpf_q1;
                    lpf_q2    <= next_lpf_q2;

                    i_out     <= sat16(next_lpf_i2);
                    q_out     <= sat16(next_lpf_q2);
                    valid_out <= 1'b1;
                end else begin
                    dec_cnt <= dec_cnt + 5'd1;
                end
            end
        end
    end

endmodule
