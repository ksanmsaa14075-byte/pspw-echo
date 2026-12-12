// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Local music player (ADDONS > MUSIC): Ogg Vorbis and 16-bit PCM WAV files from RS_MUSIC_DIR, played by a plugin thread on
// its own system audio port (sceAudioOut), next to the game's own music. Config key `music` (on by default).
// Every call is from the menu; no game function is called.

#ifdef __cplusplus
extern "C" {
#endif

// Native MUSIQUE screen filled offline (music_ui.c, config key `music_ui`).
void hook_music_ui(void);
void music_ui_tick(void); // client tick: the deferred script callback

// Route C: drive the game's JsEx client from the game thread (service_probe.c, key music_service_probe, off). Call every
// client tick; it fires once a few seconds in. See notes/re/music_spotify_ps4_app.md §4.
void music_jsex_tick(void);

#define RS_MUSIC_DIR "/data/OrbiSkate/music"

// Music mods (mod_music.cpp): the playlists the enabled mods declare in reskate-music.json, read once on the first call
// (game thread). `songs` are "artist - title" ids in the mod's order. The strings live as long as the plugin.
// Covers are "vfs:/sony_data/..." image links (notes/re/music_covers.md), 0 when the mod gives none.
typedef struct {
    const char *id, *name; // id "mod:<mod folder>:<name>"
    const char *art;
    const char *const *songs;
    const char *const *song_art; // song_art[i]: songs[i]'s cover, or 0
    int song_count;
} ModMusicPlaylist;
int mod_music_playlists(const ModMusicPlaylist **out);

int music_enabled(void);
void music_set_enabled(int on); // saved; off stops the playback
int music_track_count(void);
int music_scanned(void); // the folder was read once (starts the player thread)
const char *music_track_name(int index); // file name without its extension
int music_current(void);                 // the track playing or paused, -1 for none
int music_paused(void);
void music_play(int index);
void music_next(void);
void music_previous(void); // the start of the track after 3 s, else the track before
void music_pause_toggle(void);
void music_stop(void);
void music_rescan(void);
int music_volume(void); // percent 0..100, saved as music_volume
void music_volume_set(int pct);
int music_shuffle(void);
void music_shuffle_set(int on);
void music_position(int *seconds, int *length); // length 0 when unknown
const char *music_status(void);

#ifdef __cplusplus
}
#endif
