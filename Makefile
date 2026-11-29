# Verilator + C++ Verification Makefile for the Dodo RV32I OoO Core

VERILATOR    ?= verilator
RISCV_GCC    ?= riscv64-unknown-elf-gcc
PYTHON3      ?= python3

BUILD_DIR    := build
OBJ_DIR      := $(BUILD_DIR)/obj_dir
SIM_BIN      := $(OBJ_DIR)/Vtb_top
ARCH_OBJ_DIR := $(BUILD_DIR)/obj_dir_arch
ARCH_SIM_BIN := $(ARCH_OBJ_DIR)/Vtb_top
QEMU_RV32    ?= qemu-riscv32

RTL_SRCS     := \
	src/pkg/riscv_pkg.sv \
	src/branch_predictor.sv \
	src/fetch.sv \
	src/decoder.sv \
	src/rename_table.sv \
	src/regfile_arf.sv \
	src/rename_dispatch.sv \
	src/rob.sv \
	src/issue_queue.sv \
	src/alu_unit.sv \
	src/alu_branch_unit.sv \
	src/lsu.sv \
	src/dodo.sv \
	tb/tb_top.sv

CPP_SRCS     := $(CURDIR)/tb/difftest_main.cpp

VFLAGS       := --cc --exe --build --trace -j 0 \
                --top-module tb_top \
                --Mdir $(OBJ_DIR) \
                -Wall -Wno-DECLFILENAME -Wno-UNUSED -Wno-UNDRIVEN -Wno-PINCONNECTEMPTY \
                -CFLAGS "-std=c++17 -O2 -I$(CURDIR)/tb"

N            ?= 200
SEED         ?= 1
LEN          ?= 80
TEST         ?= ooo_branch_flush_slot0
SRC          ?= tb/programs/sample_fib_sort.c

.PHONY: all build lint setup-tests test official directed fuzz run-c riscv-tests arch-tests benchmarks perf waves clean

RV32UI_DIR   := third_party/riscv-tests/isa/rv32ui
RV32UI_TESTS := simple add addi and andi auipc beq bge bgeu blt bltu bne \
                jal jalr lb lbu ld_st lh lhu lui lw or ori sb sh \
                sll slli slt slti sltiu sltu sra srai srl srli st_ld sub sw xor xori

ARCH_DIR     := third_party/riscv-arch-test/tests/rv32i/I
ARCH_TESTS   := I-add-00 I-addi-00 I-and-00 I-andi-00 I-auipc-00 \
                I-beq-00 I-bge-00 I-bgeu-00 I-blt-00 I-bltu-00 I-bne-00 \
                I-jal-00 I-jalr-00 I-lb-00 I-lbu-00 I-lh-00 I-lhu-00 \
                I-lui-00 I-lw-00 I-nop-00 I-or-00 I-ori-00 \
                I-sb-00 I-sh-00 I-sll-00 I-slli-00 I-slt-00 I-slti-00 \
                I-sltiu-00 I-sltu-00 I-sra-00 I-srai-00 I-srl-00 I-srli-00 \
                I-sub-00 I-sw-00 I-xor-00 I-xori-00

BENCH_DIR    := third_party/riscv-tests/benchmarks

all: test

lint:
	$(VERILATOR) --lint-only --top-module dodo -Wall -Wno-DECLFILENAME -Wno-UNUSED -Wno-UNDRIVEN $(filter-out tb/tb_top.sv,$(RTL_SRCS))

setup-tests:
	@mkdir -p third_party
	@if [ ! -d third_party/riscv-tests ]; then \
		git clone --depth 1 https://github.com/riscv-software-src/riscv-tests.git third_party/riscv-tests; \
	fi
	@if [ ! -d third_party/riscv-arch-test ]; then \
		git clone --depth 1 https://github.com/riscv-non-isa/riscv-arch-test.git third_party/riscv-arch-test; \
	fi

build: $(SIM_BIN)

$(SIM_BIN): $(RTL_SRCS) $(CPP_SRCS) tb/rv32i_isa.hpp
	@mkdir -p $(BUILD_DIR)
	$(VERILATOR) $(VFLAGS) $(RTL_SRCS) $(CPP_SRCS)

$(ARCH_SIM_BIN): $(RTL_SRCS) tb/arch_runner.cpp
	@mkdir -p $(BUILD_DIR)
	$(VERILATOR) --cc --exe --build -j 0 --top-module tb_top \
		--Mdir $(ARCH_OBJ_DIR) \
		-GIMEM_WORDS=32768 -GDMEM_WORDS=32768 \
		-Wall -Wno-DECLFILENAME -Wno-UNUSED -Wno-UNDRIVEN -Wno-PINCONNECTEMPTY \
		-CFLAGS "-std=c++17 -O2" \
		$(RTL_SRCS) $(CURDIR)/tb/arch_runner.cpp

directed: $(SIM_BIN)
	@mkdir -p $(BUILD_DIR)/run
	cd $(BUILD_DIR)/run && $(CURDIR)/$(SIM_BIN) --all

fuzz: $(SIM_BIN)
	@mkdir -p $(BUILD_DIR)/run
	cd $(BUILD_DIR)/run && $(CURDIR)/$(SIM_BIN) --fuzz $(N) --seed $(SEED) --len $(LEN)

run-c: $(SIM_BIN)
	@mkdir -p $(BUILD_DIR)/prog $(BUILD_DIR)/run
	$(RISCV_GCC) -march=rv32i -mabi=ilp32 -O2 -nostdlib -ffreestanding \
		-T tb/programs/link.ld tb/programs/crt0.S $(SRC) -o $(BUILD_DIR)/prog/test.elf
	$(PYTHON3) tb/elf_to_mem.py $(BUILD_DIR)/prog/test.elf $(BUILD_DIR)/prog/imem.mem $(BUILD_DIR)/prog/dmem.mem
	cd $(BUILD_DIR)/run && $(CURDIR)/$(SIM_BIN) --imem $(CURDIR)/$(BUILD_DIR)/prog/imem.mem --dmem $(CURDIR)/$(BUILD_DIR)/prog/dmem.mem

riscv-tests: $(SIM_BIN)
	@mkdir -p $(BUILD_DIR)/rv32ui $(BUILD_DIR)/run
	@pass=0; fail=0; \
	for t in $(RV32UI_TESTS); do \
		$(RISCV_GCC) -march=rv32i -mabi=ilp32 -nostdlib -nostartfiles -ffreestanding \
			-Itb/riscv_tests_env -Ithird_party/riscv-tests/isa/macros/scalar \
			-T tb/riscv_tests_env/link.ld $(RV32UI_DIR)/$$t.S -o $(BUILD_DIR)/rv32ui/$$t.elf || { fail=$$((fail+1)); continue; }; \
		$(PYTHON3) tb/elf_to_mem.py $(BUILD_DIR)/rv32ui/$$t.elf $(BUILD_DIR)/rv32ui/$$t.imem $(BUILD_DIR)/rv32ui/$$t.dmem || { fail=$$((fail+1)); continue; }; \
		if (cd $(BUILD_DIR)/run && $(CURDIR)/$(SIM_BIN) --tohost --imem $(CURDIR)/$(BUILD_DIR)/rv32ui/$$t.imem --dmem $(CURDIR)/$(BUILD_DIR)/rv32ui/$$t.dmem | grep -q "^\[PASS\]"); then \
			printf "[PASS] rv32ui-%-8s\n" $$t; \
			pass=$$((pass+1)); \
		else \
			printf "[FAIL] rv32ui-%-8s\n" $$t; \
			(cd $(BUILD_DIR)/run && $(CURDIR)/$(SIM_BIN) --tohost --imem $(CURDIR)/$(BUILD_DIR)/rv32ui/$$t.imem --dmem $(CURDIR)/$(BUILD_DIR)/rv32ui/$$t.dmem); \
			fail=$$((fail+1)); \
		fi; \
	done; \
	echo ""; echo "Official riscv-tests (rv32ui): $$pass passed, $$fail failed."; \
	test $$fail -eq 0

arch-tests: $(ARCH_SIM_BIN)
	@mkdir -p $(BUILD_DIR)/arch $(BUILD_DIR)/run_arch
	@pass=0; fail=0; \
	for t in $(ARCH_TESTS); do \
		$(RISCV_GCC) -march=rv32i -mabi=ilp32 -nostdlib -nostartfiles -ffreestanding -DQEMU_MODEL \
			-Itb/arch_test_env -T tb/arch_test_env/link.ld $(ARCH_DIR)/$$t.S -o $(BUILD_DIR)/arch/$$t.qemu.elf || { fail=$$((fail+1)); continue; }; \
		$(RISCV_GCC) -march=rv32i -mabi=ilp32 -nostdlib -nostartfiles -ffreestanding -DRTL_MODEL \
			-Itb/arch_test_env -T tb/arch_test_env/link.ld $(ARCH_DIR)/$$t.S -o $(BUILD_DIR)/arch/$$t.rtl.elf || { fail=$$((fail+1)); continue; }; \
		$(QEMU_RV32) $(BUILD_DIR)/arch/$$t.qemu.elf > $(BUILD_DIR)/arch/$$t.qemu.sig || { printf "[FAIL] arch-%-12s (qemu error)\n" $$t; fail=$$((fail+1)); continue; }; \
		$(PYTHON3) tb/elf_to_mem.py --imem-words 32768 --dmem-words 32768 --dmem-base 0x80020000 \
			$(BUILD_DIR)/arch/$$t.rtl.elf $(BUILD_DIR)/arch/$$t.imem $(BUILD_DIR)/arch/$$t.dmem || { fail=$$((fail+1)); continue; }; \
		out=$$(cd $(BUILD_DIR)/run_arch && $(CURDIR)/$(ARCH_SIM_BIN) --imem $(CURDIR)/$(BUILD_DIR)/arch/$$t.imem --dmem $(CURDIR)/$(BUILD_DIR)/arch/$$t.dmem --sig-out $(CURDIR)/$(BUILD_DIR)/arch/$$t.rtl.sig 2>&1); \
		if echo "$$out" | grep -q "^\[PASS\]" && cmp -s $(BUILD_DIR)/arch/$$t.qemu.sig $(BUILD_DIR)/arch/$$t.rtl.sig; then \
			printf "[PASS] arch-%-12s %s\n" $$t "$$(echo "$$out" | sed 's/^\[PASS\] //')"; \
			pass=$$((pass+1)); \
		else \
			printf "[FAIL] arch-%-12s %s\n" $$t "$$out"; \
			fail=$$((fail+1)); \
		fi; \
	done; \
	echo ""; echo "Official riscv-arch-test (rv32i/I vs QEMU): $$pass passed, $$fail failed."; \
	test $$fail -eq 0

benchmarks: $(SIM_BIN) $(ARCH_SIM_BIN)
	@mkdir -p $(BUILD_DIR)/bench $(BUILD_DIR)/run $(BUILD_DIR)/run_arch
	@pass=0; fail=0; \
	run_b() { \
		name=$$1; mode=$$2; shift 2; \
		if [ "$$mode" = "8k" ]; then \
			ld=tb/benchmarks_env/link_8k.ld; iw=2048; dw=2048; db=0x80002000; bin=$(CURDIR)/$(SIM_BIN); rdir=$(BUILD_DIR)/run; \
		else \
			ld=tb/benchmarks_env/link_large.ld; iw=32768; dw=32768; db=0x80020000; bin=$(CURDIR)/$(ARCH_SIM_BIN); rdir=$(BUILD_DIR)/run_arch; \
		fi; \
		$(RISCV_GCC) -march=rv32i -mabi=ilp32 -O2 -nostdlib -nostartfiles -ffreestanding \
			-Itb/benchmarks_env -I$(BENCH_DIR)/$$name -T $$ld tb/benchmarks_env/crt0.S "$$@" -o $(BUILD_DIR)/bench/$$name.elf || { printf "[FAIL] bench-%-10s (compile)\n" $$name; fail=$$((fail+1)); return; }; \
		$(PYTHON3) tb/elf_to_mem.py --imem-words $$iw --dmem-words $$dw --dmem-base $$db \
			$(BUILD_DIR)/bench/$$name.elf $(BUILD_DIR)/bench/$$name.imem $(BUILD_DIR)/bench/$$name.dmem || { printf "[FAIL] bench-%-10s (elf2mem)\n" $$name; fail=$$((fail+1)); return; }; \
		out=$$(cd $$rdir && $$bin --tohost --max-cycles 2000000 --imem $(CURDIR)/$(BUILD_DIR)/bench/$$name.imem --dmem $(CURDIR)/$(BUILD_DIR)/bench/$$name.dmem 2>&1); \
		if echo "$$out" | grep -q "^\[PASS\]"; then \
			printf "[PASS] bench-%-10s [%s] %s\n" $$name $$mode "$$(echo "$$out" | grep "^\[PASS\]" | sed 's/^\[PASS\] //')"; \
			pass=$$((pass+1)); \
		else \
			printf "[FAIL] bench-%-10s [%s] %s\n" $$name $$mode "$$out"; \
			fail=$$((fail+1)); \
		fi; \
	}; \
	run_b towers   8k    $(BENCH_DIR)/towers/towers_main.c; \
	run_b multiply 8k    $(BENCH_DIR)/multiply/multiply_main.c $(BENCH_DIR)/multiply/multiply.c; \
	run_b vvadd    8k    $(BENCH_DIR)/vvadd/vvadd_main.c; \
	run_b median   8k    $(BENCH_DIR)/median/median_main.c $(BENCH_DIR)/median/median.c; \
	run_b qsort    large $(BENCH_DIR)/qsort/qsort_main.c; \
	echo ""; echo "Official riscv-tests benchmarks: $$pass passed, $$fail failed."; \
	test $$fail -eq 0

LABEL        ?= snapshot

waves: $(SIM_BIN)
	@mkdir -p $(BUILD_DIR)/run
	cd $(BUILD_DIR)/run && $(CURDIR)/$(SIM_BIN) --test $(TEST) --vcd $(CURDIR)/$(BUILD_DIR)/$(TEST).vcd
	@echo "Waveform written to $(BUILD_DIR)/$(TEST).vcd"

test: directed fuzz run-c

perf:
	$(PYTHON3) tb/record_perf.py --label "$(LABEL)"

official: riscv-tests arch-tests benchmarks

clean:
	rm -rf $(BUILD_DIR)
