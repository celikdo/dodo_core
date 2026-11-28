#include "Vtb_top.h"
#include "verilated.h"

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

static bool copy_file(const std::string& src, const std::string& dst) {
    std::ifstream ifs(src, std::ios::binary);
    std::ofstream ofs(dst, std::ios::binary);
    if (!ifs || !ofs) return false;
    ofs << ifs.rdbuf();
    return ofs.good();
}

int main(int argc, char** argv) {
    Verilated::commandArgs(argc, argv);

    std::string imem_path;
    std::string dmem_path;
    std::string sig_out_path;
    bool        tohost_only = false;
    int         max_cycles  = 500000;

    for (int i = 1; i < argc; i++) {
        std::string arg = argv[i];
        if (arg == "--imem" && i + 1 < argc)            { imem_path = argv[++i]; }
        else if (arg == "--dmem" && i + 1 < argc)       { dmem_path = argv[++i]; }
        else if (arg == "--sig-out" && i + 1 < argc)    { sig_out_path = argv[++i]; }
        else if (arg == "--tohost")                     { tohost_only = true; }
        else if (arg == "--max-cycles" && i + 1 < argc) { max_cycles = std::atoi(argv[++i]); }
        else {
            std::cerr << "Unknown argument: " << arg << "\n";
            return 2;
        }
    }

    if (imem_path.empty() || dmem_path.empty()) {
        std::cerr << "Usage: " << argv[0] << " --imem <file> --dmem <file> [--sig-out <file> | --tohost] [--max-cycles N]\n";
        return 2;
    }

    if (!copy_file(imem_path, "imem.mem") || !copy_file(dmem_path, "dmem.mem")) {
        std::cerr << "[FAIL] Failed to stage imem.mem / dmem.mem\n";
        return 1;
    }

    auto dut = std::make_unique<Vtb_top>();
    dut->clk_i  = 0;
    dut->rstn_i = 0;
    dut->addr_i = 0;
    dut->eval();

    for (int i = 0; i < 3; i++) {
        dut->clk_i = 1; dut->eval();
        dut->clk_i = 0; dut->eval();
    }
    dut->rstn_i = 1;
    dut->eval();

    uint64_t commits        = 0;
    uint64_t cycles         = 0;
    uint32_t last_commit_id = 0;
    int      idle_cycles    = 0;
    uint32_t tohost         = 0;
    bool     halted         = false;

    bool     stats_active   = false;
    bool     has_kernel     = false;
    uint64_t kernel_commits = 0;
    uint64_t kernel_cycles  = 0;
    uint64_t k_cyc_0c       = 0;
    uint64_t k_cyc_1c       = 0;
    uint64_t k_cyc_2c       = 0;

    auto is_stats_store = [](bool mem_wrt, uint32_t mem_addr) -> bool {
        return mem_wrt && (mem_addr == 0x80002004u || mem_addr == 0x80020004u);
    };

    for (int cyc = 0; cyc < max_cycles; cyc++) {
        cycles = static_cast<uint64_t>(cyc);
        int  k_commits_this_cyc = 0;
        bool was_active         = stats_active;

        auto process_slot = [&](bool valid, uint32_t id, bool mem_wrt,
                                uint32_t mem_addr, uint32_t mem_data) -> bool {
            if (!valid) return true;
            if (id <= last_commit_id) {
                std::cerr << "[FAIL] Non-monotonic commit id=" << id << "\n";
                return false;
            }
            last_commit_id = id;
            commits++;
            idle_cycles = 0;
            if (is_stats_store(mem_wrt, mem_addr)) {
                if (mem_data == 1u) {
                    stats_active = true;
                    has_kernel   = true;
                } else if (mem_data == 0u) {
                    stats_active = false;
                }
            } else if (stats_active) {
                kernel_commits++;
                k_commits_this_cyc++;
            }
            return true;
        };

        if (!process_slot(dut->commit0_valid_o, dut->commit0_id_o,
                          dut->commit0_mem_wrt_o, dut->commit0_mem_addr_o, dut->commit0_mem_data_o) ||
            !process_slot(dut->commit1_valid_o, dut->commit1_id_o,
                          dut->commit1_mem_wrt_o, dut->commit1_mem_addr_o, dut->commit1_mem_data_o)) {
            return 1;
        }
        if (was_active && stats_active) {
            kernel_cycles++;
            if (k_commits_this_cyc == 0) k_cyc_0c++;
            else if (k_commits_this_cyc == 1) k_cyc_1c++;
            else k_cyc_2c++;
        }
        if (!dut->commit0_valid_o && !dut->commit1_valid_o) {
            idle_cycles++;
        }

        dut->clk_i = 1; dut->eval();
        dut->clk_i = 0; dut->eval();

        dut->addr_i = 0;
        dut->eval();
        tohost = dut->data_o;
        if (tohost != 0 && idle_cycles >= 16) {
            halted = true;
            break;
        }
        if (idle_cycles > 500) {
            std::cerr << "[FAIL] Deadlock watchdog at cycle " << cyc << " (" << commits << " commits)\n";
            return 1;
        }
    }

    if (!halted) {
        std::cerr << "[FAIL] Timed out after " << max_cycles << " cycles (tohost=" << tohost << ")\n";
        return 1;
    }

    if (tohost != 1u) {
        std::cerr << "[FAIL] Non-pass tohost=0x" << std::hex << tohost
                  << " (code=" << std::dec << (tohost >> 1) << ")\n";
        return 1;
    }

    if (!sig_out_path.empty()) {
        dut->addr_i = 4; // DMEM[1] = sig_bytes
        dut->eval();
        uint32_t sig_bytes = dut->data_o;
        uint32_t sig_words = sig_bytes / 4u;

        std::ofstream ofs(sig_out_path, std::ios::binary);
        if (!ofs) {
            std::cerr << "[FAIL] Cannot open sig output: " << sig_out_path << "\n";
            return 1;
        }
        for (uint32_t i = 0; i < sig_words; i++) {
            dut->addr_i = 16u + i * 4u; // DMEM[4 + i] = rvtest_sig_begin[i]
            dut->eval();
            uint32_t w = dut->data_o;
            ofs.write(reinterpret_cast<const char*>(&w), 4);
        }
        ofs.close();
    }

    double ipc = cycles ? static_cast<double>(commits) / cycles : 0.0;
    if (has_kernel && kernel_cycles > 0) {
        double kipc = static_cast<double>(kernel_commits) / kernel_cycles;
        double p0   = 100.0 * k_cyc_0c / kernel_cycles;
        double p1   = 100.0 * k_cyc_1c / kernel_cycles;
        double p2   = 100.0 * k_cyc_2c / kernel_cycles;
        std::cout << "[PASS] kernel=(" << kernel_commits << " insns, " << kernel_cycles
                  << " cyc, IPC=" << std::fixed << std::setprecision(3) << kipc
                  << ", 0/1/2-ret=" << std::setprecision(0) << p0 << "%/" << p1 << "%/" << p2 << "%)"
                  << " total=(" << commits << " insns, " << cycles
                  << " cyc, IPC=" << std::setprecision(2) << ipc << ")\n";
    } else {
        std::cout << "[PASS] (" << commits << " commits, " << cycles
                  << " cycles, IPC=" << std::fixed << std::setprecision(2) << ipc << ")\n";
    }
    return 0;
}
