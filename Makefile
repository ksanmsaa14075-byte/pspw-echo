# SPDX-License-Identifier: GPL-3.0-or-later
# OrbiSkate - build of the GoldHEN plugin build/orbiskate.prx.
# Flags follow GoldHEN_Plugins_Repository/plugin_src/plugin_template/Makefile.

OO_PS4_TOOLCHAIN ?= $(CURDIR)/tools/openorbis-0.5.4/OpenOrbis/PS4Toolchain
GOLDHEN_SDK      ?= $(CURDIR)/tools/goldhen-plugins-sdk
# Compiler: clang-18 by default; override with `make CC=...` or the environment.
# (`CC ?=` alone would not work: make predefines CC=cc.)
ifeq ($(origin CC),default)
CC := clang-18
endif
ifeq ($(origin CXX),default)
CXX = $(CC) --driver-mode=g++
endif
LD_LLD           ?= ld.lld
OPENGNM          ?= $(CURDIR)/tools/opengnm
export OO_PS4_TOOLCHAIN

# Game update targeted (selects src/build/ps4-<ver>/addr.h): 1.25, 1.29 (default) or 1.30.
GAME_VER ?= 1.29
NAME     := orbiskate
BUILD    := build/$(GAME_VER)
OBJDIR   := $(BUILD)/obj
SOURCES  := $(wildcard src/plugin/*.c src/core/*.c src/runtime/*.c src/features/*/*.c)
OBJS     := $(patsubst src/%.c,$(OBJDIR)/%.o,$(SOURCES))
# GoldHEN SDK sources used by the plugin: Detour (hooks) and its instruction-length decoder; Syscall and GoldHEN for
# the modmerge link probe (run.cpp: link(2) and the SDK's jailbreak).
SDK_SRC  := Detour HDE64 Syscall GoldHEN
OBJS     += $(patsubst %,$(OBJDIR)/sdk/%.o,$(SDK_SRC))
# opengnm surface/tiling code (MIT, tools/opengnm, pinned by scripts/ci/setup-toolchain.sh): where a pixel lives in a tiled display buffer.
GNM_SRC  := gpuaddr/decompress gpuaddr/error gpuaddr/surface gpuaddr/surfgen gpuaddr/tilemodes gpuaddr/tiler dataformat error
OBJS     += $(patsubst %,$(OBJDIR)/opengnm/%.o,$(GNM_SRC))
# Dear ImGui (third_party/imgui_orbis) and its software renderer, the only C++ of the plugin: no exceptions, no RTTI, no libc++ library.
IMGUI    := third_party/imgui_orbis
IMGUI_SRC := imgui imgui_draw imgui_tables imgui_widgets
OBJS     += $(OBJDIR)/features/overlay/ui.o $(OBJDIR)/features/debug_ui/menu.o $(OBJDIR)/features/debug_ui/controller.o $(patsubst %,$(OBJDIR)/imgui/%.o,$(IMGUI_SRC))
# SQLite, built from the ReSkate submodule. The OS layer (VFS) is in src/features/profile/save_db.c.
SQLITE   := reference/ReSkate/External/sqlite
OBJS     += $(OBJDIR)/sqlite3.o
# Mod merge (src/modmerge/, port of ReSkate's merge): C++20 with exceptions and RTTI, std::filesystem. Static libc++
# (the system runtime is Sony's, not libc++), see LDFLAGS and notes/re/mods_toolchain_cpp.md. malloc, stat, readdir...
# stay Sony's.
MM_SRC   := $(wildcard src/modmerge/*.cpp src/modmerge/resource/*.cpp src/modmerge/vfs/*.cpp)
OBJS     += $(patsubst src/%.cpp,$(OBJDIR)/%.o,$(MM_SRC))
# The readers of a mod's own files (music playlists): C++ with the merge's runtime (MMFLAGS).
FEAT_MM  := $(patsubst %,$(OBJDIR)/features/%.o,mods/enabled music/mod_music)
OBJS     += $(FEAT_MM)
# ReSkate's plugin host on the console (features/plugins/): its Environment and Game, built with ReSkate's flags.
PLUGIN_PS4 := $(patsubst %,$(OBJDIR)/features/plugins/%.o,host_ps4 game_ps4)
OBJS     += $(PLUGIN_PS4)
# reskate.audio's WAVE decoder, ReSkate's own (Extension/Plugins/plugin_wave.cpp), built from the submodule.
OBJS     += $(OBJDIR)/plugin_wave.o
# ReSkate's plugin host and its whole reskate.* API (Extension/Plugins and what it needs), built from the submodule as
# Luau is. OrbiSkate gives it the game (features/plugins/). libc++ 11 lacks some C++20/23 it uses: src/compat/libcxx
# fills it, and map / set get the heterogeneous contains() by a copy of the toolchain's own (LIBCXX_GEN).
RS       := reference/ReSkate
RS_SRC   := $(addprefix Extension/Plugins/,plugin_manifest plugin_approval plugin_listing plugin_server_scope plugin_vm \
              plugin_api plugin_api_ui plugin_api_more plugin_api_world plugin_api_vehicles plugin_api_physics plugin_api_services \
              plugin_api_throwdowns plugin_api_capture plugin_api_object_physics plugin_api_values plugin_ui_values_reservations \
              plugin_content plugin_api_effects plugin_api_viewmodel plugin_api_files plugin_api_picture plugin_zip_file plugin_effects \
              plugin_host) \
            $(addprefix Extension/Throwdowns/,throwdown_kit custom_modes challenge_registry) Extension/AnimationStudio/anim_core \
            $(addprefix Extension/Skater/,pose_offset pose_place pose_replay) \
            $(addprefix Engine/Core/Console/,console_core command_registry console_activity) Engine/Core/Json/json
RS_OBJS  := $(patsubst %,$(OBJDIR)/reskate/%.o,$(RS_SRC))
OBJS     += $(RS_OBJS) $(OBJDIR)/features/plugins/launcher_sha256.o
LIBCXX_GEN := $(OBJDIR)/libcxx/map $(OBJDIR)/libcxx/set
# Luau (VM and compiler), built from the ReSkate submodule as SQLite is: the plugins' VM.
LUAU     := reference/ReSkate/External/luau
LUAU_OBJS := $(patsubst $(LUAU)/%.cpp,$(OBJDIR)/luau/%.o,$(wildcard $(LUAU)/Common/src/*.cpp $(LUAU)/Ast/src/*.cpp $(LUAU)/Compiler/src/*.cpp $(LUAU)/Bytecode/src/*.cpp $(LUAU)/VM/src/*.cpp))
LUAU_INC := $(patsubst %,-I$(LUAU)/%/include,Common Ast Bytecode Compiler VM)
OBJS     += $(LUAU_OBJS)
# The in-game mod install (src/modmerge/live.cpp) reads the catalog with RapidJSON and unzips with miniz, both from the
# ReSkate submodule, as the launcher does.
MINIZ    := reference/ReSkate/External/miniz
RAPIDJSON := reference/ReSkate/External
OBJS     += $(OBJDIR)/miniz.o
SQLITE_DEFS := -DSQLITE_OS_OTHER=1 -DSQLITE_THREADSAFE=0 -DSQLITE_TEMP_STORE=3 -DSQLITE_OMIT_WAL \
            -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_OMIT_LOCALTIME -DSQLITE_OMIT_SHARED_CACHE \
            -DSQLITE_DEFAULT_MEMSTATUS=0 -DSQLITE_DQS=0
CRT      := $(OBJDIR)/crtprx.o

CFLAGS   := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -Wall -Wextra -Wno-unused-parameter \
            -O2 -isysroot $(OO_PS4_TOOLCHAIN) -isystem $(OO_PS4_TOOLCHAIN)/include -I$(GOLDHEN_SDK)/include -Isrc -I$(SQLITE) -Ireference/ReSkate/External/bcdec \
            -DPS4_VERSION_$(subst .,,$(GAME_VER))
# libc++.a (with libc++abi and libunwind) comes before Sony's stubs: the libc stub also names _Unwind_*, __cxa_* and
# std:: typeinfo, and taking those from it splits the exception runtime in two (the game's libc lacks some of them:
# PRX_NOT_RESOLVED_FUNCTION on the first throw). What Sony's libc lacks comes from src/modmerge/libc_shim.cpp, not
# musl's libc.a (its locale code uses a thread_local the PRX would reach inside the game's TLS block).
LDFLAGS  := -m elf_x86_64 -pie --script $(OO_PS4_TOOLCHAIN)/link.x -e _init --eh-frame-hdr \
            -L$(OO_PS4_TOOLCHAIN)/lib $(OO_PS4_TOOLCHAIN)/lib/libc++.a \
            -lSceLibcInternal -lkernel -lSceUserService -lSceNet -lSceSsl -lSceHttp -lSceVideoOut -lSceImeDialog -lSceSysmodule -lSceSystemService -lSceAudioIn -lSceAudioOut

.PHONY: all clean deploy modmerge-test modmerge-ebx-test modmerge-merge-test modmerge-shader-state-test modmerge-levels-test
all: $(BUILD)/$(NAME).prx

$(BUILD)/$(NAME).prx: $(CRT) $(OBJS)
	$(LD_LLD) $(CRT) $(OBJS) -o $(BUILD)/$(NAME).elf $(LDFLAGS)
	$(OO_PS4_TOOLCHAIN)/bin/linux/create-fself -in=$(BUILD)/$(NAME).elf -out=$(BUILD)/$(NAME).oelf --lib=$@ --paid 0x3800000000000011

$(OBJDIR)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

$(OBJDIR)/sqlite3.o: $(SQLITE)/sqlite3.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SQLITE_DEFS) -w -c $< -o $@

$(OBJDIR)/features/%.o: src/features/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SQLITE_DEFS) -c $< -o $@

CXXFLAGS := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -Wall -Wno-unused-parameter -O2 -std=c++17 -fno-exceptions -fno-rtti \
            -fno-threadsafe-statics -isysroot $(OO_PS4_TOOLCHAIN) -isystem $(OO_PS4_TOOLCHAIN)/include/c++/v1 -isystem $(OO_PS4_TOOLCHAIN)/include \
            -I$(IMGUI) -Isrc

$(OBJDIR)/features/overlay/ui.o: src/features/overlay/ui.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OBJDIR)/features/debug_ui/%.o: src/features/debug_ui/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -c $< -o $@

MMFLAGS  := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -Wall -Wno-unused-parameter -O2 -std=c++20 -fexceptions \
            -frtti -D_GNU_SOURCE -isysroot $(OO_PS4_TOOLCHAIN) -isystem $(OO_PS4_TOOLCHAIN)/include/c++/v1 \
            -isystem $(OO_PS4_TOOLCHAIN)/include -Isrc

$(OBJDIR)/modmerge/%.o: src/modmerge/%.cpp $(wildcard src/modmerge/*.h src/modmerge/*/*.h)
	@mkdir -p $(dir $@)
	$(CXX) $(MMFLAGS) -c $< -o $@

$(FEAT_MM): $(OBJDIR)/%.o: src/%.cpp src/features/mods/enabled.h src/features/music/music.h Launcher/src/json.h
	@mkdir -p $(dir $@)
	$(CXX) $(MMFLAGS) $(LUAU_INC) -I$(RAPIDJSON) -c $< -o $@

$(OBJDIR)/plugin_wave.o: reference/ReSkate/Extension/Plugins/plugin_wave.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(MMFLAGS) -c $< -o $@

# thread_local (plugin_api_world.cpp, pose_replay.cpp) would put a TLS block in the PRX, which lands in the game's own
# (notes/re/mods_toolchain_cpp.md): all of it runs on the game thread, so static does. miniz's options as miniz.o's: they
# change mz_zip_archive_file_stat.
RSFLAGS   = -I$(OBJDIR)/libcxx -Isrc/compat/libcxx $(MMFLAGS) -I$(RS) -I$(RAPIDJSON) -I$(MINIZ) -I$(RS)/External/rapidjson/include \
            $(LUAU_INC) -Dthread_local=static -DMINIZ_NO_STDIO -DMINIZ_NO_TIME -DMINIZ_NO_ARCHIVE_WRITING_APIS -DMINIZ_NO_ZLIB_COMPATIBLE_NAMES
$(RS_OBJS): $(OBJDIR)/reskate/%.o: $(RS)/%.cpp $(LIBCXX_GEN) $(wildcard src/compat/libcxx/*)
	@mkdir -p $(dir $@)
	$(CXX) $(RSFLAGS) -w -c $< -o $@
# The Luau VMs on OrbiSkate's heap (src/modmerge/heap.cpp mm_realloc), not the game's libc.
$(OBJDIR)/reskate/Extension/Plugins/plugin_vm.o: RSFLAGS += -Drealloc=mm_realloc -Dfree=mm_free
$(PLUGIN_PS4): $(OBJDIR)/%.o: src/%.cpp src/features/plugins/plugins.h $(LIBCXX_GEN) $(wildcard src/compat/libcxx/*)
	@mkdir -p $(dir $@)
	$(CXX) $(RSFLAGS) -c $< -o $@

$(OBJDIR)/features/plugins/launcher_sha256.o: src/features/plugins/launcher_sha256.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(MMFLAGS) -c $< -o $@

# Both copies must gain the two lines, or the build stops.
$(LIBCXX_GEN): $(OBJDIR)/libcxx/%: $(OO_PS4_TOOLCHAIN)/include/c++/v1/%
	@mkdir -p $(dir $@)
	sed 's/^    bool contains(const key_type& __k) const {return find(__k) != end();}$$/&\n    template <class _K2, class = typename enable_if<__is_transparent<_Compare, _K2>::value>::type>\n    _LIBCPP_INLINE_VISIBILITY bool contains(const _K2\& __k) const {return find(__k) != end();}/' $< > $@.tmp
	test $$(grep -c 'contains(const _K2' $@.tmp) = 2 && mv $@.tmp $@

$(LUAU_OBJS): $(OBJDIR)/luau/%.o: $(LUAU)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(MMFLAGS) $(LUAU_INC) -w -c $< -o $@

# The PC to PS4 texture conversion tiles with opengnm's gpuaddr.
$(OBJDIR)/modmerge/resource/texture_ps4.o: MMFLAGS += -DOPENGNM_ORBIS -I$(OPENGNM)/include
$(OBJDIR)/modmerge/live.o: MMFLAGS += -I$(MINIZ) -I$(RAPIDJSON) -DMINIZ_NO_STDIO -DMINIZ_NO_TIME -DMINIZ_NO_ARCHIVE_WRITING_APIS -DMINIZ_NO_ZLIB_COMPATIBLE_NAMES

$(OBJDIR)/miniz.o: $(MINIZ)/miniz.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -w -DMINIZ_NO_STDIO -DMINIZ_NO_TIME -DMINIZ_NO_ARCHIVE_WRITING_APIS -DMINIZ_NO_ZLIB_COMPATIBLE_NAMES -c $< -o $@

$(OBJDIR)/imgui/%.o: $(IMGUI)/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -w -c $< -o $@

$(OBJDIR)/opengnm/%.o: $(OPENGNM)/src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -w -DOPENGNM_ORBIS -I$(OPENGNM)/include -I$(OPENGNM)/src -c $< -o $@

$(OBJDIR)/features/overlay/%.o: CFLAGS += -DOPENGNM_ORBIS -I$(OPENGNM)/include
$(OBJDIR)/features/assets/%.o: CFLAGS += -DOPENGNM_ORBIS -I$(OPENGNM)/include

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

# The host checks build opengnm's gpuaddr for the host (texture_ps4.cpp).
GNM_HOST := $(patsubst %,build/host/opengnm/%.o,$(GNM_SRC))
HOST_GNM  = -I$(OPENGNM)/include $(GNM_HOST) -lm
build/host/opengnm/%.o: $(OPENGNM)/src/%.c
	@mkdir -p $(dir $@)
	clang -O2 -w -I$(OPENGNM)/include -I$(OPENGNM)/src -c $< -o $@

# Host check of the ported merge on the game's TOCs (src/modmerge/test/toc_test.cpp): make modmerge-test TOCS="dir/*.toc"
modmerge-test: $(GNM_HOST)
	@mkdir -p build/host
	c++ -std=c++20 -O2 -Wall -Isrc src/modmerge/test/toc_test.cpp src/modmerge/resource/*.cpp $(HOST_GNM) -o build/host/toc_test
	build/host/toc_test $(TOCS)

# Host check of the EBX reader and writer on the pairs the console check dumps (src/modmerge/test/ebx_test.cpp):
# make modmerge-ebx-test EBX="dir/*_shipped.ebx"
modmerge-ebx-test: $(GNM_HOST)
	@mkdir -p build/host
	c++ -std=c++20 -O2 -Wall -Isrc src/modmerge/test/ebx_test.cpp src/modmerge/resource/*.cpp $(HOST_GNM) -o build/host/ebx_test
	build/host/ebx_test $(EBX)

# Host check of the shader state database and lookup table (src/modmerge/test/shader_state_test.cpp) on decoded copies:
# make modmerge-shader-state-test SS="<ps4 db> 0x122d20 0x17a5c <ps4 lookup> [<pc db> <payload> <relocations> <pc lookup>]..."
modmerge-shader-state-test:
	@mkdir -p build/host
	c++ -std=c++20 -O1 -g -Wall -Isrc src/modmerge/test/shader_state_test.cpp src/modmerge/resource/shader_state.cpp \
	    -o build/host/shader_state_test
	build/host/shader_state_test $(SS)

# Host check of the reskate-levels.json reader (src/modmerge/test/levels_test.cpp): make modmerge-levels-test
modmerge-levels-test:
	@mkdir -p build/host
	c++ -std=c++20 -O1 -g -Wall -Isrc src/modmerge/test/levels_test.cpp src/modmerge/vfs/levels.cpp -o build/host/levels_test
	build/host/levels_test

# Host check of the whole merge on the console's game files and mods, read over FTP (src/modmerge/test/merge_test.cpp):
# make modmerge-merge-test MIRROR=<copy of mods.json and the mods' .toc> OUT=<empty dir> [PS4_IP=...] [DATA=<local Data copy>]
modmerge-merge-test: $(GNM_HOST)
	@mkdir -p build/host
	c++ -std=c++20 -O1 -g -Isrc src/modmerge/test/merge_test.cpp src/modmerge/vfs/*.cpp src/modmerge/resource/*.cpp $(HOST_GNM) -ldl \
	    -o build/host/merge_test
	build/host/merge_test $(MIRROR) $(OUT) $(PS4_IP) $(DATA)

# Upload the plugin by FTP (GoldHEN, port 2121) and register it in plugins.ini.
# plugins.ini is backed up to plugins.ini.bak (first time only), and edited only if the section is missing.
# PRX=path deploys a file you already have (e.g. a CI artifact) without building locally.
PRX ?= $(BUILD)/$(NAME).prx
deploy: $(PRX)
	@test -n "$(PS4_IP)" || { echo "PS4_IP is not set"; exit 1; }
	# GoldHEN's FTP does not replace an existing file: delete it first. A missing file is not an error (the mail target
	# prefix '-'), and with curl a DELE the server refuses is fatal even with the QUOT '-', so the whole line is ignored.
	-curl -sS -o /dev/null -Q "-DELE /data/GoldHEN/plugins/$(NAME).prx" ftp://$(PS4_IP):2121/
	curl -sS --ftp-create-dirs -T $(PRX) ftp://$(PS4_IP):2121/data/GoldHEN/plugins/$(NAME).prx
	# GoldHEN's FTP serves a SELF as its decrypted ELF, so the readback is not byte-identical: only report its size.
	@echo "uploaded $$(stat -c %s $(PRX)) bytes, console now serves $$(curl -sS ftp://$(PS4_IP):2121/data/GoldHEN/plugins/$(NAME).prx | wc -c) bytes (decrypted view)"
	scripts/deploy_plugins_ini.sh $(PS4_IP) CUSA37423 /data/GoldHEN/plugins/$(NAME).prx
