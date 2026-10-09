# SPDX-License-Identifier: GPL-3.0-or-later
# ReSkate PS4 - build of the GoldHEN plugin build/reskate_ps4.prx.
# Flags follow GoldHEN_Plugins_Repository/plugin_src/plugin_template/Makefile.

OO_PS4_TOOLCHAIN ?= $(CURDIR)/tools/openorbis-0.5.4/OpenOrbis/PS4Toolchain
GOLDHEN_SDK      ?= $(CURDIR)/tools/goldhen-plugins-sdk
# Compiler: clang-18 by default; override with `make CC=...` or the environment.
# (`CC ?=` alone would not work: make predefines CC=cc.)
ifeq ($(origin CC),default)
CC := clang-18
endif
LD_LLD           ?= ld.lld
export OO_PS4_TOOLCHAIN

NAME     := reskate_ps4
BUILD    := build
OBJDIR   := $(BUILD)/obj
SOURCES  := $(wildcard src/plugin/*.c)
OBJS     := $(patsubst src/%.c,$(OBJDIR)/%.o,$(SOURCES))
# GoldHEN SDK sources used by the plugin: Detour (hooks) and its instruction-length decoder.
SDK_SRC  := Detour HDE64
OBJS     += $(patsubst %,$(OBJDIR)/sdk/%.o,$(SDK_SRC))
CRT      := $(OBJDIR)/crtprx.o

CFLAGS   := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -Wall -Wextra -Wno-unused-parameter \
            -O2 -isysroot $(OO_PS4_TOOLCHAIN) -isystem $(OO_PS4_TOOLCHAIN)/include -I$(GOLDHEN_SDK)/include -Isrc
LDFLAGS  := -m elf_x86_64 -pie --script $(OO_PS4_TOOLCHAIN)/link.x -e _init --eh-frame-hdr \
            -L$(OO_PS4_TOOLCHAIN)/lib -lSceLibcInternal -lkernel

.PHONY: all clean deploy
all: $(BUILD)/$(NAME).prx

$(BUILD)/$(NAME).prx: $(CRT) $(OBJS)
	$(LD_LLD) $(CRT) $(OBJS) -o $(BUILD)/$(NAME).elf $(LDFLAGS)
	$(OO_PS4_TOOLCHAIN)/bin/linux/create-fself -in=$(BUILD)/$(NAME).elf -out=$(BUILD)/$(NAME).oelf --lib=$@ --paid 0x3800000000000011

$(OBJDIR)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(OBJDIR)/sdk/%.o: $(GOLDHEN_SDK)/source/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

# Module entry/param stub from the GoldHEN SDK, built like the SDK's own "crt" target.
$(CRT): $(GOLDHEN_SDK)/crt/crtprx.c
	@mkdir -p $(dir $@)
	$(CC) -target x86_64-pc-linux-gnu -ffreestanding -nostdlib -fno-builtin -fPIC \
	    -isysroot $(OO_PS4_TOOLCHAIN) -isystem $(OO_PS4_TOOLCHAIN)/include -c $< -o $@

clean:
	rm -rf $(BUILD)

# Upload the plugin by FTP (GoldHEN, port 2121) and register it in plugins.ini.
# plugins.ini is backed up to plugins.ini.bak (first time only), and edited only if the section is missing.
# PRX=path deploys a file you already have (e.g. a CI artifact) without building locally.
PRX ?= $(BUILD)/$(NAME).prx
deploy: $(PRX)
	@test -n "$(PS4_IP)" || { echo "PS4_IP is not set"; exit 1; }
	# GoldHEN's FTP does not replace an existing file: delete it first (a leading '-' ignores a missing file).
	curl -sS -o /dev/null -Q "-DELE /data/GoldHEN/plugins/$(NAME).prx" ftp://$(PS4_IP):2121/
	curl -sS --ftp-create-dirs -T $(PRX) ftp://$(PS4_IP):2121/data/GoldHEN/plugins/$(NAME).prx
	# GoldHEN's FTP serves a SELF as its decrypted ELF, so the readback is not byte-identical: only report its size.
	@echo "uploaded $$(stat -c %s $(PRX)) bytes, console now serves $$(curl -sS ftp://$(PS4_IP):2121/data/GoldHEN/plugins/$(NAME).prx | wc -c) bytes (decrypted view)"
	scripts/deploy_plugins_ini.sh $(PS4_IP) CUSA37423 /data/GoldHEN/plugins/$(NAME).prx
