// SPDX-License-Identifier: GPL-3.0-or-later
//
// Addresses and signatures of the skate. PS4 eboot, Update 1.25 (CUSA37423).
// Every value is an offset from the module base (= Ghidra address - 0x1000000, i.e. the ELF vaddr).
// Proofs: notes/re/progression_check_entitlements.md, notes/re/00_build_identity.md.
// Confidence: `sûr` (static analysis only, nothing here is `validé console`).
#pragma once

#include <stdint.h>

// Detection signature: first 32 bytes of rs_check_entitlements (Ghidra 0x02dcf2c0).
// Read in input/eboot.bin and in the backported work/backport/bp_1150/eboot.bin (identical).
#define ADDR_SIGNATURE_OFFSET 0x1dcf2c0ull
static const uint8_t ADDR_SIGNATURE[32] = {
    0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x48, 0x81, 0xec,
    0x08, 0x01, 0x00, 0x00, 0x4c, 0x8b, 0x35, 0x25, 0xbd, 0xc4, 0x09, 0x49, 0x89, 0xfc, 0x4c, 0x8d,
};

// engine::backend_services (Ghidra 0x0d1a41e8), pointer-sized global.
#define ADDR_ENGINE_BACKEND_SERVICES 0xc1a41e8ull

// vtable stored in [object] by the backend_services constructor rs_backend_services_ctor (Ghidra 0x03acbfc0):
// `lea rax,[rip+..] ; mov [r14],rax` at 0x03acc009/0x03acc02b gives Ghidra 0x0c6248e0. Read from the raw eboot
// (objdump), not yet checked on the console.
#define ADDR_BACKEND_SERVICES_VTABLE 0xb6248e0ull
