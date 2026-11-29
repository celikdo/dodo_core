`timescale 1ns / 1ps
// 2-wide fetch: PC register + instruction memory + branch predictor
module fetch
  import riscv_pkg::*;
#(
    parameter IMemInitFile = "imem.mem",
    parameter int IMEM_WORDS = 2048
) (
    input  logic clk_i,
    input  logic rstn_i,

    input  logic            stall_i,
    input  logic            flush_i,
    input  logic [XLEN-1:0] redirect_pc_i,

    // Commit-time branch predictor training
    input  bp_update_t      bp_upd0_i,
    input  bp_update_t      bp_upd1_i,

    // Fetched bundle + predictions
    output logic [XLEN-1:0]     pc0_o,
    output logic [XLEN-1:0]     instr0_o,
    output logic                pred0_taken_o,
    output logic [XLEN-1:0]     pred0_target_o,
    output logic [BP_GHR_W-1:0] pred0_pht_idx_o,

    output logic                slot1_valid_o,
    output logic [XLEN-1:0]     pc1_o,
    output logic [XLEN-1:0]     instr1_o,
    output logic                pred1_taken_o,
    output logic [XLEN-1:0]     pred1_target_o,
    output logic [BP_GHR_W-1:0] pred1_pht_idx_o
);

  localparam int IMEM_ADDR_W = $clog2(IMEM_WORDS);

  logic [XLEN-1:0] instr_mem[0:IMEM_WORDS-1];
  initial begin
    $readmemh(IMemInitFile, instr_mem, 0, IMEM_WORDS-1);
  end

  localparam logic [XLEN-1:0] PcLo = 32'h8000_0000;
  localparam logic [XLEN-1:0] PcHi = PcLo + (IMEM_WORDS * 4);

  logic [XLEN-1:0] pc_q;
  logic            pc0_in_range, pc1_in_range;
  logic            fetch_advance;

  assign pc0_o         = pc_q;
  assign pc1_o         = pc_q + 32'd4;
  assign pc0_in_range  = (pc0_o >= PcLo) && (pc0_o < PcHi);
  assign pc1_in_range  = (pc1_o >= PcLo) && (pc1_o < PcHi);
  assign instr0_o      = pc0_in_range ? instr_mem[pc0_o[IMEM_ADDR_W+1:2]] : 32'h0000_0000;
  assign instr1_o      = pc1_in_range ? instr_mem[pc1_o[IMEM_ADDR_W+1:2]] : 32'h0000_0000;
  assign fetch_advance = !stall_i && !flush_i && pc0_in_range;

  branch_predictor bp_i (
      .clk_i          (clk_i),
      .rstn_i         (rstn_i),
      .flush_i        (flush_i),
      .fetch_advance_i(fetch_advance),

      .pc0_valid_i    (pc0_in_range),
      .pc0_i          (pc0_o),
      .instr0_i       (instr0_o),
      .pc1_valid_i    (pc1_in_range),
      .pc1_i          (pc1_o),
      .instr1_i       (instr1_o),

      .pred0_taken_o  (pred0_taken_o),
      .pred0_target_o (pred0_target_o),
      .pred0_pht_idx_o(pred0_pht_idx_o),
      .pred1_taken_o  (pred1_taken_o),
      .pred1_target_o (pred1_target_o),
      .pred1_pht_idx_o(pred1_pht_idx_o),

      .upd0_i         (bp_upd0_i),
      .upd1_i         (bp_upd1_i)
  );

  // Squash slot 1 if slot 0 is predicted taken
  assign slot1_valid_o = pc1_in_range && !pred0_taken_o;

  always_ff @(posedge clk_i) begin
    if (!rstn_i) begin
      pc_q <= PcLo;
    end else if (flush_i) begin
      pc_q <= redirect_pc_i;
    end else if (stall_i || !pc0_in_range) begin
      pc_q <= pc_q;
    end else if (pred0_taken_o) begin
      pc_q <= pred0_target_o;
    end else if (pred1_taken_o) begin
      pc_q <= pred1_target_o;
    end else begin
      pc_q <= pc_q + 32'd8;
    end
  end

endmodule
