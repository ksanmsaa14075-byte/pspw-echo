# music_ui — native music screen initialization (1.29)

Reference: `reference/ReSkate/Engine/Game/Build/20260929/local_music.h` (`music_ui_initialize_contract` 0x868760,
`publish_playlists` 0x6e88d0, `publish_songs` 0x6e8e30, `complete_delegate` 0x58b1f00) and
`Extension/Music/local_music_ui.cpp` (`music_ui_initialize_hook`, `update_music_catalog`).

Offline the music screen shows "no playlist yet" and Back does nothing: the initializer sends two server requests
(playlists, songs) and the script callback is only invoked from the playlists response, which never comes.

## rs_music_manager_initialize — module 0x1e0ca10 (IDA 0x220ca10)

First 16 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec` (32 in `addr.h`).

Proof:
- The reflected parameter table of the script native at IDA 0xbe2c160 lists, in order, `PlaylistContextAll`,
  `PlaylistContextIsHiddenFromPlayer`, `PlaylistContextFeatured`, `PlaylistContextLiked`, `PlaylistContextDiscovered`,
  `PlaylistContextFavorites`, `SongContextAll`, `PlaylistHandleFavorites`, `Callback`: the 9 arguments of the PC hook.
  Its descriptor (IDA 0xc5bd690) points at the native thunk `rs_music_ui_initialize` (IDA 0x25c1cc0), which looks the
  services up (`rs_music_v1_script_lookup`) and tail-calls this function with (manager global, services, a3, args…).
- Stores, as ReSkate writes them: contexts at manager +0xf8 (all), +0x100, +0x108, +0x110/+0x118 (liked, discovered,
  passed as one 16-byte stack argument), +0x120 (favorites), +0x128 (songs); `*handle` at +0x1f8;
  `model_field(model(+0x80), favorites, 2)` at +0x130; `challenge_map_insert(&out, manager+0xa8, manager+8, &favorites)`;
  publishes `manager+8` (string) into favorites fields 0 and 3.
- Then sends the playlists request through `services[20]` vtable +0x10 (closure {manager, *callback}, invoker
  `rs_music_playlists_response`) and the songs request through `services[22]`.

SysV: rdi manager (global module 0xc62d790, vtable 0xb996378, constructor IDA 0x220c110), rsi services, edx a3, rcx all, r8 hidden, r9 featured, stack: {liked, discovered}, favorites,
songs, handle*, callback*.

Prologue displaced by the hook: `push rbp; mov rbp,rsp; push r15..r12; push rbx; sub rsp,0x298` (20 bytes, no RIP use).

## rs_music_publish_playlists — module 0x1e0e9a0 (IDA 0x220e9a0)

First 16 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 81 ec`.
(manager, shared_ptr<response>*). response+0 = vector of 16-byte shared pointers to playlist DTOs; a null response
pointer is accepted (the list at manager+0x198 = PC +0x198 is just cleared). Called by `rs_music_playlists_response`.

## rs_music_publish_songs — module 0x1e10fa0 (IDA 0x2210fa0)

First 16 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec`.
Same shape, list at manager+0x1c8. Called by `rs_music_songs_response` (IDA 0x2266180), which invokes no callback.

## Callback invocation (inlined, `rs_music_playlists_response` IDA 0x2263b37..0x2263c25)

delegate value D = closure+8 (the `*callback` given to the initializer); impl = [D];
if `[impl+0x40]` and `byte [impl+0x68] == 0`: `call [impl+0x40]`; else
`call [impl+0x30](&&ctx, &0, &0, ctx)` with ctx = `[impl+0x38]`. Same test as PC `complete_delegate`.
When `*callback & 1` the initializer copies 16 bytes to the heap first: not handled, the hook forwards.

## Catalog (step 2): registry and DTOs

Music asset registry: global module 0xc6a26b0 (IDA `qword_CAA26B0`), found through the " - " string (IDA 0xa5a4ee8)
used by `rs_music_asset_register` (IDA 0x36a8cb0) and unregister (IDA 0x36a9690). Lock as the game does: trylock of the
mutex at +0x20 (`scePthreadMutexTrylock(reg+0x20)`, then `++[reg+0x28]`), unlock `--[reg+0x28]`,
`scePthreadMutexUnlock(reg+0x20)` (decompiled register function, 0x36a8cb0). Song map: buckets +0x68, bucket count u32
+0x70, count u32 +0x74; node {u32 hash, +8 graph (&~4), +0x10 next}; hash = djb2-xor of "artist - title". graph+0x20
(&~4) = metadata, metadata +0x18 artist, +0x20 title (char*). Tags graph+0x28 (native array, &~4 each, tag +0x18
enumeration (+0x18 path), +0x20 selection (+0x18 name)): PC layout, not checked on PS4, logged for the first song.

Playlist DTO block (inline, IDA 0x31197f9), 0xf0 bytes: control vtable module 0xba443b0 (slots 0x2d1b760..), strong/weak
+8, heap at +0xe8, body +0x10 vtable module 0xbab0db8, name module 0xa1c7678 "dingo.data.common.music.v1.Playlist",
strings allocator at +0x28/+0x40/+0x48/+0x68/+0x70/+0x98/+0xc0, SSO flags 0x0f at +0x27/+0x97. Decoder = body vtable
slot 3 = module 0x3ab6130 (IDA 0x3eb6130, bytes `55 48 89 e5 41 57 41 56 41 55 41 54 53 48 83 ec 18 48 c7 47 70 00 00
00 00 48 8d 47 78 48 89 f3`).
Song DTO block (inline, IDA 0x3127419), 0xc0 bytes: control vtable module 0xba44ef0, heap +0xb8, body vtable module
0xbab0e00, name module 0xa1c76bd "dingo.data.common.music.v1.Song", decoder module 0x3ab6ed0 (IDA 0x3eb6ed0).
Wire (decoders read, same as PC `music_ui_wire`, unframed): playlist {1 id, 2 song ids, 3 = 1, 10 {10 name, 11
artwork, 12 0}}, song {1 "artist - title", 10 {10 artist, 11 title, 12 artwork}}.
Publish: `publish(manager, &{response, 0})`, response = {begin, end, cap} of 16-byte {body, control}; the game copies
them (ReSkate releases its own after).

Confidence: probable (à vérifier on console).

## Local file rows (registry song map)

Lookup native IDA 0x2951710 (`Name` -> `ReturnValue`): djb2-xor of the name, bucket `hash % [reg+0x70]` in
`[reg+0x68]`, chain on node +0x10 until 0, stops at the bucket array's end marker `buckets[count]` (EASTL hashtable);
returns node +8 `&~4`, taking a reference (+0x10) unless `byte [asset+0x15] & 0x20` (= u16 +0x14 flag 0x2000, ReSkate
`never_freed`). The insert is inlined in the batch register IDA 0x36a8cb0 (not callable for one asset), so OrbiSkate
links its own node at a bucket's head and increments the count +0x74, under the registry lock. The asset is ReSkate
`spotify_rows::ensure`'s copy (16 identity bytes before, 0x200 copied, metadata +0x18 artist / +0x20 title, graph
+0x20 metadata, +0x28 tags 0). Confidence: à vérifier (whether the screen's rows read this map is the test).

## rs_music_request_song — module 0x123a0a0 (IDA 0x163a0a0)

Reference: `addr::local_music::song_request_contract` (PC 0x14f8060), ReSkate `spotify_rows::request_hook`.
First 16 bytes: `55 48 89 e5 41 57 41 56 41 55 41 54 53 50 49 89` (32 in `addr.h`).

Proof: the script native with parameters `TargetMusicPlaylistAsset`, `MusicHandle`, `MusicAssets` (param table IDA
0xbcff560, descriptor IDA 0xc4c3348 → module 0x1221080 = IDA 0x1621080, same native hash 0x873b65f800030008 as the PC
descriptor next to PC 0x14155a0b0) calls this function once per asset, `(queue, asset & ~4)` — its only caller, as PC
0x14155a21c is PC request_song's only caller. Body as PC: check (IDA 0x16371a0), loop over the u32 list +0x58..+0x60
of indices into `[[queue+0x30]+0x60]`, 16-byte identity compare (flag `byte +0x15 & 1` = PC word +0x14 & 0x100), then
under the mutex +0x130 push_back of the index into the vector +0x78.
SysV: rdi queue, rsi asset. Prologue displaced by the hook: `push rbp; mov rbp,rsp; push r15..r12; push rbx; push rax`
(14 bytes, no RIP use). OrbiSkate: a local file's row plays through the local player, the game is not called.
Confidence: probable.
