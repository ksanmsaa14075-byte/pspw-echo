# Backport plan: 1.25 (SDK 12.50) → 11.50 → 9.00 → 6.72 → 5.05

Status: **analysis only, read-only. No binary modified.** A tier is attempted only after the previous one works on console.

## Method

- Imports: parsed from the original 1.25 ELFs in `game/Update/Image0`, using the SCE dynamic tables
  (`DT_SCE_IMPORT_LIB`, `DT_SCE_NEEDED_MODULE`, `DT_SCE_SYMTAB`/`STRTAB` in `PT_SCE_DYNLIBDATA`; symbol names `NID#lib#module`).
  Script: `work/backport/sceimports.py` (local, git-ignored).
- Scope: `eboot.bin`, `Engine.Render.Core2.PlatformPs4.prx` and the 7 `sce_module/*.prx` (`right.sprx` has no imports to check).
- Imports satisfied by the game's own bundled modules (`libc`, `libSceFios2`, `libSceNpToolkit2`, `libSceNpCppWebApi`,
  `libSceFace`, `libSceHand`, `libSceS3DConversion`, `Engine.Render…`) do not depend on the firmware and are excluded:
  2 073 import references, 477 bundled, **1 596 firmware references = 986 unique NIDs over 54 system modules**.
- Firmware exports: **[idc/ps4libdoc](https://github.com/idc/ps4libdoc)**, branches `9.00`, `6.72`, `5.05`
  (one JSON per system `.sprx`, per library: exported NIDs `encoded_id` and known names; last push 2022-07-11).
  The whole branches were downloaded (546 / 511 / 455 files). Libraries are matched by library name and NID.
  **Results for 9.00 / 6.72 / 5.05 are "d'après base de données, non vérifié sur console".**
- 11.50: ps4libdoc has no 11.50 branch. The source must be the console's own libraries (not done yet, see open points).

## Summary

| Tier | Missing NIDs (cumulative) | New vs previous tier | Libraries entirely absent | Blocking candidates (GPU / memory / kernel) | Estimated feasibility |
|---|---|---|---|---|---|
| 11.50 | **not measured** (needs console libraries) | — | — | — | Only the SDK version fields are known to differ (`0x12508001` → `0x11508011`). Likely the easiest tier. |
| 9.00 | 2 | 2 | none | none identified (2 unnamed `libScePad` NIDs) | **Good**, if the 2 pad NIDs can be stubbed or replaced |
| 6.72 | 40 | 38 | `libSceHttp2`, `libSceNpGameIntent`, `libSceNpWebApi2`, `libScePlayerInvitationDialog`, `libkernel_cpumode_platform` | `sceGnmGetGpuCoreClockFrequency` (GPU), `sceKernelIsProspero` (kernel) | **Medium**: whole online libraries to stub. Offline mode makes most of them unused. |
| 5.05 | 47 | 7 | same as 6.72 | `sceKernelConfiguredFlexibleMemorySize` (memory), `sceSysmoduleGetModuleInfoForUnwind` (unwinding, in `libc.prx`) | **Medium to hard**: memory query and C++ unwinding support |

## Missing NIDs by tier

Game feature column: **to do**. The Ghidra MCP was unavailable when this was written (Ghidra not running, stale `projects/SkatePS4.lock`).

### New at 9.00 (also missing at 6.72 and 5.05)
| NID | Library | Name | Imported by | Possible solution |
|---|---|---|---|---|
| `fCWdlnmB1Ks` | libScePad | unknown (newer than ps4libdoc's names) | eboot | identify usage in Ghidra. Stub if optional (pad feature query), else equivalent older pad call |
| `oARLr0ca9N8` | libScePad | unknown | eboot | same |

### New at 6.72 (also missing at 5.05)
| NID | Library | Name | Imported by | Possible solution |
|---|---|---|---|---|
| `Fwvh++m9IQI` | libSceGnmDriver | `sceGnmGetGpuCoreClockFrequency` | eboot, Engine.Render prx, libSceS3DConversion | **GPU (flagged)**: query only. Stub returning the known clock, to confirm in Ghidra how the value is used |
| `3JCe3lCbQ8A`, `YiBUtz-pGkc` | libSceHttp2 | `sceHttp2Init`, `sceHttp2Term` | eboot | online: stub (offline mode never connects) |
| `KI4dHLlTNl0` | libSceNpAuth | `sceNpAuthGetAuthorizationCodeV3` | eboot | online auth: stub returning an error |
| 4 NIDs | libSceNpGameIntent | `Initialize`, `Terminate`, `ReceiveIntent`, `GetPropertyValueString` | eboot | system "game intent" (activities): stub, no intent received |
| 23 NIDs | libSceNpWebApi2 | `sceNpWebApi2*` (Initialize, CreateUserContext, CreateRequest, SendRequest, ReadData, PushEvent*, …) | eboot, libSceNpCppWebApi.prx | online web API: stub returning errors. Offline mode must never reach it |
| 5 NIDs | libScePlayerInvitationDialog | `scePlayerInvitationDialog*` (Initialize, Open, UpdateStatus, GetResult, Terminate) | eboot | multiplayer invitations: stub or disable |
| `kLB5aGoUJXg` | libSceSsl | `sceSslGetPem` | eboot | TLS (online): stub |
| `mpxAdqW7dKY` | libkernel_cpumode_platform | `sceKernelIsProspero` | Engine.Render prx | **kernel (flagged)**: "running on PS5?". Stub returning 0 |

### New at 5.05
| NID | Library | Name | Imported by | Possible solution |
|---|---|---|---|---|
| 4 NIDs | libSceJson2 | `sce::Json::InitParameter2` (ctor, `setAllocator`, `setFileBufferSize`), `Initializer::initialize(InitParameter2)` | eboot | older `InitParameter` API exists. Needs a shim that maps to it |
| `4fU5yvOkVG4` | libSceSysmodule | `sceSysmoduleGetModuleInfoForUnwind` | libc.prx | **kernel/runtime (flagged)**: C++ exception unwinding. Option: use the base game's older `libc.prx` (to verify) |
| `mPpPxv5CZt4` | libSceSystemService | `sceSystemServiceGetHdrToneMapLuminance` | Engine.Render prx | HDR info: stub returning default luminance (HDR off) |
| `n1-v6FgU7MQ` | libkernel | `sceKernelConfiguredFlexibleMemorySize` | eboot | **memory (flagged)**: the game sizes its allocations from it. Stub must return a correct value (to confirm in Ghidra) |

## Blocking cases (GPU driver, memory, kernel)

1. `sceGnmGetGpuCoreClockFrequency` (6.72): GPU driver, but a read-only query. Probably harmless once stubbed.
2. `sceKernelIsProspero` (6.72): kernel query. Trivial stub (0).
3. `sceKernelConfiguredFlexibleMemorySize` (5.05): **memory**. A wrong value can break the allocators. Highest risk.
4. `sceSysmoduleGetModuleInfoForUnwind` (5.05): **runtime/unwinding** in the bundled `libc.prx`. A crash only appears when an exception is thrown. Hard to test exhaustively.
Beyond NIDs: the GPU command-buffer format and shader binaries built with SDK 12.50 may need features of the newer driver.
No NID shows this. Only a console test can tell.

## How a stub would be provided

Not decided. Options: (a) GoldHEN plugin resolving the missing NIDs at load (to verify that GoldHEN allows it before
module linking); (b) patch each import to an existing NID plus a shim; (c) for 5.05, replace bundled modules with the
base game's versions where compatible. To evaluate after the 11.50 and 9.00 tiers.

## Open points

- **11.50 data**: needs the console's decrypted system libraries, or another source.
- **Game features** for each NID: needs Ghidra (xrefs to the import stubs).
- The 2 unnamed `libScePad` NIDs: identify them (Ghidra usage, other NID databases).
