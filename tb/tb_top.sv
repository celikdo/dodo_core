`timescale 1ns / 1ps
// Thin Verilator wrapper around dodo that unpacks struct array ports
// into flat signals for clean C++ Difftest inspection.
module tb_top
  import riscv_pkg::*;
#(
    parameter DMemInitFile = "dmem.mem",
    parameter IMemInitFile = "imem.mem",
    parameter int IMEM_WORDS = 2048,
    parameter int DMEM_WORDS = 2048
) (
    input  logic            clk_i,
    input  logic            rstn_i,
    input  logic [XLEN-1:0] addr_i,
    output logic [XLEN-1:0] data_o,

    // Unpacked decode_o[0..1]
    output logic            decode0_valid_o,
    output logic [31:0]     decode0_id_o,
    output logic [XLEN-1:0] decode0_pc_o,
    output logic            decode1_valid_o,
    output logic [31:0]     decode1_id_o,
    output logic [XLEN-1:0] decode1_pc_o,

    // Unpacked execute_o[0..2]
    output logic            exec0_valid_o,
    output logic [31:0]     exec0_id_o,
    output logic            exec1_valid_o,
    output logic [31:0]     exec1_id_o,
    output logic            exec2_valid_o,
    output logic [31:0]     exec2_id_o,

    // Unpacked commit_o[0..1]
    output logic            commit0_valid_o,
    output logic [XLEN-1:0] commit0_pc_o,
    output logic [XLEN-1:0] commit0_instr_o,
    output logic [4:0]      commit0_reg_addr_o,
    output logic [XLEN-1:0] commit0_reg_data_o,
    output logic [XLEN-1:0] commit0_mem_addr_o,
    output logic [XLEN-1:0] commit0_mem_data_o,
    output logic            commit0_mem_wrt_o,
    output logic [31:0]     commit0_id_o,

    output logic            commit1_valid_o,
    output logic [XLEN-1:0] commit1_pc_o,
    output logic [XLEN-1:0] commit1_instr_o,
    output logic [4:0]      commit1_reg_addr_o,
    output logic [XLEN-1:0] commit1_reg_data_o,
    output logic [XLEN-1:0] commit1_mem_addr_o,
    output logic [XLEN-1:0] commit1_mem_data_o,
    output logic            commit1_mem_wrt_o,
    output logic [31:0]     commit1_id_o
);

  dinstr_t  decode_w [2];
  execute_t execute_w[3];
  commit_t  commit_w [2];

  dodo #(
      .DMemInitFile(DMemInitFile),
      .IMemInitFile(IMemInitFile),
      .IMEM_WORDS  (IMEM_WORDS),
      .DMEM_WORDS  (DMEM_WORDS)
  ) dut_i (
      .clk_i    (clk_i),
      .rstn_i   (rstn_i),
      .addr_i   (addr_i),
      .data_o   (data_o),
      .decode_o (decode_w),
      .execute_o(execute_w),
      .commit_o (commit_w)
  );

  assign decode0_valid_o    = decode_w[0].valid;
  assign decode0_id_o       = decode_w[0].id;
  assign decode0_pc_o       = decode_w[0].pc;
  assign decode1_valid_o    = decode_w[1].valid;
  assign decode1_id_o       = decode_w[1].id;
  assign decode1_pc_o       = decode_w[1].pc;

  assign exec0_valid_o      = execute_w[0].valid;
  assign exec0_id_o         = execute_w[0].id;
  assign exec1_valid_o      = execute_w[1].valid;
  assign exec1_id_o         = execute_w[1].id;
  assign exec2_valid_o      = execute_w[2].valid;
  assign exec2_id_o         = execute_w[2].id;

  assign commit0_valid_o    = commit_w[0].valid;
  assign commit0_pc_o       = commit_w[0].pc;
  assign commit0_instr_o    = commit_w[0].instr;
  assign commit0_reg_addr_o = commit_w[0].reg_addr;
  assign commit0_reg_data_o = commit_w[0].reg_data;
  assign commit0_mem_addr_o = commit_w[0].mem_addr;
  assign commit0_mem_data_o = commit_w[0].mem_data;
  assign commit0_mem_wrt_o  = commit_w[0].mem_wrt;
  assign commit0_id_o       = commit_w[0].id;

  assign commit1_valid_o    = commit_w[1].valid;
  assign commit1_pc_o       = commit_w[1].pc;
  assign commit1_instr_o    = commit_w[1].instr;
  assign commit1_reg_addr_o = commit_w[1].reg_addr;
  assign commit1_reg_data_o = commit_w[1].reg_data;
  assign commit1_mem_addr_o = commit_w[1].mem_addr;
  assign commit1_mem_data_o = commit_w[1].mem_data;
  assign commit1_mem_wrt_o  = commit_w[1].mem_wrt;
  assign commit1_id_o       = commit_w[1].id;

endmodule
