# progression RIP score (collection score) model (1.29)

- Reference: `Extension/Progression/local_rip_score_runtime.cpp` (`update_rip_score`), `addr::profile::rip_score_context_contract`
  (PC `0x91bbc0`), `addr::local_rip_score::rip_score_type` (`0x7253080`), `rip_score_record_hash` (`0x7f66ed0`, hash `0x3b7ce311`,
  size `0x70`), `rip_score_total_field` (`0x82f8070`, hash `0x2891685a`, `+0x10`, `engine::int64_type`).
- Tool: IDA 9.4, `tools/ida/eboot_129.i64` (offset `addr.h` = IDA ea − `0x400000`).

## Result — confidence `probable`

| Name | IDA ea | Offset (`addr.h`) | First 32 bytes |
|---|---|---|---|
| `rs_rip_score_context` | `0x27075b0` | site `rip_score_context` `0x23075b0` | `554889e54156534883ec204c8b356ee4b3094889fb498b06488945e8c745dc89` |
| `rs_rip_score_type` | `0xca933d8` | `ADDR_RIP_SCORE_TYPE 0xc6933d8` | data |
| `rs_rip_score_record_hash` | `0xc5c1610` | evidence only | `11 e3 7c 3b 45 00 70 00` |
| `rs_rip_score_fields` | `0xbe2e8c0` | evidence only | field array |
| `rs_int64_type` | `0xc8b6780` | evidence only | data |

## Evidence

1. `11 e3 7c 3b 45 00 70 00` (hash `0x3b7ce311`, size `0x70` at `+6`) is at `0xc5c1610`. Two other hits (`0xbe2eb40`,
   `0xbe2eb70`) are 0-padded relocation data, not a TypeInfoData. Its only code xref is the static initializer `sub_2F98E60`
   (`0x2f9ee9d`): `lea rax, qword_C5C1610` / `mov cs:qword_CA933D8, rax`, the same shape as the neighborhood TypeInfo
   (`progression_neighborhood_record_type.md`).
2. `rs_rip_score_context` (`sub_27075B0`) is the PC function: system lookup by hash `0xbf0f9789` (`-1089497207`), ready byte,
   model = `*(*(sys + 0x18) + rs_context_model_offset)`, djb2 of `*id`, then `rs_model_create(model, &qword_CA933D8, hash, 0, 0, 1)`.
   PC: `call 0x1418b6e40` (lookup), `cmp byte [rax+0xa0]`, djb2, `lea rdx, 0x147253080`, `call 0x141918860` (`model_create`) with
   `(…, 0, 0, 1)`. The PS4 version inlines the lookup; ready byte offset is `+0x90` there.
3. The server response handler `rs_models_response_unknown` (`0x2708ce0`) also calls `rs_model_create(v4, &qword_CA933D8, djb2, 0, 0, 1)`.
4. Field array at `0xbe2e8c0` (entries `{u32 hash, u64 offset, TypeInfo *}`, stride `0x18`), first entry hash `0x2891685a`
   offset `0x10` type `0xc8b6780` (the reference's total field):
   Int64 (`0xc8b6780`) at `0x10 0x40 0x30 0x48 0x38 0x28 0x00 0x08`, `0xc8b69a0` (Int32) at `0x64 0x5c`, `0xc8b6980` (Float) at
   `0x60 0x58`, `0xc8b6960` (Bool) at `0x68`, `0xc8b68b8` (CString) at `0x18`, `0xc691110` at `0x50 0x20` (not touched).
   These are exactly the offsets and widths `update_rip_score` writes on PC: same layout.

`validé console` (user report, 2026-10-21).
