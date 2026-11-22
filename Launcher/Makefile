# SPDX-License-Identifier: GPL-3.0-or-later
# OrbiSkate Launcher: OpenOrbis homebrew PKG. `make` builds build/IV0000-ORBI00001_00-ORBISKATELAUNCH0.pkg.
# Optional: GAME_PKG_URL=https://... bakes the game package URL in.

OO_PS4_TOOLCHAIN ?= $(abspath ../tools/openorbis-0.5.4/OpenOrbis/PS4Toolchain)
export OO_PS4_TOOLCHAIN
export DOTNET_SYSTEM_GLOBALIZATION_INVARIANT := 1
export LD_LIBRARY_PATH := $(CURDIR)/third_party/openssl11:$(LD_LIBRARY_PATH)
ifeq ($(origin CC),default)
CC := clang-18
endif
ifeq ($(origin CXX),default)
CXX = $(CC) --driver-mode=g++
endif
LD_LLD   ?= ld.lld

TITLE      := OrbiSkate Launcher
# Version tracks the plugin (src/core/version.h RS_VERSION) so the pkg/param.sfo matches it at every release.
VERSION    := $(shell sed -n 's/.*RS_VERSION "\([^"]*\)".*/\1/p' ../src/core/version.h)
# param.sfo APP_VER/VERSION must be "XX.YY" or the ShellUI falls back to 1.00: 0.1.8 -> 00.18.
# ponytail: minor/patch packed as one digit each, revisit if either reaches 10.
SFO_VER    := $(shell echo '$(VERSION)' | awk -F. '{printf "%02d.%d%d", $$1, $$2, $$3}')
TITLE_ID   := ORBI00001
CONTENT_ID := IV0000-ORBI00001_00-ORBISKATELAUNCH0

TC       := $(OO_PS4_TOOLCHAIN)
BIN      := $(TC)/bin/linux
COMMON   := $(TC)/samples/_common
B        := build
OBJ      := $(B)/obj
STAGE    := $(B)/pkg
PKG      := $(B)/$(CONTENT_ID).pkg

ASSET_SRC := $(shell find assets -type f)
ASSETS   := $(patsubst %,$(STAGE)/%,$(ASSET_SRC))
SRCS     := $(wildcard src/*.cpp)
OBJS     := $(patsubst src/%.cpp,$(OBJ)/%.o,$(SRCS)) $(OBJ)/graphics.o $(OBJ)/miniz.o $(OBJ)/sha256.o

COMMON_FLAGS := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -O2 -isysroot $(TC) -isystem $(TC)/include
CFLAGS   := $(COMMON_FLAGS) -Wall -Wextra -Wno-unused-parameter
CXXFLAGS := $(CFLAGS) -std=c++17 -isystem $(TC)/include/c++/v1 -Isrc -I../src -Ithird_party/miniz -I$(COMMON) -D_GNU_SOURCE -DGRAPHICS_USES_FONT \
            $(if $(GAME_PKG_URL),-DGAME_PKG_URL='"$(GAME_PKG_URL)"')
MZFLAGS  := $(COMMON_FLAGS) -w -DMINIZ_NO_TIME -DMINIZ_NO_ARCHIVE_WRITING_APIS -DMINIZ_NO_ZLIB_COMPATIBLE_NAMES
LIBS     := -lc -lkernel -lc++ -lSceVideoOut -lSceSysmodule -lSceFreeType -lScePad -lSceUserService -lSceNet -lSceSsl -lSceHttp \
            -lSceAppInstUtil -lSceLncUtil -lSceBgft -lSceSystemService -lSceImeDialog -lSceCommonDialog
LDFLAGS  := -m elf_x86_64 -pie --script $(TC)/link.x --eh-frame-hdr -L$(TC)/lib $(LIBS) $(TC)/lib/crt1.o

.PHONY: all clean
all: $(PKG)

$(PKG): third_party/openssl11/libssl.so.1.1 $(STAGE)/eboot.bin $(STAGE)/sce_sys/param.sfo $(STAGE)/sce_sys/icon0.png $(ASSETS)
	mkdir -p $(STAGE)/sce_sys/about && cp -f $(TC)/samples/font/sce_sys/about/right.sprx $(STAGE)/sce_sys/about/
	mkdir -p $(STAGE)/sce_module && cp -f $(TC)/samples/font/sce_module/*.prx $(STAGE)/sce_module/
	rm -f $(STAGE)/pkg.gp4
	cd $(STAGE) && $(BIN)/create-gp4 -out pkg.gp4 --content-id=$(CONTENT_ID) --files "$$(find . -type f | sed 's|^\./||' | sort | tr '\n' ' ')"
	cd $(STAGE) && $(BIN)/PkgTool.Core pkg_build pkg.gp4 ..

$(STAGE)/eboot.bin: $(OBJS)
	@mkdir -p $(STAGE)
	$(LD_LLD) $(OBJS) -o $(B)/launcher.elf $(LDFLAGS)
	$(BIN)/create-fself -in=$(B)/launcher.elf -out=$(B)/launcher.oelf --eboot $@ --paid 0x3800000000000011

$(STAGE)/sce_sys/icon0.png: sce_sys/icon0.png
	@mkdir -p $(dir $@) && cp $< $@

# UI assets (fonts: Montserrat + Permanent Marker, OFL; photo and icons from the ReSkate launcher, GPL-3.0).
$(STAGE)/assets/%: assets/%
	@mkdir -p $(dir $@) && cp $< $@

$(STAGE)/sce_sys/param.sfo: Makefile
	@mkdir -p $(dir $@)
	rm -f $@
	$(BIN)/PkgTool.Core sfo_new $@
	$(BIN)/PkgTool.Core sfo_setentry $@ APP_TYPE --type Integer --maxsize 4 --value 1
	$(BIN)/PkgTool.Core sfo_setentry $@ APP_VER --type Utf8 --maxsize 8 --value '$(SFO_VER)'
	# ATTRIBUTE 0x2: the system dialogs (the search keyboard) enter with CROSS and close with CIRCLE; without it they
	# took CIRCLE to type and CROSS to close.
	$(BIN)/PkgTool.Core sfo_setentry $@ ATTRIBUTE --type Integer --maxsize 4 --value 2
	$(BIN)/PkgTool.Core sfo_setentry $@ CATEGORY --type Utf8 --maxsize 4 --value 'gd'
	$(BIN)/PkgTool.Core sfo_setentry $@ CONTENT_ID --type Utf8 --maxsize 48 --value '$(CONTENT_ID)'
	$(BIN)/PkgTool.Core sfo_setentry $@ DOWNLOAD_DATA_SIZE --type Integer --maxsize 4 --value 0
	$(BIN)/PkgTool.Core sfo_setentry $@ SYSTEM_VER --type Integer --maxsize 4 --value 0
	$(BIN)/PkgTool.Core sfo_setentry $@ TITLE --type Utf8 --maxsize 128 --value '$(TITLE)'
	$(BIN)/PkgTool.Core sfo_setentry $@ TITLE_ID --type Utf8 --maxsize 12 --value '$(TITLE_ID)'
	$(BIN)/PkgTool.Core sfo_setentry $@ VERSION --type Utf8 --maxsize 8 --value '$(SFO_VER)'

$(OBJ)/%.o: src/%.cpp $(wildcard src/*.h) third_party/miniz/miniz.h
	@mkdir -p $(OBJ)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OBJ)/graphics.o: $(COMMON)/graphics.cpp
	@mkdir -p $(OBJ)
	$(CXX) $(CXXFLAGS) -w -c $< -o $@

$(OBJ)/miniz.o: third_party/miniz/miniz.c
	@mkdir -p $(OBJ)
	$(CC) $(MZFLAGS) -c $< -o $@

# The plugin's SHA-256 (plain C), shared for update verification.
$(OBJ)/sha256.o: ../src/core/sha256.c
	@mkdir -p $(OBJ)
	$(CC) $(COMMON_FLAGS) -w -I../src -c $< -o $@

third_party/miniz/miniz.h third_party/openssl11/libssl.so.1.1:
	bash scripts/fetch-deps.sh

clean:
	rm -rf $(B)
