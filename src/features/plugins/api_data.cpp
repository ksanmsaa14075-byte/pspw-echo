// SPDX-License-Identifier: GPL-3.0-or-later
// The plugin API that needs no game: reskate.json, hash, storage, package (plugin_api.cpp) and files
// (plugin_api_throwdowns.cpp, plugin_api_files.cpp). JSON goes through RapidJSON: ReSkate's Engine/Core/Json wraps it
// with <ranges>, which the OpenOrbis libc++ (11) does not have.
// A plugin's storage and data folder live under RS_PLUGIN_DATA/<id>/ (storage.json, data/), as ReSkate keeps them in
// mods/plugin_data/<id>; "<folder>:<path>" (a folder beside the game, files.folders) has no PS4 counterpart.
#include "features/plugins/host.h"
extern "C" {
#include "core/sha256.h"
}
#include "features/mods/live.h"
#include "modmerge/vfs/io.h"
#include "modmerge/vfs/variants.h"
#include "rapidjson/prettywriter.h"
#include "rapidjson/stringbuffer.h"
#include "rapidjson/writer.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <optional>
#include <stdexcept>

namespace fs = std::filesystem;
using rapidjson::Value;
using Allocator = rapidjson::Document::AllocatorType;

namespace plug {
namespace {
constexpr std::size_t kKey = 128, kListing = 1000, kStorageBytes = 1u << 20, kPackageFileBytes = 16u << 20;
constexpr std::size_t kHashBytes = 64u << 20, kJsonBytes = 16u << 20;
// ponytail: ReSkate allows 512 MB a file and 50000 files a folder; one 64 MB cap here (the plugin heap is 32 MB), a
// file count when a plugin fills /data.
constexpr std::size_t kFileBytes = 64u << 20;
constexpr int kFileCallsPerSecond = 2000;

// --- Lua <-> JSON (plugin_api.cpp to_json / push_json_value) ----------------------------------------------------------
struct Budget {
    std::size_t values = 1u << 20, bytes = 16u << 20;
    void spend(std::size_t count, std::size_t size) {
        if (count > values || size > bytes) throw std::runtime_error("the value is too large to turn into JSON");
        values -= count;
        bytes -= size;
    }
};

// Whole numbers stay integers ("3", not "3.0"), as ReSkate's Json keeps them.
Value number(double value) {
    if (value == std::floor(value) && std::fabs(value) <= 9007199254740992.0) return Value(static_cast<std::int64_t>(value));
    return Value(value);
}

Value to_json(lua_State *L, int index, int depth, Budget &budget, Allocator &a) {
    if (depth > 32) throw std::runtime_error("tables nested deeper than 32 cannot be turned into JSON");
    index = lua_absindex(L, index);
    budget.spend(1, 0);
    switch (lua_type(L, index)) {
    case LUA_TNIL: return Value();
    case LUA_TBOOLEAN: return Value(lua_toboolean(L, index) != 0);
    case LUA_TNUMBER: {
        const double value = lua_tonumber(L, index);
        if (!std::isfinite(value)) throw std::runtime_error("JSON has no NaN or infinity");
        return number(value);
    }
    case LUA_TSTRING: {
        std::size_t length = 0;
        const char *text = lua_tolstring(L, index, &length);
        budget.spend(0, length);
        return Value(text, static_cast<rapidjson::SizeType>(length), a);
    }
    case LUA_TVECTOR: { // a position: [x, y, z]
        const float *v = lua_tovector(L, index);
        if (!std::isfinite(v[0]) || !std::isfinite(v[1]) || !std::isfinite(v[2])) throw std::runtime_error("JSON has no NaN or infinity");
        budget.spend(3, 0);
        Value result(rapidjson::kArrayType);
        for (int i = 0; i < 3; ++i) result.PushBack(Value(static_cast<double>(v[i])), a);
        return result;
    }
    case LUA_TTABLE: {
        luaL_checkstack(L, 4, "tables nested too deep");
        const int length = lua_objlen(L, index);
        bool list = length > 0;
        int count = 0;
        lua_pushnil(L);
        while (lua_next(L, index)) {
            ++count;
            if (lua_type(L, -2) != LUA_TNUMBER) list = false;
            else {
                const double key = lua_tonumber(L, -2);
                if (key != std::floor(key) || key < 1 || key > length) list = false;
            }
            lua_pop(L, 1);
        }
        if (list && count == length) {
            Value result(rapidjson::kArrayType);
            for (int i = 1; i <= length; ++i) {
                lua_rawgeti(L, index, i);
                result.PushBack(to_json(L, -1, depth + 1, budget, a), a);
                lua_pop(L, 1);
            }
            return result;
        }
        Value result(rapidjson::kObjectType);
        lua_pushnil(L);
        while (lua_next(L, index)) {
            if (lua_type(L, -2) != LUA_TSTRING)
                throw std::runtime_error("only a list (keys 1 to n) or a table with string keys can be turned into JSON");
            std::size_t size = 0;
            const char *key = lua_tolstring(L, -2, &size);
            budget.spend(0, size);
            Value name(key, static_cast<rapidjson::SizeType>(size), a);
            result.AddMember(std::move(name), to_json(L, -1, depth + 1, budget, a), a);
            lua_pop(L, 1);
        }
        return result;
    }
    default: throw std::runtime_error(std::string("a ") + lua_typename(L, lua_type(L, index)) + " cannot be turned into JSON");
    }
}

void push_json_value(lua_State *L, const Value &value, int depth) {
    luaL_checkstack(L, 4, "JSON nested too deep");
    if (depth > 64) throw std::runtime_error("JSON nested too deep");
    if (value.IsNull()) lua_pushnil(L);
    else if (value.IsBool()) lua_pushboolean(L, value.GetBool());
    else if (value.IsNumber()) lua_pushnumber(L, value.GetDouble());
    else if (value.IsString()) lua_pushlstring(L, value.GetString(), value.GetStringLength());
    else if (value.IsArray()) {
        lua_createtable(L, static_cast<int>(value.Size()), 0);
        int index = 0;
        for (const auto &item : value.GetArray()) {
            push_json_value(L, item, depth + 1);
            lua_rawseti(L, -2, ++index);
        }
    } else {
        lua_createtable(L, 0, static_cast<int>(value.MemberCount()));
        for (const auto &member : value.GetObject()) {
            lua_pushlstring(L, member.name.GetString(), member.name.GetStringLength());
            push_json_value(L, member.value, depth + 1);
            lua_rawset(L, -3);
        }
    }
}

std::string dump(const Value &value, bool pretty = false) {
    rapidjson::StringBuffer out;
    if (pretty) {
        rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(out);
        writer.SetIndent(' ', 2);
        value.Accept(writer);
    } else {
        rapidjson::Writer<rapidjson::StringBuffer> writer(out);
        value.Accept(writer);
    }
    return {out.GetString(), out.GetSize()};
}

// Iterative: a file nested a million deep cannot exhaust the stack (push_json_value stops at 64).
void parse(rapidjson::Document &d, std::string_view text) {
    if (text.size() > kJsonBytes) throw std::runtime_error("the JSON is larger than 16 MB");
    d.Parse<rapidjson::kParseIterativeFlag>(text.data(), text.size());
    if (d.HasParseError()) throw std::runtime_error("not valid JSON (at byte " + std::to_string(d.GetErrorOffset()) + ")");
}

void push_texts(lua_State *L, const std::vector<std::string> &texts) {
    lua_createtable(L, static_cast<int>(texts.size()), 0);
    for (std::size_t i = 0; i < texts.size(); ++i) {
        lua_pushlstring(L, texts[i].data(), texts[i].size());
        lua_rawseti(L, -2, static_cast<int>(i + 1));
    }
}

// A file's bytes, at most `most`; nullopt when there is none. Throws for one that is larger or cannot be read.
std::optional<std::string> read_file(const std::string &path, std::size_t most) {
    std::error_code ec;
    if (!fs::is_regular_file(path, ec)) return std::nullopt;
    const auto size = fs::file_size(path, ec);
    if (ec) throw std::runtime_error("cannot be read");
    if (size > most) throw std::runtime_error("is larger than " + std::to_string(most >> 20) + " MB");
    return read_text(path, most);
}

int api_encode(lua_State *L) {
    luaL_checkany(L, 1);
    rapidjson::Document d;
    const auto text = dump(lua_to_json(L, 1, d.GetAllocator()), lua_toboolean(L, 2));
    lua_pushlstring(L, text.data(), text.size());
    return 1;
}

int api_decode(lua_State *L) {
    std::size_t length = 0;
    const char *text = luaL_checklstring(L, 1, &length);
    rapidjson::Document d;
    parse(d, {text, length});
    push_json(L, d);
    return 1;
}

// --- hash (plugin_api_files.cpp): of bytes the plugin holds, no permission -------------------------------------------
std::string_view bytes_of(lua_State *L, int index, const char *what) {
    std::size_t length = 0;
    const char *text = luaL_checklstring(L, index, &length);
    if (length > kHashBytes) luaL_error(L, "%s takes at most 64 MB", what);
    return {text, length};
}

std::string sha256_hex(std::string_view bytes) {
    RsSha256 c;
    uint8_t digest[32];
    char hex[65];
    rs_sha256_init(&c);
    rs_sha256_update(&c, bytes.data(), bytes.size());
    rs_sha256_final(&c, digest);
    rs_sha256_hex(digest, hex);
    return {hex, 64};
}

int api_sha256(lua_State *L) {
    const auto hex = sha256_hex(bytes_of(L, 1, "reskate.hash.sha256"));
    lua_pushlstring(L, hex.data(), hex.size());
    return 1;
}

// miniz's mz_crc32: the zlib CRC-32 (reflected 0xEDB88320).
int api_crc32(lua_State *L) {
    std::uint32_t crc = 0xffffffffu;
    for (const unsigned char byte : bytes_of(L, 1, "reskate.hash.crc32")) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    lua_pushnumber(L, static_cast<double>(crc ^ 0xffffffffu));
    return 1;
}

// --- storage (plugin_api.cpp, plugin_vm.cpp): one JSON object a plugin, saved every 2 s while it changed ---------------
std::string storage_file(const Plugin &p) { return RS_PLUGIN_DATA "/" + p.id + "/storage.json"; }

rapidjson::Document &storage_of(lua_State *L, const char *what) {
    auto &p = permitted(L, "storage", what);
    if (!p.storage_loaded) {
        p.storage_loaded = true;
        p.storage.SetObject();
        const auto file = storage_file(p);
        try {
            if (const auto text = read_file(file, kStorageBytes * 2)) {
                rapidjson::Document stored;
                parse(stored, *text);
                if (!stored.IsObject()) throw std::runtime_error("it does not hold an object");
                p.storage.Swap(stored);
            }
        } catch (const std::exception &e) {
            std::error_code ec;
            fs::rename(file, file + ".bad", ec); // kept aside, not overwritten by the next save
            say(p, "warn: ", std::string("its storage could not be read and was set aside: ") + e.what());
        }
    }
    return p.storage;
}

std::string key_of(lua_State *L, int index) {
    std::size_t length = 0;
    const char *key = luaL_checklstring(L, index, &length);
    if (length == 0 || length > kKey) luaL_error(L, "a storage key must be 1 to %d characters", static_cast<int>(kKey));
    return {key, length};
}

Value::MemberIterator find(rapidjson::Document &storage, const std::string &key) {
    return storage.FindMember(Value(rapidjson::StringRef(key.data(), key.size())));
}

int api_storage_get(lua_State *L) {
    auto &storage = storage_of(L, "reskate.storage");
    const auto it = find(storage, key_of(L, 1));
    if (it != storage.MemberEnd()) push_json(L, it->value);
    else lua_pushnil(L);
    return 1;
}

// Sets a key (null removes it) and checks the whole store against the quota; the value it had comes back on failure.
// Members keep their order, so storage.json lists keys as they were first set.
void store(lua_State *L, const std::string &key, Value value) {
    auto &p = plugin_of(L);
    auto &a = p.storage.GetAllocator();
    Value previous;
    auto it = find(p.storage, key);
    const bool had = it != p.storage.MemberEnd();
    if (had) previous.CopyFrom(it->value, a);
    if (value.IsNull()) {
        if (had) p.storage.EraseMember(it);
    } else if (had) it->value = std::move(value);
    else p.storage.AddMember(Value(key.data(), static_cast<rapidjson::SizeType>(key.size()), a), std::move(value), a);
    if (const auto size = dump(p.storage).size(); size > kStorageBytes) {
        it = find(p.storage, key);
        if (had && it != p.storage.MemberEnd()) it->value = std::move(previous);
        else if (had) p.storage.AddMember(Value(key.data(), static_cast<rapidjson::SizeType>(key.size()), a), std::move(previous), a);
        else if (it != p.storage.MemberEnd()) p.storage.EraseMember(it);
        luaL_error(L, "storage is full: that would make it %d KB, and a plugin has %d KB", static_cast<int>(size >> 10),
                   static_cast<int>(kStorageBytes >> 10));
    }
    p.storage_dirty = true;
    // RapidJSON's pool never frees what a set replaced: copied into a fresh one once it holds 8 times the quota.
    if (a.Size() > 8 * kStorageBytes) {
        rapidjson::Document fresh;
        fresh.CopyFrom(p.storage, fresh.GetAllocator());
        p.storage.Swap(fresh);
    }
}

int api_storage_set(lua_State *L) {
    auto &storage = storage_of(L, "reskate.storage");
    store(L, key_of(L, 1), lua_to_json(L, 2, storage.GetAllocator()));
    return 0;
}

int api_storage_add(lua_State *L) {
    auto &storage = storage_of(L, "reskate.storage");
    const auto key = key_of(L, 1);
    const double by = luaL_optnumber(L, 2, 1);
    if (!std::isfinite(by)) luaL_argerror(L, 2, "must be a finite number");
    double value = 0;
    if (const auto it = find(storage, key); it != storage.MemberEnd()) {
        if (!it->value.IsNumber()) luaL_error(L, "storage key \"%s\" does not hold a number", key.c_str());
        value = it->value.GetDouble();
    }
    value += by;
    store(L, key, number(value));
    lua_pushnumber(L, value);
    return 1;
}

int api_storage_keys(lua_State *L) {
    auto &storage = storage_of(L, "reskate.storage");
    lua_createtable(L, static_cast<int>(storage.MemberCount()), 0);
    int index = 0;
    for (const auto &member : storage.GetObject()) {
        lua_pushlstring(L, member.name.GetString(), member.name.GetStringLength());
        lua_rawseti(L, -2, ++index);
    }
    return 1;
}

// --- package (plugin_api.cpp): the plugin's own mod folder, read only, no permission ---------------------------------
std::string package_path(lua_State *L, Plugin &p, const char *path, bool folder) {
    if (folder && !*path) return p.directory;
    const auto relative = safe_relative_path(path);
    if (relative.empty()) luaL_error(L, "\"%s\" is not a path inside the plugin's package (use / between folders, no ..)", path);
    return p.directory + "/" + relative;
}

std::optional<std::string> package_text(lua_State *L, Plugin &p) {
    const char *name = luaL_checkstring(L, 1);
    try {
        return read_file(package_path(L, p, name, false), kPackageFileBytes);
    } catch (const std::runtime_error &e) {
        luaL_error(L, "%s %s", name, e.what());
    }
}

int api_package_read(lua_State *L) {
    const auto text = package_text(L, plugin_of(L));
    if (text) lua_pushlstring(L, text->data(), text->size());
    else lua_pushnil(L);
    return 1;
}

int api_package_read_json(lua_State *L) {
    const auto text = package_text(L, plugin_of(L));
    if (!text) {
        lua_pushnil(L);
        return 1;
    }
    rapidjson::Document d;
    parse(d, *text);
    push_json(L, d);
    return 1;
}

// Names in a folder, folders ending in "/", sorted; at most kListing. `skip_tmp`: a write going on is left out.
std::vector<std::string> names_in(lua_State *L, const std::string &folder, bool skip_tmp) {
    std::vector<std::string> names;
    std::error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec)) {
        auto name = it->path().filename().string();
        if (!std::all_of(name.begin(), name.end(), [](unsigned char c) { return c >= 0x20 && c < 0x7f; })) continue;
        if (skip_tmp && name.ends_with(".tmp")) continue;
        std::error_code status;
        if (it->is_directory(status)) name += '/';
        names.push_back(std::move(name));
        if (names.size() > kListing) luaL_error(L, "the folder holds more than %d entries", static_cast<int>(kListing));
    }
    std::sort(names.begin(), names.end());
    return names;
}

int api_package_list(lua_State *L) {
    auto &p = plugin_of(L);
    push_texts(L, names_in(L, package_path(L, p, luaL_optstring(L, 1, ""), true), false));
    return 1;
}

// variants(): the variants the plugin's own mod holds (its reskate-plugin.json "variants", modmerge/vfs/variants.h):
// {list = {...}, chosen = name or nil, in_play = name or nil}, its "order" first; nil when it declares none.
// ponytail: the folder is read on every call (ReSkate keeps it 2 s), cache it if a plugin asks every frame.
int api_package_variants(lua_State *L) {
    auto &p = plugin_of(L);
    const auto declared = mm::vfs::declared_variants(p.directory);
    if (!declared) {
        lua_pushnil(L);
        return 1;
    }
    std::vector<std::string> names;
    for (auto &v : mm::vfs::variants_inside(p.directory, *declared)) names.push_back(std::move(v.first));
    lua_createtable(L, 0, 3);
    push_texts(L, names);
    lua_setfield(L, -2, "list");
    for (const auto &[field, value] : {std::pair{"chosen", mm::vfs::chosen_variant(p.id)}, {"in_play", mm::vfs::variant_in_play(p.id)}})
        if (!value.empty()) {
            lua_pushlstring(L, value.data(), value.size());
            lua_setfield(L, -2, field);
        }
    return 1;
}

// choose(name[, {now = false}]): that variant of the plugin's own mod in the game: kept as the choice, the mods merged
// again and the level loaded again with it. With now = false it is only kept, for the game's next launch. true, or
// false and why not.
int api_package_choose(lua_State *L) {
    auto &p = plugin_of(L);
    need(L, p, "variants", "reskate.package.choose");
    const auto name = lower(luaL_checkstring(L, 1));
    bool now = true;
    if (!lua_isnoneornil(L, 2)) {
        luaL_checktype(L, 2, LUA_TTABLE);
        lua_getfield(L, 2, "now");
        if (!lua_isnil(L, -1)) now = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
    }
    const auto declared = mm::vfs::declared_variants(p.directory);
    if (!declared) return result(L, "its mod declares no variants");
    const auto inside = mm::vfs::variants_inside(p.directory, *declared);
    if (std::none_of(inside.begin(), inside.end(), [&](const auto &v) { return v.first == name; }))
        return result(L, "its mod has no variant " + name);
    if (now && mods_busy()) return result(L, "the mods are being applied");
    if (!mm::vfs::save_variant(p.id, name)) return result(L, "the choice could not be saved");
    if (now && name != mm::vfs::variant_in_play(p.id)) mods_request_apply(true);
    return result(L, "");
}

// --- files: the plugin's own data folder (files permission, 2000 calls a second) -------------------------------------
Plugin &files_call(lua_State *L, const char *what) {
    auto &p = permitted(L, "files", what);
    const double now = now_ms();
    if (now - p.files_second >= 1000) {
        p.files_second = now;
        p.file_calls = 0;
    }
    if (++p.file_calls > kFileCallsPerSecond) luaL_error(L, "more than %d file calls in a second", kFileCallsPerSecond);
    return p;
}

std::string data_root(const Plugin &p) { return RS_PLUGIN_DATA "/" + p.id + "/data"; }

// plugin_api.cpp data_path: a path inside the data folder (empty: the folder itself, when `folder`).
std::string data_path(lua_State *L, int index, bool folder) {
    if (folder && lua_isnoneornil(L, index)) return data_root(plugin_of(L));
    std::size_t length = 0;
    const char *text = luaL_checklstring(L, index, &length);
    if (length > 200) luaL_argerror(L, index, "a data path is at most 200 characters");
    std::string path(text, length);
    if (path.find(':') != std::string::npos)
        luaL_error(L, "a path in a folder beside the game (\"<folder>:<path>\") is not in OrbiSkate (PS4)");
    while (folder && path.ends_with('/')) path.pop_back();
    if (folder && path.empty()) return data_root(plugin_of(L));
    if (safe_relative_path(path).empty()) luaL_argerror(L, index, "a path inside the plugin's data folder (no .., / between folders)");
    return data_root(plugin_of(L)) + "/" + path;
}

int api_files_list(lua_State *L) {
    files_call(L, "reskate.files.list");
    const auto folder = data_path(L, 1, true);
    std::error_code ec;
    if (!fs::exists(folder, ec)) {
        if (lua_isnoneornil(L, 1)) push_texts(L, {});
        else return failed(L, "not found");
        return 1;
    }
    if (!fs::is_directory(folder, ec)) return failed(L, "not a folder");
    push_texts(L, names_in(L, folder, true));
    return 1;
}

int api_files_read(lua_State *L) {
    files_call(L, "reskate.files.read");
    try {
        const auto text = read_file(data_path(L, 1, false), kFileBytes);
        if (!text) return failed(L, "not found");
        lua_pushlstring(L, text->data(), text->size());
        return 1;
    } catch (const std::runtime_error &e) {
        return failed(L, std::string("the file ") + e.what());
    }
}

// Written aside, then renamed over the old one: a write cut short never leaves half a file.
std::string write_whole(const std::string &file, std::string_view text) {
    std::error_code ec;
    if (fs::is_directory(file, ec)) return "a folder is there";
    fs::create_directories(fs::path(file).parent_path(), ec);
    if (ec) return "the folder cannot be made";
    const auto temporary = file + ".tmp";
    try {
        mm::write_file(temporary, {reinterpret_cast<const std::byte *>(text.data()), text.size()});
    } catch (const std::exception &) {
        fs::remove(temporary, ec);
        return "the file cannot be written";
    }
    fs::rename(temporary, file, ec);
    if (ec) {
        fs::remove(temporary, ec);
        return "the file cannot be written";
    }
    return {};
}

int api_files_write(lua_State *L) {
    files_call(L, "reskate.files.write");
    const auto path = data_path(L, 1, false);
    std::size_t length = 0;
    const char *text = luaL_checklstring(L, 2, &length);
    if (length > kFileBytes) return result(L, "a file is at most 64 MB");
    return result(L, write_whole(path, {text, length}));
}

int api_files_remove(lua_State *L) {
    files_call(L, "reskate.files.remove");
    const auto path = data_path(L, 1, false);
    std::error_code ec;
    if (!fs::exists(path, ec)) return result(L, "not found");
    if (fs::is_directory(path, ec) && !fs::is_empty(path, ec)) return result(L, "the folder is not empty");
    return result(L, fs::remove(path, ec) ? "" : "it cannot be removed");
}

int api_files_info(lua_State *L) {
    files_call(L, "reskate.files.info");
    const auto path = data_path(L, 1, false);
    std::error_code ec;
    const auto status = fs::status(path, ec);
    if (ec || !fs::exists(status)) return failed(L, "not found");
    const bool folder = fs::is_directory(status);
    const auto time = fs::last_write_time(path, ec);
    lua_createtable(L, 0, 3);
    lua_pushnumber(L, folder ? 0 : static_cast<double>(fs::file_size(path, ec)));
    lua_setfield(L, -2, "size");
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(time.time_since_epoch()).count();
    lua_pushnumber(L, ec ? 0 : static_cast<double>(seconds)); // ponytail: the file clock's epoch, 1970 on libc++
    lua_setfield(L, -2, "modified");
    lua_pushboolean(L, folder);
    lua_setfield(L, -2, "folder");
    return 1;
}

int api_files_move(lua_State *L) {
    files_call(L, "reskate.files.move");
    const auto from = data_path(L, 1, false), to = data_path(L, 2, false);
    std::error_code ec;
    if (!fs::exists(from, ec)) return result(L, "not found");
    if (fs::is_directory(to, ec)) return result(L, "a folder is there");
    fs::create_directories(fs::path(to).parent_path(), ec);
    fs::rename(from, to, ec);
    return result(L, ec ? "it cannot be moved" : "");
}

int api_files_copy(lua_State *L) {
    files_call(L, "reskate.files.copy");
    const auto from = data_path(L, 1, false), to = data_path(L, 2, false);
    try {
        const auto text = read_file(from, kFileBytes);
        if (!text) return result(L, "not found");
        return result(L, write_whole(to, *text));
    } catch (const std::runtime_error &e) {
        return result(L, std::string("the file ") + e.what());
    }
}

int api_files_hash(lua_State *L) {
    files_call(L, "reskate.files.hash");
    char hex[65];
    if (!rs_sha256_file(data_path(L, 1, false).c_str(), hex, nullptr)) return failed(L, "not found");
    lua_pushlstring(L, hex, 64);
    return 1;
}
} // namespace

Value lua_to_json(lua_State *L, int index, Allocator &a) {
    Budget budget;
    return to_json(L, index, 0, budget, a);
}

void push_json(lua_State *L, const Value &value) { push_json_value(L, value, 0); }

void save_storage(Plugin &p) {
    if (!p.storage_dirty) return;
    p.storage_dirty = false;
    if (const auto why = write_whole(storage_file(p), dump(p.storage)); !why.empty())
        say(p, "warn: ", "its storage could not be saved: " + why);
}

void install_data(lua_State *L) {
    add_functions(L, "json", {{"encode", api_encode}, {"decode", api_decode}});
    add_functions(L, "hash", {{"sha256", api_sha256}, {"crc32", api_crc32}});
    add_functions(L, "storage", {{"get", api_storage_get}, {"set", api_storage_set}, {"add", api_storage_add}, {"keys", api_storage_keys}});
    add_functions(L, "package", {{"read", api_package_read}, {"read_json", api_package_read_json}, {"list", api_package_list},
                                 {"variants", api_package_variants}, {"choose", api_package_choose}});
    add_functions(L, "files", {{"list", api_files_list}, {"read", api_files_read}, {"write", api_files_write}, {"remove", api_files_remove},
                               {"info", api_files_info}, {"move", api_files_move}, {"copy", api_files_copy}, {"hash", api_files_hash}});
}
} // namespace plug
