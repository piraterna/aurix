MOD_NAME := i8042_ps2
BUILD_DIR := $(BUILD_DIR)/$(MOD_NAME)
MOD_FILE := $(BUILD_DIR)/$(MOD_NAME).sys

MOD_CFLAGS += $(foreach d,$(MOD_DEFINES),-D$(d)) -DMOD_NAME=$(MOD_NAME)

MOD_CFILES := i8042.c
MOD_OBJ := $(MOD_CFILES:%.c=$(BUILD_DIR)/%.c.o)

.PHONY: all install clean
all: $(MOD_FILE)

install: all
	@mkdir -p $(MOD_INSTALL_DIR)
	@cp $(MOD_FILE) $(MOD_INSTALL_DIR)

clean:
	@rm -rf $(BUILD_DIR)

$(MOD_FILE): $(MOD_OBJ) $(KERNLIB_FILE)
	@mkdir -p $(@D)
	@printf "  LD\t$(notdir $@)\n"
	@$(MOD_LD) $(MOD_LDFLAGS) $(MOD_OBJ) $(KERNLIB_FILE) -o $@
ifneq ($(BUILD_TYPE),debug)
	@$(MOD_OBJCOPY) --only-keep-debug $@ $(BUILD_DIR)/m_$(MOD_NAME).sym
	@$(MOD_OBJCOPY) --strip-debug --strip-unneeded $@
endif

$(BUILD_DIR)/%.c.o: %.c
	@mkdir -p $(@D)
	@printf "  CC\t$<\n"
	@$(MOD_CC) $(MOD_CFLAGS) -c $< -o $@
