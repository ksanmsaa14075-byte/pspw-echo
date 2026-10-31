# Throwdown mode parameters request (`throwdowns_v1`) - confidence `probable` (one of two copies, which one is `à vérifier`)

IDA `eboot_129.i64`, 2026-10-28 (read-only study, IDA 9.4). Module offset (`addr.h`) = IDA - `0x400000`. SysV ABI (rdi, rsi, rdx, rcx, r8, r9);
the PC reference (`Build/20260929/native_throwdowns.h`, patch 0.32.2) is Windows x64. Nothing here is in `src/build/`; nothing is validated on console.

- PC: `parameters` `0x852f60`, `Address(Address output, Address callback)`, prefix `40 55 57 41 54 41 56 48 8d 6c 24 a8 48 81 ec 58 01 00 00`; hooked to complete the request offline (copy the callback with `delegate_copy`, answer from `mode_parameters`).
- Candidates: `0x258bfa0` (`rs_throwdowns_request_a`, module `0x218bfa0`) and `0x258cbe0` (`rs_throwdowns_request_b`, `0x218cbe0`), both 3128 B, `(__int64* out, __int64* callback)` returning `out`. First 16 bytes (both): `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec`.
- Proof: both pick the services object by realm (`0xbf0f9789` -> `qword_CAA09C8`, `0x98bdf455` -> `qword_CA30E98`), call `rs_throwdowns_container_lookup`, return `*out = 0` if absent (exactly the PC "no service: null request, never calls back"), then build a request with the callback and send it through a container method. Their bodies are identical except: container member `+232/+240` (a) vs `+208/+216` (b), the response handler (`sub_25A16A0` vs `sub_25A4250`) and the request object vtable. So a and b are **two different `throwdowns_v1` methods**; only one is "mode parameters".
- Wrappers: generic/fast natives `0x2e58240/0x2e582b0` (a), `0x2e58310/0x2e58380` (b).
- To settle (needs the response element layout): which response handler builds the array of `{mode String, parameter String, 3 floats, flag at +0x1d}` (stride 0x20, PC `build_mode_parameters`). Static: look at the callees of `sub_25A16A0` / `sub_25A4250`; or log at runtime which one the Spot Battle host page calls (`OnPopulateTDParams`, graph `0x091ea871`).
- Not searched: PC helpers `delegate_copy/destroy/invoke`, `array_allocate`, `string_assign_chars` (ReSkate `engine.h` `0x3dd5540/0x3dd5780/0x58b1d60`). Found only: `rs_string_assign` `0x16eab20` (`String*, chars, len`, 510 B) and the empty string `byte_C8BC348` (see `throwdowns_network_event.md`).

## 2026-10-31: which copy settled - `a` = mode parameters - confidence `sûr`

- PC `parameters` `0x140852f60` is in the record with hash **`0xa19bea95`** (`objdump` / pointer search of the reference `Skate.exe`).
  PS4: that hash occurs once, record IDA `0xc5a4d40` (DATA), slots `+0x30` `0x2a58240`, `+0x40` **`0x218bfa0`**, `+0x48` `0x2a582b0`
  (slot addresses IDA `0xc5a4d70` / `0xc5a4d80` / `0xc5a4d88`). So **`0x258bfa0` is `parameters`** (renamed `rs_throwdown_parameters`).
- `b` (`0x258cbe0`) is the native `0x6e321f99`; that hash is **not in the PC binary** (version difference or renamed method).
- Callback (`*a2`, a tagged delegate word: bit 0 = boxed 16-byte copy) is wrapped in a `std::function` with manager `0x25a3b20`
  (renamed `rs_throwdown_parameters_delegate_manager`; `(dst, src, op)`: 1 copy, 2 move, 0 destroy) whose **32 first bytes equal
  `rs_challenge_delegate_manager` `0x2482620`** (already in `addr.h` as `challenge_delegate_manager`). The PC `delegate_copy` /
  `delegate_destroy` are therefore covered by that existing site: op 1 = copy, op 0 = destroy.
- Response flattener (PC `0x84f2f0`): IDA `0x25a3c20` (module `0x21a3c20`, 1414 B, `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec`,
  renamed `rs_throwdown_parameters_response`). Proof: starts from `qword_A72B030` (= `ADDR_EMPTY_ARRAY` `0xa32b030`); per element
  `v62[4*n]` (**stride 0x20**), two strings built with `rs_allocate` + `memcpy` (empty = `byte_C8BC348`), then 8 bytes at `+0x10` and
  8 bytes at `+0x16` copied from the protobuf element (so `+0x10..+0x1d`: 3 floats + flag bytes, PC `build_mode_parameters` layout);
  header `capacity = data-8`, `count = data-4 & 0x7fffffff`.
- **Delegate invoke is inlined** there (PC `delegate_invoke` has no PS4 function): `desc = **callback; if (desc[+0x40] && !byte desc[+0x68])
  desc[+0x40](&array) else desc[+0x30](&{&desc[+0x38]}, &ret, {&array})` = the recipe already used for news (`profile_news.md`).
- **Array release is inlined** too: each element's two strings freed with `rs_allocator_of` (`0x16c9110`) + `rs_free` (`0x16d5b60`)
  unless `== byte_C8BC348`, then the block `data-8` the same way (`coop_event_type_construct.md` 2 and 4).
- Allocation: `rs_allocate` (`0x16d5520` = `ui_alloc` in `addr.h`) with `qword_C8BBED0` (`ADDR_STRING_ALLOCATOR`) and `dword_C8B67E4`
  (`ADDR_UI_ALLOC_FLAGS`). Strings: `rs_string_assign` (`0x16eab20`, in `addr.h`). PC `array_allocate` / `string_assign_chars` /
  `array_release` / `empty_array` need **no new address**.
- Still `à vérifier`: the 14 bytes at `+0x10` are copied raw from the protobuf element: confirm floats (not doubles) and which byte is
  "enabled" (PC `+0x1d`). No backend answers offline, so this can only be read statically from the protobuf element filled by the
  response handler `sub_25A16A0` (not done), or trusted from the PC layout and checked on the host page (rows shown or not).

## 2026-10-31: stage 0 probe (in `src/build/ps4-1.29/addr.h`)

Slots used by `src/features/throwdowns/probe.c` (log only): module `0xc1a4d70` (generic `0x2a58240`) and `0xc1a4d88` (fast
`0x2a582b0`), segment DATA (RW). Disassembly (IDA `0x2e58240` / `0x2e582b0`): generic `(ctx, Address **out, Address **args)`:
`rs_throwdown_parameters(&tmp, args[0])`, then swaps `tmp` into `**out` and releases the old one; fast `(Address *callback,
Address *out)`, same with `*out`. So the request (0 when the container is absent) is `**out` / `*out` after the call.
32 bytes: generic `55 48 89 e5 41 57 41 56 53 48 83 ec 18 4c 8b 3d dc d7 3e 09 48 89 f3 4c 8d 75 d8 4c 89 f7 49 8b`,
fast `55 48 89 e5 41 57 41 56 53 48 83 ec 18 4c 8b 3d 6c d7 3e 09 4c 8d 75 d8 48 89 f3 48 89 fe 4c 89`.
