###################################################################################
## Module Name:  Makefile                                                        ##
## Project:      AurixOS                                                         ##
##                                                                               ##
## Copyright (c) 2024-2026 Jozef Nagy                                            ##
##                                                                               ##
## This source is subject to the MIT License.                                    ##
## See License.txt in the root of this repository.                               ##
## All other rights reserved.                                                    ##
##                                                                               ##
## THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR    ##
## IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,      ##
## FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE   ##
## AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER        ##
## LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, ##
## OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE ##
## SOFTWARE.                                                                     ##
###################################################################################

.DEFAULT_GOAL := all

INCLUDE_DIRS := include

BUILD_DIR ?= build
SYSROOT_DIR ?= sysroot

KERNEL_FILE := $(BUILD_DIR)/axkrnl
KERNEL_PRE_FILE := $(BUILD_DIR)/axkrnl.pre
KERNEL_KSYMS_C := $(BUILD_DIR)/kernel/ksyms_gen.c
KERNEL_KSYMS_O := $(BUILD_DIR)/kernel/ksyms_gen.c.o
KERNEL_KERNLIB_CFILES := ../kernlib/kernel_api.c ../kernlib/exports.c
KERNEL_KERNLIB_OBJ := $(KERNEL_KERNLIB_CFILES:../kernlib/%.c=$(BUILD_DIR)/kernel/kernlib/%.c.o)

INCLUDE_DIRS := include \
				include/aurix \
				include/lib \
				include/ext \
				include/arch/$(ARCH) \
				include/platform/$(PLATFORM)

DEFINES += __$(ARCH)__

KERNEL_NASM := nasm

KERNEL_AS      := $(AURIX_AS)
KERNEL_CC      := $(AURIX_CC)
KERNEL_LD      := $(AURIX_LD)
KERNEL_OBJCOPY := $(AURIX_OBJCOPY)

KERNEL_ASFLAGS := $(foreach d, $(INCLUDE_DIRS), -I$d) \
				$(foreach d, $(DEFINES), -D$d)

KERNEL_NASMFLAGS := $(foreach d, $(INCLUDE_DIRS), -I$d) \
					$(foreach d, $(DEFINES), -D$d) \
					-felf64 \
					-gdwarf

KERNEL_CFLAGS := $(foreach d, $(INCLUDE_DIRS), -I$d) \
				$(foreach d, $(DEFINES), -D$d) \
				-D__$(ARCH) \
				-D__KERNEL__ \
				-std=c99 \
				-Wall \
				-Wextra \
				-Werror \
				-Wno-unused-function \
				-ffreestanding \
				-fno-omit-frame-pointer \
				-fno-stack-protector \
				-fno-stack-check \
				-fno-pic \
				-fno-pie \
				-MMD \
				-MP

KERNEL_LDFLAGS := -Tarch/$(ARCH)/linker.ld \
				-nostdlib \
				-static

ifeq ($(BUILD_TYPE),debug)
KERNEL_CFLAGS += -O0 -g3 -D_DEBUG
else
KERNEL_CFLAGS += -O2
endif

KERNEL_CFILES := $(shell find . -type d \( -name arch -o -name platform -o -name modules \) -prune -o -name '*.c' -print)
KERNEL_ARCH_CFILES := $(shell find arch/$(ARCH) -name '*.c')
KERNEL_ARCH_ASFILES := $(shell find arch/$(ARCH) -name '*.S')
KERNEL_ARCH_NASMFILES := $(shell find arch/$(ARCH) -name '*.asm')
KERNEL_PLATFORM_CFILES := $(shell find platform/$(PLATFORM) -name '*.c')
KERNEL_PLATFORM_ASFILES := $(shell find platform/$(PLATFORM) -name '*.S')
KERNEL_PLATFORM_NASMFILES := $(shell find platform/$(PLATFORM) -name '*.asm')

KERNEL_OBJ_BASE := $(KERNEL_CFILES:%.c=$(BUILD_DIR)/kernel/%.c.o) \
			$(KERNEL_ARCH_CFILES:arch/$(ARCH)/%.c=$(BUILD_DIR)/kernel/arch/%.c.o) \
			$(KERNEL_ARCH_ASFILES:arch/$(ARCH)/%.S=$(BUILD_DIR)/kernel/arch/%.S.o) \
			$(KERNEL_ARCH_NASMFILES:arch/$(ARCH)/%.asm=$(BUILD_DIR)/kernel/arch/%.asm.o) \
			$(KERNEL_PLATFORM_CFILES:platform/$(PLATFORM)/%.c=$(BUILD_DIR)/kernel/platform/%.c.o) \
			$(KERNEL_PLATFORM_NASMFILES:platform/$(PLATFORM)/%.asm=$(BUILD_DIR)/kernel/platform/%.asm.o) \
			$(KERNEL_KERNLIB_OBJ)

KERNEL_OBJ := $(KERNEL_OBJ_BASE) $(KERNEL_KSYMS_O)

-include arch/$(ARCH)/config.mk
-include $(wildcard $(BUILD_DIR)/kernel/*.d \
	$(BUILD_DIR)/kernel/sys/*.d \
	$(BUILD_DIR)/kernel/kernlib/*.d)

# a little bit shady, but it works for now
-include ../.config

.PHONY: deps
deps:
	@printf ">>> Fetching dependencies...\n"
ifeq ($(CONFIG_KCONSOLE),y)
	@if [ ! -d external/flanterm ]; then \
		printf ">>> Cloning flanterm...\n"; \
		git clone --depth 1 https://github.com/mintsuki/flanterm.git external/flanterm; \
	else \
		printf ">>> flanterm already exists, skipping...\n"; \
	fi
endif

ifeq ($(CONFIG_KCONSOLE),y)
KERNEL_CFILES += $(shell find external/flanterm -name '*.c')
KERNEL_CFLAGS += -Iexternal/flanterm/src
endif

$(KERNEL_PRE_FILE): $(KERNEL_OBJ_BASE)
	@mkdir -p $(@D)
	@printf "  LD\t$(notdir $@)\n"
	@$(KERNEL_LD) $(KERNEL_LDFLAGS) $^ -o $@

$(KERNEL_KSYMS_C): $(KERNEL_PRE_FILE) ../utils/gen_ksyms.py
	@mkdir -p $(@D)
	@printf "  GEN\t$(notdir $@)\n"
	@python3 ../utils/gen_ksyms.py $(KERNEL_PRE_FILE) $(KERNEL_KSYMS_C)

$(KERNEL_KSYMS_O): $(KERNEL_KSYMS_C)
	@mkdir -p $(@D)
	@printf "  CC\t$(notdir $<)\n"
	@$(KERNEL_CC) $(KERNEL_CFLAGS) -c $< -o $@

$(KERNEL_FILE): $(KERNEL_OBJ_BASE) $(KERNEL_KSYMS_O)
	@mkdir -p $(@D)
	@printf "  LD\t$(notdir $@)\n"
	@$(KERNEL_LD) $(KERNEL_LDFLAGS) $^ -o $@
ifneq ($(BUILD_TYPE),debug)
	@printf "  OBJCOPY axkrnl.sym\n"
	@$(KERNEL_OBJCOPY) --only-keep-debug $@ $(BUILD_DIR)/axkrnl.sym
	@$(KERNEL_OBJCOPY) --strip-debug --strip-unneeded $@
endif

$(BUILD_DIR)/kernel/%.c.o: %.c Makefile include/config.h | deps
	@mkdir -p $(@D)
	@printf "  CC\t$<\n"
	@$(KERNEL_CC) $(KERNEL_CFLAGS) -c $< -o $@

$(BUILD_DIR)/kernel/kernlib/%.c.o: ../kernlib/%.c Makefile ../kernlib/Makefile
	@mkdir -p $(@D)
	@printf "  CC\t$<\n"
	@$(KERNEL_CC) $(KERNEL_CFLAGS) -c $< -o $@

$(BUILD_DIR)/kernel/arch/%.c.o: arch/$(ARCH)/%.c Makefile include/config.h | deps
	@mkdir -p $(@D)
	@printf "  CC\t$<\n"
	@$(KERNEL_CC) $(KERNEL_CFLAGS) -c $< -o $@

$(BUILD_DIR)/kernel/arch/%.S.o: arch/$(ARCH)/%.S Makefile | deps
	@mkdir -p $(@D)
	@printf "  AS\t$<\n"
	@$(KERNEL_AS) $(KERNEL_ASFLAGS) -c $< -o $@

$(BUILD_DIR)/kernel/arch/%.asm.o: arch/$(ARCH)/%.asm Makefile | deps
	@mkdir -p $(@D)
	@printf "  NASM\t$<\n"
	@$(KERNEL_NASM) $(KERNEL_NASMFLAGS) $< -o $@

$(BUILD_DIR)/kernel/platform/%.c.o: platform/$(PLATFORM)/%.c Makefile include/config.h | deps
	@mkdir -p $(@D)
	@printf "  CC\t$<\n"
	@$(KERNEL_CC) $(KERNEL_CFLAGS) -c $< -o $@

$(BUILD_DIR)/kernel/platform/%.S.o: platform/$(PLATFORM)/%.S Makefile | deps
	@mkdir -p $(@D)
	@printf "  AS\t$<\n"
	@$(KERNEL_AS) $(KERNEL_ASFLAGS) -c $< -o $@

$(BUILD_DIR)/kernel/platform/%.asm.o: platform/$(PLATFORM)/%.asm Makefile | deps
	@mkdir -p $(@D)
	@printf "  NASM\t$<\n"
	@$(KERNEL_NASM) $(KERNEL_NASMFLAGS) $< -o $@

.PHONY: all
all: kernel

.PHONY: kernel
kernel: $(KERNEL_FILE)

.PHONY: install
install: install-kernel

.PHONY: install-kernel
install-kernel: kernel
	@mkdir -p $(SYSROOT_DIR)/System
	@printf "  INSTALL\t/System/$(notdir $(KERNEL_FILE))\n"
	@cp $(KERNEL_FILE) $(SYSROOT_DIR)/System

.PHONY: clean
clean:
	@rm -rf $(BUILD_DIR) $(SYSROOT_DIR)
