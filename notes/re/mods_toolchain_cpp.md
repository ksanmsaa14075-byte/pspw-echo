# mods — can ReSkate's C++ merge code build for the plugin and the Launcher? (phase 0, draft)

Question: can `reference/ReSkate/Engine/Vfs/mod_merge*.cpp` and `Engine/Resource/*` be compiled into the plugin
(`orbiskate.prx`) and/or the homebrew Launcher (`Launcher/`) with OpenOrbis v0.5.4? Needed: `std::filesystem`,
C++ exceptions, and the C++20 library features the code uses.

Short answer: **filesystem and exceptions: yes on both targets** (Launcher with no build change, plugin with a static
`libc++.a` plus a few libc gap fillers). The real blocker is elsewhere: OpenOrbis ships **libc++ 11**, and ReSkate is
C++20 (`std::ranges`, `std::bit_cast`, `<=>` on `std::array`), plus Windows-only code and Oodle loaded from a DLL.

Confidence: **validé console** for the plugin (section 6); the rest of this note is compile and link tests. Tests used the system
`clang 22.1.8` / `ld.lld` with the toolchain's headers, libs and `link.x` (clang-18 is not installed locally; CI uses
clang-18, same headers and libs). Probe sources: scratchpad, not committed.

Note: CLAUDE.md phase 3 says the merge runs on PC (`pc/modmerge/`, which does not exist yet) and the console only
loads the result. Porting the merge to the console would change that plan.

## 1. std::filesystem

- Headers: `tools/openorbis-0.5.4/OpenOrbis/PS4Toolchain/include/c++/v1/filesystem` present;
  `__config:75` `#define _LIBCPP_VERSION 11000` (libc++ 11); `version`: `__cpp_lib_filesystem 201703L`.
- Library: `lib/libc++.a` members `operations.cpp.o`, `directory_iterator.cpp.o` (803 defined `__fs10filesystem`
  symbols), e.g. `T _ZNSt3__14__fs10filesystem8__statusERKNS1_4pathEPNS_10error_codeE` (operations.cpp.o),
  `__create_directories`, `__copy_file`, `__remove_all`, `__rename`, `__file_size`, `__canonical`,
  `recursive_directory_iterator::__increment`.
- Not in the system runtime: `lib/libSceLibcInternal.so` exports **0** `std::__1` symbols (973 other `_ZNSt...`
  symbols: Sony's own C++ library, different ABI). So the plugin cannot get filesystem from the game's libc; it must
  link `libc++.a` statically.
- `<filesystem>` only compiles with `-D_GNU_SOURCE` (as the Launcher already passes). Without it:
  `__threading_support:539 use of undeclared identifier 'nanosleep'`, `support/musl/xlocale.h:28 unknown type name
  'locale_t'`. The plugin's `CXXFLAGS` lack it.

## 2. Exceptions

- `libc++.a` bundles libc++abi and libunwind: `cxa_exception.cpp.o` `T __cxa_throw`, `cxa_personality.cpp.o`
  `__gxx_personality_v0`, `UnwindLevel1.c.o` `T _Unwind_RaiseException`, `UnwindLevel1-gcc-ext.c.o`
  `T _Unwind_Find_FDE`, `T __register_frame`. (`libc++abi.a` and `libunwind.a` also exist separately.)
- libunwind is built in bare-metal mode: `libunwind.cpp.o` has `U __eh_frame_start`, `__eh_frame_end`,
  `__eh_frame_hdr_start`, `__eh_frame_hdr_end`, defined by `PS4Toolchain/link.x` ("Since we lack a proper POSIX
  dladdr() on a PS4, we define these global symbols for libunwind's bare metal compilation mode"). No
  `dl_iterate_phdr` needed. It therefore works in any module linked with `link.x`, the PRX included, but **only sees
  that module's own `.eh_frame`**: a throw must be caught before it would unwind through game or Sony-runtime frames.
- CHANGELOG v0.5.2: "C++ exception support has been added".
- Both Makefiles already pass `-funwind-tables` and `--eh-frame-hdr`; the probe link gives `.eh_frame`,
  `.eh_frame_hdr` and a `GNU_EH_FRAME` program header.

## 3. Link tests (probe: recursive_directory_iterator, create_directories, ofstream, file_size, map::contains,
string::starts_with, std::span, std::thread, std::mutex, throw/catch std::runtime_error; `-std=c++20 -fexceptions
-frtti -D_GNU_SOURCE`)

| Link | Result |
|---|---|
| A. plugin flags + `libc++.a`, stubs `-lSceLibcInternal -lkernel` only | undefined: `__errno_location`, `__assert_fail`, `fchmodat`, `utimensat`, `readlink`, `symlink`, `link`, `pathconf`, `syscall`, `newlocale`, `freelocale`, `islower_l`, `iswlower_l`, `strcoll_l`, `strxfrm_l`, `wcscoll_l`, `wcsxfrm_l`, `strftime_l` |
| B. plugin flags, no `libc++.a` (Sony runtime only) | all `std::__1::*` undefined (filesystem, string, mutex, thread, runtime_error): Sony's runtime is not libc++ |
| C. A + OpenOrbis musl `lib/libc.a` after the Sony stubs | **links clean** (only `module_start/stop`, which the real plugin defines). `__cxa_throw`, `_Unwind_RaiseException`, `__gxx_personality_v0` are local `T` in the PRX; `malloc`, `opendir`, `readdir`, `stat` still imported from the system |
| D. Launcher flags (`-lc -lkernel -lc++ crt1.o`) | **links clean**, 824 filesystem symbols |

C gap fillers (64 small musl objects): `__errno_location.lo` calls `__error` (libkernel); `readlink`, `symlink`, `link`,
`fchmodat`, `utimensat`, `syscall` only reference `___errno_location` (ENOSYS stubs: symlinks, permissions and
setting mtimes fail, the merge does not need them); locale objects (`newlocale` uses `malloc` + `pthread_once`);
`assert.lo` writes to musl's `stderr` (fd 2). It also pulls musl's `__libc`/`__hwcap`/`__progname` data, never
initialised in a PRX. `struct dirent` in OpenOrbis `bits/dirent.h` is the BSD layout (`d_fileno` u32, `d_reclen` u16,
`d_type`, `d_namlen`, `d_name[256]`), same as Sony's `readdir`.

Size: the probe alone is 1.2 MB of text (static libc++ with locale/iostream). Current `orbiskate.prx` is 3.6 MB.

## 4. Per target

### Plugin

- filesystem: **yes** (static `lib/libc++.a`, + musl `lib/libc.a` as gap filler or a ~20-line shim for the 18
  symbols above).
- exceptions: **yes** (`-fexceptions -frtti` on the merge TUs only; ImGui TUs keep `-fno-exceptions -fno-rtti`).
- Gotchas:
  - Global constructors: `tools/goldhen-plugins-sdk/crt/crtprx.c` `_init` only calls `module_start`, and
    `src/plugin/main.c` `module_start` returns 0. Nothing walks `.init_array` (the probe's `static std::mutex` already
    emits one entry). Whether the PS4 loader runs `DT_INIT_ARRAY` for a PRX is **to verify**; otherwise
    `plugin_load` must call `__init_array_start..end` itself, or the ported code must have no non-trivial globals.
  - Exceptions must stay inside plugin frames (bare-metal unwinder, see 2). Run the merge on a plugin thread; it
    calls no game function, so the `client_tick` rule is not involved, but Oodle would be (see 5).
  - Memory and time inside the game process.

### Launcher

- filesystem: **yes**, exceptions: **yes**, no build change. `Launcher/Makefile` has no `-fno-exceptions` (clang's
  C++ default is exceptions on) and links `-lc -lkernel -lc++` with `crt1.o` (musl init, so `.init_array` runs).
  `Launcher/build/launcher.elf` already contains `T __cxa_throw` (0xbc830), `T _Unwind_RaiseException` (0x857e0),
  `R __eh_frame_hdr_start`. Launcher sources do not use `try`/`throw` today.
- Only need: `-std=c++20` on the merge TUs (Launcher is `-std=c++17`).

## 5. What ReSkate's merge code uses (mod_merge*.cpp/.h + Engine/Resource, ~10.5k lines)

`cmake/ProjectOptions.cmake`: `CMAKE_CXX_STANDARD 20`.

| Feature | Uses | On libc++ 11 |
|---|---|---|
| `throw` / `try` / `catch` | 256 / 50 / 51 | OK with `-fexceptions`. Error model of every parser (`Engine/Resource` throws `std::runtime_error` on bad input, merge catches per mod). Return codes = rewrite of the whole closure: not worth it |
| `std::filesystem` / `fs::` | 147 lines | OK (see 1) |
| `std::ranges::` | 57 | **missing** (`no member named 'ranges' in namespace 'std'`; `version` has `__cpp_lib_ranges` commented out) |
| `std::bit_cast` | 4 (`binary_io.h`, `ebx_merge.cpp`, `material_grid.cpp`) | **missing**; `__builtin_bit_cast` works |
| defaulted `<=>` on `std::array` (`Guid`, `Sha1` in `binary_io.h`, `CasIdentifier` in `binary_bundle.h`) | 3 | **fails**: "operator<=> is implicitly deleted" (libc++ 11 `std::array` has no `<=>`); hand-written compare needed |
| `std::span`, `map::contains`, `string::starts_with/ends_with`, `std::erase_if`, `requires` clauses | many | OK (probe compiles) |
| `std::thread` / mutex / atomic / condition_variable | 1 / 12 | links (libkernel pthreads); `hardware_concurrency` in `mod_merge.cpp:124` |
| `fstream` | 15 | links |
| `std::regex`, `std::format`, RTTI (`dynamic_cast`/`typeid`) | 0 | n/a |
| Windows API | `<Windows.h>` in 6 merge files; `CreateFileW`/`GetLastError` + BCrypt SHA-1 in `mod_merge_files.cpp`; `LoadLibraryExW`/`GetProcAddress` for Oodle in `Resource/cas_codec.cpp:57-85` | replace (POSIX/`sceKernel*`, `src/core/sha*` style hash) |
| Wide paths (`wstring`, `L""`, `Engine/Core/Platform/path_text.h`) | ~35 lines | adapt to `char` paths |
| Other deps | `External/zstd`, `lz4`, `miniz`, `Engine/Core/Json`, `native_db`, `content_cache`, `game_archives`, `mod_catalog`, ... | to port too |

Oodle: on PC `cas_codec.cpp` loads the game's `oo2core` DLL. On PS4 the codec lives in the game eboot and is
already located: `oodle_lz_decompress` (offset `0xcac00`, notes/re/assets_oodle_decompress.md). The plugin can call it; the Launcher, a separate process,
cannot, so any Oodle-compressed CAS data is out of reach there.

## Recommendation

1. Keep exceptions and `std::filesystem`; do not rewrite to return codes. Compile only the ported merge TUs with
   `-std=c++20 -fexceptions -frtti -D_GNU_SOURCE`, the rest of each target unchanged.
2. Copy the needed files out of `reference/` (read-only) into the repo and patch the libc++ 11 gaps there: ranges
   → iterator algorithms (57 sites), `bit_cast` → `__builtin_bit_cast` or `memcpy`, hand-written `<=>`/`<` for
   `Guid`/`Sha1`/`CasIdentifier`; replace the Windows bits.
3. Host: the **Launcher** is the cheaper target (exceptions, libc++ and init_array already work, own process). The
   plugin works only with the static libc++ + musl gap filler + init_array handling, and is the only one that could
   reach the game's Oodle.
4. Alternative avoiding all of this: keep the merge on PC as CLAUDE.md plans.

## 5. Console result of the first plugin link (commit e4b94a2): crash, link order

- **lu dans le log** (klog, 2026-11-21): `modmerge: global constructors not run by the loader (1 run here), probe
  'ctor'`, then on the first `throw`: `exception: 0xa0020101 (PRX_NOT_RESOLVED_FUNCTION)`, rip in libkernel.
  So the PS4 loader does **not** walk a PRX's `.init_array`; `modmerge_init` does it (works).
- Cause (link map): with `libc++.a` after `-lSceLibcInternal`, lld resolved `_Unwind_RaiseException`,
  `_Unwind_Resume`, `__gxx_personality_v0`, `__cxa_get_globals`, `__cxa_guard_*` and the `std::*_error` typeinfo /
  vtables against Sony's libc stub, while `__cxa_throw` came from `libc++abi`: the exception runtime was split, and
  at least one of those imports does not exist in the game's `libSceLibcInternal.sprx`. Fix: `libc++.a` **before**
  the Sony stubs; after that the PRX imports none of them.
- musl `libc.a` dropped: its locale objects keep `__musl_current_locale` in a `thread_local`; in a PIE lld relaxes
  the access to local-exec (`%fs:0` minus a fixed offset), which in a PRX loaded after the game lands in the
  game's TLS block. The 41 missing symbols (`*_l`, `newlocale`/`uselocale`, ENOSYS file stubs, `__errno_location`
  over libkernel `__error`, `cat*`, `mbsnrtowcs`/`wcsnrtombs` failing) are in `src/modmerge/libc_shim.cpp`. The
  PRX then has no `PT_TLS` and the same 12 `%fs` uses as before.
- Header types vs Sony's: `struct stat` and `dirent` are FreeBSD layout; musl's `pthread_mutex_t` (40 B),
  `pthread_cond_t`, `pthread_rwlock_t` hold Sony's 8-byte pointer; `pthread_once_t` is 4 B (libthr only uses
  `state`); `pthread_mutexattr_t` is 4 B but its slot in `__libcpp_recursive_mutex_init` has 8 B (padding), and
  libc++.a passes `PTHREAD_MUTEX_RECURSIVE` = 2 (FreeBSD value). Wide-string codecvt is not supported.

## 6. Console result after the fixes (commit 0874d96): validé console

- **lu dans le log** (2026-11-21, build 19:31): `global constructors not run by the loader (1 run here), probe
  'ctor'`, `exception caught ('thrown')`, `mods/patch/`, `mods/333-Skate_3_Improved/`, `mods/mods.json`,
  `mods/Genetics-SmokeyBundle/`, `filesystem ok, 4 entries`, `filesystem_error caught ('filesystem error: in
  file_size: No such file or directory [/data/OrbiSkate/no-such-file]')`; the game reached free skate.
- Sony's `opendir` returned EPERM in the game process (previous build: `filesystem Operation not permitted`);
  `libc_shim.cpp` now lists directories with `sceKernelOpen(O_DIRECTORY)` + `sceKernelGetdents`.

## 7. Heap and floating point for the merge (EBX check on globals.toc): validé console

- **Heap.** The game's libc heap is fixed at about 13 MiB and nearly full in a level. Lu dans le log (2026-11-21,
  bb1d193): `libc heap rc 0 system 13712 KiB (max 13712), in use 12075 KiB (max 13668)` while the check ran, then
  game_textures crashed on a null malloc (signal 11, rax 0). `src/modmerge/heap.cpp` replaces the PRX's
  `operator new`/`delete` (weak in libc++.a) with an mspace of 64 MiB on flexible memory
  (`sceKernelMapFlexibleMemory` prot 3, flags 0; `sceLibcMspaceCreate(name, base, size, 0)`). Lu (0a444e3): `heap: 64
  MiB at 8814e4000`, merge heap at most 36753 KiB, libc heap at most 9965 KiB, flexible left 166912 KiB, no crash.
- **MXCSR.** Lu (e34fba0): `thread MXCSR 0x9FC0` (FTZ 0x8000 and DAZ 0x0040 set) in the thread the plugin starts.
  The EBX reader widens floats to double and the writer narrows them back, so denormals (0x00000001, 0x80000001 in a
  FloatCurveCollectionAsset) came out as 0 / -0. `mm::ExactFloats` (`src/modmerge/compat.h`) clears both bits for
  its scope and restores them; every read / merge / write must hold one, also on a game thread.
- **Result** (e34fba0): `14 bundles, 8130 ebx: 8130 read, 6512 rewritten identical, 1618 failed`. The rewrites that
  differ are layout only: `make modmerge-ebx-test` on the 12 dumped pairs (first file of 12 types) reads each rewrite
  back to the same instances, imports and values, and the host writer gives the console's bytes for all 12. ReSkate
  rewrites only the EBX it merges, so a byte-identical rewrite is not required. Not yet tested: the game loading a
  rewritten EBX.
