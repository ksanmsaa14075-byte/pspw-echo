// SPDX-License-Identifier: GPL-3.0-or-later
// Shared by every OrbiSkate source file: system and SDK headers, the game version's addresses, shared macros
// and the functions each module exports.
#pragma once

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <Common.h>
#include <orbis/libkernel.h>

#include "features/profile/save_db.h"
#include "plugin/log.h"

#if defined(PS4_VERSION_125)
#include "build/ps4-1.25/addr.h"
#elif defined(PS4_VERSION_130)
#include "build/ps4-1.30/addr.h"
#else
#include "build/ps4-1.29/addr.h"
#endif

#define RS_LOG_DIR "/data/OrbiSkate"
#define RS_LOG_FILE RS_LOG_DIR "/orbiskate.log"
#define RS_CONFIG_FILE RS_LOG_DIR "/config.ini"
#define RS_MENU_FILE RS_LOG_DIR "/menu.ini"
#if defined(PS4_VERSION_130)
#define RS_LOCAL_CHALLENGES 0
#else
#define RS_LOCAL_CHALLENGES 1
#endif
// The game update this build targets, as written in the release manifest (`game=`): the update check refuses a build
// meant for another update instead of installing a plugin whose patches would all mismatch.
#if defined(PS4_VERSION_125)
#define RS_GAME_VER "1.25"
#elif defined(PS4_VERSION_130)
#define RS_GAME_VER "1.30"
#else
#define RS_GAME_VER "1.29"
#endif
#define RS_MENU_COUNTER_PERIOD_MS 10000u
#define RS_FAKE_NP_ACCOUNT_ID 0x52534b41u // "RSKA"
// FreeBSD open flags.
#define RS_O_WRONLY 0x0001
#define RS_O_APPEND 0x0008
#define RS_O_CREAT 0x0200
#define RS_O_TRUNC 0x0400

#include "core/config.h"
#include "core/crash.h"
#include "core/download.h"
#include "core/memory.h"
#include "core/patch.h"
#include "features/boot/boot.h"
#include "features/boot/engine_settings.h"
#include "features/boot/playgo.h"
#include "features/discord/discord.h"
#include "features/multiplayer/probe.h"
#include "features/overlay/overlay.h"
#include "features/multiplayer/pose_sync.h"
#include "features/online/chat.h"
#include "features/online/online.h"
#include "features/online/session_map.h"
#include "features/online/session_mods.h"
#include "features/profile/cosmetics.h"
#include "features/profile/entitlements.h"
#include "features/profile/hub.h"
#include "features/profile/loadouts.h"
#include "features/profile/native_settings.h"
#include "features/profile/gameplay_settings.h"
#include "features/profile/news.h"
#include "features/profile/objects.h"
#include "features/profile/onboarding.h"
#include "features/profile/play_events.h"
#include "features/profile/park_editor.h"
#include "features/profile/placements.h"
#include "features/profile/player_card.h"
#include "features/profile/readiness.h"
#include "features/profile/replay_drafts.h"
#include "features/profile/skater_slots.h"
#include "features/profile/starter_loadout.h"
#include "features/profile/user_values.h"
#include "features/profile/worn_items.h"
#include "features/progression/board_wear.h"
#include "features/progression/bus_stops.h"
#include "features/progression/challenges.h"
#include "features/progression/neighborhoods.h"
#include "features/progression/quests.h"
#include "features/progression/rip_score.h"
#include "features/progression/travel.h"
#include "features/progression/triggers.h"
#include "features/skater/first_person.h"
#include "features/skater/noclip.h"
#include "features/skater/no_bail.h"
#include "features/skater/physics_steps.h"
#include "features/skater/skater_api.h"
#include "features/skater/score_hud.h"
#include "features/skater/speed_hud.h"
#include "features/render/fps60.h"
#include "features/replay/export_trace.h"
#include "features/replay/key_smooth.h"
#include "features/world/fog.h"
#include "features/world/post_process.h"
#include "features/world/park_rotation.h"
#include "features/world/population.h"
#include "features/world/time_of_day.h"
#include "features/music/music.h"
#include "features/plugins/plugins.h"
#include "runtime/client_tick.h"
#include "runtime/diagnostics.h"
#include "runtime/expressions.h"
#include "runtime/level_requests.h"
#include "runtime/menu.h"
