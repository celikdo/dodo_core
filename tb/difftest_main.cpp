#include "Vtb_top.h"
#include "rv32i_isa.hpp"
#include "verilated.h"
#include "verilated_vcd_c.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <unordered_set>
#include <vector>

using namespace rv32i;

// -----------------------------------------------------------------------------
// Helpers to read/write 2048-word hex .mem files for $readmemh
// -----------------------------------------------------------------------------
static bool write_mem_file(const std::string& path, const std::array<uint32_t, MEM_WORDS>& mem) {
    std::ofstream ofs(path);
    if (!ofs) return false;
    for (size_t i = 0; i < MEM_WORDS; i++) {
        ofs << std::hex << std::setw(8) << std::setfill('0') << mem[i] << "\n";
    }
    return ofs.good();
}

static bool read_mem_file(const std::string& path, std::array<uint32_t, MEM_WORDS>& mem) {
    mem.fill(0);
    std::ifstream ifs(path);
    if (!ifs) return false;
    std::string line;
    size_t idx = 0;
    while (std::getline(ifs, line) && idx < MEM_WORDS) {
        // Strip comments/whitespace
        auto pos = line.find("//");
        if (pos != std::string::npos) line = line.substr(0, pos);
        std::istringstream iss(line);
        std::string tok;
        if (!(iss >> tok)) continue;
        if (tok[0] == '@') {
            idx = std::stoul(tok.substr(1), nullptr, 16);
            continue;
        }
        mem[idx++] = static_cast<uint32_t>(std::stoul(tok, nullptr, 16));
    }
    return true;
}

// -----------------------------------------------------------------------------
// Core Difftest Runner
// -----------------------------------------------------------------------------
struct RunConfig {
    std::string name;
    int         max_cycles       = 20000;
    int         watchdog_cycles  = 100;
    int         post_drain_cycles = 32;
    bool        verbose          = false;
    std::string vcd_path;
};

struct RunStats {
    bool     passed         = false;
    uint64_t cycles         = 0;
    uint64_t commits        = 0;
    bool     has_kernel     = false;
    uint64_t kernel_cycles  = 0;
    uint64_t kernel_commits = 0;
    uint64_t k_cyc_0c       = 0;
    uint64_t k_cyc_1c       = 0;
    uint64_t k_cyc_2c       = 0;
    std::string error;
};

static RunStats run_difftest(const std::array<uint32_t, MEM_WORDS>& imem,
                             const std::array<uint32_t, MEM_WORDS>& dmem_init,
                             const RunConfig& cfg) {
    RunStats stats{};

    // Write imem.mem / dmem.mem in CWD before DUT construction ($readmemh)
    if (!write_mem_file("imem.mem", imem) || !write_mem_file("dmem.mem", dmem_init)) {
        stats.error = "Failed to write imem.mem or dmem.mem";
        return stats;
    }

    // Pre-compute full expected commit trace from Golden RV32I ISS
    GoldenRV32I golden;
    golden.reset(imem, dmem_init);
    std::vector<CommitRecord> expected;
    const size_t max_expected = static_cast<size_t>(cfg.max_cycles) * 2;
    {
        CommitRecord rec;
        while (expected.size() < max_expected && golden.step(rec)) {
            expected.push_back(rec);
        }
        if (expected.size() >= max_expected) {
            stats.error = "Golden model hit max instruction limit (infinite loop?)";
            return stats;
        }
    }

    auto dut = std::make_unique<Vtb_top>();
    std::unique_ptr<VerilatedVcdC> tfp;
    vluint64_t sim_time = 0;

    if (!cfg.vcd_path.empty()) {
        Verilated::traceEverOn(true);
        tfp = std::make_unique<VerilatedVcdC>();
        dut->trace(tfp.get(), 99);
        tfp->open(cfg.vcd_path.c_str());
    }

    auto dump_wave = [&]() {
        if (tfp) tfp->dump(sim_time++);
    };

    // Reset sequence (hold rstn_i = 0 for 3 cycles; verify decode/commit stay 0)
    dut->clk_i  = 0;
    dut->rstn_i = 0;
    dut->addr_i = 0;
    dut->eval();
    dump_wave();

    for (int i = 0; i < 3; i++) {
        dut->clk_i = 1;
        dut->eval();
        dump_wave();
        dut->clk_i = 0;
        dut->eval();
        dump_wave();
        if (dut->decode0_valid_o || dut->decode1_valid_o) {
            stats.error = "decode_o.valid asserted while rstn_i == 0";
            if (tfp) tfp->close();
            return stats;
        }
        if (dut->commit0_valid_o || dut->commit1_valid_o) {
            stats.error = "commit_o.valid asserted while rstn_i == 0";
            if (tfp) tfp->close();
            return stats;
        }
    }

    // Release reset
    dut->rstn_i = 1;
    dut->eval();
    dump_wave();

    std::unordered_set<uint32_t> decoded_ids;
    std::unordered_set<uint32_t> executed_ids;
    uint32_t last_commit_id = 0;
    size_t   commit_idx     = 0;
    int      idle_cycles    = 0;
    int      drain_left     = -1;

    auto check_commit = [&](int slot, bool valid, uint32_t pc, uint32_t instr,
                            uint8_t reg_addr, uint32_t reg_data,
                            uint32_t mem_addr, uint32_t mem_data,
                            bool mem_wrt, uint32_t id) -> bool {
        if (!valid) return true;

        if (commit_idx >= expected.size()) {
            std::ostringstream oss;
            oss << "Cycle " << stats.cycles << " slot " << slot
                << ": unexpected extra commit (id=" << id
                << " pc=0x" << std::hex << pc << " instr=0x" << instr << ")";
            stats.error = oss.str();
            return false;
        }

        // Check pipeline ID invariants
        if (decoded_ids.find(id) == decoded_ids.end()) {
            std::ostringstream oss;
            oss << "Cycle " << stats.cycles << " slot " << slot
                << ": committed id=" << id << " was never seen on decode_o";
            stats.error = oss.str();
            return false;
        }
        if (executed_ids.find(id) == executed_ids.end()) {
            std::ostringstream oss;
            oss << "Cycle " << stats.cycles << " slot " << slot
                << ": committed id=" << id << " was never seen on execute_o";
            stats.error = oss.str();
            return false;
        }
        if (id <= last_commit_id) {
            std::ostringstream oss;
            oss << "Cycle " << stats.cycles << " slot " << slot
                << ": non-monotonic commit id=" << id << " after " << last_commit_id;
            stats.error = oss.str();
            return false;
        }
        last_commit_id = id;

        const CommitRecord& exp = expected[commit_idx];
        bool mismatch = (pc != exp.pc) ||
                        (instr != exp.instr) ||
                        (reg_addr != exp.reg_addr) ||
                        (reg_data != exp.reg_data) ||
                        (mem_addr != exp.mem_addr) ||
                        (mem_data != exp.mem_data) ||
                        (mem_wrt != exp.mem_wrt);

        if (cfg.verbose || mismatch) {
            std::ostringstream oss;
            oss << "Commit #" << commit_idx << " (cyc=" << stats.cycles << " slot=" << slot << " id=" << id << ")\n"
                << "  RTL: pc=0x" << std::hex << std::setw(8) << std::setfill('0') << pc
                << " instr=0x" << std::setw(8) << instr
                << " rd=x" << std::dec << static_cast<int>(reg_addr)
                << " rdata=0x" << std::hex << std::setw(8) << reg_data
                << " maddr=0x" << std::setw(8) << mem_addr
                << " mdata=0x" << std::setw(8) << mem_data
                << " mwrt=" << std::dec << (mem_wrt ? 1 : 0) << "\n"
                << "  REF: pc=0x" << std::hex << std::setw(8) << exp.pc
                << " instr=0x" << std::setw(8) << exp.instr
                << " rd=x" << std::dec << static_cast<int>(exp.reg_addr)
                << " rdata=0x" << std::hex << std::setw(8) << exp.reg_data
                << " maddr=0x" << std::setw(8) << exp.mem_addr
                << " mdata=0x" << std::setw(8) << exp.mem_data
                << " mwrt=" << std::dec << (exp.mem_wrt ? 1 : 0);
            if (mismatch) {
                stats.error = "Commit mismatch!\n" + oss.str();
                return false;
            } else {
                std::cout << oss.str() << "\n";
            }
        }

        commit_idx++;
        stats.commits++;
        idle_cycles = 0;
        return true;
    };

    for (int cyc = 0; cyc < cfg.max_cycles; cyc++) {
        stats.cycles = static_cast<uint64_t>(cyc);

        // 1. Sample combinational decode/execute/commit BEFORE posedge
        if (dut->decode0_valid_o) decoded_ids.insert(dut->decode0_id_o);
        if (dut->decode1_valid_o) decoded_ids.insert(dut->decode1_id_o);
        if (dut->exec0_valid_o)   executed_ids.insert(dut->exec0_id_o);
        if (dut->exec1_valid_o)   executed_ids.insert(dut->exec1_id_o);
        if (dut->exec2_valid_o)   executed_ids.insert(dut->exec2_id_o);

        bool c0_ok = check_commit(0, dut->commit0_valid_o, dut->commit0_pc_o, dut->commit0_instr_o,
                                  dut->commit0_reg_addr_o, dut->commit0_reg_data_o,
                                  dut->commit0_mem_addr_o, dut->commit0_mem_data_o,
                                  dut->commit0_mem_wrt_o, dut->commit0_id_o);
        if (!c0_ok) {
            if (tfp) tfp->close();
            return stats;
        }

        bool c1_ok = check_commit(1, dut->commit1_valid_o, dut->commit1_pc_o, dut->commit1_instr_o,
                                  dut->commit1_reg_addr_o, dut->commit1_reg_data_o,
                                  dut->commit1_mem_addr_o, dut->commit1_mem_data_o,
                                  dut->commit1_mem_wrt_o, dut->commit1_id_o);
        if (!c1_ok) {
            if (tfp) tfp->close();
            return stats;
        }

        if (!dut->commit0_valid_o && !dut->commit1_valid_o) {
            idle_cycles++;
        }

        // 2. Clock posedge + negedge
        dut->clk_i = 1;
        dut->eval();
        dump_wave();

        dut->clk_i = 0;
        dut->eval();
        dump_wave();

        // 3. Termination & watchdog checks
        if (commit_idx == expected.size()) {
            if (drain_left < 0) {
                drain_left = cfg.post_drain_cycles;
            } else if (--drain_left == 0) {
                break;
            }
        } else if (idle_cycles > cfg.watchdog_cycles) {
            std::ostringstream oss;
            oss << "Deadlock watchdog triggered at cycle " << cyc
                << " (" << commit_idx << "/" << expected.size() << " commits done; "
                << "next expected pc=0x" << std::hex << expected[commit_idx].pc
                << " instr=0x" << expected[commit_idx].instr << ")";
            stats.error = oss.str();
            if (tfp) tfp->close();
            return stats;
        }
    }

    if (commit_idx != expected.size()) {
        std::ostringstream oss;
        oss << "Timed out after " << cfg.max_cycles << " cycles ("
            << commit_idx << "/" << expected.size() << " commits done)";
        stats.error = oss.str();
        if (tfp) tfp->close();
        return stats;
    }

    // 4. Full 2048-word DMEM verification via addr_i / data_o
    for (size_t w = 0; w < MEM_WORDS; w++) {
        dut->addr_i = static_cast<uint32_t>(w << 2);
        dut->eval();
        uint32_t got = dut->data_o;
        uint32_t exp = golden.dmem[w];
        if (got != exp) {
            std::ostringstream oss;
            oss << "DMEM mismatch at addr=0x" << std::hex << (w << 2)
                << ": RTL=0x" << std::setw(8) << std::setfill('0') << got
                << " REF=0x" << std::setw(8) << exp;
            stats.error = oss.str();
            if (tfp) tfp->close();
            return stats;
        }
    }

    if (tfp) tfp->close();
    stats.passed = true;
    return stats;
}

// -----------------------------------------------------------------------------
// Independent Self-Checking Runner (no Golden ISS — checks tohost == 1 in DMEM[0])
// Used for official upstream riscv-tests (isa/rv32ui/*.S).
// -----------------------------------------------------------------------------
static RunStats run_tohost(const std::array<uint32_t, MEM_WORDS>& imem,
                           const std::array<uint32_t, MEM_WORDS>& dmem_init,
                           const RunConfig& cfg) {
    RunStats stats{};
    if (!write_mem_file("imem.mem", imem) || !write_mem_file("dmem.mem", dmem_init)) {
        stats.error = "Failed to write imem.mem or dmem.mem";
        return stats;
    }

    auto dut = std::make_unique<Vtb_top>();
    std::unique_ptr<VerilatedVcdC> tfp;
    vluint64_t sim_time = 0;

    if (!cfg.vcd_path.empty()) {
        Verilated::traceEverOn(true);
        tfp = std::make_unique<VerilatedVcdC>();
        dut->trace(tfp.get(), 99);
        tfp->open(cfg.vcd_path.c_str());
    }
    auto dump_wave = [&]() {
        if (tfp) tfp->dump(sim_time++);
    };

    dut->clk_i  = 0;
    dut->rstn_i = 0;
    dut->addr_i = 0;
    dut->eval();
    dump_wave();

    for (int i = 0; i < 3; i++) {
        dut->clk_i = 1; dut->eval(); dump_wave();
        dut->clk_i = 0; dut->eval(); dump_wave();
    }
    dut->rstn_i = 1;
    dut->eval();
    dump_wave();

    uint32_t last_commit_id = 0;
    int      idle_cycles    = 0;
    uint32_t tohost         = 0;
    bool     halted         = false;
    bool     stats_active   = false;

    auto is_stats_store = [](bool mem_wrt, uint32_t mem_addr) -> bool {
        return mem_wrt && (mem_addr == 0x80002004u || mem_addr == 0x80020004u);
    };

    for (int cyc = 0; cyc < cfg.max_cycles; cyc++) {
        stats.cycles = static_cast<uint64_t>(cyc);
        int k_commits_this_cyc = 0;
        bool was_active = stats_active;

        auto process_slot = [&](bool valid, uint32_t id, bool mem_wrt,
                                uint32_t mem_addr, uint32_t mem_data) -> bool {
            if (!valid) return true;
            if (id <= last_commit_id) {
                stats.error = "Non-monotonic commit id=" + std::to_string(id);
                return false;
            }
            last_commit_id = id;
            stats.commits++;
            idle_cycles = 0;

            if (is_stats_store(mem_wrt, mem_addr)) {
                if (mem_data == 1u) {
                    stats_active = true;
                    stats.has_kernel = true;
                } else if (mem_data == 0u) {
                    stats_active = false;
                }
            } else if (stats_active) {
                stats.kernel_commits++;
                k_commits_this_cyc++;
            }
            return true;
        };

        if (!process_slot(dut->commit0_valid_o, dut->commit0_id_o,
                          dut->commit0_mem_wrt_o, dut->commit0_mem_addr_o, dut->commit0_mem_data_o) ||
            !process_slot(dut->commit1_valid_o, dut->commit1_id_o,
                          dut->commit1_mem_wrt_o, dut->commit1_mem_addr_o, dut->commit1_mem_data_o)) {
            if (tfp) tfp->close();
            return stats;
        }
        if (was_active && stats_active) {
            stats.kernel_cycles++;
            if (k_commits_this_cyc == 0) stats.k_cyc_0c++;
            else if (k_commits_this_cyc == 1) stats.k_cyc_1c++;
            else stats.k_cyc_2c++;
        }
        if (!dut->commit0_valid_o && !dut->commit1_valid_o) {
            idle_cycles++;
        }

        dut->clk_i = 1; dut->eval(); dump_wave();
        dut->clk_i = 0; dut->eval(); dump_wave();

        // Check DMEM[0] (tohost)
        dut->addr_i = 0;
        dut->eval();
        tohost = dut->data_o;
        if (tohost != 0 && idle_cycles >= 16) {
            halted = true;
            break;
        }
        if (idle_cycles > cfg.watchdog_cycles) {
            stats.error = "Deadlock / timeout waiting for tohost at cycle " + std::to_string(cyc);
            if (tfp) tfp->close();
            return stats;
        }
    }

    if (tfp) tfp->close();

    if (!halted) {
        stats.error = "Timed out after " + std::to_string(cfg.max_cycles) +
                      " cycles (tohost=" + std::to_string(tohost) + ")";
        return stats;
    }
    if (tohost != 1u) {
        std::ostringstream oss;
        oss << "Official riscv-tests FAILED at test case #" << (tohost >> 1)
            << " (tohost=0x" << std::hex << tohost << ")";
        stats.error = oss.str();
        return stats;
    }

    stats.passed = true;
    return stats;
}

// -----------------------------------------------------------------------------
// Program Builder Helper
// -----------------------------------------------------------------------------
struct Program {
    std::array<uint32_t, MEM_WORDS> imem{};
    std::array<uint32_t, MEM_WORDS> dmem{};
    size_t cursor = 0;

    void emit(uint32_t instr) {
        if (cursor < MEM_WORDS) imem[cursor++] = instr;
    }
    void emit_at(size_t word_idx, uint32_t instr) {
        if (word_idx < MEM_WORDS) imem[word_idx] = instr;
    }
    void end() {
        emit(EBREAK_INS);
    }
};

// -----------------------------------------------------------------------------
// Directed ISA + OoO Hazard Tests
// -----------------------------------------------------------------------------
struct NamedTest {
    std::string name;
    Program (*build)();
    int post_drain = 32;
};

static Program test_alu_all_ops() {
    Program p;
    // Load edge values into x1..x6
    p.emit(LUI(1, 0x80000000u));          // x1 = 0x80000000 (INT32_MIN)
    p.emit(LUI(2, 0x7FFFF000u));
    p.emit(ORI(2, 2, 0x7FF));             // x2 = 0x7FFFF7FF
    p.emit(ADDI(2, 2, 0x7FF));            // x2 = 0x7FFFFFFE
    p.emit(ADDI(2, 2, 1));                // x2 = 0x7FFFFFFF (INT32_MAX)
    p.emit(ADDI(3, 0, -1));               // x3 = 0xFFFFFFFF (-1)
    p.emit(ADDI(4, 0, 0));                // x4 = 0
    p.emit(ADDI(5, 0, 31));               // x5 = 31
    p.emit(AUIPC(6, 0x12345000u));        // x6 = pc + 0x12345000

    // All I-type ALU ops
    p.emit(ADDI(7,  1, -1));
    p.emit(SLTI(8,  1, 0));               // 1 (signed min < 0)
    p.emit(SLTI(9,  2, 0));               // 0
    p.emit(SLTIU(10, 1, -1));             // 1 (0x80000000 < 0xFFFFFFFF)
    p.emit(SLTIU(11, 3, -1));             // 0 (0xFFFFFFFF < 0xFFFFFFFF)
    p.emit(XORI(12, 1, -1));
    p.emit(ORI(13,  4, 0x5A5));
    p.emit(ANDI(14, 2, 0x5A5));
    p.emit(SLLI(15, 2, 0));
    p.emit(SLLI(16, 2, 31));
    p.emit(SRLI(17, 1, 31));              // 1 (logical)
    p.emit(SRAI(18, 1, 31));              // 0xFFFFFFFF (arithmetic)
    p.emit(SRAI(19, 2, 1));               // 0x3FFFFFFF

    // All R-type ALU ops
    p.emit(ADD(20, 1, 2));
    p.emit(SUB(21, 1, 2));
    p.emit(SLL(22, 2, 5));
    p.emit(SLT(23, 1, 2));                // 1
    p.emit(SLT(24, 2, 1));                // 0
    p.emit(SLTU(25, 1, 2));               // 0 (unsigned 0x80000000 > 0x7FFFFFFF)
    p.emit(SLTU(26, 2, 1));               // 1
    p.emit(XOR(27, 1, 3));
    p.emit(SRL(28, 1, 5));                // 1
    p.emit(SRA(29, 1, 5));                // 0xFFFFFFFF
    p.emit(OR(30, 13, 1));
    p.emit(AND(31, 2, 3));

    // Store results to DMEM to cross-check final state
    for (uint32_t r = 1; r <= 31; r++) {
        p.emit(SW(r, 0, static_cast<int32_t>(r * 4)));
    }
    p.end();
    return p;
}

static Program test_x0_invariance() {
    Program p;
    p.dmem[0] = 0xDEADBEEFu;
    p.emit(ADDI(0, 0, 123));
    p.emit(LUI(0, 0xABCD0000u));
    p.emit(AUIPC(0, 0x1000u));
    p.emit(LW(0, 0, 0));
    p.emit(JAL(0, 8));                    // must report reg_addr=0, reg_data=0
    p.emit(ADDI(1, 0, 999));              // skipped
    p.emit(AUIPC(2, 0));
    p.emit(JALR(0, 2, 12));               // jump over next instruction, rd=x0
    p.emit(ADDI(3, 0, 888));              // skipped
    p.emit(ADD(4, 0, 0));                 // x4 must be 0
    p.emit(SW(0, 0, 4));
    p.emit(SW(4, 0, 8));
    p.end();
    return p;
}

static Program test_branches_all() {
    Program p;
    p.emit(LUI(1, 0x80000000u));          // x1 = -2^31 (unsigned > x2)
    p.emit(ADDI(2, 0, 1));                // x2 = +1
    p.emit(ADDI(3, 0, 1));                // x3 = +1
    p.emit(ADDI(10, 0, 0));               // pass counter

    // BEQ not-taken & taken
    p.emit(BEQ(1, 2, 8));
    p.emit(ADDI(10, 10, 1));              // executes (+1)
    p.emit(BEQ(2, 3, 8));
    p.emit(ADDI(10, 10, 100));            // skipped

    // BNE not-taken & taken
    p.emit(BNE(2, 3, 8));
    p.emit(ADDI(10, 10, 2));              // executes (+2)
    p.emit(BNE(1, 2, 8));
    p.emit(ADDI(10, 10, 100));            // skipped

    // BLT signed: x1(-2^31) < x2(+1) is TRUE; x2 < x1 is FALSE
    p.emit(BLT(2, 1, 8));
    p.emit(ADDI(10, 10, 4));              // executes (+4)
    p.emit(BLT(1, 2, 8));
    p.emit(ADDI(10, 10, 100));            // skipped

    // BGE signed: x2(+1) >= x1(-2^31) is TRUE; x1 >= x2 is FALSE; x2 >= x3 is TRUE
    p.emit(BGE(1, 2, 8));
    p.emit(ADDI(10, 10, 8));              // executes (+8)
    p.emit(BGE(2, 1, 8));
    p.emit(ADDI(10, 10, 100));            // skipped
    p.emit(BGE(2, 3, 8));
    p.emit(ADDI(10, 10, 100));            // skipped

    // BLTU unsigned: x2(1) < x1(0x80000000) is TRUE; x1 < x2 is FALSE
    p.emit(BLTU(1, 2, 8));
    p.emit(ADDI(10, 10, 16));             // executes (+16)
    p.emit(BLTU(2, 1, 8));
    p.emit(ADDI(10, 10, 100));            // skipped

    // BGEU unsigned: x1(0x80000000) >= x2(1) is TRUE; x2 >= x1 is FALSE; x2 >= x3 is TRUE
    p.emit(BGEU(2, 1, 8));
    p.emit(ADDI(10, 10, 32));             // executes (+32)
    p.emit(BGEU(1, 2, 8));
    p.emit(ADDI(10, 10, 100));            // skipped
    p.emit(BGEU(2, 3, 8));
    p.emit(ADDI(10, 10, 100));            // skipped

    p.emit(SW(10, 0, 0));
    p.end();
    return p;
}

static Program test_jal_jalr_odd_pc() {
    Program p;
    // Jump to odd word (pc = 0x8000000C) and verify JAL link register & JALR LSB clearing
    p.emit(JAL(1, 12));                   // word 0 (0x00): x1 = 0x80000004, jump -> word 3 (0x0C)
    p.emit(ADDI(2, 0, 777));              // word 1 (0x04): skipped
    p.emit(ADDI(2, 0, 888));              // word 2 (0x08): skipped
    // word 3 (0x0C, odd word):
    p.emit(ADDI(3, 1, 16 + 1));           // x3 = 0x80000004 + 17 = 0x80000015 (odd LSB!)
    p.emit(JALR(3, 3, 0));                // rd==rs1! target = 0x80000014 (word 5), x3 = 0x80000014
    // word 5 (0x14):
    p.emit(ADDI(4, 0, 42));               // word 5
    p.emit(SW(1, 0, 0));
    p.emit(SW(3, 0, 4));
    p.emit(SW(4, 0, 8));
    p.end();
    return p;
}

static Program test_mem_load_store_sizes() {
    Program p;
    p.dmem[0] = 0x8192A3B4u;
    p.dmem[1] = 0x11223344u;

    // LB / LBU across all 4 bytes
    p.emit(LB(1,  0, 0));
    p.emit(LB(2,  0, 1));
    p.emit(LB(3,  0, 2));
    p.emit(LB(4,  0, 3));
    p.emit(LBU(5, 0, 0));
    p.emit(LBU(6, 0, 1));
    p.emit(LBU(7, 0, 2));
    p.emit(LBU(8, 0, 3));

    // LH / LHU across both halfwords
    p.emit(LH(9,   0, 0));
    p.emit(LH(10,  0, 2));
    p.emit(LHU(11, 0, 0));
    p.emit(LHU(12, 0, 2));
    p.emit(LW(13,  0, 0));

    // Partial SB / SH overwrites preserving neighboring bytes
    p.emit(ADDI(14, 0, 0x7A));
    p.emit(SB(14, 0, 4));                 // word 1 byte 0 -> 0x7A
    p.emit(ADDI(15, 0, -16));             // 0xFFFFFFF0
    p.emit(SB(15, 0, 7));                 // word 1 byte 3 -> 0xF0
    p.emit(LW(16, 0, 4));                 // expect 0xF022337A

    p.emit(LUI(17, 0x12345000u));
    p.emit(ORI(17, 17, 0x678));
    p.emit(SW(17, 0, 8));
    p.emit(ADDI(18, 0, -2));              // 0xFFFFFFFE
    p.emit(SH(18, 0, 10));                // upper half of word 2 -> 0xFFFE
    p.emit(LW(19, 0, 8));                 // expect 0xFFFE5678
    p.emit(SH(14, 0, 8));                 // lower half of word 2 -> 0x007A
    p.emit(LW(20, 0, 8));                 // expect 0xFFFE007A

    for (uint32_t r = 1; r <= 20; r++) {
        p.emit(SW(r, 0, static_cast<int32_t>(0x40 + r * 4)));
    }
    p.end();
    return p;
}

static Program test_ooo_intrapair_raw_waw() {
    Program p;
    // Bundle 0 (pc 0, 4): intra-pair RAW x1 -> x2
    p.emit(ADDI(1, 0, 10));
    p.emit(ADDI(2, 1, 5));
    // Bundle 1 (pc 8, 12): intra-pair RAW + WAW on x1
    p.emit(ADDI(1, 2, 7));                // x1 = 22
    p.emit(ADD(1, 1, 2));                 // x1 = 22 + 15 = 37
    // Bundle 2 (pc 16, 20): pure WAW on x3 (both independent, commit same cycle)
    p.emit(ADDI(3, 0, 111));
    p.emit(ADDI(3, 0, 222));
    // Bundle 3 (pc 24, 28): read x3 and x1
    p.emit(ADD(4, 3, 1));                 // 222 + 37 = 259
    p.emit(SUB(5, 3, 1));                 // 222 - 37 = 185
    // Bundle 4: intra-pair RAW on both rs1 & rs2
    p.emit(ADDI(6, 0, 13));
    p.emit(ADD(7, 6, 6));                 // 26
    // Bundle 5: intra-pair WAW where older is slower (dep chain) and younger is ready
    p.emit(ADD(8, 7, 4));
    p.emit(ADDI(8, 0, 99));               // x8 must end up 99!
    p.emit(ADD(9, 8, 0));
    p.emit(SW(1, 0, 0));
    p.emit(SW(3, 0, 4));
    p.emit(SW(4, 0, 8));
    p.emit(SW(5, 0, 12));
    p.emit(SW(7, 0, 16));
    p.emit(SW(8, 0, 20));
    p.emit(SW(9, 0, 24));
    p.end();
    return p;
}

static Program test_ooo_rob_iq_saturation() {
    Program p;
    p.emit(ADDI(1, 0, 1));
    p.emit(ADDI(2, 0, 2));
    // 32 back-to-back ALU ops saturating IQ_B, spilling to IQ_A, wrapping ROB (depth 8) 4x
    for (int i = 0; i < 32; i++) {
        uint32_t rd = static_cast<uint32_t>((i % 4) + 1);
        uint32_t r1 = static_cast<uint32_t>(((i + 3) % 4) + 1);
        uint32_t r2 = static_cast<uint32_t>(((i + 2) % 4) + 1);
        if (i % 3 == 0) p.emit(ADD(rd, r1, r2));
        else if (i % 3 == 1) p.emit(XOR(rd, r1, r2));
        else p.emit(ADDI(rd, r1, i - 10));
    }
    p.emit(SW(1, 0, 0));
    p.emit(SW(2, 0, 4));
    p.emit(SW(3, 0, 8));
    p.emit(SW(4, 0, 12));
    p.end();
    return p;
}

static Program test_ooo_cdb_bypass_commit_race() {
    Program p;
    // Mix slow load (head-gated) + immediate ALU consumers to hit CDB bypass & commit-rename races
    p.dmem[0] = 0x0000002Au;
    p.dmem[1] = 0x00000010u;
    p.emit(LW(1, 0, 0));
    p.emit(ADDI(2, 1, 1));
    p.emit(ADDI(3, 2, 2));
    p.emit(ADDI(4, 3, 3));
    p.emit(ADDI(5, 4, 4));
    p.emit(ADDI(6, 5, 5));
    p.emit(ADDI(7, 6, 6));
    p.emit(LW(8, 0, 4));
    p.emit(ADD(9, 7, 8));
    p.emit(ADD(10, 9, 1));
    p.emit(SW(9, 0, 8));
    p.emit(SW(10, 0, 12));
    p.end();
    return p;
}

static Program test_ooo_branch_flush_slot0() {
    Program p;
    p.dmem[0] = 0x11111111u;
    p.emit(ADDI(1, 0, 5));                // word 0
    p.emit(ADDI(2, 0, 5));                // word 1
    // Bundle at word 2 (slot 0 = taken BEQ, slot 1 = speculative SW + ALU!)
    p.emit(BEQ(1, 2, 20));                // word 2 (0x08) -> target word 7 (0x1C)
    p.emit(SW(1, 0, 0));                  // word 3: SPECULATIVE STORE! Must NOT overwrite dmem[0]!
    p.emit(ADDI(1, 0, 999));              // word 4: SPECULATIVE ALU! Must NOT clobber x1!
    p.emit(SW(1, 0, 4));                  // word 5: SPECULATIVE STORE!
    p.emit(ADDI(2, 0, 888));              // word 6: SPECULATIVE ALU!
    // Target word 7 (0x1C):
    p.emit(ADD(3, 1, 2));                 // must be 5 + 5 = 10
    p.emit(LW(4, 0, 0));                  // must still be 0x11111111
    p.emit(SW(3, 0, 8));
    p.emit(SW(4, 0, 12));
    p.end();
    return p;
}

static Program test_ooo_branch_flush_slot1() {
    Program p;
    p.dmem[0] = 0x22222222u;
    p.emit(ADDI(1, 0, 7));                // word 0
    p.emit(ADDI(2, 0, 7));                // word 1
    // Bundle at word 2: slot 0 = valid ALU writing x5, slot 1 = taken BEQ!
    p.emit(ADDI(5, 1, 100));              // word 2 (slot 0): MUST commit (x5 = 107)
    p.emit(BEQ(1, 2, 16));                // word 3 (slot 1, 0x0C) -> target word 7 (0x1C)
    p.emit(ADDI(5, 0, 999));              // word 4: SPECULATIVE overwrite of x5! Must flush!
    p.emit(SW(5, 0, 0));                  // word 5: SPECULATIVE store! Must flush!
    p.emit(ADDI(1, 0, 444));              // word 6: SPECULATIVE!
    // Target word 7 (0x1C):
    p.emit(ADD(6, 5, 1));                 // must be 107 + 7 = 114
    p.emit(SW(6, 0, 4));
    p.end();
    return p;
}

static Program test_ooo_mem_ordering() {
    Program p;
    p.emit(ADDI(1, 0, 0x123));
    p.emit(ADDI(2, 0, 0x456));
    p.emit(SW(1, 0, 0));                  // dmem[0] = 0x123
    p.emit(LW(3, 0, 0));                  // load back 0x123
    p.emit(SW(3, 0, 4));                  // load -> dependent store
    p.emit(SW(2, 0, 0));                  // overwrite dmem[0] = 0x456
    p.emit(LW(4, 0, 0));                  // load back 0x456
    p.emit(SB(1, 0, 0));                  // overwrite low byte of dmem[0] with 0x23 -> 0x423
    p.emit(LW(5, 0, 0));                  // load back 0x423
    p.emit(SW(4, 0, 8));
    p.emit(SW(5, 0, 12));
    // Fill IQ_C beyond depth 4
    for (int i = 0; i < 8; i++) {
        p.emit(SW(5, 0, 0x40 + i * 4));
    }
    for (int i = 0; i < 8; i++) {
        p.emit(LW(6, 0, 0x40 + i * 4));
    }
    p.emit(SW(6, 0, 16));
    p.end();
    return p;
}

static Program test_edge_invalid_slot0() {
    Program p;
    // Regression test for Blocker #1 (alloc0=0, alloc1=1) and illegal shift func7
    p.emit(0x00000000u);                  // word 0 (slot 0): invalid!
    p.emit(ADDI(1, 0, 55));               // word 1 (slot 1): valid!
    p.emit(enc_r(0x01u, 1, 1, 1, 2, 0x13u)); // word 2 (slot 0): SLLI with illegal func7 -> valid=0!
    p.emit(ADDI(2, 1, 45));               // word 3 (slot 1): valid! x2 = 100
    p.emit(enc_r(0x02u, 1, 1, 5, 3, 0x13u)); // word 4 (slot 0): SRLI/SRAI illegal func7 -> valid=0!
    p.emit(ADD(3, 1, 2));                 // word 5 (slot 1): valid! x3 = 155
    p.emit(SW(1, 0, 0));
    p.emit(SW(2, 0, 4));
    p.emit(SW(3, 0, 8));
    p.end();
    return p;
}

static Program test_edge_pc_upper_boundary() {
    Program p;
    // Regression test for Blocker #2:
    // Put a store at word 0 (0x80000000), jump straight to word 2046 (0x80001FF8),
    // execute words 2046 and 2047 (0x80001FFC) without EBREAK so PC reaches 0x80002000,
    // and drain 1200 cycles! If fetch wraps to 0x80000000, word 0's SW would corrupt dmem!
    p.emit_at(0, JAL(0, 8));              // word 0: jump over trap store on first pass
    p.emit_at(1, ADDI(10, 0, 0x777));     // word 1: only executed if jumped to
    p.emit_at(2, ADDI(1, 0, 99));         // word 2 (0x80000008): normal entry
    p.emit_at(3, SW(1, 0, 0));            // word 3: dmem[0] = 99
    p.emit_at(4, LUI(2, 0x80002000u));    // word 4: x2 = 0x80002000
    p.emit_at(5, JALR(0, 2, -8));         // word 5: jump to 0x80001FF8 (word 2046)
    p.emit_at(2046, ADDI(3, 1, 1));       // word 2046 (0x80001FF8): x3 = 100
    p.emit_at(2047, SW(3, 0, 4));         // word 2047 (0x80001FFC): dmem[1] = 100; pc1 = 0x80002000!
    // Intentionally NO EBREAK after word 2047 — falls off end of IMEM!
    return p;
}

static Program test_loop_factorial_gcd() {
    Program p;
    // Compute 10! via repeated-addition multiply (pure RV32I, no M extension)
    // x1 = n = 8, x2 = result = 1
    p.emit(ADDI(1, 0, 8));                // 0
    p.emit(ADDI(2, 0, 1));                // 1
    // outer_loop (word 2): if x1 <= 1 goto done (word 10)
    p.emit(ADDI(3, 0, 1));                // 2
    p.emit(BGE(3, 1, 28));                // 3: 3 + 7 = 10
    // inner_mul: x4 = 0, x5 = x1
    p.emit(ADDI(4, 0, 0));                // 4
    p.emit(ADD(5, 1, 0));                 // 5
    // mul_loop (word 6):
    p.emit(ADD(4, 4, 2));                 // 6: x4 += x2
    p.emit(ADDI(5, 5, -1));               // 7: x5--
    p.emit(BNE(5, 0, -8));                // 8: if x5 != 0 goto 6
    p.emit(ADD(2, 4, 0));                 // 9: x2 = x4
    p.emit(ADDI(1, 1, -1));               // 10: x1--
    p.emit(JAL(0, -36));                  // 11 -> word 2 (2 - 11 = -9 -> -36 bytes)
    // Fix outer exit offset: word 3 -> word 12 is +9 words = +36 bytes
    p.emit_at(3, BGE(3, 1, 36));
    // done (word 12):
    p.emit(SW(2, 0, 0));                  // 8! = 40320 (0x9D80)
    p.end();
    return p;
}

static const std::vector<NamedTest> DIRECTED_TESTS = {
    {"alu_all_ops",              test_alu_all_ops,              32},
    {"x0_invariance",            test_x0_invariance,            32},
    {"branches_all",             test_branches_all,             32},
    {"jal_jalr_odd_pc",          test_jal_jalr_odd_pc,          32},
    {"mem_load_store_sizes",     test_mem_load_store_sizes,     32},
    {"ooo_intrapair_raw_waw",    test_ooo_intrapair_raw_waw,    32},
    {"ooo_rob_iq_saturation",    test_ooo_rob_iq_saturation,    32},
    {"ooo_cdb_bypass_commit",    test_ooo_cdb_bypass_commit_race, 32},
    {"ooo_branch_flush_slot0",   test_ooo_branch_flush_slot0,   32},
    {"ooo_branch_flush_slot1",   test_ooo_branch_flush_slot1,   32},
    {"ooo_mem_ordering",         test_ooo_mem_ordering,         32},
    {"edge_invalid_slot0",       test_edge_invalid_slot0,       32},
    {"edge_pc_upper_boundary",   test_edge_pc_upper_boundary, 1200},
    {"loop_factorial",           test_loop_factorial_gcd,       32},
};

// -----------------------------------------------------------------------------
// Constrained-Random RV32I Program Generator
// -----------------------------------------------------------------------------
static Program generate_random_program(uint32_t seed, int num_instrs) {
    std::mt19937 rng(seed);
    Program p;

    // Seed DMEM with pseudo-random words in [0..63]
    for (int i = 0; i < 64; i++) {
        p.dmem[i] = rng();
    }

    // Small register pool (x0..x6) to maximize RAW/WAW/WAR hazards and ROB pressure!
    auto rand_reg = [&]() -> uint32_t {
        if (rng() % 8 == 0) return 0; // include x0 writes/reads
        return 1 + (rng() % 6);
    };

    // Initialize x1..x6 with interesting random values
    for (uint32_t r = 1; r <= 6; r++) {
        uint32_t val = rng();
        p.emit(LUI(r, val & 0xFFFFF000u));
        p.emit(ADDI(r, r, static_cast<int32_t>(val & 0x7FFu)));
    }
    // Keep x7 = 0 as a clean base address for aligned memory accesses in [0..255]
    p.emit(ADDI(7, 0, 0));

    int base_cursor   = static_cast<int>(p.cursor);
    int total_end     = base_cursor + num_instrs;
    int max_jump_dest = 0;

    while (static_cast<int>(p.cursor) < total_end) {
        int cur = static_cast<int>(p.cursor);
        int rem = total_end - cur;
        uint32_t kind = rng() % 100;

        if (kind < 35) {
            // R-type ALU
            uint32_t rd = rand_reg(), r1 = rand_reg(), r2 = rand_reg();
            switch (rng() % 10) {
                case 0: p.emit(ADD(rd, r1, r2));  break;
                case 1: p.emit(SUB(rd, r1, r2));  break;
                case 2: p.emit(SLL(rd, r1, r2));  break;
                case 3: p.emit(SLT(rd, r1, r2));  break;
                case 4: p.emit(SLTU(rd, r1, r2)); break;
                case 5: p.emit(XOR(rd, r1, r2));  break;
                case 6: p.emit(SRL(rd, r1, r2));  break;
                case 7: p.emit(SRA(rd, r1, r2));  break;
                case 8: p.emit(OR(rd, r1, r2));   break;
                case 9: p.emit(AND(rd, r1, r2));  break;
            }
        } else if (kind < 65) {
            // I-type ALU + LUI + AUIPC
            uint32_t rd = rand_reg(), r1 = rand_reg();
            int32_t  imm = static_cast<int32_t>(rng() % 4096) - 2048;
            uint32_t sh  = rng() % 32;
            switch (rng() % 11) {
                case 0: p.emit(ADDI(rd, r1, imm));  break;
                case 1: p.emit(SLTI(rd, r1, imm));  break;
                case 2: p.emit(SLTIU(rd, r1, imm)); break;
                case 3: p.emit(XORI(rd, r1, imm));  break;
                case 4: p.emit(ORI(rd, r1, imm));   break;
                case 5: p.emit(ANDI(rd, r1, imm));  break;
                case 6: p.emit(SLLI(rd, r1, sh));   break;
                case 7: p.emit(SRLI(rd, r1, sh));   break;
                case 8: p.emit(SRAI(rd, r1, sh));   break;
                case 9: p.emit(LUI(rd, rng() & 0xFFFFF000u)); break;
                case 10: p.emit(AUIPC(rd, rng() & 0xFFFFF000u)); break;
            }
        } else if (kind < 85) {
            // Aligned Load / Store in DMEM [0..255] using base x7=0
            uint32_t rd  = rand_reg();
            uint32_t rs2 = rand_reg();
            int32_t  off_b = static_cast<int32_t>(rng() % 256);
            int32_t  off_h = off_b & ~1;
            int32_t  off_w = off_b & ~3;
            switch (rng() % 8) {
                case 0: p.emit(LB(rd, 7, off_b));  break;
                case 1: p.emit(LBU(rd, 7, off_b)); break;
                case 2: p.emit(LH(rd, 7, off_h));  break;
                case 3: p.emit(LHU(rd, 7, off_h)); break;
                case 4: p.emit(LW(rd, 7, off_w));  break;
                case 5: p.emit(SB(rs2, 7, off_b)); break;
                case 6: p.emit(SH(rs2, 7, off_h)); break;
                case 7: p.emit(SW(rs2, 7, off_w)); break;
            }
        } else if (kind < 97 && rem > 3) {
            // Forward branch / JAL / JALR (guarantees termination while exercising flushes!)
            int max_skip = std::min(rem, 6);
            int skip_words = 1 + static_cast<int>(rng() % max_skip);
            int32_t byte_off = skip_words * 4;
            uint32_t btype = rng() % 8;
            if (btype < 6) {
                max_jump_dest = std::max(max_jump_dest, cur + skip_words);
                uint32_t r1 = rand_reg(), r2 = rand_reg();
                switch (btype) {
                    case 0: p.emit(BEQ(r1, r2, byte_off));  break;
                    case 1: p.emit(BNE(r1, r2, byte_off));  break;
                    case 2: p.emit(BLT(r1, r2, byte_off));  break;
                    case 3: p.emit(BGE(r1, r2, byte_off));  break;
                    case 4: p.emit(BLTU(r1, r2, byte_off)); break;
                    case 5: p.emit(BGEU(r1, r2, byte_off)); break;
                }
            } else if (btype == 6) {
                max_jump_dest = std::max(max_jump_dest, cur + skip_words);
                p.emit(JAL(rand_reg(), byte_off));
            } else if (rem > 4 && cur >= max_jump_dest) {
                // AUIPC + JALR forward jump (no earlier branch can land between them)
                int jskip = 2 + static_cast<int>(rng() % std::min(rem - 1, 5));
                max_jump_dest = std::max(max_jump_dest, cur + jskip);
                p.emit(AUIPC(8, 0));
                p.emit(JALR(rand_reg(), 8, jskip * 4 + static_cast<int>(rng() % 2)));
            } else {
                p.emit(ADDI(rand_reg(), rand_reg(), 1));
            }
        } else {
            // Occasional invalid word (tests alloc0=0, alloc1=1 handling under random state!)
            p.emit(0x00000000u);
        }
    }

    // Final architectural state dump into DMEM[64..70]
    for (uint32_t r = 1; r <= 6; r++) {
        p.emit(SW(r, 7, static_cast<int32_t>(256 + r * 4)));
    }
    p.end();
    return p;
}

// -----------------------------------------------------------------------------
// CLI Entrypoint
// -----------------------------------------------------------------------------
static void print_usage(const char* prog) {
    std::cout << "Usage: " << prog << " [options]\n"
              << "  --all                 Run all directed tests (default if no mode given)\n"
              << "  --test <name>         Run a single named directed test\n"
              << "  --list                List all named directed tests\n"
              << "  --fuzz <N>            Run N constrained-random RV32I Difftest programs\n"
              << "  --seed <S>            Base RNG seed for --fuzz (default: 1)\n"
              << "  --len <L>             Instructions per random program (default: 80)\n"
              << "  --imem <file>         Run external imem.mem file via Difftest\n"
              << "  --dmem <file>         Optional initial dmem.mem for --imem\n"
              << "  --tohost              Check tohost (DMEM[0]==1) instead of Golden ISS (for riscv-tests)\n"
              << "  --max-cycles <C>      Max simulation cycles per test (default: 20000)\n"
              << "  --vcd <file>          Dump VCD waveform\n"
              << "  --verbose             Print every commit comparison\n";
}

int main(int argc, char** argv) {
    Verilated::commandArgs(argc, argv);

    bool        run_all    = false;
    std::string single_test;
    bool        list_only  = false;
    int         fuzz_count = 0;
    uint32_t    fuzz_seed  = 1;
    int         fuzz_len   = 80;
    std::string ext_imem;
    std::string ext_dmem;
    std::string vcd_path;
    bool        use_tohost = false;
    int         max_cycles = 20000;
    bool        verbose    = false;

    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "--all")        { run_all = true; }
        else if (arg == "--list")  { list_only = true; }
        else if (arg == "--verbose") { verbose = true; }
        else if (arg == "--tohost")  { use_tohost = true; }
        else if (arg == "--test" && i + 1 < argc)       { single_test = argv[++i]; }
        else if (arg == "--fuzz" && i + 1 < argc)       { fuzz_count = std::atoi(argv[++i]); }
        else if (arg == "--seed" && i + 1 < argc)       { fuzz_seed = static_cast<uint32_t>(std::stoul(argv[++i])); }
        else if (arg == "--len" && i + 1 < argc)        { fuzz_len = std::atoi(argv[++i]); }
        else if (arg == "--imem" && i + 1 < argc)       { ext_imem = argv[++i]; }
        else if (arg == "--dmem" && i + 1 < argc)       { ext_dmem = argv[++i]; }
        else if (arg == "--vcd" && i + 1 < argc)        { vcd_path = argv[++i]; }
        else if (arg == "--max-cycles" && i + 1 < argc) { max_cycles = std::atoi(argv[++i]); }
        else if (arg == "-h" || arg == "--help")        { print_usage(argv[0]); return 0; }
        else {
            std::cerr << "Unknown argument: " << arg << "\n";
            print_usage(argv[0]);
            return 2;
        }
    }

    if (list_only) {
        for (const auto& t : DIRECTED_TESTS) std::cout << t.name << "\n";
        return 0;
    }

    if (!run_all && single_test.empty() && fuzz_count == 0 && ext_imem.empty()) {
        run_all = true;
    }

    int passed = 0;
    int failed = 0;

    // Mode 1: External hex program
    if (!ext_imem.empty()) {
        std::array<uint32_t, MEM_WORDS> imem{}, dmem{};
        if (!read_mem_file(ext_imem, imem)) {
            std::cerr << "[FAIL] Could not read imem file: " << ext_imem << "\n";
            return 1;
        }
        if (!ext_dmem.empty() && !read_mem_file(ext_dmem, dmem)) {
            std::cerr << "[FAIL] Could not read dmem file: " << ext_dmem << "\n";
            return 1;
        }
        RunConfig cfg;
        cfg.name       = ext_imem;
        cfg.max_cycles = max_cycles;
        cfg.verbose    = verbose;
        cfg.vcd_path   = vcd_path;
        auto st = use_tohost ? run_tohost(imem, dmem, cfg) : run_difftest(imem, dmem, cfg);
        if (st.passed) {
            double ipc = st.cycles ? static_cast<double>(st.commits) / st.cycles : 0.0;
            if (st.has_kernel && st.kernel_cycles > 0) {
                double kipc = static_cast<double>(st.kernel_commits) / st.kernel_cycles;
                double p0 = 100.0 * st.k_cyc_0c / st.kernel_cycles;
                double p1 = 100.0 * st.k_cyc_1c / st.kernel_cycles;
                double p2 = 100.0 * st.k_cyc_2c / st.kernel_cycles;
                std::cout << "[PASS] " << cfg.name
                          << " kernel=(" << st.kernel_commits << " insns, " << st.kernel_cycles
                          << " cyc, IPC=" << std::fixed << std::setprecision(3) << kipc
                          << ", 0/1/2-ret=" << std::setprecision(0) << p0 << "%/" << p1 << "%/" << p2 << "%)"
                          << " total=(" << st.commits << " insns, " << st.cycles
                          << " cyc, IPC=" << std::setprecision(2) << ipc << ")\n";
            } else {
                std::cout << "[PASS] " << cfg.name << " (" << st.commits << " commits, "
                          << st.cycles << " cycles, IPC=" << std::fixed << std::setprecision(2) << ipc << ")\n";
            }
            passed++;
        } else {
            std::cerr << "[FAIL] " << cfg.name << ": " << st.error << "\n";
            failed++;
        }
    }

    // Mode 2: Directed tests
    if (run_all || !single_test.empty()) {
        bool found = false;
        for (const auto& t : DIRECTED_TESTS) {
            if (!single_test.empty() && t.name != single_test) continue;
            found = true;
            Program p = t.build();
            RunConfig cfg;
            cfg.name              = t.name;
            cfg.max_cycles        = max_cycles;
            cfg.post_drain_cycles = t.post_drain;
            cfg.verbose           = verbose;
            cfg.vcd_path          = vcd_path;
            auto st = run_difftest(p.imem, p.dmem, cfg);
            if (st.passed) {
                double ipc = st.cycles ? static_cast<double>(st.commits) / st.cycles : 0.0;
                std::cout << "[PASS] " << std::left << std::setw(26) << t.name
                          << " (" << std::setw(4) << std::right << st.commits << " commits, "
                          << std::setw(5) << st.cycles << " cycles, IPC="
                          << std::fixed << std::setprecision(2) << ipc << ")\n";
                passed++;
            } else {
                std::cerr << "[FAIL] " << t.name << ": " << st.error << "\n";
                failed++;
            }
        }
        if (!single_test.empty() && !found) {
            std::cerr << "[ERROR] Unknown test name: " << single_test << "\n";
            return 2;
        }
    }

    // Mode 3: Constrained-random Difftest fuzzer
    if (fuzz_count > 0) {
        uint64_t total_commits = 0;
        uint64_t total_cycles  = 0;
        int fuzz_pass = 0;
        for (int i = 0; i < fuzz_count; i++) {
            uint32_t seed = fuzz_seed + static_cast<uint32_t>(i);
            Program p = generate_random_program(seed, fuzz_len);
            RunConfig cfg;
            cfg.name       = "fuzz_seed_" + std::to_string(seed);
            cfg.max_cycles = max_cycles;
            cfg.verbose    = verbose;
            cfg.vcd_path   = (fuzz_count == 1) ? vcd_path : "";
            auto st = run_difftest(p.imem, p.dmem, cfg);
            if (st.passed) {
                fuzz_pass++;
                passed++;
                total_commits += st.commits;
                total_cycles  += st.cycles;
            } else {
                std::cerr << "[FAIL] " << cfg.name << " (reproduce with --fuzz 1 --seed " << seed
                          << " --len " << fuzz_len << " --vcd fail.vcd):\n"
                          << st.error << "\n";
                failed++;
                break;
            }
        }
        if (fuzz_pass == fuzz_count) {
            double ipc = total_cycles ? static_cast<double>(total_commits) / total_cycles : 0.0;
            std::cout << "[PASS] fuzz (" << fuzz_pass << "/" << fuzz_count
                      << " random programs, " << total_commits << " total commits, avg IPC="
                      << std::fixed << std::setprecision(2) << ipc << ")\n";
        }
    }

    std::cout << "\nSummary: " << passed << " passed, " << failed << " failed.\n";
    return (failed == 0) ? 0 : 1;
}
