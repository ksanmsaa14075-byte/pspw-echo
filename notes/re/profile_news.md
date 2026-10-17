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
| CString assign | `0x16eab20` | `0x12eab20` | `(CString *, text, len)` (also used by `rs_challenge_*`, loadouts) |

Proof: the 4 callers of `rs_backend_motd` are 2 subscribe-like functions (3 args) and the two getters above, which
match PC first/list (lookup, then convert each MotdMessage). Post layout: 12 CString slots + `int32` priority `+0x60`
(0x68, as ReSkate `NativeNewsPost`). `rs_news_from_motd` fills slots in the order 6, 8, 3, 5, 10, 4, 11, 9, then 1, 0, 2:
the same order ReSkate's `fill_news_post` uses for id, title, description, body, small/large image, fallback small/large.

Plugin (`local_news=1`): both getters replaced (not forwarded): one offline post (id, title, description, body,
fallback images). Subscription (`0x2448c00` / `0x24496c0`) not ported: the post shows only where the UI calls the getters.
