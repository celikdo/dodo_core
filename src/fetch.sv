`timescale 1ns / 1ps
// 2-wide fetch: PC register + instruction memory
module fetch
  import riscv_pkg::*;
#(
    parameter IMemInitFile = "imem.mem",
    parameter int IMEM_WORDS = 2048
) (input  logic clk_i,
    input  logic rstn_i,

    input  logic            stall_i,
    input  logic            flush_i,
    input  logic [XLEN-1:0] redirect_pc_i,
    output logic [XLEN-1:0] pc0_o,
    output logic [XLEN-1:0] instr0_o,
    output logic [XLEN-1:0] pc1_o,
    output logic [XLEN-1:0] instr1_o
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

  assign pc0_o        = pc_q;
  assign pc1_o        = pc_q + 32'd4;
  assign pc0_in_range = (pc0_o >= PcLo) && (pc0_o < PcHi);
  assign pc1_in_range = (pc1_o >= PcLo) && (pc1_o < PcHi);
  assign instr0_o     = pc0_in_range ? instr_mem[pc0_o[IMEM_ADDR_W+1:2]] : 32'h0000_0000;
  assign instr1_o     = pc1_in_range ? instr_mem[pc1_o[IMEM_ADDR_W+1:2]] : 32'h0000_0000;


  always_ff @(posedge clk_i) begin
    if (!rstn_i) begin
      pc_q <= PcLo;
    end else if (flush_i) begin
      pc_q <= redirect_pc_i;
    end else if (stall_i || !pc0_in_range) begin
      pc_q <= pc_q;
    end else begin
      pc_q <= pc_q + 32'd8;
    end
  end

endmodule
