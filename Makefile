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

MAKEFLAGS += --quiet

.DEFAULT_GOAL := all

GITREV := $(shell git rev-parse --short HEAD)
export AURIXBUILD

##
# Kconfig configuration
#
export KCONFIG_CONFIG := .config
export MENUCONFIG_STYLE := aquatic

-include $(ROOT_DIR)/$(KCONFIG_CONFIG)

##
# Build configuration
#

export ARCH ?= x86_64
export PLATFORM ?= generic-pc
export BUILD_TYPE ?= debug

export ROOT_DIR := $(dir $(abspath $(lastword $(MAKEFILE_LIST))))

ROOT_DIR_NOSLASH := $(patsubst %/,%,$(ROOT_DIR))

-include $(ROOT_DIR)/.toolchain

export TOOLCHAIN_DIR ?= $(ROOT_DIR)/libc/toolchain/usr/bin
export TOOLCHAIN_PREFIX ?= $(ARCH)-aurix
TOOLCHAIN_PREFIX_NODASH := $(patsubst %-,%,$(TOOLCHAIN_PREFIX))

ifeq ($(TOOLCHAIN_PREFIX_NODASH),host)
export AURIX_CC ?= gcc
export AURIX_AS ?= gcc
export AURIX_CXX ?= g++
export AURIX_LD ?= ld
export AURIX_AR ?= ar
export AURIX_OBJCOPY ?= objcopy
export AURIX_STRIP ?= strip
export BOOT_CC ?= gcc
export BOOT_LD ?= ld
export BOOT_OBJCOPY ?= objcopy
else ifeq ($(TOOLCHAIN_PREFIX_NODASH),)
export AURIX_CC ?= gcc
export AURIX_AS ?= gcc
export AURIX_CXX ?= g++
export AURIX_LD ?= ld
export AURIX_AR ?= ar
export AURIX_OBJCOPY ?= objcopy
export AURIX_STRIP ?= strip
export BOOT_CC ?= gcc
export BOOT_LD ?= ld
export BOOT_OBJCOPY ?= objcopy
else
export AURIX_CC ?= $(TOOLCHAIN_PREFIX_NODASH)-gcc
export AURIX_AS ?= $(TOOLCHAIN_PREFIX_NODASH)-gcc
export AURIX_CXX ?= $(TOOLCHAIN_PREFIX_NODASH)-g++
export AURIX_LD ?= $(TOOLCHAIN_PREFIX_NODASH)-ld
export AURIX_AR ?= $(TOOLCHAIN_PREFIX_NODASH)-ar
export AURIX_OBJCOPY ?= $(TOOLCHAIN_PREFIX_NODASH)-objcopy
export AURIX_STRIP ?= $(TOOLCHAIN_PREFIX_NODASH)-strip
export BOOT_CC ?= $(ARCH)-elf-gcc
export BOOT_LD ?= $(ARCH)-elf-ld
export BOOT_OBJCOPY ?= $(ARCH)-elf-objcopy
endif

ifneq (,$(wildcard $(TOOLCHAIN_DIR)/$(notdir $(AURIX_CC))))
export PATH := $(TOOLCHAIN_DIR):$(PATH)
endif

export APPS_DIR ?= $(ROOT_DIR)/src
export BUILD_DIR ?= $(ROOT_DIR)/build
export SYSROOT_DIR ?= $(ROOT_DIR)/sysroot
export RELEASE_DIR ?= $(ROOT_DIR)/release
export MODULE_DIR ?= $(ROOT_DIR)/modules

export NOUEFI ?= n

##
# Image generation and running
#

RAMDISK := $(BUILD_DIR)/ramdisk.gz

NVRAM_JSON := $(BUILD_DIR)/uefi_nvram.json

LIVECD := $(RELEASE_DIR)/aurix-$(GITREV)-livecd_$(ARCH)-$(PLATFORM).iso
LIVEHDD := $(RELEASE_DIR)/aurix-$(GITREV)-livehdd_$(ARCH)-$(PLATFORM).img
LIVESD := $(RELEASE_DIR)/aurix-$(GITREV)-livesd_$(ARCH)-$(PLATFORM).img

HOST_OS := $(shell uname -s 2>/dev/null || printf "Unknown")

QEMU_ACCEL_DEFAULT := tcg,thread=multi,tb-size=1024

ifeq ($(HOST_OS),Linux)
# Asahi Linux cannot reliably use KVM in QEMU.
ASAHI_LINUX := $(shell grep -s 'Asahi' /etc/fedora-release 2>/dev/null)
KVM_AVAILABLE := $(shell test -r /dev/kvm && test -w /dev/kvm && printf yes)
ifeq ($(ASAHI_LINUX),)
ifneq ($(KVM_AVAILABLE),)
QEMU_ACCEL_DEFAULT := kvm
endif
endif
else ifeq ($(HOST_OS),Darwin)
QEMU_ACCEL_DEFAULT := hvf
else ifneq (,$(findstring MINGW,$(HOST_OS)))
QEMU_ACCEL_DEFAULT := whpx
else ifneq (,$(findstring MSYS,$(HOST_OS)))
QEMU_ACCEL_DEFAULT := whpx
else ifneq (,$(findstring CYGWIN,$(HOST_OS)))
QEMU_ACCEL_DEFAULT := whpx
endif

QEMU_ACCEL ?= -accel $(QEMU_ACCEL_DEFAULT)
QEMU_CPU ?= $(if $(filter tcg%,$(QEMU_ACCEL)),max,host)
QEMU_SMP ?= 4
QEMU_DEBUG ?= 1

QEMU_FLAGS := -m 2G -smp $(QEMU_SMP) -rtc base=localtime $(QEMU_ACCEL) -no-reboot

ifeq ($(QEMU_ACCELL),none)
QEMU_ACCEL :=
else ifeq ($(QEMU_ACCEL),)
QEMU_ACCEL :=
else
QEMU_FLAGS += -cpu $(QEMU_CPU)
endif

ifeq ($(QEMU_DEBUG),1)
QEMU_FLAGS += -serial stdio
else
QEMU_FLAGS += -serial none
endif

# Keep keyboard input on QEMU's default PS/2 device for i8042 testing.
QEMU_FLAGS += -device VGA -device qemu-xhci -device usb-mouse

# QEMU Audio support (macos only)
#QEMU_FLAGS += -audiodev coreaudio,id=coreaudio0 -device ich9-intel-hda -device hda-output,audiodev=coreaudio0

# QEMU Mouse support
#QEMU_FLAGS += -usb -device usb-mouse

-include machine/$(ARCH)/qemu.mk

##
# General info
#

export CODENAME := "Matterhorn"
export VERSION := "0.1"
export GITREV := $(shell git rev-parse --short HEAD)

export DEFINES := AURIX_CODENAME=\"$(CODENAME)\" \
                  AURIX_VERSION=\"$(VERSION)\" \
                  AURIX_GITREV=\"$(GITREV)\" \
                  BUILD_TYPE=\"$(BUILD_TYPE)\"

ifeq ($(BUILD_TYPE),debug)
DEFINES += BUILD_DEBUG
else
DEFINES += BUILD_RELEASE
endif

##
# Check if toolchain exists
#

ifeq (, $(shell command -v $(firstword $(AURIX_CC))))
$(error Aurix compiler not found: $(firstword $(AURIX_CC)))
endif

##
# Recipes
#

.PHONY: all
all: genconfig boot kernel
	@:

.PHONY: boot
boot:
	@printf ">>> Building bootloader...\n"
	@$(MAKE) -C boot all BOOT_ROOT=$(ROOT_DIR)/boot

.PHONY: kernel
kernel:
	@printf ">>> Building kernel...\n"
	@$(MAKE) -C kernel

.PHONY: kmodules
kmodules:
	@$(MAKE) -C $(MODULE_DIR)

.PHONY: libc
libc:
	@$(MAKE) -C libc

.PHONY: apps
apps:
	@printf ">>> Building apps...\n"
	@$(MAKE) -C $(APPS_DIR)

.PHONY: install
install: boot kernel
	@printf ">>> Building sysroot...\n"
	@mkdir -p $(SYSROOT_DIR)
ifneq (,$(filter $(ARCH),i686 x86_64))
	@$(MAKE) -C boot install PLATFORM=pc-bios BOOT_ROOT=$(ROOT_DIR)/boot
else
	@$(MAKE) -C boot install BOOT_ROOT=$(ROOT_DIR)/boot
endif
ifneq (,$(filter $(ARCH),i686 x86_64 arm32 aarch64))
ifeq ($(NOUEFI),n)
	@$(MAKE) -C boot install PLATFORM=uefi BOOT_ROOT=$(ROOT_DIR)/boot
endif
endif
	@$(MAKE) -C kernel install
	@$(MAKE) -C $(MODULE_DIR) install
	@$(MAKE) -C libc install

.PHONY: livecd
livecd: install
	@printf ">>> Generating Live CD..."
	@mkdir -p $(RELEASE_DIR)
	@utils/arch/$(ARCH)/generate-iso.sh $(LIVECD) $(SYSROOT_DIR)

.PHONY: livehdd
livehdd: install
	@printf ">>> Generating Live HDD..."
	@mkdir -p $(RELEASE_DIR)
	@utils/arch/$(ARCH)/generate-hdd.sh $(LIVEHDD)

.PHONY: livesd
livesd: install
	@$(error SD Card Generation is not supported yet!)
	@printf ">>> Generating Live SD Card..."
	@mkdir -p $(RELEASE_DIR)
	@utils/arch/$(ARCH)/generate-sd.sh $(LIVESD)

nvram:
	@printf ">>> Generating NVRAM...\n"
	@mkdir -p $(BUILD_DIR)
	@./utils/gen-nvram.sh -o $(NVRAM_JSON) -var,guid=d8637320-2230-4748-b8e8-a69d8e9708f6,name=boot-args,data="-v debug\0",attr=7

.PHONY: run
run: livecd nvram
	@printf ">>> Running QEMU (UEFI)...\n"
	@qemu-system-$(ARCH) $(QEMU_FLAGS) $(QEMU_MACHINE_FLAGS) \
	-drive if=pflash,format=raw,unit=0,file=ovmf/ovmf_code-$(ARCH).fd,readonly=on \
	-drive if=pflash,format=raw,unit=1,file=ovmf/ovmf_vars-$(ARCH).fd \
	-device uefi-vars-x64,jsonfile=$(NVRAM_JSON) \
	-cdrom $(LIVECD) -d guest_errors

.PHONY: run-bios
run-bios: livecd
	@printf ">>> Running QEMU...\n"
	@qemu-system-$(ARCH) $(QEMU_FLAGS) $(QEMU_MACHINE_FLAGS) -cdrom $(LIVECD)

.PHONY: genconfig
genconfig: .config
	@printf "  GEN\tconfig.h\n"
	@python3 utils/kconfiglib/genconfig.py --header-path $(ROOT_DIR)/kernel/include/config.h

.PHONY: menuconfig
menuconfig:
	@python3 utils/kconfiglib/menuconfig.py
	@$(MAKE) genconfig

.PHONY: defconfig
defconfig:
	@cp utils/arch/$(ARCH)/defconfig .config
	@$(MAKE) genconfig

.PHONY: format
format:
	@clang-format -i $(shell find . -name "*.c" -o -name "*.h")

.PHONY: clean
clean:
	@$(MAKE) -C boot clean
	@$(MAKE) -C $(MODULE_DIR) clean
	@rm -rf $(BUILD_DIR) $(SYSROOT_DIR)

.PHONY: distclean
distclean:
	@$(MAKE) -C boot clean
	@$(MAKE) -C $(MODULE_DIR) clean
	@$(MAKE) -C $(APPS_DIR) clean
	@rm -rf $(BUILD_DIR) $(SYSROOT_DIR) $(RELEASE_DIR)
