`timescale 1ns / 1ps
// Execution unit C: Decoupled Load-Store Unit (AGU + Split Load Queue +
// Post-Commit Draining Store Queue with Byte-Level Store-to-Load Forwarding)
module lsu
  import riscv_pkg::*;
#(
    parameter DMemInitFile = "dmem.mem",
    parameter int DMEM_WORDS = 2048
) (
    input  logic        clk_i,
    input  logic        rstn_i,
    input  logic        flush_i,

    // In-order allocation from rename/dispatch (up to 2/cycle)
    input  lsq_alloc_t            lq_alloc0_i,
    input  lsq_alloc_t            lq_alloc1_i,
    input  lsq_alloc_t            sq_alloc0_i,
    input  lsq_alloc_t            sq_alloc1_i,
    output logic [LQ_IDX_W:0]     lq_free_count_o,
    output logic [SQ_IDX_W:0]     sq_free_count_o,
    output logic [LQ_IDX_W-1:0]   lq_tail_o,
    output logic [SQ_IDX_W-1:0]   sq_tail_o,

    // Stage 1: AGU dispatch from IQ_C (out-of-order)
    input  logic        dispatch_valid_i,
    input  iq_entry_t   dispatch_data_i,

    // ROB commit notifications (up to 2/cycle, supports 2 store commits/cycle)
    input  logic        commit0_is_load_i,
    input  logic        commit0_is_store_i,
    input  logic        commit1_is_load_i,
    input  logic        commit1_is_store_i,

    // Completion outputs
    output lsu_cdb_t    cdb_o,
    output store_done_t st_done_o,
    output execute_t    execute_o,

    // External DMEM read port (coherent with committed-undrained stores)
    input  logic [XLEN-1:0] addr_i,
    output logic [XLEN-1:0] data_o
);

  localparam int DMEM_ADDR_W = $clog2(DMEM_WORDS);

  logic [XLEN-1:0] data_mem[0:DMEM_WORDS-1];
  initial begin
    $readmemh(DMemInitFile, data_mem, 0, DMEM_WORDS-1);
  end

  // ---------------------------------------------------------------------------
  // Load Queue (LQ) & Store Queue (SQ) state
  // ---------------------------------------------------------------------------
  typedef struct packed {
    logic                 valid;
    logic                 addr_valid;
    logic                 issued;
    logic [ROB_IDX_W-1:0] rob_tag;
    logic [SQ_IDX_W:0]    sq_tail_snap; // wrap-bit snapshot of older SQ boundary
    logic [XLEN-1:0]      addr;
    operation_e           op;
    logic [31:0]          id;
  } lq_entry_t;

  typedef struct packed {
    logic                 valid;
    logic                 executed;     // addr, wdata, byte_mask populated by AGU
    logic [ROB_IDX_W-1:0] rob_tag;
    logic [XLEN-1:0]      addr;
    logic [XLEN-1:0]      wdata;        // byte-lane aligned write data
    logic [3:0]           byte_mask;
    operation_e           op;
    logic [31:0]          id;
  } sq_entry_t;

  lq_entry_t lq_q[LQ_DEPTH];
  lq_entry_t lq_next[LQ_DEPTH];
  logic [LQ_IDX_W:0] lq_head_q, lq_head_next;
  logic [LQ_IDX_W:0] lq_tail_q, lq_tail_next;

  sq_entry_t sq_q[SQ_DEPTH];
  sq_entry_t sq_next[SQ_DEPTH];
  // Invariant: sq_drain_q <= sq_commit_q <= sq_tail_q (mod 2*SQ_DEPTH)
  // [sq_drain_q, sq_commit_q)  : committed stores draining to data_mem (survive flush)
  // [sq_commit_q, sq_tail_q)   : speculative uncommitted stores (squashed on flush)
  logic [SQ_IDX_W:0] sq_drain_q,  sq_drain_next;
  logic [SQ_IDX_W:0] sq_commit_q, sq_commit_next;
  logic [SQ_IDX_W:0] sq_tail_q,   sq_tail_next;

  logic [LQ_IDX_W:0] lq_used;
  logic [SQ_IDX_W:0] sq_used;

  assign lq_used         = lq_tail_q - lq_head_q;
  assign sq_used         = sq_tail_q - sq_drain_q;
  assign lq_free_count_o = (LQ_IDX_W+1)'(LQ_DEPTH) - lq_used;
  assign sq_free_count_o = (SQ_IDX_W+1)'(SQ_DEPTH) - sq_used;
  assign lq_tail_o       = lq_tail_q[LQ_IDX_W-1:0];
  assign sq_tail_o       = sq_tail_q[SQ_IDX_W-1:0];

  // ---------------------------------------------------------------------------
  // Stage 1: AGU (computes address; populates LQ or SQ; completes stores to ROB)
  // ---------------------------------------------------------------------------
  logic [XLEN-1:0]     agu_addr;
  logic                agu_is_store;
  logic [LQ_IDX_W-1:0] agu_lsq_idx;
  logic [3:0]          agu_byte_mask;
  logic [XLEN-1:0]     agu_wdata;

  assign agu_addr     = dispatch_data_i.src1.val + dispatch_data_i.dinstr.imm;
  assign agu_is_store = dispatch_data_i.dinstr.is_store;
  assign agu_lsq_idx  = dispatch_data_i.lsq_idx;

  always_comb begin
    agu_byte_mask = 4'b0000;
    agu_wdata     = '0;
    case (dispatch_data_i.dinstr.op)
      SW: begin
        agu_byte_mask = 4'b1111;
        agu_wdata     = dispatch_data_i.src2.val;
      end
      SH: begin
        if (agu_addr[1]) begin
          agu_byte_mask = 4'b1100;
          agu_wdata     = {dispatch_data_i.src2.val[15:0], 16'b0};
        end else begin
          agu_byte_mask = 4'b0011;
          agu_wdata     = {16'b0, dispatch_data_i.src2.val[15:0]};
        end
      end
      SB: begin
        case (agu_addr[1:0])
          2'b00: begin
            agu_byte_mask = 4'b0001;
            agu_wdata     = {24'b0, dispatch_data_i.src2.val[7:0]};
          end
          2'b01: begin
            agu_byte_mask = 4'b0010;
            agu_wdata     = {16'b0, dispatch_data_i.src2.val[7:0], 8'b0};
          end
          2'b10: begin
            agu_byte_mask = 4'b0100;
            agu_wdata     = {8'b0, dispatch_data_i.src2.val[7:0], 16'b0};
          end
          2'b11: begin
            agu_byte_mask = 4'b1000;
            agu_wdata     = {dispatch_data_i.src2.val[7:0], 24'b0};
          end
        endcase
      end
      default: ;
    endcase
  end

  // Store finishes in Stage 1 (AGU): marks ROB done with raw rs2 value for commit_o
  assign st_done_o.valid    = dispatch_valid_i && agu_is_store && !flush_i;
  assign st_done_o.tag      = dispatch_data_i.rob_tag;
  assign st_done_o.mem_addr = agu_addr;
  assign st_done_o.mem_data = dispatch_data_i.src2.val;

  // Every load and store passes through AGU exactly once (1/cycle)
  assign execute_o.valid = dispatch_valid_i && !flush_i;
  assign execute_o.id    = dispatch_data_i.dinstr.id;

  // ---------------------------------------------------------------------------
  // Stage 2: Load Selection (oldest ready LQ entry) + DMEM Read + Byte-Level STLF
  // ---------------------------------------------------------------------------
  logic                ld_issue_valid;
  logic [LQ_IDX_W-1:0] ld_issue_idx;
  lq_entry_t           ld_issue_entry;
  logic [SQ_IDX_W:0]   ld_issue_older_cnt;

  always_comb begin
    logic [LQ_IDX_W-1:0] lidx;
    logic [SQ_IDX_W-1:0] sidx;
    logic [SQ_IDX_W:0]   older_cnt;
    logic                older_ready;

    ld_issue_valid     = 1'b0;
    ld_issue_idx       = '0;
    ld_issue_entry     = '0;
    ld_issue_older_cnt = '0;
    lidx               = '0;
    sidx               = '0;
    older_cnt          = '0;
    older_ready        = 1'b1;

    for (int k = 0; k < LQ_DEPTH; k++) begin
      if ((LQ_IDX_W+1)'(k) < lq_used) begin
        lidx = lq_head_q[LQ_IDX_W-1:0] + LQ_IDX_W'(k);
        if (lq_q[lidx].valid && lq_q[lidx].addr_valid && !lq_q[lidx].issued) begin
          older_cnt   = lq_q[lidx].sq_tail_snap - sq_drain_q;
          older_ready = 1'b1;
          for (int s = 0; s < SQ_DEPTH; s++) begin
            if ((SQ_IDX_W+1)'(s) < older_cnt) begin
              sidx = sq_drain_q[SQ_IDX_W-1:0] + SQ_IDX_W'(s);
              if (!sq_q[sidx].executed) older_ready = 1'b0;
            end
          end
          if (older_ready && !ld_issue_valid) begin
            ld_issue_valid     = 1'b1;
            ld_issue_idx       = lidx;
            ld_issue_entry     = lq_q[lidx];
            ld_issue_older_cnt = older_cnt;
          end
        end
      end
    end
  end

  // Byte-level Store-to-Load Forwarding (oldest -> youngest across [sq_drain_q, sq_tail_snap))
  logic [XLEN-1:0] merged_word;
  always_comb begin
    logic [SQ_IDX_W-1:0] sidx;
    sidx        = '0;
    merged_word = data_mem[ld_issue_entry.addr[DMEM_ADDR_W+1:2]];

    for (int s = 0; s < SQ_DEPTH; s++) begin
      if ((SQ_IDX_W+1)'(s) < ld_issue_older_cnt) begin
        sidx = sq_drain_q[SQ_IDX_W-1:0] + SQ_IDX_W'(s);
        if (sq_q[sidx].addr[DMEM_ADDR_W+1:2] == ld_issue_entry.addr[DMEM_ADDR_W+1:2]) begin
          for (int b = 0; b < 4; b++) begin
            if (sq_q[sidx].byte_mask[b]) begin
              merged_word[b*8 +: 8] = sq_q[sidx].wdata[b*8 +: 8];
            end
          end
        end
      end
    end
  end

  logic [XLEN-1:0] load_data;
  always_comb begin
    load_data = merged_word;
    case (ld_issue_entry.op)
      LH:  load_data = ld_issue_entry.addr[1] ? {{16{merged_word[31]}}, merged_word[31:16]}
                                              : {{16{merged_word[15]}}, merged_word[15:0]};
      LHU: load_data = ld_issue_entry.addr[1] ? {16'b0, merged_word[31:16]}
                                              : {16'b0, merged_word[15:0]};
      LB: begin
        case (ld_issue_entry.addr[1:0])
          2'b00: load_data = {{24{merged_word[7]}},  merged_word[7:0]};
          2'b01: load_data = {{24{merged_word[15]}}, merged_word[15:8]};
          2'b10: load_data = {{24{merged_word[23]}}, merged_word[23:16]};
          2'b11: load_data = {{24{merged_word[31]}}, merged_word[31:24]};
        endcase
      end
      LBU: begin
        case (ld_issue_entry.addr[1:0])
          2'b00: load_data = {24'b0, merged_word[7:0]};
          2'b01: load_data = {24'b0, merged_word[15:8]};
          2'b10: load_data = {24'b0, merged_word[23:16]};
          2'b11: load_data = {24'b0, merged_word[31:24]};
        endcase
      end
      default: load_data = merged_word; // LW
    endcase
  end

  assign cdb_o.cdb.valid        = ld_issue_valid && !flush_i;
  assign cdb_o.cdb.tag          = ld_issue_entry.rob_tag;
  assign cdb_o.cdb.value        = load_data;
  assign cdb_o.cdb.redirect     = 1'b0;
  assign cdb_o.cdb.redirect_pc  = '0;
  assign cdb_o.cdb.actual_taken = 1'b0;
  assign cdb_o.mem_addr        = ld_issue_entry.addr;
  assign cdb_o.mem_data        = load_data;

  // ---------------------------------------------------------------------------
  // Stage 3: Post-Commit Store Drain (1 committed store/cycle -> data_mem)
  // ---------------------------------------------------------------------------
  logic                sq_drain_valid;
  logic [SQ_IDX_W-1:0] sq_drain_idx;
  sq_entry_t           sq_drain_entry;

  assign sq_drain_valid = (sq_drain_q != sq_commit_q);
  assign sq_drain_idx   = sq_drain_q[SQ_IDX_W-1:0];
  assign sq_drain_entry = sq_q[sq_drain_idx];

  always_ff @(posedge clk_i) begin
    if (rstn_i && sq_drain_valid) begin
      for (int b = 0; b < 4; b++) begin
        if (sq_drain_entry.byte_mask[b]) begin
          data_mem[sq_drain_entry.addr[DMEM_ADDR_W+1:2]][b*8 +: 8] <= sq_drain_entry.wdata[b*8 +: 8];
        end
      end
    end
  end

  // External DMEM read port: overlay committed-undrained stores [sq_drain_q, sq_commit_q)
  logic [SQ_IDX_W:0] commit_undrained_cnt;
  assign commit_undrained_cnt = sq_commit_q - sq_drain_q;

  always_comb begin
    logic [SQ_IDX_W-1:0] sidx;
    sidx   = '0;
    data_o = data_mem[addr_i[DMEM_ADDR_W+1:2]];
    for (int s = 0; s < SQ_DEPTH; s++) begin
      if ((SQ_IDX_W+1)'(s) < commit_undrained_cnt) begin
        sidx = sq_drain_q[SQ_IDX_W-1:0] + SQ_IDX_W'(s);
        if (sq_q[sidx].addr[DMEM_ADDR_W+1:2] == addr_i[DMEM_ADDR_W+1:2]) begin
          for (int b = 0; b < 4; b++) begin
            if (sq_q[sidx].byte_mask[b]) begin
              data_o[b*8 +: 8] = sq_q[sidx].wdata[b*8 +: 8];
            end
          end
        end
      end
    end
  end

  // ---------------------------------------------------------------------------
  // LQ & SQ next-state updates
  // ---------------------------------------------------------------------------
  logic [1:0] n_ld_commit, n_st_commit;
  logic [1:0] n_ld_alloc,  n_st_alloc;

  assign n_ld_commit = {1'b0, commit0_is_load_i}  + {1'b0, commit1_is_load_i};
  assign n_st_commit = {1'b0, commit0_is_store_i} + {1'b0, commit1_is_store_i};
  assign n_ld_alloc  = {1'b0, lq_alloc0_i.valid}  + {1'b0, lq_alloc1_i.valid};
  assign n_st_alloc  = {1'b0, sq_alloc0_i.valid}  + {1'b0, sq_alloc1_i.valid};

  always_comb begin
    logic [LQ_IDX_W-1:0] lq_a0_idx, lq_a1_idx;
    logic [SQ_IDX_W-1:0] sq_a0_idx, sq_a1_idx;
    logic [SQ_IDX_W:0]   squash_cnt;
    logic [SQ_IDX_W-1:0] sidx;

    lq_next        = lq_q;
    sq_next        = sq_q;
    lq_head_next   = lq_head_q + (LQ_IDX_W+1)'(n_ld_commit);
    lq_tail_next   = lq_tail_q;
    sq_drain_next  = sq_drain_valid ? (sq_drain_q + (SQ_IDX_W+1)'(1)) : sq_drain_q;
    sq_commit_next = sq_commit_q + (SQ_IDX_W+1)'(n_st_commit);
    sq_tail_next   = sq_tail_q;

    lq_a0_idx      = lq_tail_q[LQ_IDX_W-1:0];
    lq_a1_idx      = lq_alloc0_i.valid ? (lq_tail_q[LQ_IDX_W-1:0] + LQ_IDX_W'(1))
                                       :  lq_tail_q[LQ_IDX_W-1:0];
    sq_a0_idx      = sq_tail_q[SQ_IDX_W-1:0];
    sq_a1_idx      = sq_alloc0_i.valid ? (sq_tail_q[SQ_IDX_W-1:0] + SQ_IDX_W'(1))
                                       :  sq_tail_q[SQ_IDX_W-1:0];
    squash_cnt     = '0;
    sidx           = '0;

    // 1. Stage 1 AGU writes
    if (dispatch_valid_i && !flush_i) begin
      if (agu_is_store) begin
        sq_next[agu_lsq_idx].executed  = 1'b1;
        sq_next[agu_lsq_idx].addr      = agu_addr;
        sq_next[agu_lsq_idx].wdata     = agu_wdata;
        sq_next[agu_lsq_idx].byte_mask = agu_byte_mask;
      end else begin
        lq_next[agu_lsq_idx].addr       = agu_addr;
        lq_next[agu_lsq_idx].addr_valid = 1'b1;
      end
    end

    // 2. Stage 2 Load completion mark
    if (ld_issue_valid && !flush_i) begin
      lq_next[ld_issue_idx].issued = 1'b1;
    end

    // 3. Stage 3 Store drain clear
    if (sq_drain_valid) begin
      sq_next[sq_drain_idx].valid    = 1'b0;
      sq_next[sq_drain_idx].executed = 1'b0;
    end

    // 4. Load commit pop
    if (n_ld_commit >= 2'd1) begin
      lq_next[lq_head_q[LQ_IDX_W-1:0]].valid = 1'b0;
    end
    if (n_ld_commit == 2'd2) begin
      lq_next[lq_head_q[LQ_IDX_W-1:0] + LQ_IDX_W'(1)].valid = 1'b0;
    end

    // 5. Flush vs. Allocation
    if (flush_i) begin
      // Squash all uncommitted loads
      for (int i = 0; i < LQ_DEPTH; i++) begin
        lq_next[i].valid      = 1'b0;
        lq_next[i].addr_valid = 1'b0;
        lq_next[i].issued     = 1'b0;
      end
      lq_tail_next = lq_head_next;

      // Squash only uncommitted stores [sq_commit_next, sq_tail_q); keep committed-undrained stores!
      squash_cnt = sq_tail_q - sq_commit_next;
      for (int s = 0; s < SQ_DEPTH; s++) begin
        if ((SQ_IDX_W+1)'(s) < squash_cnt) begin
          sidx                    = sq_commit_next[SQ_IDX_W-1:0] + SQ_IDX_W'(s);
          sq_next[sidx].valid     = 1'b0;
          sq_next[sidx].executed  = 1'b0;
        end
      end
      sq_tail_next = sq_commit_next;
    end else begin
      // Allocate new loads into LQ
      if (lq_alloc0_i.valid) begin
        lq_next[lq_a0_idx] = '{
          valid:        1'b1,
          addr_valid:   1'b0,
          issued:       1'b0,
          rob_tag:      lq_alloc0_i.rob_tag,
          sq_tail_snap: sq_tail_q,
          addr:         '0,
          op:           lq_alloc0_i.op,
          id:           lq_alloc0_i.id
        };
      end
      if (lq_alloc1_i.valid) begin
        lq_next[lq_a1_idx] = '{
          valid:        1'b1,
          addr_valid:   1'b0,
          issued:       1'b0,
          rob_tag:      lq_alloc1_i.rob_tag,
          sq_tail_snap: sq_alloc0_i.valid ? (sq_tail_q + (SQ_IDX_W+1)'(1)) : sq_tail_q,
          addr:         '0,
          op:           lq_alloc1_i.op,
          id:           lq_alloc1_i.id
        };
      end
      lq_tail_next = lq_tail_q + (LQ_IDX_W+1)'(n_ld_alloc);

      // Allocate new stores into SQ
      if (sq_alloc0_i.valid) begin
        sq_next[sq_a0_idx] = '{
          valid:     1'b1,
          executed:  1'b0,
          rob_tag:   sq_alloc0_i.rob_tag,
          addr:      '0,
          wdata:     '0,
          byte_mask: 4'b0000,
          op:        sq_alloc0_i.op,
          id:        sq_alloc0_i.id
        };
      end
      if (sq_alloc1_i.valid) begin
        sq_next[sq_a1_idx] = '{
          valid:     1'b1,
          executed:  1'b0,
          rob_tag:   sq_alloc1_i.rob_tag,
          addr:      '0,
          wdata:     '0,
          byte_mask: 4'b0000,
          op:        sq_alloc1_i.op,
          id:        sq_alloc1_i.id
        };
      end
      sq_tail_next = sq_tail_q + (SQ_IDX_W+1)'(n_st_alloc);
    end
  end

  always_ff @(posedge clk_i) begin
    if (!rstn_i) begin
      for (int i = 0; i < LQ_DEPTH; i++) lq_q[i] <= '0;
      for (int i = 0; i < SQ_DEPTH; i++) sq_q[i] <= '0;
      lq_head_q   <= '0;
      lq_tail_q   <= '0;
      sq_drain_q  <= '0;
      sq_commit_q <= '0;
      sq_tail_q   <= '0;
    end else begin
      lq_q        <= lq_next;
      sq_q        <= sq_next;
      lq_head_q   <= lq_head_next;
      lq_tail_q   <= lq_tail_next;
      sq_drain_q  <= sq_drain_next;
      sq_commit_q <= sq_commit_next;
      sq_tail_q   <= sq_tail_next;
    end
  end

endmodule
