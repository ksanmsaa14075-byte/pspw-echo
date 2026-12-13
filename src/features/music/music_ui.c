// SPDX-License-Identifier: GPL-3.0-or-later

#include "core/common.h"
#include "core/wire.h"
#include "core/download.h"
#include "features/music/music_catalog.h"

// music_ui=1: ReSkate Extension/Music/local_music_ui.cpp (music_ui_initialize_hook, update_music_catalog). Offline the
// music screen's initializer waits for two server answers that never come, and its script callback is only invoked from
// the playlists answer: the screen stays empty and Back does nothing. The hook does the initializer's local part (the
// contexts and the Favorites playlist, as the game writes them) without the requests, and the client tick then
// publishes the lists and invokes the callback as the playlists answer would. The lists are the game's own registered
// songs (ReSkate read_music_catalog): artist and title from each song's asset, playlists from its
// DGO_MUS_Playlist_FilterTags tags. notes/re/music_ui.md

typedef struct {
    uint64_t liked, discovered;
} ContextPair; // one 16-byte stack argument

typedef uint64_t (*init_fn)(uint64_t manager, uint64_t services, uint32_t a3, uint64_t all, uint64_t hidden,
                            uint64_t featured, ContextPair pair, uint64_t favorites, uint64_t songs,
                            const uint32_t *handle, const uint64_t *callback);
typedef void (*publish_list_fn)(uint64_t manager, const uint64_t *response); // shared_ptr {body, control}
typedef uint64_t (*model_field_fn)(uint64_t model, uint64_t handle, uint32_t index, uint32_t element, uint8_t);
typedef uint8_t (*model_publish_fn)(uint64_t model, uint64_t handle, uint64_t type, const void *data);
typedef void (*map_insert_fn)(uint64_t *result, uint64_t map, const char *const *key, const uint64_t *handle);

static Detour g_init_detour;
static volatile int g_init_hooked;
static volatile uint64_t g_pending_manager, g_pending_delegate;

static uint64_t q64(uint64_t a) { return *(const volatile uint64_t *)a; }

static int manager_ok(uint64_t manager) {
    return manager && readable(g_base + ADDR_MUSIC_MANAGER, 8, NULL, NULL) && q64(g_base + ADDR_MUSIC_MANAGER) == manager &&
           readable(manager, 0x200, NULL, NULL) && q64(manager) == g_base + ADDR_MUSIC_MANAGER_VTABLE && q64(manager + 0x80);
}

static uint64_t init_hook(uint64_t manager, uint64_t services, uint32_t a3, uint64_t all, uint64_t hidden,
                          uint64_t featured, ContextPair pair, uint64_t favorites, uint64_t songs, const uint32_t *handle,
                          const uint64_t *callback) {
    model_field_fn field = (model_field_fn)checked_function("model_field");
    model_publish_fn publish = (model_publish_fn)checked_site(&ADDR_CHALLENGE_SITES[1], "model_publish_value");
    map_insert_fn insert = (map_insert_fn)checked_site(&ADDR_CHALLENGE_SITES[2], "challenge_map_insert");
    // A heap-held callback (low bit) is copied by the game in a way not read here: the game's own path.
    if (!cfg_enabled("music_ui") || !field || !publish || !insert || !manager_ok(manager) || !all || !hidden ||
        !featured || !pair.liked || !pair.discovered || !favorites || !songs || !handle || !callback || !*callback ||
        (*callback & 1)) {
        rs_log("OrbiSkate: music_ui: initialize forwarded to the game");
        return ((init_fn)g_init_detour.StubPtr)(manager, services, a3, all, hidden, featured, pair, favorites, songs,
                                                 handle, callback);
    }
    // As the game's own initializer, up to its requests (rs_music_manager_initialize, IDA 0x220ca10).
    uint64_t contexts[7] = {all, hidden, featured, pair.liked, pair.discovered, favorites, songs}, model = q64(manager + 0x80);
    memcpy((void *)(manager + 0xf8), contexts, sizeof(contexts));
    *(volatile uint32_t *)(manager + 0x1f8) = *handle;
    *(volatile uint64_t *)(manager + 0x130) = field(model, favorites, 2, 0xffffffffu, 0);
    uint64_t result[4];
    insert(result, manager + 0xa8, (const char *const *)(manager + 8), &favorites);
    uint64_t id = field(model, favorites, 0, 0xffffffffu, 0), title = field(model, favorites, 3, 0xffffffffu, 0);
    if (id)
        publish(model, id, g_base + ADDR_STRING_TYPE, (const void *)(manager + 8));
    if (title)
        publish(model, title, g_base + ADDR_STRING_TYPE, (const void *)(manager + 8));
    g_pending_delegate = *callback;
    g_pending_manager = manager;
    rs_log("OrbiSkate: music_ui: initialize taken locally (manager 0x%lx), callback deferred to the client tick",
           (unsigned long)manager);
    return 0;
}

// The playlists answer's tail (rs_music_playlists_response, IDA 0x2263b37): [impl+0x40]() when set and [impl+0x68] is
// 0, else [impl+0x30](&&ctx, &0, &0, ctx) with ctx = [impl+0x38].
static void invoke_delegate(uint64_t value) {
    uint64_t impl = q64(value), direct = q64(impl + 0x40);
    if (direct && !*(const volatile uint8_t *)(impl + 0x68)) {
        ((void (*)(void))direct)();
        return;
    }
    uint64_t ctx = q64(impl + 0x38), a = 0, b = 0, *pctx = &ctx;
    ((void (*)(uint64_t **, uint64_t *, uint64_t *, uint64_t))q64(impl + 0x30))(&pctx, &a, &b, ctx);
}

#define RS_MOST_SONGS 2000
#define RS_MOST_PLAYLISTS 256
#define RS_MOST_PLACES 16384
#define RS_SONG_PLAYLISTS 16
#define RS_MUSIC_ART RS_ASSETS_URL "/music/" // covers mirrored from the game's CDN by pc/catalog/music.py
// A cover is a file under RS_MUSIC_ART, or a whole link (a mod's vfs: cover, notes/re/music_covers.md).
#define RS_ART_PREFIX(art) (strchr((art), ':') ? "" : RS_MUSIC_ART)
#define RS_TEXT 256
#define RS_LOCAL_PLAYLIST "OrbiSkate"
#define RS_WAIT_TICKS 600 // the registry is waited for this many ticks, then the lists are published empty

typedef struct {
    char id[RS_TEXT * 2 + 4], artist[RS_TEXT], title[RS_TEXT];
    const char *art; // RS_MUSIC_CACHE_SONGS file, a mod's cover link, or 0
    uint16_t playlists[RS_SONG_PLAYLISTS];
    uint8_t playlist_count;
    int16_t track; // the local player's file index + 1, 0 for a game song
} Song;

typedef struct {
    char id[RS_TEXT];
    const char *name, *art; // display name and cover (RS_MUSIC_CACHE_PLAYLISTS file or a mod's link), or 0
    const char *const *order; // a mod playlist's songs in the mod's order (mod_music_playlists), or 0: sorted
    int order_count;
} Playlist;

typedef struct {
    Song *songs;
    Playlist *playlists;
    int song_count, playlist_count, places, skipped;
} Catalog;

static uint32_t djb2(const char *s) {
    uint32_t h = 5381;
    while (*s)
        h = h * 33 ^ (uint8_t)*s++;
    return h;
}

// Printable text of at most `cap - 1` bytes, 0 if unreadable, empty or too long.
static int text(uint64_t p, char *out, size_t cap) {
    for (size_t i = 0; p && i < cap; i++) {
        if (!readable(p + i, 1, NULL, NULL))
            return 0;
        uint8_t c = *(const volatile uint8_t *)(p + i);
        out[i] = (char)c;
        if (!c)
            return i > 0;
        if (c < 32 || c == 127)
            return 0;
    }
    return 0;
}

static uint64_t ptr(uint64_t a) { return readable(a, 8, NULL, NULL) ? q64(a) & ~4ull : 0; }

static uint64_t g_template_graph; // a registered song's asset, copied for the local files' rows
#define RS_MOST_ROWS 256           // music.c RS_MUSIC_MAX
static uint64_t g_row_graph[RS_MOST_ROWS]; // each local file's row asset, by file index (game thread only)

// The registry's lock as the game takes it (rs_music_asset_register IDA 0x36a8cb0): trylock of the mutex at +0x20,
// then its depth +0x28.
static uint64_t lock_registry(void) {
    uint64_t reg = readable(g_base + ADDR_MUSIC_REGISTRY, 8, NULL, NULL) ? q64(g_base + ADDR_MUSIC_REGISTRY) : 0;
    if (!reg || reg == ~0ull || !readable(reg, 0x78, NULL, NULL) || scePthreadMutexTrylock((OrbisPthreadMutex *)(reg + 0x20)))
        return 0;
    ++*(volatile uint32_t *)(reg + 0x28);
    return reg;
}

static void unlock_registry(uint64_t reg) {
    --*(volatile uint32_t *)(reg + 0x28);
    scePthreadMutexUnlock((OrbisPthreadMutex *)(reg + 0x20));
}

// A song's playlists: its tags whose enumeration is the playlist filter (PC layout, logged once for the first song).
static void song_playlists(Catalog *c, Song *song, uint64_t graph, int diagnose) {
    uint64_t tags = ptr(graph + 0x28);
    uint32_t count = tags && readable(tags - 4, 4, NULL, NULL) ? (uint32_t)stall_u32(tags - 4) & 0x7fffffff : 0;
    if (count > 128 || (count && !readable(tags, count * 8, NULL, NULL)))
        count = 0;
    if (diagnose)
        rs_log("OrbiSkate: music_ui: first song '%s': tags 0x%lx, %u tag(s)", song->id, (unsigned long)tags, count);
    for (uint32_t i = 0; i < count; i++) {
        uint64_t tag = ptr(tags + i * 8), enumeration = tag ? ptr(tag + 0x18) : 0, selection = tag ? ptr(tag + 0x20) : 0;
        char path[RS_TEXT] = "", name[RS_TEXT] = "";
        int has_path = enumeration && text(q64(enumeration + 0x18), path, sizeof(path));
        int has_name = selection && readable(selection + 0x18, 8, NULL, NULL) && text(q64(selection + 0x18), name, sizeof(name));
        if (diagnose)
            rs_log("OrbiSkate: music_ui:   tag %u: '%s' = '%s'", i, has_path ? path : "?", has_name ? name : "?");
        if (!has_path || !has_name || strcasecmp(path, "Audio/Music/Playlist/DGO_MUS_Playlist_FilterTags") ||
            !strcmp(name, "Invalid") || !strcmp(name, "ChallengeMusic_Test"))
            continue;
        int p = 0;
        while (p < c->playlist_count && strcmp(c->playlists[p].id, name))
            p++;
        if (p == c->playlist_count) {
            if (p == RS_MOST_PLAYLISTS)
                continue;
            strcpy(c->playlists[c->playlist_count++].id, name);
        }
        int seen = 0;
        for (int k = 0; k < song->playlist_count; k++)
            seen |= song->playlists[k] == p;
        if (!seen && song->playlist_count < RS_SONG_PLAYLISTS && c->places < RS_MOST_PLACES) {
            song->playlists[song->playlist_count++] = (uint16_t)p;
            c->places++;
        }
    }
}

// The music asset registry's song map (rs_music_asset_register IDA 0x36a8cb0): buckets +0x68, bucket count +0x70,
// count +0x74, nodes {u32 hash, +8 graph, +0x10 next}, keyed by djb2("artist - title"). Read under its lock (+0x20
// mutex, +0x28 depth). 1: read, 0: not ready yet (try again), -1: unreadable.
static int read_catalog(Catalog *c) {
    uint64_t reg = lock_registry();
    if (!reg)
        return 0;
    uint64_t buckets = q64(reg + 0x68);
    uint32_t bucket_count = *(const volatile uint32_t *)(reg + 0x70), count = *(const volatile uint32_t *)(reg + 0x74);
    int result = count ? 1 : 0, visited = 0;
    if (!buckets || !bucket_count || bucket_count > 16384 || count > 8192 ||
        !readable(buckets, (bucket_count + 1) * 8ull, NULL, NULL))
        result = count ? -1 : 0;
    uint64_t sentinel = result > 0 ? q64(buckets + bucket_count * 8ull) : 0;
    for (uint32_t b = 0; result > 0 && b < bucket_count; b++) {
        for (uint64_t node = q64(buckets + b * 8ull); node && node != sentinel; node = q64(node + 0x10)) {
            if (++visited > (int)count || !readable(node, 0x18, NULL, NULL)) {
                result = -1;
                break;
            }
            uint32_t hash = *(const volatile uint32_t *)node;
            uint64_t graph = q64(node + 8) & ~4ull, metadata = graph ? ptr(graph + 0x20) : 0;
            Song *song = &c->songs[c->song_count];
            memset(song, 0, sizeof(*song));
            if (c->song_count == RS_MOST_SONGS || !metadata || !readable(metadata + 0x18, 0x10, NULL, NULL) ||
                !text(q64(metadata + 0x18), song->artist, RS_TEXT) || !text(q64(metadata + 0x20), song->title, RS_TEXT)) {
                c->skipped++;
                continue;
            }
            snprintf(song->id, sizeof(song->id), "%s - %s", song->artist, song->title);
            if (djb2(song->id) != hash) { // not this registration's name: left out, as ReSkate does
                c->skipped++;
                continue;
            }
            song_playlists(c, song, graph, c->song_count == 0);
            if (!g_template_graph && readable(graph - 0x10, 0x210, NULL, NULL) && readable(metadata - 0x10, 0x210, NULL, NULL))
                g_template_graph = graph;
            c->song_count++;
        }
    }
    if (result > 0 && visited != (int)count)
        result = -1;
    unlock_registry(reg);
    return result;
}

// A local file's row, as ReSkate spotify_rows::ensure: a copy of a registered song's asset and metadata (16 random
// identity bytes before each, never freed: flag 0x2000 of u16 +0x14, which the lookup reads as +0x15 & 0x20), with its
// own artist and title and no tags, put in the registry's song map so the screen's lookup (IDA 0x2951710, djb2 of
// "artist - title") finds it. The game's insert is inlined in its batch register (IDA 0x36a8cb0), so the node is
// linked here: EASTL hashtable, nodes {u32 hash, +8 asset, +0x10 next}, bucket chains end with 0, count u32 +0x74.
// ponytail: never freed (a few hundred bytes a file, once per game); a rehash relinks nodes without freeing them.
static int register_row(uint64_t reg, const Song *song) {
    enum { header = 0x10, copied = 0x200 };
    uint64_t buckets = q64(reg + 0x68), graph = g_template_graph, metadata = graph ? ptr(graph + 0x20) : 0;
    uint32_t bucket_count = *(const volatile uint32_t *)(reg + 0x70), hash = djb2(song->id);
    if (!metadata || !buckets || !bucket_count || bucket_count > 16384)
        return 0;
    uint64_t *bucket = (uint64_t *)(buckets + (hash % bucket_count) * 8ull);
    for (uint64_t node = *bucket; node; node = q64(node + 0x10))
        if (*(const volatile uint32_t *)node == hash)
            return 1; // already there (the screen opened again)
    if (song->track < 1 || song->track > RS_MOST_ROWS)
        return 0;
    uint8_t *g = malloc(header + copied), *m = malloc(header + copied);
    uint64_t *node = malloc(0x18);
    char *artist = strdup(song->artist), *title = strdup(song->title);
    if (!g || !m || !node || !artist || !title)
        return 0;
    memcpy(g + header, (const void *)graph, copied);
    memcpy(m + header, (const void *)metadata, copied);
    for (int i = 0; i < header; i++) {
        g[i] = (uint8_t)rand();
        m[i] = (uint8_t)rand();
    }
    *(uint16_t *)(g + header + 0x14) |= 0x2000;
    *(uint16_t *)(m + header + 0x14) |= 0x2000;
    *(uint64_t *)(m + header + 0x18) = (uint64_t)artist;
    *(uint64_t *)(m + header + 0x20) = (uint64_t)title;
    *(uint64_t *)(g + header + 0x20) = (uint64_t)(m + header);
    *(uint64_t *)(g + header + 0x28) = 0;
    node[0] = hash;
    node[1] = (uint64_t)(g + header);
    node[2] = *bucket;
    *bucket = (uint64_t)node;
    ++*(volatile uint32_t *)(reg + 0x74);
    g_row_graph[song->track - 1] = node[1];
    return 1;
}

// The local player's files (RS_MUSIC_DIR) as songs of their own playlist: "Artist - Title" names split, others under
// the playlist's name. Picking one is caught by request_hook.
static void add_local_tracks(Catalog *c) {
    int added = 0;
    for (int i = 0; i < music_track_count() && c->song_count < RS_MOST_SONGS && c->places < RS_MOST_PLACES; i++) {
        const char *name = music_track_name(i), *dash = strstr(name, " - ");
        Song *song = &c->songs[c->song_count];
        memset(song, 0, sizeof(*song));
        if (dash && dash > name && dash[3]) {
            snprintf(song->artist, RS_TEXT, "%.*s", (int)(dash - name), name);
            snprintf(song->title, RS_TEXT, "%s", dash + 3);
        } else {
            snprintf(song->artist, RS_TEXT, "%s", RS_LOCAL_PLAYLIST);
            snprintf(song->title, RS_TEXT, "%s", name);
        }
        snprintf(song->id, sizeof(song->id), "%s - %s", song->artist, song->title);
        int taken = 0;
        for (int k = 0; k < c->song_count && !taken; k++)
            taken = !strcmp(c->songs[k].id, song->id);
        if (taken || !song->title[0])
            continue;
        song->playlists[song->playlist_count++] = 0;
        song->track = (int16_t)(i + 1);
        c->places++;
        c->song_count++;
        added++;
    }
    if (!added) { // a playlist with no song is not one the screen takes
        memmove(&c->playlists[0], &c->playlists[1], (size_t)(c->playlist_count - 1) * sizeof(Playlist));
        c->playlist_count--;
        for (int i = 0; i < c->song_count; i++)
            for (int k = 0; k < c->songs[i].playlist_count; k++)
                c->songs[i].playlists[k]--;
    }
    int rows = 0;
    uint64_t reg = added ? lock_registry() : 0;
    for (int i = 0; reg && i < c->song_count; i++)
        if (c->songs[i].playlist_count && c->songs[i].playlists[0] == 0 && !strcmp(c->playlists[0].id, RS_LOCAL_PLAYLIST))
            rows += register_row(reg, &c->songs[i]);
    if (reg)
        unlock_registry(reg);
    rs_log("OrbiSkate: music_ui: %d local track(s) in the '%s' playlist, %d registered as rows (template 0x%lx%s)", added,
           RS_LOCAL_PLAYLIST, rows, (unsigned long)g_template_graph, added && !reg ? ", registry busy" : "");
}

// ReSkate read_music_catalog's merge: the content cache's playlists (the licensed stations, and display names and covers
// of the tag playlists), intersected with the registered songs, and each song's cover.
static void add_cache_catalog(Catalog *c) {
    int songs_with_art = 0, matched = 0, unmatched = 0;
    for (int i = 0; i < c->song_count; i++)
        for (size_t k = 0; k < sizeof(RS_MUSIC_CACHE_SONGS) / sizeof(RS_MUSIC_CACHE_SONGS[0]); k++)
            if (!strcmp(c->songs[i].id, RS_MUSIC_CACHE_SONGS[k].id)) {
                c->songs[i].art = RS_MUSIC_CACHE_SONGS[k].art;
                songs_with_art++;
                break;
            }
    for (size_t k = 0; k < sizeof(RS_MUSIC_CACHE_PLAYLISTS) / sizeof(RS_MUSIC_CACHE_PLAYLISTS[0]); k++) {
        const MusicCachePlaylist *cache = &RS_MUSIC_CACHE_PLAYLISTS[k];
        int p = 0;
        while (p < c->playlist_count && strcmp(c->playlists[p].id, cache->id))
            p++;
        for (const char *const *track = cache->tracks; *track; track++) {
            Song *song = 0;
            for (int i = 0; i < c->song_count && !song; i++)
                song = strcmp(c->songs[i].id, *track) ? 0 : &c->songs[i];
            if (!song) {
                unmatched++;
                continue;
            }
            matched++;
            if (p == c->playlist_count) { // created with its first registered song
                if (p == RS_MOST_PLAYLISTS || strlen(cache->id) >= RS_TEXT)
                    break;
                snprintf(c->playlists[c->playlist_count++].id, RS_TEXT, "%s", cache->id);
            }
            int seen = 0;
            for (int n = 0; n < song->playlist_count; n++)
                seen |= song->playlists[n] == p;
            if (!seen && song->playlist_count < RS_SONG_PLAYLISTS && c->places < RS_MOST_PLACES) {
                song->playlists[song->playlist_count++] = (uint16_t)p;
                c->places++;
            }
        }
        if (p < c->playlist_count) {
            c->playlists[p].name = cache->name;
            c->playlists[p].art = cache->art[0] ? cache->art : 0;
        }
    }
    rs_log("OrbiSkate: music_ui: content cache: %d song cover(s), %d station track(s) matched, %d not registered",
           songs_with_art, matched, unmatched);
}

// ReSkate read_music_catalog's mod playlists (reskate-music.json, mod_music.cpp): each a name and the ids of songs the
// mod adds, intersected with the registered songs. A playlist with none is not created.
static void add_mod_catalog(Catalog *c) {
    const ModMusicPlaylist *lists;
    int n = mod_music_playlists(&lists), matched = 0, unmatched = 0, made = 0;
    for (int k = 0; k < n; k++) {
        int p = 0;
        while (p < c->playlist_count && strcmp(c->playlists[p].id, lists[k].id))
            p++;
        for (int s = 0; s < lists[k].song_count; s++) {
            Song *song = 0;
            for (int i = 0; i < c->song_count && !song; i++)
                song = strcmp(c->songs[i].id, lists[k].songs[s]) ? 0 : &c->songs[i];
            if (!song) {
                unmatched++;
                continue;
            }
            matched++;
            if (!song->art && lists[k].song_art[s]) // the content cache's cover first, as ReSkate
                song->art = lists[k].song_art[s];
            if (p == c->playlist_count) {
                if (p == RS_MOST_PLAYLISTS || strlen(lists[k].id) >= RS_TEXT)
                    break;
                snprintf(c->playlists[c->playlist_count++].id, RS_TEXT, "%s", lists[k].id);
                made++;
            }
            int seen = 0;
            for (int m = 0; m < song->playlist_count; m++)
                seen |= song->playlists[m] == p;
            if (!seen && song->playlist_count < RS_SONG_PLAYLISTS && c->places < RS_MOST_PLACES) {
                song->playlists[song->playlist_count++] = (uint16_t)p;
                c->places++;
            }
        }
        if (p < c->playlist_count) {
            c->playlists[p].name = lists[k].name;
            if (lists[k].art)
                c->playlists[p].art = lists[k].art;
            c->playlists[p].order = lists[k].songs;
            c->playlists[p].order_count = lists[k].song_count;
        }
    }
    if (n)
        rs_log("OrbiSkate: music_ui: mods: %d playlist(s) declared, %d shown; %d song(s) matched, %d not registered", n,
               made, matched, unmatched);
}

static int in_playlist(const Song *song, int p) {
    for (int k = 0; k < song->playlist_count; k++)
        if (song->playlists[k] == p)
            return 1;
    return 0;
}

static int song_order(const void *a, const void *b) { return strcmp(((const Song *)a)->id, ((const Song *)b)->id); }

// The message blocks the game builds inline (playlist IDA 0x31197f9, song 0x3127419): control block, body, context
// {allocator, allocator, 0}, then decoded with the body's own decoder (vtable slot 3).
static int make_dto(int is_playlist, const uint8_t *wire, size_t len, Shared *out) {
    typedef void *(*alloc_fn)(uint64_t *, uint64_t, uint32_t);
    typedef uint8_t (*decode_fn)(uint64_t, uint64_t *);
    const size_t size = is_playlist ? 0xf0 : 0xc0;
    uint64_t heap = 0, strings = stall_u64(g_base + ADDR_STRING_ALLOCATOR);
    uint8_t *b = ((alloc_fn)stall_u64(g_base + ADDR_GAME_ALLOC_DEFAULT))(&heap, size, 0);
    if (!b)
        return 0;
    memset(b, 0, size);
#define Q(o) (*(uint64_t *)(b + (o)))
    Q(0) = g_base + (is_playlist ? ADDR_MUSIC_PLAYLIST_CONTROL_VTABLE : ADDR_MUSIC_SONG_CONTROL_VTABLE);
    Q(8) = 0x100000001ull; // strong 1, weak 1
    Q(size - 8) = heap;
    Q(0x10) = g_base + (is_playlist ? ADDR_MUSIC_PLAYLIST_VTABLE : ADDR_MUSIC_SONG_VTABLE);
    b[0x27] = 0x0f;
    Q(0x28) = strings;
    Q(0x38) = g_base + (is_playlist ? ADDR_MUSIC_PLAYLIST_NAME : ADDR_MUSIC_SONG_NAME);
    Q(0x40) = strings;
    Q(0x48) = strings;
    Q(0x68) = strings; // context {allocator, allocator, 0}
    Q(0x70) = strings;
    b[0x97] = 0x0f;
    Q(0x98) = strings;
    if (is_playlist)
        Q(0xc0) = strings;
#undef Q
    uint64_t body = (uint64_t)(b + 0x10), reader[4] = {(uint64_t)wire, len, 0, 0};
    decode_fn decode = (decode_fn)stall_u64(stall_u64(body) + 0x18);
    out->body = body;
    out->control = (uint64_t)b;
    return decode == (decode_fn)(g_base + (is_playlist ? ADDR_MUSIC_PLAYLIST_DECODE : ADDR_MUSIC_SONG_DECODE)) &&
           decode(body, reader) && reader[2] == len;
}

// ReSkate music_ui_wire: playlist {1 id, 2 song ids, 3 = 1, 10 {10 name, 11 cover, 12 0}}, song {1 id, 10 {10 artist,
// 11 title, 12 cover}}.
static size_t playlist_wire(Buf *out, const Catalog *c, int p) {
    const Playlist *playlist = &c->playlists[p];
    char url[RS_TEXT];
    uint8_t pres_data[RS_TEXT * 2 + 16];
    Buf pres = {pres_data, 0, sizeof(pres_data), 1};
    wire_string(&pres, 10, playlist->name ? playlist->name : playlist->id);
    if (playlist->art && snprintf(url, sizeof(url), "%s%s", RS_ART_PREFIX(playlist->art), playlist->art) < (int)sizeof(url))
        wire_string(&pres, 11, url);
    wire_number(&pres, 12, 0);
    wire_string(out, 1, c->playlists[p].id);
    // A mod's playlist keeps its authored order (ReSkate), each member once; the others are in song order.
    for (int s = 0; s < playlist->order_count; s++) {
        int again = 0;
        for (int e = 0; e < s && !again; e++)
            again = !strcmp(playlist->order[e], playlist->order[s]);
        for (int i = 0; !again && i < c->song_count; i++)
            if (!strcmp(c->songs[i].id, playlist->order[s]) && in_playlist(&c->songs[i], p)) {
                wire_string(out, 2, c->songs[i].id);
                break;
            }
    }
    for (int i = 0; !playlist->order && i < c->song_count; i++) // sorted songs: sorted members
        if (in_playlist(&c->songs[i], p))
            wire_string(out, 2, c->songs[i].id);
    wire_number(out, 3, 1);
    wire_bytes(out, 10, pres.p, pres.len);
    return pres.ok && out->ok ? out->len : 0;
}

static size_t song_wire(Buf *out, const Song *song) {
    char url[RS_TEXT];
    uint8_t pres_data[RS_TEXT * 3 + 16];
    Buf pres = {pres_data, 0, sizeof(pres_data), 1};
    wire_string(&pres, 10, song->artist);
    wire_string(&pres, 11, song->title);
    if (song->art && snprintf(url, sizeof(url), "%s%s", RS_ART_PREFIX(song->art), song->art) < (int)sizeof(url))
        wire_string(&pres, 12, url);
    wire_string(out, 1, song->id);
    wire_bytes(out, 10, pres.p, pres.len);
    return pres.ok && out->ok ? out->len : 0;
}

// Builds every DTO; the publish functions copy the shared pointers, ours are released after.
static int publish_catalog(uint64_t manager, const Catalog *c, publish_list_fn songs, publish_list_fn playlists) {
    size_t total = (size_t)c->song_count + (size_t)c->playlist_count, built = 0, wire_cap = 512 * 1024;
    Shared *items = calloc(total ? total : 1, sizeof(Shared));
    uint8_t *wire = malloc(wire_cap);
    int ok = items && wire;
    // Published in screen order: the local files' playlist, the mods' (before the game's, as ReSkate), then the rest.
    for (int rank = 0; rank < 3; rank++)
    for (int p = 0; ok && p < c->playlist_count; p++) {
        const char *id = c->playlists[p].id;
        if ((p == 0 && !strcmp(id, RS_LOCAL_PLAYLIST) ? 0 : !strncmp(id, "mod:", 4) ? 1 : 2) != rank)
            continue;
        Buf b = {wire, 0, wire_cap, 1};
        size_t len = playlist_wire(&b, c, p);
        ok = len && make_dto(1, wire, len, &items[built++]);
        if (!ok)
            rs_log("OrbiSkate: music_ui: playlist '%s' not built (wire %zu byte(s))", c->playlists[p].id, len);
    }
    for (int i = 0; ok && i < c->song_count; i++, built++) {
        Buf b = {wire, 0, wire_cap, 1};
        size_t len = song_wire(&b, &c->songs[i]);
        ok = len && make_dto(0, wire, len, &items[built]);
        if (!ok)
            rs_log("OrbiSkate: music_ui: song '%s' not built (wire %zu byte(s))", c->songs[i].id, len);
    }
    if (ok) { // playlists then songs, as ReSkate
        Shared *end_p = items + c->playlist_count, *end_s = items + total;
        uint64_t list_p[3] = {(uint64_t)items, (uint64_t)end_p, (uint64_t)end_p};
        uint64_t list_s[3] = {(uint64_t)end_p, (uint64_t)end_s, (uint64_t)end_s};
        uint64_t answer_p[2] = {(uint64_t)list_p, 0}, answer_s[2] = {(uint64_t)list_s, 0};
        playlists(manager, answer_p);
        songs(manager, answer_s);
    }
    for (size_t i = 0; items && i < total; i++)
        release(&items[i]);
    free(items);
    free(wire);
    return ok;
}

static int g_wait_ticks;

void music_ui_tick(void) {
    uint64_t manager = g_pending_manager, delegate = g_pending_delegate;
    if (!manager)
        return;
    if (!manager_ok(manager) || !readable(delegate, 8, NULL, NULL) || !readable(q64(delegate), 0x70, NULL, NULL)) {
        g_pending_manager = 0;
        rs_log("OrbiSkate: music_ui: the music screen went away before its callback, nothing invoked");
        return;
    }
    publish_list_fn songs = (publish_list_fn)checked_function("music_publish_songs");
    publish_list_fn playlists = (publish_list_fn)checked_function("music_publish_playlists");
    Catalog c = {calloc(RS_MOST_SONGS, sizeof(Song)), calloc(RS_MOST_PLAYLISTS, sizeof(Playlist)), 0, 0, 0, 0};
    if (c.playlists)
        strcpy(c.playlists[c.playlist_count++].id, RS_LOCAL_PLAYLIST); // first, so first on the screen
    int read = c.songs && c.playlists ? read_catalog(&c) : -1;
    if (read > 0 && music_enabled() && !music_scanned())
        read = 0; // the local files are listed too: their folder first
    if (!read && ++g_wait_ticks < RS_WAIT_TICKS) {
        free(c.songs);
        free(c.playlists);
        return; // registry not there or busy: next tick
    }
    g_pending_manager = 0;
    g_wait_ticks = 0;
    int published = 0;
    if (read > 0 && songs && playlists) {
        add_cache_catalog(&c);
        add_mod_catalog(&c);
        add_local_tracks(&c);
        qsort(c.songs, (size_t)c.song_count, sizeof(Song), song_order);
        published = publish_catalog(manager, &c, songs, playlists);
        rs_log("OrbiSkate: music_ui: catalog %s: %d song(s) (%d left out), %d playlist(s), %d place(s); manager counts "
               "+0x1b8 %u, +0x1e8 %u",
               published ? "published" : "NOT built", c.song_count, c.skipped, c.playlist_count, c.places,
               *(const volatile uint32_t *)(manager + 0x1b8), *(const volatile uint32_t *)(manager + 0x1e8));
    } else
        rs_log("OrbiSkate: music_ui: song registry %s, lists left empty", read < 0 ? "unreadable" : "not ready");
    if (!published && songs && playlists) {
        const uint64_t none[2] = {0, 0}; // no answer body: the game's lists are cleared
        songs(manager, none);
        playlists(manager, none);
    }
    free(c.songs);
    free(c.playlists);
    invoke_delegate(delegate);
    rs_log("OrbiSkate: music_ui: callback invoked");
}

// The game asked to play a picked song (rs_music_request_song, IDA 0x163a0a0, ReSkate spotify_rows request_hook): a row
// of ours plays its file through the local player. The game is not asked: its queue would play the template's sound
// (the row is a copy of it) or nothing.
static Detour g_request_detour;
static volatile int g_request_hooked;
typedef void (*request_fn)(uint64_t queue, uint64_t asset);
static void request_hook(uint64_t queue, uint64_t asset) {
    uint64_t graph = asset & ~4ull;
    for (int i = 0; graph && i < RS_MOST_ROWS; i++)
        if (g_row_graph[i] == graph) {
            rs_log("OrbiSkate: music_ui: row '%s' picked, played by the local player", music_track_name(i));
            music_play(i);
            return;
        }
    ((request_fn)g_request_detour.StubPtr)(queue, asset);
}

void hook_music_ui(void) {
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; sub rsp,0x298  (20 bytes, no RIP use)
    static const uint8_t displaced[20] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55,
                                          0x41, 0x54, 0x53, 0x48, 0x81, 0xec, 0x98, 0x02, 0x00, 0x00};
    if (!checked_function("music_publish_songs") || !checked_function("music_publish_playlists")) {
        rs_log("OrbiSkate: music_ui: publish functions MISMATCH, nothing hooked");
        return;
    }
    install_logging_hook("music_ui", "music_manager_initialize", &g_init_detour, (void *)init_hook, displaced,
                         sizeof(displaced), &g_init_hooked);
    // push rbp; mov rbp,rsp; push r15; push r14; push r13; push r12; push rbx; push rax  (14 bytes, no RIP use)
    static const uint8_t request_displaced[14] = {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41,
                                                  0x56, 0x41, 0x55, 0x41, 0x54, 0x53, 0x50};
    install_logging_hook("music_ui", "music_request_song", &g_request_detour, (void *)request_hook, request_displaced,
                         sizeof(request_displaced), &g_request_hooked);
}
