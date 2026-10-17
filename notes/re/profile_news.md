# News (MOTD): news_first / news_list (Update 1.29)

ReSkate: `Extension/News/local_news_runtime.cpp`, `config/defaults/news.json` (one offline post), entries
`addr::profile::news_first_contract` (`0x7aaa50`), `news_list_contract` (`0x7aac10`). Inventory entry #12.
Confidence `probable` (static only). IDA ea = offset + `0x400000`; renamed in IDA.

| Name | IDA ea | Offset | Role |
|---|---|---|---|
| `rs_backend_motd` | `0x2449250` | `0x2049250` | `motd_v1` service lookup = PC `0x14079ffc0` (only PC user of `"motd_v1"`) |
| `rs_news_first` | `0x2449d10` | `0x2049d10` | `Post *(Post *dest, char **group)`; no service → 12 empty CStrings, priority 0 |
| `rs_news_list` | `0x2449ed0` | `0x2049ed0` | `Array<Post> *(dest, char **group)`; no service → empty array (`ADDR_EMPTY_ARRAY`) |
| `rs_news_from_motd` | `0x2448850` | `0x2048850` | MotdMessage → Post |
| `rs_news_array_reserve` | `0x2492fa0` | `0x2092fa0` | `(array, count, 0)` |
| `rs_news_array_push` | `0x24931b0` | `0x20931b0` | returns the new element, uninitialized (the caller writes all 13 fields) |
| `rs_news_subscribe_first` | `0x2448c00` | `0x2048c00` | `(Ref *dest, char **group, Delegate *cb)`, Post callback (`sub_24923A0`) |
| `rs_news_subscribe_list` | `0x24496c0` | `0x20496c0` | same, Array<Post> callback (`sub_2493640`) = PC `news_subscribe_contract` (`0x7b1930`) |
| CString assign | `0x16eab20` | `0x12eab20` | `(CString *, text, len)` (also used by `rs_challenge_*`, loadouts) |

Proof: the 4 callers of `rs_backend_motd` are 2 subscribe-like functions (3 args) and the two getters above, which
match PC first/list (lookup, then convert each MotdMessage). Post layout: 12 CString slots + `int32` priority `+0x60`
(0x68, as ReSkate `NativeNewsPost`). `rs_news_from_motd` fills slots in the order 6, 8, 3, 5, 10, 4, 11, 9, then 1, 0, 2:
the same order ReSkate's `fill_news_post` uses for id, title, description, body, small/large image, fallback small/large.

Native records (RW data `0xc54f1d0`..`0xc54f390`, 0x38 bytes each, module offsets as stored): hash `0x732d72ed`
subscribe_first (adapters `0x25b7680` / `0x25b76f0`), `0x52524f7c` subscribe_list (`0x25b7760` / `0x25b77d0`),
`0xd2654297` first (`0x25b7840` / `0x25b7b60`), `0x925d1a92` list (`0x25b7e80` / `0x25b7f50`). Both adapters of each
record call the plain function, so hooking the plain function covers them.

Subscribe offline: `qword_CAA09C8` (backend_services) is 0, so `*dest = 0` and the delegate is dropped: the UI never gets
a post. Console test 2026-10-18: the news screen shows "EEEEEEEE" (placeholder) and `news_list` is never called.

Delegate invoke (inlined in both callbacks, e.g. `0x2493d5d`): `obj = delegate word`, `desc = *obj`;
`desc[+0x40]` non-null and byte `desc[+0x68] == 0` → `call desc[+0x40](rdi = &value)`; else
`desc[+0x30](&{&desc[+0x38]}, &0, &{&value})`. Same layout as PC `engine::delegate_invoke` (`0x58b1d60`:
`mov r8,[rcx]; mov rcx,[r8]; mov rax,[rcx+0x40]; … cmp byte [rcx+0x68],0`). The caller destroys the value after the
call. Delegate copy (in subscribe): bit 0 set → 16-byte heap copy, else the word is copied as is.

Plugin (`local_news=1`): both getters replaced (not forwarded): one offline post (id, title, description, body,
fallback images). Both subscriptions replaced: 16-byte copy of the delegate object queued, `*dest = 0`, answered from
the client tick with the same post (first) or a one-post array (list), through the inline invoke above.
Subscriptions `probable` (static only).
