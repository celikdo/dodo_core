`timescale 1ns / 1ps
// 2-wide Branch Predictor:
// - Pre-decoded direct JAL and conditional BRANCH targets (0 cold target misses)
// - Gshare direction predictor (8-bit speculative/architectural GHR XOR PC -> 256-entry 2-bit PHT)
// - 16-entry speculative + architectural Return Address Stack (RAS)
// - 32-entry direct-mapped BTB for indirect JALR targets
module branch_predictor
  import riscv_pkg::*;
(
    input  logic clk_i,
    input  logic rstn_i,
    input  logic flush_i,
    input  logic fetch_advance_i, // !stall_i && !flush_i && pc0_in_range

    // Fetch bundle lookup
    input  logic            pc0_valid_i,
    input  logic [XLEN-1:0] pc0_i,
    input  logic [XLEN-1:0] instr0_i,
    input  logic            pc1_valid_i,
    input  logic [XLEN-1:0] pc1_i,
    input  logic [XLEN-1:0] instr1_i,

    // Predictions for slot 0 and slot 1
    output logic                pred0_taken_o,
    output logic [XLEN-1:0]     pred0_target_o,
    output logic [BP_GHR_W-1:0] pred0_pht_idx_o,
    output logic                pred1_taken_o,
    output logic [XLEN-1:0]     pred1_target_o,
    output logic [BP_GHR_W-1:0] pred1_pht_idx_o,

    // Commit-time training (up to 2/cycle)
    input  bp_update_t upd0_i,
    input  bp_update_t upd1_i
);

  // ---------------------------------------------------------------------------
  // State: PHT, speculative/arch GHR, BTB, speculative/arch RAS
  // ---------------------------------------------------------------------------
  logic [1:0]          pht_q[BP_PHT_SIZE];
  logic [1:0]          pht_next[BP_PHT_SIZE];

  logic [BP_GHR_W-1:0] ghr_spec_q, ghr_spec_next;
  logic [BP_GHR_W-1:0] ghr_arch_q, ghr_arch_next;

  localparam int BTB_TAG_W = XLEN - BP_BTB_W - 2;
  typedef struct packed {
    logic                 valid;
    logic [BTB_TAG_W-1:0] tag;
    logic [XLEN-1:0]      target;
  } btb_entry_t;

  btb_entry_t btb_q[BP_BTB_SIZE];
  btb_entry_t btb_next[BP_BTB_SIZE];

  logic [XLEN-1:0]   ras_spec_q[BP_RAS_SIZE], ras_spec_next[BP_RAS_SIZE];
  logic [BP_RAS_W-1:0] ras_spec_sp_q, ras_spec_sp_next;
  logic [BP_RAS_W:0]   ras_spec_cnt_q, ras_spec_cnt_next;

  logic [XLEN-1:0]   ras_arch_q[BP_RAS_SIZE], ras_arch_next[BP_RAS_SIZE];
  logic [BP_RAS_W-1:0] ras_arch_sp_q, ras_arch_sp_next;
  logic [BP_RAS_W:0]   ras_arch_cnt_q, ras_arch_cnt_next;

  // ---------------------------------------------------------------------------
  // Helpers
  // ---------------------------------------------------------------------------
  function automatic logic is_link_reg(logic [4:0] r);
    return (r == 5'd1) || (r == 5'd5);
  endfunction

  function automatic logic [1:0] sat_update(logic [1:0] cnt, logic taken);
    if (taken) return (cnt == 2'b11) ? 2'b11 : (cnt + 2'b01);
    else       return (cnt == 2'b00) ? 2'b00 : (cnt - 2'b01);
  endfunction

  // ---------------------------------------------------------------------------
  // Pre-decode slot 0 and slot 1 control-flow instructions
  // ---------------------------------------------------------------------------
  logic [6:0] op0, op1;
  logic [2:0] f3_0, f3_1;
  logic [4:0] rd0, rs1_0, rd1, rs1_1;

  assign op0   = instr0_i[6:0];
  assign f3_0  = instr0_i[14:12];
  assign rd0   = instr0_i[11:7];
  assign rs1_0 = instr0_i[19:15];

  assign op1   = instr1_i[6:0];
  assign f3_1  = instr1_i[14:12];
  assign rd1   = instr1_i[11:7];
  assign rs1_1 = instr1_i[19:15];

  logic is_jal0, is_jalr0, is_br0;
  logic is_jal1, is_jalr1, is_br1;
  logic [XLEN-1:0] jal_tgt0, br_tgt0, jal_tgt1, br_tgt1;

  assign is_jal0  = pc0_valid_i && (op0 == OpcodeJal);
  assign is_jalr0 = pc0_valid_i && (op0 == OpcodeJalr) && (f3_0 == 3'b000);
  assign is_br0   = pc0_valid_i && (op0 == OpcodeBranch) && (f3_0 != 3'b010) && (f3_0 != 3'b011);

  assign jal_tgt0 = pc0_i + {{12{instr0_i[31]}}, instr0_i[19:12], instr0_i[20], instr0_i[30:21], 1'b0};
  assign br_tgt0  = pc0_i + {{20{instr0_i[31]}}, instr0_i[7], instr0_i[30:25], instr0_i[11:8], 1'b0};

  // RAS hint classification (RISC-V Unprivileged Spec section 2.5)
  logic slot0_ras_push, slot0_ras_pop;
  logic slot1_ras_push, slot1_ras_pop;

  assign slot0_ras_push = (is_jal0 && is_link_reg(rd0)) || (is_jalr0 && is_link_reg(rd0));
  assign slot0_ras_pop  = is_jalr0 && is_link_reg(rs1_0) && (!is_link_reg(rd0) || (rs1_0 != rd0));

  // BTB lookup for slot 0
  logic [BP_BTB_W-1:0]  btb_idx0;
  logic [BTB_TAG_W-1:0] btb_tag0;
  logic                 btb_hit0;
  logic [XLEN-1:0]      btb_tgt0;

  assign btb_idx0 = pc0_i[BP_BTB_W+1:2];
  assign btb_tag0 = pc0_i[XLEN-1:BP_BTB_W+2];
  assign btb_hit0 = btb_q[btb_idx0].valid && (btb_q[btb_idx0].tag == btb_tag0);
  assign btb_tgt0 = btb_q[btb_idx0].target;

  // Slot 0 Gshare prediction
  logic [BP_GHR_W-1:0] pht_idx0;
  logic                br_pred0;

  assign pht_idx0 = pc0_i[BP_GHR_W+1:2] ^ ghr_spec_q;
  assign br_pred0 = pht_q[pht_idx0][1];

  logic [XLEN-1:0] ras_top0;
  logic            ras_nonempty0;
  assign ras_top0      = ras_spec_q[ras_spec_sp_q - BP_RAS_W'(1)];
  assign ras_nonempty0 = (ras_spec_cnt_q != '0);

  always_comb begin
    pred0_taken_o   = 1'b0;
    pred0_target_o  = pc0_i + 32'd4;
    pred0_pht_idx_o = pht_idx0;

    if (is_jal0) begin
      pred0_taken_o  = 1'b1;
      pred0_target_o = jal_tgt0;
    end else if (is_br0) begin
      pred0_taken_o  = br_pred0;
      pred0_target_o = br_pred0 ? br_tgt0 : (pc0_i + 32'd4);
    end else if (is_jalr0) begin
      if (slot0_ras_pop && ras_nonempty0) begin
        pred0_taken_o  = 1'b1;
        pred0_target_o = ras_top0;
      end else if (btb_hit0) begin
        pred0_taken_o  = 1'b1;
        pred0_target_o = btb_tgt0;
      end
    end
  end

  // ---------------------------------------------------------------------------
  // Slot 1 lookup (only active if pc1_valid_i && !pred0_taken_o)
  // ---------------------------------------------------------------------------
  logic slot1_active;
  assign slot1_active = pc1_valid_i && !pred0_taken_o;

  assign is_jal1  = slot1_active && (op1 == OpcodeJal);
  assign is_jalr1 = slot1_active && (op1 == OpcodeJalr) && (f3_1 == 3'b000);
  assign is_br1   = slot1_active && (op1 == OpcodeBranch) && (f3_1 != 3'b010) && (f3_1 != 3'b011);

  assign jal_tgt1 = pc1_i + {{12{instr1_i[31]}}, instr1_i[19:12], instr1_i[20], instr1_i[30:21], 1'b0};
  assign br_tgt1  = pc1_i + {{20{instr1_i[31]}}, instr1_i[7], instr1_i[30:25], instr1_i[11:8], 1'b0};

  assign slot1_ras_push = (is_jal1 && is_link_reg(rd1)) || (is_jalr1 && is_link_reg(rd1));
  assign slot1_ras_pop  = is_jalr1 && is_link_reg(rs1_1) && (!is_link_reg(rd1) || (rs1_1 != rd1));

  // If slot 0 was a not-taken branch, slot 1 sees the updated GHR with 0 shifted in
  logic [BP_GHR_W-1:0] ghr_mid;
  logic [BP_GHR_W-1:0] pht_idx1;
  logic                br_pred1;

  assign ghr_mid  = is_br0 ? {ghr_spec_q[BP_GHR_W-2:0], 1'b0} : ghr_spec_q;
  assign pht_idx1 = pc1_i[BP_GHR_W+1:2] ^ ghr_mid;
  assign br_pred1 = pht_q[pht_idx1][1];

  // BTB lookup for slot 1
  logic [BP_BTB_W-1:0]  btb_idx1;
  logic [BTB_TAG_W-1:0] btb_tag1;
  logic                 btb_hit1;
  logic [XLEN-1:0]      btb_tgt1;

  assign btb_idx1 = pc1_i[BP_BTB_W+1:2];
  assign btb_tag1 = pc1_i[XLEN-1:BP_BTB_W+2];
  assign btb_hit1 = btb_q[btb_idx1].valid && (btb_q[btb_idx1].tag == btb_tag1);
  assign btb_tgt1 = btb_q[btb_idx1].target;

  // Slot 1 sees RAS state (note: if slot 0 had a taken call/ret, slot1_active is 0;
  // only a non-taken JALR call on BTB-miss could push before slot 1)
  logic [XLEN-1:0] ras_top1;
  logic            ras_nonempty1;
  assign ras_top1      = slot0_ras_push ? (pc0_i + 32'd4) : ras_top0;
  assign ras_nonempty1 = slot0_ras_push || ras_nonempty0;

  always_comb begin
    pred1_taken_o   = 1'b0;
    pred1_target_o  = pc1_i + 32'd4;
    pred1_pht_idx_o = pht_idx1;

    if (is_jal1) begin
      pred1_taken_o  = 1'b1;
      pred1_target_o = jal_tgt1;
    end else if (is_br1) begin
      pred1_taken_o  = br_pred1;
      pred1_target_o = br_pred1 ? br_tgt1 : (pc1_i + 32'd4);
    end else if (is_jalr1) begin
      if (slot1_ras_pop && ras_nonempty1) begin
        pred1_taken_o  = 1'b1;
        pred1_target_o = ras_top1;
      end else if (btb_hit1) begin
        pred1_taken_o  = 1'b1;
        pred1_target_o = btb_tgt1;
      end
    end
  end

  // ---------------------------------------------------------------------------
  // Commit-time training (PHT, BTB, arch GHR, arch RAS) & Speculative updates
  // ---------------------------------------------------------------------------
  always_comb begin
    logic u0_push, u0_pop, u1_push, u1_pop;

    pht_next          = pht_q;
    btb_next          = btb_q;
    ghr_arch_next     = ghr_arch_q;
    ras_arch_next     = ras_arch_q;
    ras_arch_sp_next  = ras_arch_sp_q;
    ras_arch_cnt_next = ras_arch_cnt_q;

    // --- Commit slot 0 training ---
    if (upd0_i.valid) begin
      if (upd0_i.is_branch) begin
        pht_next[upd0_i.pred_pht_idx] = sat_update(pht_next[upd0_i.pred_pht_idx], upd0_i.actual_taken);
        ghr_arch_next                 = {ghr_arch_next[BP_GHR_W-2:0], upd0_i.actual_taken};
      end
      if (upd0_i.is_jump && (upd0_i.op == JALR)) begin
        btb_next[upd0_i.pc[BP_BTB_W+1:2]] = '{
          valid:  1'b1,
          tag:    upd0_i.pc[XLEN-1:BP_BTB_W+2],
          target: upd0_i.actual_target
        };
      end

      u0_push = upd0_i.is_jump && is_link_reg(upd0_i.rd_idx);
      u0_pop  = upd0_i.is_jump && (upd0_i.op == JALR) && is_link_reg(upd0_i.rs1_idx) &&
                (!is_link_reg(upd0_i.rd_idx) || (upd0_i.rs1_idx != upd0_i.rd_idx));

      if (u0_pop && (ras_arch_cnt_next != '0)) begin
        ras_arch_sp_next  = ras_arch_sp_next - BP_RAS_W'(1);
        ras_arch_cnt_next = ras_arch_cnt_next - (BP_RAS_W+1)'(1);
      end
      if (u0_push) begin
        ras_arch_next[ras_arch_sp_next] = upd0_i.pc + 32'd4;
        ras_arch_sp_next                = ras_arch_sp_next + BP_RAS_W'(1);
        if (ras_arch_cnt_next < (BP_RAS_W+1)'(BP_RAS_SIZE)) begin
          ras_arch_cnt_next = ras_arch_cnt_next + (BP_RAS_W+1)'(1);
        end
      end
    end else begin
      u0_push = 1'b0;
      u0_pop  = 1'b0;
    end

    // --- Commit slot 1 training ---
    if (upd1_i.valid) begin
      if (upd1_i.is_branch) begin
        pht_next[upd1_i.pred_pht_idx] = sat_update(pht_next[upd1_i.pred_pht_idx], upd1_i.actual_taken);
        ghr_arch_next                 = {ghr_arch_next[BP_GHR_W-2:0], upd1_i.actual_taken};
      end
      if (upd1_i.is_jump && (upd1_i.op == JALR)) begin
        btb_next[upd1_i.pc[BP_BTB_W+1:2]] = '{
          valid:  1'b1,
          tag:    upd1_i.pc[XLEN-1:BP_BTB_W+2],
          target: upd1_i.actual_target
        };
      end

      u1_push = upd1_i.is_jump && is_link_reg(upd1_i.rd_idx);
      u1_pop  = upd1_i.is_jump && (upd1_i.op == JALR) && is_link_reg(upd1_i.rs1_idx) &&
                (!is_link_reg(upd1_i.rd_idx) || (upd1_i.rs1_idx != upd1_i.rd_idx));

      if (u1_pop && (ras_arch_cnt_next != '0)) begin
        ras_arch_sp_next  = ras_arch_sp_next - BP_RAS_W'(1);
        ras_arch_cnt_next = ras_arch_cnt_next - (BP_RAS_W+1)'(1);
      end
      if (u1_push) begin
        ras_arch_next[ras_arch_sp_next] = upd1_i.pc + 32'd4;
        ras_arch_sp_next                = ras_arch_sp_next + BP_RAS_W'(1);
        if (ras_arch_cnt_next < (BP_RAS_W+1)'(BP_RAS_SIZE)) begin
          ras_arch_cnt_next = ras_arch_cnt_next + (BP_RAS_W+1)'(1);
        end
      end
    end else begin
      u1_push = 1'b0;
      u1_pop  = 1'b0;
    end

    // --- Speculative GHR & RAS update (or exact arch restore on flush) ---
    ghr_spec_next     = ghr_spec_q;
    ras_spec_next     = ras_spec_q;
    ras_spec_sp_next  = ras_spec_sp_q;
    ras_spec_cnt_next = ras_spec_cnt_q;

    if (flush_i) begin
      ghr_spec_next     = ghr_arch_next;
      ras_spec_next     = ras_arch_next;
      ras_spec_sp_next  = ras_arch_sp_next;
      ras_spec_cnt_next = ras_arch_cnt_next;
    end else if (fetch_advance_i) begin
      // Update speculative GHR
      if (pred0_taken_o) begin
        if (is_br0) ghr_spec_next = {ghr_spec_q[BP_GHR_W-2:0], 1'b1};
      end else begin
        ghr_spec_next = is_br1 ? {ghr_mid[BP_GHR_W-2:0], br_pred1} : ghr_mid;
      end

      // Update speculative RAS for slot 0
      if (slot0_ras_pop && (ras_spec_cnt_next != '0)) begin
        ras_spec_sp_next  = ras_spec_sp_next - BP_RAS_W'(1);
        ras_spec_cnt_next = ras_spec_cnt_next - (BP_RAS_W+1)'(1);
      end
      if (slot0_ras_push) begin
        ras_spec_next[ras_spec_sp_next] = pc0_i + 32'd4;
        ras_spec_sp_next                = ras_spec_sp_next + BP_RAS_W'(1);
        if (ras_spec_cnt_next < (BP_RAS_W+1)'(BP_RAS_SIZE)) begin
          ras_spec_cnt_next = ras_spec_cnt_next + (BP_RAS_W+1)'(1);
        end
      end

      // Update speculative RAS for slot 1 (only if slot1_active)
      if (slot1_active) begin
        if (slot1_ras_pop && (ras_spec_cnt_next != '0)) begin
          ras_spec_sp_next  = ras_spec_sp_next - BP_RAS_W'(1);
          ras_spec_cnt_next = ras_spec_cnt_next - (BP_RAS_W+1)'(1);
        end
        if (slot1_ras_push) begin
          ras_spec_next[ras_spec_sp_next] = pc1_i + 32'd4;
          ras_spec_sp_next                = ras_spec_sp_next + BP_RAS_W'(1);
          if (ras_spec_cnt_next < (BP_RAS_W+1)'(BP_RAS_SIZE)) begin
            ras_spec_cnt_next = ras_spec_cnt_next + (BP_RAS_W+1)'(1);
          end
        end
      end
    end
  end

  always_ff @(posedge clk_i) begin
    if (!rstn_i) begin
      pht_q          <= '{default: 2'b01}; // weakly not-taken
      btb_q          <= '{default: '0};
      ras_spec_q     <= '{default: '0};
      ras_arch_q     <= '{default: '0};
      ghr_spec_q     <= '0;
      ghr_arch_q     <= '0;
      ras_spec_sp_q  <= '0;
      ras_spec_cnt_q <= '0;
      ras_arch_sp_q  <= '0;
      ras_arch_cnt_q <= '0;
    end else begin
      pht_q          <= pht_next;
      btb_q          <= btb_next;
      ghr_spec_q     <= ghr_spec_next;
      ghr_arch_q     <= ghr_arch_next;
      ras_spec_q     <= ras_spec_next;
      ras_spec_sp_q  <= ras_spec_sp_next;
      ras_spec_cnt_q <= ras_spec_cnt_next;
      ras_arch_q     <= ras_arch_next;
      ras_arch_sp_q  <= ras_arch_sp_next;
      ras_arch_cnt_q <= ras_arch_cnt_next;
    end
  end

endmodule
