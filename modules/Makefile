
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

MAKE_TARGETS := all install clean
MOD_DIRS = $(foreach v,$(wildcard */.),$(if $(findstring .nocomp,$v),,$v))

BUILD_DIR ?= ../build
SYSROOT_DIR ?= ../sysroot
KERNLIB_FILE ?= $(abspath $(BUILD_DIR)/kernlib/libkernlib.a)
export KERNLIB_FILE

export BUILD_DIR := $(abspath $(BUILD_DIR))/kernel/mod
export MOD_INSTALL_DIR := $(abspath $(SYSROOT_DIR))/System/support

export MOD_CFLAGS := -Wall -Wextra -ffreestanding -fpic -fpie -fno-stack-protector -I$(abspath ../kernel/include) -I$(abspath ../kernel/include/aurix) # -fno-stack-protector: no TLS for modules
export MOD_LDFLAGS := -nostdlib -pie --no-dynamic-linker -e 0
export MOD_DEFINES := __$(ARCH)__

ifeq ($(ARCH),x86_64)
# GCC/Clang do not support -mcmodel=kernel together with PIC/PIE codegen.
# Drivers are loaded as PIE (ET_DYN) into the higher half, so we use -mcmodel=large.
export MOD_CFLAGS += -mcmodel=large -mno-red-zone
endif

export MOD_AS := $(ARCH)-aurix-gcc
export MOD_CC := $(ARCH)-aurix-gcc
export MOD_LD := $(ARCH)-aurix-ld
export MOD_AR := $(ARCH)-aurix-ar
export MOD_OBJCOPY := $(ARCH)-aurix-objcopy

ifeq ($(BUILD_TYPE),debug)
export MOD_CFLAGS += -O0 -g3 -D_DEBUG
else
export MOD_CFLAGS += -O2
endif

.PHONY: kernlib
kernlib:
	@$(MAKE) -C ../kernlib all KERNLIB_FILE=$(KERNLIB_FILE)

all install: kernlib $(MOD_DIRS)

clean: $(MOD_DIRS)
	@$(MAKE) -C ../kernlib clean KERNLIB_FILE=$(KERNLIB_FILE)

$(MOD_DIRS):
ifeq ($(MAKECMDGOALS),)
	@printf ">>> Building module '%s'...\n" "$(patsubst %/,%,$(dir $(@)))"
endif
	@$(MAKE) -C "$@" $(MAKECMDGOALS)

ifneq ($(filter clean,$(MAKECMDGOALS)),clean)
$(MOD_DIRS): kernlib
endif

.PHONY: $(MAKE_TARGETS) $(MOD_DIRS)
