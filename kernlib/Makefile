.DEFAULT_GOAL := all

KERNEL_API_DEFS := ../kernel/include/aurix/axapi_defs.inc
KERNEL_API_HEADER := ../kernel/include/aurix/axapi.h
KERNLIB_FILE ?= $(abspath ../build/kernlib/libkernlib.a)
KERNLIB_BUILD_DIR := $(patsubst %/,%,$(dir $(KERNLIB_FILE)))
KERNLIB_IMPORT_NAMES := $(shell python3 gen_imports.py --list $(KERNEL_API_DEFS))
KERNLIB_IMPORT_OBJ := $(KERNLIB_IMPORT_NAMES:%=$(KERNLIB_BUILD_DIR)/imports/%.c.o)

KERNLIB_CC ?= $(MOD_CC)
KERNLIB_AR ?= $(MOD_AR)
KERNLIB_CFLAGS ?= $(MOD_CFLAGS)
KERNLIB_CFLAGS += -ffreestanding -fPIC -fPIE -fno-stack-protector \
	-I../kernel/include -I../kernel/include/aurix

.PHONY: all clean generate-imports
all: $(KERNLIB_FILE)

generate-imports:
	@python3 gen_imports.py $(KERNEL_API_DEFS) $(KERNLIB_BUILD_DIR)/imports

$(KERNLIB_FILE): $(KERNLIB_IMPORT_OBJ) Makefile
	@mkdir -p $(@D)
	@printf "  AR\t$(notdir $@)\n"
	@rm -f $@
	@$(KERNLIB_AR) rcs $@ $(KERNLIB_IMPORT_OBJ)

$(KERNLIB_IMPORT_OBJ): $(KERNLIB_BUILD_DIR)/imports/%.c.o: \
		$(KERNEL_API_DEFS) $(KERNEL_API_HEADER) gen_imports.py | generate-imports
	@mkdir -p $(@D)
	@printf "  CC\t%s\n" "$*.c"
	@$(KERNLIB_CC) $(KERNLIB_CFLAGS) -c \
		$(KERNLIB_BUILD_DIR)/imports/$*.c -o $@

clean:
	@rm -rf $(KERNLIB_BUILD_DIR)
