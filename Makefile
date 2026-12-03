# SPDX-License-Identifier: BSD-2-Clause
# Valance OS — Modern C23 build system

HOST_CC ?= gcc
CROSS_CC ?= clang
LLD ?= ld.lld
LLD_LINK ?= lld-link

# Strict ISO C23, no GNU dialect. Every warning here is one the tree already passes
# under both compilers, so a new one is a regression and stops the build.
WARN_FLAGS := -Wall -Wextra -Wpedantic -Werror -Wswitch-enum -Wshadow -Wconversion -Wsign-conversion \
              -Wstrict-prototypes -Wmissing-prototypes -Wundef -Wvla -Wimplicit-fallthrough -Wcast-qual \
              -Wformat=2 -Wnull-dereference -Wdouble-promotion
COMMON_FLAGS := -std=c23 -O2 $(WARN_FLAGS)
HOST_CFLAGS := $(COMMON_FLAGS)
HOST_DEPFLAGS := -MMD -MP
# Host links get HOST_CFLAGS too, so a flag needed at both steps (-fsanitize, -flto,
# --coverage) can be given once: make HOST_CFLAGS='-std=c23 -O1 -g -fsanitize=address'
HOST_LDFLAGS ?=
# tools/check_flaws.py builds its mutants with the same compiler and flags.
export HOST_CC HOST_CFLAGS HOST_LDFLAGS
UEFI_CFLAGS := --target=aarch64-unknown-windows $(COMMON_FLAGS) -MMD -MP -ffreestanding -fno-stack-protector -mno-stack-arg-probe
AARCH64_CFLAGS := --target=aarch64-none-elf $(COMMON_FLAGS) -MMD -MP -ffreestanding -fno-asynchronous-unwind-tables \
                  -fno-stack-protector -fno-pic -fno-pie -ffunction-sections -fdata-sections
KERN_CFLAGS := $(AARCH64_CFLAGS) -mgeneral-regs-only -mstrict-align -fno-jump-tables
KERN_DEBUG_CFLAGS := $(KERN_CFLAGS) -DQK_DEBUG
RV64_CFLAGS := --target=riscv64-none-elf -march=rv64gc -mabi=lp64 -mcmodel=medany $(COMMON_FLAGS) -MMD -MP -ffreestanding \
               -fno-asynchronous-unwind-tables -fno-stack-protector -ffunction-sections -fdata-sections
RV64_UEFI_CFLAGS := --target=riscv64-none-elf -march=rv64gc -mabi=lp64d -mcmodel=medany -fpic $(COMMON_FLAGS) -MMD -MP \
                    -ffreestanding -fno-asynchronous-unwind-tables -fno-stack-protector -ffunction-sections -fdata-sections
RV64_KERN_CFLAGS := $(RV64_CFLAGS) -fno-pic -fno-pie -fno-jump-tables
RV64_KERN_DEBUG_CFLAGS := $(RV64_KERN_CFLAGS) -DQK_DEBUG

BUILD := build

.DELETE_ON_ERROR:

.PHONY: all build-all clean test test-flaws test-boot test-boot-rv64 test-kernel test-kernel-rv64 \
        vimage machc loader loader-rv64 testkernel testkernel-rv64 qk qk-debug qk-rv64 qk-rv64-debug \
        compdb format format-check tidy lint

all: vimage machc loader loader-rv64 qk qk-rv64 compdb

$(BUILD) $(BUILD)/boot $(BUILD)/test $(BUILD)/gen $(BUILD)/kernel $(BUILD)/kernel-debug:
	@mkdir -p $@

# ---- Host object compilation (one .o and .d per .c file) -------------------

$(BUILD)/host/%.o: %.c
	@mkdir -p $(dir $@)
	$(HOST_CC) $(HOST_CFLAGS) $(HOST_DEPFLAGS) -c $< -o $@

$(BUILD)/host-aa64/%.o: %.c
	@mkdir -p $(dir $@)
	$(HOST_CC) $(HOST_CFLAGS) $(HOST_DEPFLAGS) -DQK_MMU_AARCH64 -c $< -o $@

$(BUILD)/host-rv64/%.o: %.c
	@mkdir -p $(dir $@)
	$(HOST_CC) $(HOST_CFLAGS) $(HOST_DEPFLAGS) -DQK_MMU_RISCV64 -c $< -o $@

# ---- Host tools ------------------------------------------------------------

VIMAGE_SRCS := tools/vimage/vimage.c runtime/bootimage/bootimage.c runtime/bootimage/sha256.c runtime/bootimage/write.c
vimage: $(BUILD)/vimage
$(BUILD)/vimage: $(addprefix $(BUILD)/host/,$(VIMAGE_SRCS:.c=.o)) | $(BUILD)
	$(HOST_CC) $(HOST_CFLAGS) $(filter %.o,$^) $(HOST_LDFLAGS) -o $@

machc: $(BUILD)/machc
$(BUILD)/machc: $(BUILD)/host/tools/machc/machc.o | $(BUILD)
	$(HOST_CC) $(HOST_CFLAGS) $(filter %.o,$^) $(HOST_LDFLAGS) -o $@

$(BUILD)/gen/virt_manifest.c $(BUILD)/gen/virt_rv64_manifest.c &: $(BUILD)/machc $(wildcard machine/*.mach machine/maps/*.map) | $(BUILD)/gen
	./$(BUILD)/machc machine $(BUILD)/gen

# ---- UEFI Loader (AArch64 PE/COFF) -----------------------------------------

LOADER_OBJS := $(BUILD)/boot/loader.obj $(BUILD)/boot/bi.obj $(BUILD)/boot/sha.obj $(BUILD)/boot/ho.obj

$(BUILD)/boot/loader.obj: boot/loader/loader.c | $(BUILD)/boot
	$(CROSS_CC) $(UEFI_CFLAGS) -c $< -o $@
$(BUILD)/boot/bi.obj: runtime/bootimage/bootimage.c | $(BUILD)/boot
	$(CROSS_CC) $(UEFI_CFLAGS) -c $< -o $@
$(BUILD)/boot/sha.obj: runtime/bootimage/sha256.c | $(BUILD)/boot
	$(CROSS_CC) $(UEFI_CFLAGS) -c $< -o $@
$(BUILD)/boot/ho.obj: runtime/handoff/handoff.c | $(BUILD)/boot
	$(CROSS_CC) $(UEFI_CFLAGS) -c $< -o $@

loader: $(BUILD)/boot/loader.efi
$(BUILD)/boot/loader.efi: $(LOADER_OBJS)
	$(LLD_LINK) /subsystem:efi_application /entry:efi_main /nodefaultlib /out:$@ $^

# ---- UEFI Loader (RISC-V 64 PE/COFF via ELF->PE) ---------------------------

LOADER_RV64_OBJS := $(BUILD)/boot/loader_rv64.o $(BUILD)/boot/bi_rv64.o $(BUILD)/boot/sha_rv64.o $(BUILD)/boot/ho_rv64.o

$(BUILD)/boot/loader_rv64.o: boot/loader/loader.c | $(BUILD)/boot
	$(CROSS_CC) $(RV64_UEFI_CFLAGS) -c $< -o $@
$(BUILD)/boot/bi_rv64.o: runtime/bootimage/bootimage.c | $(BUILD)/boot
	$(CROSS_CC) $(RV64_UEFI_CFLAGS) -c $< -o $@
$(BUILD)/boot/sha_rv64.o: runtime/bootimage/sha256.c | $(BUILD)/boot
	$(CROSS_CC) $(RV64_UEFI_CFLAGS) -c $< -o $@
$(BUILD)/boot/ho_rv64.o: runtime/handoff/handoff.c | $(BUILD)/boot
	$(CROSS_CC) $(RV64_UEFI_CFLAGS) -c $< -o $@

loader-rv64: $(BUILD)/boot/loader-rv64.efi
$(BUILD)/boot/loader-rv64.elf: $(LOADER_RV64_OBJS)
	$(LLD) -nostdlib -static -pie --no-dynamic-linker --gc-sections --image-base=0x1000 -z max-page-size=4096 --entry=efi_main $^ -o $@
$(BUILD)/boot/loader-rv64.efi: $(BUILD)/boot/loader-rv64.elf tools/elf2efi.py
	python3 -I tools/elf2efi.py $< $@

# ---- Boot testkernel (AArch64 ELF) -----------------------------------------

TK_OBJS := $(BUILD)/boot/testkernel.o $(BUILD)/boot/tk_bi.o $(BUILD)/boot/tk_sha.o $(BUILD)/boot/tk_ho.o

$(BUILD)/boot/testkernel.o: boot/testkernel/testkernel.c | $(BUILD)/boot
	$(CROSS_CC) $(KERN_CFLAGS) -c $< -o $@
$(BUILD)/boot/tk_bi.o: runtime/bootimage/bootimage.c | $(BUILD)/boot
	$(CROSS_CC) $(KERN_CFLAGS) -c $< -o $@
$(BUILD)/boot/tk_sha.o: runtime/bootimage/sha256.c | $(BUILD)/boot
	$(CROSS_CC) $(KERN_CFLAGS) -c $< -o $@
$(BUILD)/boot/tk_ho.o: runtime/handoff/handoff.c | $(BUILD)/boot
	$(CROSS_CC) $(KERN_CFLAGS) -c $< -o $@

testkernel: $(BUILD)/boot/testkernel
$(BUILD)/boot/testkernel: $(TK_OBJS)
	$(LLD) -nostdlib -static --gc-sections --image-base=0x48000000 -z max-page-size=4096 -z separate-loadable-segments --entry=_start $^ -o $@

# ---- Boot testkernel (RISC-V 64 ELF) ---------------------------------------

TK_RV64_OBJS := $(BUILD)/boot/testkernel_rv64.o $(BUILD)/boot/tk_bi_rv64.o $(BUILD)/boot/tk_sha_rv64.o $(BUILD)/boot/tk_ho_rv64.o

$(BUILD)/boot/testkernel_rv64.o: boot/testkernel/testkernel.c | $(BUILD)/boot
	$(CROSS_CC) $(RV64_KERN_CFLAGS) -c $< -o $@
$(BUILD)/boot/tk_bi_rv64.o: runtime/bootimage/bootimage.c | $(BUILD)/boot
	$(CROSS_CC) $(RV64_KERN_CFLAGS) -c $< -o $@
$(BUILD)/boot/tk_sha_rv64.o: runtime/bootimage/sha256.c | $(BUILD)/boot
	$(CROSS_CC) $(RV64_KERN_CFLAGS) -c $< -o $@
$(BUILD)/boot/tk_ho_rv64.o: runtime/handoff/handoff.c | $(BUILD)/boot
	$(CROSS_CC) $(RV64_KERN_CFLAGS) -c $< -o $@

testkernel-rv64: $(BUILD)/boot/testkernel-rv64
$(BUILD)/boot/testkernel-rv64: $(TK_RV64_OBJS)
	$(LLD) -nostdlib -static --gc-sections --image-base=0x88000000 -z max-page-size=4096 -z separate-loadable-segments --entry=_start $^ -o $@

# ---- Kernel (qk, AArch64 ELF) ----------------------------------------------

QK_COMMON_OBJS := \
	$(BUILD)/kernel/entry.o \
	$(BUILD)/kernel/decode.o \
	$(BUILD)/kernel/mmu.o \
	$(BUILD)/kernel/frames.o \
	$(BUILD)/kernel/load.o \
	$(BUILD)/kernel/sched.o \
	$(BUILD)/kernel/sys.o \
	$(BUILD)/kernel/domains.o \
	$(BUILD)/kernel/ipc.o \
	$(BUILD)/kernel/lease.o \
	$(BUILD)/kernel/bootimage.o \
	$(BUILD)/kernel/sha256.o \
	$(BUILD)/kernel/handoff.o \
	$(BUILD)/kernel/manifest.o \
	$(BUILD)/kernel/virt_manifest.o

QK_OBJS := $(QK_COMMON_OBJS) $(BUILD)/kernel/arch.o $(BUILD)/kernel/runtime.o
QK_DEBUG_OBJS := $(QK_COMMON_OBJS) \
	$(BUILD)/kernel-debug/arch.o \
	$(BUILD)/kernel-debug/arch_debug.o \
	$(BUILD)/kernel-debug/runtime.o \
	$(BUILD)/kernel-debug/debug.o

$(BUILD)/kernel/entry.o: kernel/qk-arch-aarch64/entry.S | $(BUILD)/kernel
	$(CROSS_CC) --target=aarch64-none-elf -c $< -o $@
$(BUILD)/kernel/arch.o: kernel/qk-arch-aarch64/arch.c | $(BUILD)/kernel
	$(CROSS_CC) $(KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/decode.o: kernel/qk-arch-aarch64/decode.c | $(BUILD)/kernel
	$(CROSS_CC) $(KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/mmu.o: kernel/qk-arch-aarch64/mmu.c | $(BUILD)/kernel
	$(CROSS_CC) $(KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/runtime.o: kernel/qk-core/runtime.c | $(BUILD)/kernel
	$(CROSS_CC) $(KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/frames.o: kernel/qk-core/frames.c | $(BUILD)/kernel
	$(CROSS_CC) $(KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/load.o: kernel/qk-core/load.c | $(BUILD)/kernel
	$(CROSS_CC) $(KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/sched.o: kernel/qk-core/sched.c | $(BUILD)/kernel
	$(CROSS_CC) $(KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/sys.o: kernel/qk-core/sys.c | $(BUILD)/kernel
	$(CROSS_CC) $(KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/domains.o: kernel/qk-core/domains.c | $(BUILD)/kernel
	$(CROSS_CC) $(KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/ipc.o: kernel/qk-core/ipc.c | $(BUILD)/kernel
	$(CROSS_CC) $(KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/lease.o: kernel/qk-core/lease.c | $(BUILD)/kernel
	$(CROSS_CC) $(KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/bootimage.o: runtime/bootimage/bootimage.c | $(BUILD)/kernel
	$(CROSS_CC) $(KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/sha256.o: runtime/bootimage/sha256.c | $(BUILD)/kernel
	$(CROSS_CC) $(KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/handoff.o: runtime/handoff/handoff.c | $(BUILD)/kernel
	$(CROSS_CC) $(KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/manifest.o: runtime/manifest/manifest.c | $(BUILD)/kernel
	$(CROSS_CC) $(KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/virt_manifest.o: $(BUILD)/gen/virt_manifest.c | $(BUILD)/kernel
	$(CROSS_CC) $(KERN_CFLAGS) -I runtime/manifest -c $< -o $@

$(BUILD)/kernel-debug/arch.o: kernel/qk-arch-aarch64/arch.c | $(BUILD)/kernel-debug
	$(CROSS_CC) $(KERN_DEBUG_CFLAGS) -c $< -o $@
$(BUILD)/kernel-debug/arch_debug.o: kernel/qk-arch-aarch64/debug.c | $(BUILD)/kernel-debug
	$(CROSS_CC) $(KERN_DEBUG_CFLAGS) -c $< -o $@
$(BUILD)/kernel-debug/runtime.o: kernel/qk-core/runtime.c | $(BUILD)/kernel-debug
	$(CROSS_CC) $(KERN_DEBUG_CFLAGS) -c $< -o $@
$(BUILD)/kernel-debug/debug.o: kernel/qk-core/debug.c | $(BUILD)/kernel-debug
	$(CROSS_CC) $(KERN_DEBUG_CFLAGS) -c $< -o $@

qk: $(BUILD)/kernel/qk
$(BUILD)/kernel/qk: $(QK_OBJS)
	$(LLD) -nostdlib -static --gc-sections --image-base=0x48000000 -z max-page-size=4096 -z separate-loadable-segments --entry=_start $^ -o $@

qk-debug: $(BUILD)/kernel/qk-debug
$(BUILD)/kernel/qk-debug: $(QK_DEBUG_OBJS)
	$(LLD) -nostdlib -static --gc-sections --image-base=0x48000000 -z max-page-size=4096 -z separate-loadable-segments --entry=_start $^ -o $@

# ---- Kernel (qk-rv64, RISC-V 64 ELF) ---------------------------------------

QK_RV64_COMMON_OBJS := \
	$(BUILD)/kernel/rv64_entry.o \
	$(BUILD)/kernel/rv64_decode.o \
	$(BUILD)/kernel/rv64_mmu.o \
	$(BUILD)/kernel/rv64_frames.o \
	$(BUILD)/kernel/rv64_load.o \
	$(BUILD)/kernel/rv64_sched.o \
	$(BUILD)/kernel/rv64_sys.o \
	$(BUILD)/kernel/rv64_domains.o \
	$(BUILD)/kernel/rv64_ipc.o \
	$(BUILD)/kernel/rv64_lease.o \
	$(BUILD)/kernel/rv64_bootimage.o \
	$(BUILD)/kernel/rv64_sha256.o \
	$(BUILD)/kernel/rv64_handoff.o \
	$(BUILD)/kernel/rv64_manifest.o \
	$(BUILD)/kernel/rv64_virt_manifest.o

QK_RV64_OBJS := $(QK_RV64_COMMON_OBJS) $(BUILD)/kernel/rv64_arch.o $(BUILD)/kernel/rv64_runtime.o
QK_RV64_DEBUG_OBJS := $(QK_RV64_COMMON_OBJS) \
	$(BUILD)/kernel-debug/rv64_arch.o \
	$(BUILD)/kernel-debug/rv64_arch_debug.o \
	$(BUILD)/kernel-debug/rv64_runtime.o \
	$(BUILD)/kernel-debug/rv64_debug.o

$(BUILD)/kernel/rv64_entry.o: kernel/qk-arch-riscv64/entry.S | $(BUILD)/kernel
	$(CROSS_CC) --target=riscv64-none-elf -march=rv64gc -mabi=lp64 -c $< -o $@
$(BUILD)/kernel/rv64_arch.o: kernel/qk-arch-riscv64/arch.c | $(BUILD)/kernel
	$(CROSS_CC) $(RV64_KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/rv64_decode.o: kernel/qk-arch-riscv64/decode.c | $(BUILD)/kernel
	$(CROSS_CC) $(RV64_KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/rv64_mmu.o: kernel/qk-arch-riscv64/mmu.c | $(BUILD)/kernel
	$(CROSS_CC) $(RV64_KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/rv64_runtime.o: kernel/qk-core/runtime.c | $(BUILD)/kernel
	$(CROSS_CC) $(RV64_KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/rv64_frames.o: kernel/qk-core/frames.c | $(BUILD)/kernel
	$(CROSS_CC) $(RV64_KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/rv64_load.o: kernel/qk-core/load.c | $(BUILD)/kernel
	$(CROSS_CC) $(RV64_KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/rv64_sched.o: kernel/qk-core/sched.c | $(BUILD)/kernel
	$(CROSS_CC) $(RV64_KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/rv64_sys.o: kernel/qk-core/sys.c | $(BUILD)/kernel
	$(CROSS_CC) $(RV64_KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/rv64_domains.o: kernel/qk-core/domains.c | $(BUILD)/kernel
	$(CROSS_CC) $(RV64_KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/rv64_ipc.o: kernel/qk-core/ipc.c | $(BUILD)/kernel
	$(CROSS_CC) $(RV64_KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/rv64_lease.o: kernel/qk-core/lease.c | $(BUILD)/kernel
	$(CROSS_CC) $(RV64_KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/rv64_bootimage.o: runtime/bootimage/bootimage.c | $(BUILD)/kernel
	$(CROSS_CC) $(RV64_KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/rv64_sha256.o: runtime/bootimage/sha256.c | $(BUILD)/kernel
	$(CROSS_CC) $(RV64_KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/rv64_handoff.o: runtime/handoff/handoff.c | $(BUILD)/kernel
	$(CROSS_CC) $(RV64_KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/rv64_manifest.o: runtime/manifest/manifest.c | $(BUILD)/kernel
	$(CROSS_CC) $(RV64_KERN_CFLAGS) -c $< -o $@
$(BUILD)/kernel/rv64_virt_manifest.o: $(BUILD)/gen/virt_rv64_manifest.c | $(BUILD)/kernel
	$(CROSS_CC) $(RV64_KERN_CFLAGS) -I runtime/manifest -c $< -o $@

$(BUILD)/kernel-debug/rv64_arch.o: kernel/qk-arch-riscv64/arch.c | $(BUILD)/kernel-debug
	$(CROSS_CC) $(RV64_KERN_DEBUG_CFLAGS) -c $< -o $@
$(BUILD)/kernel-debug/rv64_arch_debug.o: kernel/qk-arch-riscv64/debug.c | $(BUILD)/kernel-debug
	$(CROSS_CC) $(RV64_KERN_DEBUG_CFLAGS) -c $< -o $@
$(BUILD)/kernel-debug/rv64_runtime.o: kernel/qk-core/runtime.c | $(BUILD)/kernel-debug
	$(CROSS_CC) $(RV64_KERN_DEBUG_CFLAGS) -c $< -o $@
$(BUILD)/kernel-debug/rv64_debug.o: kernel/qk-core/debug.c | $(BUILD)/kernel-debug
	$(CROSS_CC) $(RV64_KERN_DEBUG_CFLAGS) -c $< -o $@

qk-rv64: $(BUILD)/kernel/qk-rv64
$(BUILD)/kernel/qk-rv64: $(QK_RV64_OBJS)
	$(LLD) -nostdlib -static --gc-sections --image-base=0x88000000 -z max-page-size=4096 -z separate-loadable-segments --entry=_start $^ -o $@

qk-rv64-debug: $(BUILD)/kernel/qk-rv64-debug
$(BUILD)/kernel/qk-rv64-debug: $(QK_RV64_DEBUG_OBJS)
	$(LLD) -nostdlib -static --gc-sections --image-base=0x88000000 -z max-page-size=4096 -z separate-loadable-segments --entry=_start $^ -o $@

# ---- Host unit tests -------------------------------------------------------

TEST_BI_SRCS := runtime/bootimage/bootimage.c runtime/bootimage/sha256.c runtime/bootimage/write.c runtime/bootimage/test_format.c
$(BUILD)/test/test_bootimage: $(addprefix $(BUILD)/host/,$(TEST_BI_SRCS:.c=.o)) | $(BUILD)/test
	$(HOST_CC) $(HOST_CFLAGS) $(filter %.o,$^) $(HOST_LDFLAGS) -o $@

TEST_HO_SRCS := runtime/handoff/handoff.c runtime/handoff/test_format.c
$(BUILD)/test/test_handoff: $(addprefix $(BUILD)/host/,$(TEST_HO_SRCS:.c=.o)) | $(BUILD)/test
	$(HOST_CC) $(HOST_CFLAGS) $(filter %.o,$^) $(HOST_LDFLAGS) -o $@

TEST_MAN_SRCS := runtime/manifest/manifest.c runtime/manifest/test_manifest.c
$(BUILD)/test/test_manifest: $(addprefix $(BUILD)/host/,$(TEST_MAN_SRCS:.c=.o)) | $(BUILD)/test
	$(HOST_CC) $(HOST_CFLAGS) $(filter %.o,$^) $(HOST_LDFLAGS) -o $@

TEST_CORE_AA64_SRCS := kernel/qk-core/frames.c kernel/qk-arch-aarch64/mmu.c kernel/qk-arch-aarch64/decode.c kernel/qk-core/load.c kernel/qk-core/sched.c kernel/qk-core/sys.c kernel/qk-core/domains.c runtime/bootimage/bootimage.c runtime/bootimage/sha256.c runtime/bootimage/write.c kernel/qk-core/test_core.c
$(BUILD)/test/test_qk_core_aarch64: $(addprefix $(BUILD)/host-aa64/,$(TEST_CORE_AA64_SRCS:.c=.o)) | $(BUILD)/test
	$(HOST_CC) $(HOST_CFLAGS) $(filter %.o,$^) $(HOST_LDFLAGS) -o $@

TEST_CORE_RV64_SRCS := kernel/qk-core/frames.c kernel/qk-arch-riscv64/mmu.c kernel/qk-arch-riscv64/decode.c kernel/qk-core/load.c kernel/qk-core/sched.c kernel/qk-core/sys.c kernel/qk-core/domains.c runtime/bootimage/bootimage.c runtime/bootimage/sha256.c runtime/bootimage/write.c kernel/qk-core/test_core.c
$(BUILD)/test/test_qk_core_rv64: $(addprefix $(BUILD)/host-rv64/,$(TEST_CORE_RV64_SRCS:.c=.o)) | $(BUILD)/test
	$(HOST_CC) $(HOST_CFLAGS) $(filter %.o,$^) $(HOST_LDFLAGS) -o $@

TEST_DOM_SRCS := kernel/qk-core/domains.c kernel/qk-core/test_domains.c
$(BUILD)/test/test_domains: $(addprefix $(BUILD)/host/,$(TEST_DOM_SRCS:.c=.o)) | $(BUILD)/test
	$(HOST_CC) $(HOST_CFLAGS) $(filter %.o,$^) $(HOST_LDFLAGS) -o $@

TEST_IPC_SRCS := kernel/qk-core/domains.c kernel/qk-core/ipc.c kernel/qk-core/test_ipc.c
$(BUILD)/test/test_ipc: $(addprefix $(BUILD)/host/,$(TEST_IPC_SRCS:.c=.o)) | $(BUILD)/test
	$(HOST_CC) $(HOST_CFLAGS) $(filter %.o,$^) $(HOST_LDFLAGS) -o $@

TEST_LEASE_SRCS := kernel/qk-core/lease.c kernel/qk-core/test_lease.c
$(BUILD)/test/test_lease: $(addprefix $(BUILD)/host/,$(TEST_LEASE_SRCS:.c=.o)) | $(BUILD)/test
	$(HOST_CC) $(HOST_CFLAGS) $(filter %.o,$^) $(HOST_LDFLAGS) -o $@

TEST_VCORE_SRCS := lib/vcore/wire.c lib/vcore/deposits.c lib/vcore/session.c lib/vcore/timers.c lib/vcore/test_vcore.c
$(BUILD)/test/test_vcore: $(addprefix $(BUILD)/host/,$(TEST_VCORE_SRCS:.c=.o)) | $(BUILD)/test
	$(HOST_CC) $(HOST_CFLAGS) $(filter %.o,$^) $(HOST_LDFLAGS) -o $@

TEST_SESSION_SRCS := lib/vcore/wire.c lib/vcore/session.c lib/vcore/test_session.c
$(BUILD)/test/test_session: $(addprefix $(BUILD)/host/,$(TEST_SESSION_SRCS:.c=.o)) | $(BUILD)/test
	$(HOST_CC) $(HOST_CFLAGS) $(filter %.o,$^) $(HOST_LDFLAGS) -o $@

TESTS := $(BUILD)/test/test_bootimage $(BUILD)/test/test_handoff $(BUILD)/test/test_manifest \
         $(BUILD)/test/test_qk_core_aarch64 $(BUILD)/test/test_qk_core_rv64 $(BUILD)/test/test_domains \
         $(BUILD)/test/test_ipc $(BUILD)/test/test_lease $(BUILD)/test/test_vcore \
         $(BUILD)/test/test_session

# Everything that is compiled, and nothing that is run. `compdb` reads this dry.
build-all: vimage machc loader loader-rv64 testkernel testkernel-rv64 qk qk-debug qk-rv64 qk-rv64-debug $(TESTS)

test-flaws:
	python3 -I tools/check_flaws.py

# test_vcore asks for an impossible allocation to see it refused, so under ASan calloc
# has to return null there instead of aborting. Options already in the environment win.
test: all testkernel testkernel-rv64 qk-debug qk-rv64-debug format-check $(TESTS)
	./$(BUILD)/test/test_bootimage
	./$(BUILD)/test/test_handoff
	./$(BUILD)/test/test_manifest
	./$(BUILD)/test/test_qk_core_aarch64
	./$(BUILD)/test/test_qk_core_rv64
	./$(BUILD)/test/test_domains
	./$(BUILD)/test/test_ipc
	./$(BUILD)/test/test_lease
	ASAN_OPTIONS="allocator_may_return_null=1:$$ASAN_OPTIONS" ./$(BUILD)/test/test_vcore
	./$(BUILD)/test/test_session
	python3 -I tools/check_flaws.py
	python3 -I tools/vimage/test_real_elf.py $(BUILD)/vimage
	python3 -I tools/machc/test.py

test-boot:
	python3 -I boot/run.py

test-boot-rv64:
	python3 -I boot/run.py --arch riscv64

test-kernel:
	python3 -I kernel/run.py

test-kernel-rv64:
	python3 -I kernel/run.py --arch riscv64

# ---- Workspace: editor, style and static checks ----------------------------

CLANG_FORMAT ?= clang-format
CLANG_TIDY ?= clang-tidy
C_SOURCES := $(wildcard $(shell git ls-files --cached --others --exclude-standard '*.c' '*.h'))

compdb: | $(BUILD)
	@python3 -I tools/compdb.py $(BUILD)/compile_commands.json

format:
	$(CLANG_FORMAT) -i $(C_SOURCES)

format-check:
	@$(CLANG_FORMAT) --dry-run --Werror $(C_SOURCES)

tidy: compdb $(BUILD)/gen/virt_manifest.c
	$(CLANG_TIDY) -p $(BUILD) --quiet $(filter %.c,$(C_SOURCES))

lint: format-check tidy

# Header dependencies generated by -MMD -MP (run `make clean` after renaming/deleting .c files).
-include $(shell find $(BUILD) -name '*.d' 2>/dev/null)

clean:
	rm -rf $(BUILD)
