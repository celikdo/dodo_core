#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace rv32i {

constexpr uint32_t PC_LO      = 0x80000000u;
constexpr uint32_t PC_HI      = 0x80002000u;
constexpr size_t   MEM_WORDS  = 2048;
constexpr uint32_t EBREAK_INS = 0x00100073u;
constexpr uint32_t NOP_INS    = 0x00000013u;

// -----------------------------------------------------------------------------
// Standard RV32I Instruction Encoders
// -----------------------------------------------------------------------------
inline uint32_t enc_r(uint32_t f7, uint32_t rs2, uint32_t rs1, uint32_t f3, uint32_t rd, uint32_t op = 0x33u) {
    return ((f7 & 0x7Fu) << 25) | ((rs2 & 0x1Fu) << 20) | ((rs1 & 0x1Fu) << 15) |
           ((f3 & 0x7u) << 12) | ((rd & 0x1Fu) << 7) | (op & 0x7Fu);
}

inline uint32_t enc_i(int32_t imm, uint32_t rs1, uint32_t f3, uint32_t rd, uint32_t op) {
    uint32_t u = static_cast<uint32_t>(imm) & 0xFFFu;
    return (u << 20) | ((rs1 & 0x1Fu) << 15) | ((f3 & 0x7u) << 12) | ((rd & 0x1Fu) << 7) | (op & 0x7Fu);
}

inline uint32_t enc_s(int32_t imm, uint32_t rs2, uint32_t rs1, uint32_t f3, uint32_t op = 0x23u) {
    uint32_t u = static_cast<uint32_t>(imm) & 0xFFFu;
    return (((u >> 5) & 0x7Fu) << 25) | ((rs2 & 0x1Fu) << 20) | ((rs1 & 0x1Fu) << 15) |
           ((f3 & 0x7u) << 12) | ((u & 0x1Fu) << 7) | (op & 0x7Fu);
}

inline uint32_t enc_b(int32_t imm, uint32_t rs2, uint32_t rs1, uint32_t f3, uint32_t op = 0x63u) {
    uint32_t u = static_cast<uint32_t>(imm);
    uint32_t b12   = (u >> 12) & 0x1u;
    uint32_t b10_5 = (u >> 5) & 0x3Fu;
    uint32_t b4_1  = (u >> 1) & 0xFu;
    uint32_t b11   = (u >> 11) & 0x1u;
    return (b12 << 31) | (b10_5 << 25) | ((rs2 & 0x1Fu) << 20) | ((rs1 & 0x1Fu) << 15) |
           ((f3 & 0x7u) << 12) | (b4_1 << 8) | (b11 << 7) | (op & 0x7Fu);
}

inline uint32_t enc_u(uint32_t imm_hi20_shifted, uint32_t rd, uint32_t op) {
    return (imm_hi20_shifted & 0xFFFFF000u) | ((rd & 0x1Fu) << 7) | (op & 0x7Fu);
}

inline uint32_t enc_j(int32_t imm, uint32_t rd, uint32_t op = 0x6Fu) {
    uint32_t u = static_cast<uint32_t>(imm);
    uint32_t b20    = (u >> 20) & 0x1u;
    uint32_t b10_1  = (u >> 1) & 0x3FFu;
    uint32_t b11    = (u >> 11) & 0x1u;
    uint32_t b19_12 = (u >> 12) & 0xFFu;
    return (b20 << 31) | (b10_1 << 21) | (b11 << 20) | (b19_12 << 12) | ((rd & 0x1Fu) << 7) | (op & 0x7Fu);
}

// Convenience helpers for all 37 RV32I instructions
inline uint32_t LUI  (uint32_t rd, uint32_t imm)                     { return enc_u(imm, rd, 0x37u); }
inline uint32_t AUIPC(uint32_t rd, uint32_t imm)                     { return enc_u(imm, rd, 0x17u); }
inline uint32_t JAL  (uint32_t rd, int32_t imm)                      { return enc_j(imm, rd); }
inline uint32_t JALR (uint32_t rd, uint32_t rs1, int32_t imm)        { return enc_i(imm, rs1, 0, rd, 0x67u); }

inline uint32_t BEQ  (uint32_t rs1, uint32_t rs2, int32_t imm)       { return enc_b(imm, rs2, rs1, 0); }
inline uint32_t BNE  (uint32_t rs1, uint32_t rs2, int32_t imm)       { return enc_b(imm, rs2, rs1, 1); }
inline uint32_t BLT  (uint32_t rs1, uint32_t rs2, int32_t imm)       { return enc_b(imm, rs2, rs1, 4); }
inline uint32_t BGE  (uint32_t rs1, uint32_t rs2, int32_t imm)       { return enc_b(imm, rs2, rs1, 5); }
inline uint32_t BLTU (uint32_t rs1, uint32_t rs2, int32_t imm)       { return enc_b(imm, rs2, rs1, 6); }
inline uint32_t BGEU (uint32_t rs1, uint32_t rs2, int32_t imm)       { return enc_b(imm, rs2, rs1, 7); }

inline uint32_t LB   (uint32_t rd, uint32_t rs1, int32_t imm)        { return enc_i(imm, rs1, 0, rd, 0x03u); }
inline uint32_t LH   (uint32_t rd, uint32_t rs1, int32_t imm)        { return enc_i(imm, rs1, 1, rd, 0x03u); }
inline uint32_t LW   (uint32_t rd, uint32_t rs1, int32_t imm)        { return enc_i(imm, rs1, 2, rd, 0x03u); }
inline uint32_t LBU  (uint32_t rd, uint32_t rs1, int32_t imm)        { return enc_i(imm, rs1, 4, rd, 0x03u); }
inline uint32_t LHU  (uint32_t rd, uint32_t rs1, int32_t imm)        { return enc_i(imm, rs1, 5, rd, 0x03u); }

inline uint32_t SB   (uint32_t rs2, uint32_t rs1, int32_t imm)       { return enc_s(imm, rs2, rs1, 0); }
inline uint32_t SH   (uint32_t rs2, uint32_t rs1, int32_t imm)       { return enc_s(imm, rs2, rs1, 1); }
inline uint32_t SW   (uint32_t rs2, uint32_t rs1, int32_t imm)       { return enc_s(imm, rs2, rs1, 2); }

inline uint32_t ADDI (uint32_t rd, uint32_t rs1, int32_t imm)        { return enc_i(imm, rs1, 0, rd, 0x13u); }
inline uint32_t SLTI (uint32_t rd, uint32_t rs1, int32_t imm)        { return enc_i(imm, rs1, 2, rd, 0x13u); }
inline uint32_t SLTIU(uint32_t rd, uint32_t rs1, int32_t imm)        { return enc_i(imm, rs1, 3, rd, 0x13u); }
inline uint32_t XORI (uint32_t rd, uint32_t rs1, int32_t imm)        { return enc_i(imm, rs1, 4, rd, 0x13u); }
inline uint32_t ORI  (uint32_t rd, uint32_t rs1, int32_t imm)        { return enc_i(imm, rs1, 6, rd, 0x13u); }
inline uint32_t ANDI (uint32_t rd, uint32_t rs1, int32_t imm)        { return enc_i(imm, rs1, 7, rd, 0x13u); }
inline uint32_t SLLI (uint32_t rd, uint32_t rs1, uint32_t shamt)     { return enc_r(0x00u, shamt & 0x1Fu, rs1, 1, rd, 0x13u); }
inline uint32_t SRLI (uint32_t rd, uint32_t rs1, uint32_t shamt)     { return enc_r(0x00u, shamt & 0x1Fu, rs1, 5, rd, 0x13u); }
inline uint32_t SRAI (uint32_t rd, uint32_t rs1, uint32_t shamt)     { return enc_r(0x20u, shamt & 0x1Fu, rs1, 5, rd, 0x13u); }

inline uint32_t ADD  (uint32_t rd, uint32_t rs1, uint32_t rs2)       { return enc_r(0x00u, rs2, rs1, 0, rd); }
inline uint32_t SUB  (uint32_t rd, uint32_t rs1, uint32_t rs2)       { return enc_r(0x20u, rs2, rs1, 0, rd); }
inline uint32_t SLL  (uint32_t rd, uint32_t rs1, uint32_t rs2)       { return enc_r(0x00u, rs2, rs1, 1, rd); }
inline uint32_t SLT  (uint32_t rd, uint32_t rs1, uint32_t rs2)       { return enc_r(0x00u, rs2, rs1, 2, rd); }
inline uint32_t SLTU (uint32_t rd, uint32_t rs1, uint32_t rs2)       { return enc_r(0x00u, rs2, rs1, 3, rd); }
inline uint32_t XOR  (uint32_t rd, uint32_t rs1, uint32_t rs2)       { return enc_r(0x00u, rs2, rs1, 4, rd); }
inline uint32_t SRL  (uint32_t rd, uint32_t rs1, uint32_t rs2)       { return enc_r(0x00u, rs2, rs1, 5, rd); }
inline uint32_t SRA  (uint32_t rd, uint32_t rs1, uint32_t rs2)       { return enc_r(0x20u, rs2, rs1, 5, rd); }
inline uint32_t OR   (uint32_t rd, uint32_t rs1, uint32_t rs2)       { return enc_r(0x00u, rs2, rs1, 6, rd); }
inline uint32_t AND  (uint32_t rd, uint32_t rs1, uint32_t rs2)       { return enc_r(0x00u, rs2, rs1, 7, rd); }

// -----------------------------------------------------------------------------
// Expected Commit Record (matches riscv_pkg::commit_t)
// -----------------------------------------------------------------------------
struct CommitRecord {
    uint32_t pc       = 0;
    uint32_t instr    = 0;
    uint8_t  reg_addr = 0;
    uint32_t reg_data = 0;
    uint32_t mem_addr = 0;
    uint32_t mem_data = 0;
    bool     mem_wrt  = false;
};

// -----------------------------------------------------------------------------
// In-Order Golden RV32I Reference Model (ISS)
// -----------------------------------------------------------------------------
class GoldenRV32I {
public:
    std::array<uint32_t, 32>        regs{};
    std::array<uint32_t, MEM_WORDS> imem{};
    std::array<uint32_t, MEM_WORDS> dmem{};
    uint32_t                        pc = PC_LO;

    void reset(const std::array<uint32_t, MEM_WORDS>& imem_init,
               const std::array<uint32_t, MEM_WORDS>& dmem_init) {
        regs.fill(0);
        imem = imem_init;
        dmem = dmem_init;
        pc   = PC_LO;
    }

    static inline int32_t sext(uint32_t val, int bits) {
        uint32_t mask = 1u << (bits - 1);
        return static_cast<int32_t>((val ^ mask) - mask);
    }

    // Advance until the next valid RV32I instruction commits (skipping invalid
    // words just like the RTL decoder, and stopping at EBREAK or PC out of range).
    // Returns false when no more valid instructions will commit.
    bool step(CommitRecord& out) {
        int skipped = 0;
        while (pc >= PC_LO && pc < PC_HI) {
            uint32_t idx   = (pc >> 2) & 0x7FFu;
            uint32_t instr = imem[idx];

            // Treat EBREAK as clean test halt sentinel (decodes as valid=0 in RTL)
            if (instr == EBREAK_INS) {
                return false;
            }

            CommitRecord rec{};
            rec.pc    = pc;
            rec.instr = instr;

            uint32_t opcode = instr & 0x7Fu;
            uint32_t rd     = (instr >> 7) & 0x1Fu;
            uint32_t f3     = (instr >> 12) & 0x7u;
            uint32_t rs1    = (instr >> 15) & 0x1Fu;
            uint32_t rs2    = (instr >> 20) & 0x1Fu;
            uint32_t f7     = (instr >> 25) & 0x7Fu;

            uint32_t v1 = regs[rs1];
            uint32_t v2 = regs[rs2];

            uint32_t next_pc = pc + 4u;
            bool     valid   = false;
            bool     rd_used = false;
            uint32_t rd_val  = 0;

            switch (opcode) {
                case 0x37u: { // LUI
                    valid   = true;
                    rd_used = true;
                    rd_val  = instr & 0xFFFFF000u;
                    break;
                }
                case 0x17u: { // AUIPC
                    valid   = true;
                    rd_used = true;
                    rd_val  = pc + (instr & 0xFFFFF000u);
                    break;
                }
                case 0x6Fu: { // JAL
                    valid   = true;
                    rd_used = true;
                    rd_val  = pc + 4u;
                    uint32_t imm = (((instr >> 31) & 0x1u) << 20) |
                                   (((instr >> 12) & 0xFFu) << 12) |
                                   (((instr >> 20) & 0x1u) << 11) |
                                   (((instr >> 21) & 0x3FFu) << 1);
                    next_pc = pc + static_cast<uint32_t>(sext(imm, 21));
                    break;
                }
                case 0x67u: { // JALR
                    if (f3 == 0) {
                        valid   = true;
                        rd_used = true;
                        rd_val  = pc + 4u;
                        int32_t imm = sext((instr >> 20) & 0xFFFu, 12);
                        next_pc = (v1 + static_cast<uint32_t>(imm)) & ~1u;
                    }
                    break;
                }
                case 0x63u: { // BRANCH
                    uint32_t imm = (((instr >> 31) & 0x1u) << 12) |
                                   (((instr >> 7) & 0x1u) << 11) |
                                   (((instr >> 25) & 0x3Fu) << 5) |
                                   (((instr >> 8) & 0xFu) << 1);
                    int32_t off = sext(imm, 13);
                    bool taken = false;
                    switch (f3) {
                        case 0: valid = true; taken = (v1 == v2); break;
                        case 1: valid = true; taken = (v1 != v2); break;
                        case 4: valid = true; taken = (static_cast<int32_t>(v1) <  static_cast<int32_t>(v2)); break;
                        case 5: valid = true; taken = (static_cast<int32_t>(v1) >= static_cast<int32_t>(v2)); break;
                        case 6: valid = true; taken = (v1 <  v2); break;
                        case 7: valid = true; taken = (v1 >= v2); break;
                        default: break;
                    }
                    if (valid && taken) {
                        next_pc = pc + static_cast<uint32_t>(off);
                    }
                    break;
                }
                case 0x03u: { // LOAD
                    int32_t  imm  = sext((instr >> 20) & 0xFFFu, 12);
                    uint32_t addr = v1 + static_cast<uint32_t>(imm);
                    uint32_t word = dmem[(addr >> 2) & 0x7FFu];
                    uint32_t bsel = addr & 0x3u;
                    uint32_t data = 0;
                    switch (f3) {
                        case 0: { // LB
                            valid = true;
                            uint32_t b = (word >> (bsel * 8)) & 0xFFu;
                            data = static_cast<uint32_t>(sext(b, 8));
                            break;
                        }
                        case 1: { // LH
                            valid = true;
                            uint32_t h = (addr & 2u) ? ((word >> 16) & 0xFFFFu) : (word & 0xFFFFu);
                            data = static_cast<uint32_t>(sext(h, 16));
                            break;
                        }
                        case 2: { // LW
                            valid = true;
                            data  = word;
                            break;
                        }
                        case 4: { // LBU
                            valid = true;
                            data  = (word >> (bsel * 8)) & 0xFFu;
                            break;
                        }
                        case 5: { // LHU
                            valid = true;
                            data  = (addr & 2u) ? ((word >> 16) & 0xFFFFu) : (word & 0xFFFFu);
                            break;
                        }
                        default: break;
                    }
                    if (valid) {
                        rd_used      = true;
                        rd_val       = data;
                        rec.mem_addr = addr;
                        rec.mem_data = data;
                        rec.mem_wrt  = false;
                    }
                    break;
                }
                case 0x23u: { // STORE
                    uint32_t imm_u = (((instr >> 25) & 0x7Fu) << 5) | ((instr >> 7) & 0x1Fu);
                    int32_t  imm   = sext(imm_u, 12);
                    uint32_t addr  = v1 + static_cast<uint32_t>(imm);
                    uint32_t widx  = (addr >> 2) & 0x7FFu;
                    uint32_t bsel  = addr & 0x3u;
                    switch (f3) {
                        case 0: { // SB
                            valid = true;
                            uint32_t shift = bsel * 8u;
                            dmem[widx] = (dmem[widx] & ~(0xFFu << shift)) | ((v2 & 0xFFu) << shift);
                            break;
                        }
                        case 1: { // SH
                            valid = true;
                            uint32_t shift = (addr & 2u) ? 16u : 0u;
                            dmem[widx] = (dmem[widx] & ~(0xFFFFu << shift)) | ((v2 & 0xFFFFu) << shift);
                            break;
                        }
                        case 2: { // SW
                            valid      = true;
                            dmem[widx] = v2;
                            break;
                        }
                        default: break;
                    }
                    if (valid) {
                        rec.mem_addr = addr;
                        rec.mem_data = v2;
                        rec.mem_wrt  = true;
                    }
                    break;
                }
                case 0x13u: { // OP-IMM
                    int32_t  imm   = sext((instr >> 20) & 0xFFFu, 12);
                    uint32_t uimm  = static_cast<uint32_t>(imm);
                    uint32_t shamt = (instr >> 20) & 0x1Fu;
                    switch (f3) {
                        case 0: valid = true; rd_val = v1 + uimm; break;
                        case 2: valid = true; rd_val = (static_cast<int32_t>(v1) < imm) ? 1u : 0u; break;
                        case 3: valid = true; rd_val = (v1 < uimm) ? 1u : 0u; break;
                        case 4: valid = true; rd_val = v1 ^ uimm; break;
                        case 6: valid = true; rd_val = v1 | uimm; break;
                        case 7: valid = true; rd_val = v1 & uimm; break;
                        case 1:
                            if (f7 == 0x00u) { valid = true; rd_val = v1 << shamt; }
                            break;
                        case 5:
                            if (f7 == 0x00u) { valid = true; rd_val = v1 >> shamt; }
                            else if (f7 == 0x20u) { valid = true; rd_val = static_cast<uint32_t>(static_cast<int32_t>(v1) >> shamt); }
                            break;
                        default: break;
                    }
                    if (valid) rd_used = true;
                    break;
                }
                case 0x33u: { // OP (R-type)
                    uint32_t shamt = v2 & 0x1Fu;
                    if (f7 == 0x00u) {
                        switch (f3) {
                            case 0: valid = true; rd_val = v1 + v2; break;
                            case 1: valid = true; rd_val = v1 << shamt; break;
                            case 2: valid = true; rd_val = (static_cast<int32_t>(v1) < static_cast<int32_t>(v2)) ? 1u : 0u; break;
                            case 3: valid = true; rd_val = (v1 < v2) ? 1u : 0u; break;
                            case 4: valid = true; rd_val = v1 ^ v2; break;
                            case 5: valid = true; rd_val = v1 >> shamt; break;
                            case 6: valid = true; rd_val = v1 | v2; break;
                            case 7: valid = true; rd_val = v1 & v2; break;
                            default: break;
                        }
                    } else if (f7 == 0x20u) {
                        if (f3 == 0)      { valid = true; rd_val = v1 - v2; }
                        else if (f3 == 5) { valid = true; rd_val = static_cast<uint32_t>(static_cast<int32_t>(v1) >> shamt); }
                    }
                    if (valid) rd_used = true;
                    break;
                }
                default:
                    break;
            }

            if (!valid) {
                // Mirror RTL decoder: invalid words are skipped without committing
                pc += 4u;
                if (++skipped > static_cast<int>(MEM_WORDS)) return false;
                continue;
            }

            if (rd_used) {
                rec.reg_addr = static_cast<uint8_t>(rd);
                rec.reg_data = (rd != 0) ? rd_val : 0u;
                if (rd != 0) regs[rd] = rd_val;
            }

            pc  = next_pc;
            out = rec;
            return true;
        }
        return false;
    }
};

} // namespace rv32i
