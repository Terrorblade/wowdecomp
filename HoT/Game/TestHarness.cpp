#include "HoT/Game/TestHarness.h"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <memory>
#include <iterator>
#include "Engine/Source/BlizzardCore/SFile2-Core.h"
#include "Engine/Source/FrameScript/FrameScript.h"
#include "Engine/Source/Model2/M2Model.h"
#include "Engine/Source/Os/TimeManager.h"
#include "Engine/Source/Scrn/Scrn.h"
#include "Engine/Source/lua-5.1/src/lauxlib.h"
#include "Engine/Source/lua-5.1/src/lua.h"
#include "HoT/Core/Modules.h"
#include "HoT/Editor/Resources.h"
#include "HoT/Net/Opcodes.h"
#include "WoW/Source/WowSvcs/WowSvcsClient/ClientServices.h"
#include "Engine/Source/Base/CDataStore.h"
#include "HoT/Lua/Script.h"
#include "WoW/Source/DB/DBClient/DBClient.h"
#include "WoW/Source/DB/Rec/SpellRec.h"
#include "WoW/Source/Glue/CGlueMgr.h"
#include "WoW/Source/Object/ObjectClient/GameObject_C.h"
#include "WoW/Source/Object/ObjectClient/Player_C.h"
#include "WoW/Source/Object/ObjectClient/Unit_C.h"
#include "WoW/Source/ObjectMgrClient/ObjectMgrClient.h"
#include "WoW/Source/UIUtil/Camera.h"
#include "WoW/Source/Ui/GameUI.h"
#include "WoW/Source/WorldClient/World.h"

namespace HoT::TestHarness {

namespace fs = std::filesystem;

static fs::path s_dir;
static std::string s_output;
static uint32_t s_lastStatus = 0;

// Written to a temporary name and renamed, so a reader never sees half a file
static void WriteFile(const char* name, const std::string& text) {
    fs::path target = s_dir / name;
    fs::path temp = s_dir / (std::string(name) + ".tmp");
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        out << text;
    }
    std::error_code ec;
    fs::rename(temp, target, ec);
    if (ec) {
        fs::remove(target, ec);
        fs::rename(temp, target, ec);
    }
}

static void PushGuid(lua_State* L, const WOWGUID& guid) {
    char text[24];
    snprintf(text, sizeof(text), "0x%016llX", static_cast<unsigned long long>(guid.m_guid));
    lua_pushstring(L, text);
}

static void SetNumber(lua_State* L, const char* key, double value) {
    lua_pushnumber(L, value);
    lua_setfield(L, -2, key);
}

static void SetString(lua_State* L, const char* key, const char* value) {
    lua_pushstring(L, value ? value : "");
    lua_setfield(L, -2, key);
}

// HarnessWrite(...): appends its arguments, tab separated, as one line of the running command's result
static int32_t Script_Write(lua_State* L) {
    int32_t count = lua_gettop(L);
    for (int32_t i = 1; i <= count; i++) {
        lua_getglobal(L, "tostring");
        lua_pushvalue(L, i);
        lua_call(L, 1, 1);
        size_t length = 0;
        const char* text = lua_tolstring(L, -1, &length);
        if (i > 1) {
            s_output.push_back('\t');
        }
        s_output.append(text ? text : "", text ? length : 0);
        lua_pop(L, 1);
    }
    s_output.push_back('\n');
    return 0;
}

struct EnumState {
    lua_State* L;
    C3Vector center;
    float radius;
    OBJECT_TYPE mask;
    int32_t count;
};

static bool InRange(const EnumState& state, const C3Vector& position) {
    float dx = position.x - state.center.x, dy = position.y - state.center.y, dz = position.z - state.center.z;
    return state.radius <= 0.0f || dx * dx + dy * dy + dz * dz <= state.radius * state.radius;
}

// The animation playing on a model's root bone, -1 while it is still loading (reading it then would block)
static int32_t RootAnimation(CM2Model* model) {
    if (!model || !(model->m_fFlags & 1)) {
        return -1;
    }

    return static_cast<int32_t>(model->GetBoneSequenceId(0xFFFFFFFF));
}

static int32_t CollectUnit(WOWGUID guid, void* param) {
    EnumState& state = *static_cast<EnumState*>(param);
    CGUnit_C* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(guid, TYPE_UNIT, __FILE__, __LINE__));
    if (!unit) {
        return 1;
    }

    C3Vector position = unit->GetPosition();
    if (!InRange(state, position)) {
        return 1;
    }

    lua_State* L = state.L;
    lua_newtable(L);
    PushGuid(L, guid);
    lua_setfield(L, -2, "guid");
    SetNumber(L, "entry", unit->m_obj->m_entryID);
    SetNumber(L, "player", (unit->m_obj->m_type & TYPE_PLAYER) ? 1 : 0);
    SetString(L, "name", unit->GetObjectName());
    SetNumber(L, "x", position.x);
    SetNumber(L, "y", position.y);
    SetNumber(L, "z", position.z);
    SetNumber(L, "o", unit->GetFacing());
    SetNumber(L, "health", unit->m_unit->m_unitFieldHealth);
    SetNumber(L, "maxHealth", unit->m_unit->m_unitFieldMaxhealth);
    SetNumber(L, "level", unit->m_unit->m_unitFieldLevel);
    SetNumber(L, "faction", unit->m_unit->m_unitFieldFactiontemplate);
    SetNumber(L, "flags", unit->m_unit->m_unitFieldFlags);
    SetNumber(L, "flags2", unit->m_unit->m_unitFieldFlags2);
    SetNumber(L, "display", unit->m_unit->m_unitFieldDisplayid);
    SetNumber(L, "nativeDisplay", unit->m_unit->m_unitFieldNativedisplayid);
    SetNumber(L, "mountDisplay", unit->m_unit->m_unitFieldMountdisplayid);
    SetNumber(L, "moveFlags", unit->m_movement ? unit->m_movement->m_flags : 0);
    SetNumber(L, "anim", RootAnimation(unit->m_worldModel));
    SetNumber(L, "mountAnim", RootAnimation(unit->m_mountModel));
    lua_rawseti(L, -2, ++state.count);
    return 1;
}

static int32_t CollectGameObject(WOWGUID guid, void* param) {
    EnumState& state = *static_cast<EnumState*>(param);
    CGGameObject_C* object = static_cast<CGGameObject_C*>(ClntObjMgrObjectPtr(guid, TYPE_GAMEOBJECT, __FILE__, __LINE__));
    if (!object) {
        return 1;
    }

    C3Vector position = object->GetPosition();
    if (!InRange(state, position)) {
        return 1;
    }

    lua_State* L = state.L;
    lua_newtable(L);
    PushGuid(L, guid);
    lua_setfield(L, -2, "guid");
    SetNumber(L, "entry", object->m_obj->m_entryID);
    SetString(L, "name", object->GetObjectName());
    SetNumber(L, "x", position.x);
    SetNumber(L, "y", position.y);
    SetNumber(L, "z", position.z);
    SetNumber(L, "o", object->GetFacing());
    SetNumber(L, "display", object->m_gameObject->m_displayID);
    SetNumber(L, "flags", object->m_gameObject->m_flags);
    SetNumber(L, "state", object->m_gameObject->m_state);
    SetNumber(L, "type", object->m_gameObject->m_typeID);
    lua_rawseti(L, -2, ++state.count);
    return 1;
}

// Centre of a search: the given x, y, z, or the player
static bool SearchCenter(lua_State* L, int32_t first, C3Vector& center) {
    if (lua_isnumber(L, first) && lua_isnumber(L, first + 1) && lua_isnumber(L, first + 2)) {
        center = C3Vector(static_cast<float>(lua_tonumber(L, first)), static_cast<float>(lua_tonumber(L, first + 1)), static_cast<float>(lua_tonumber(L, first + 2)));
        return true;
    }

    CGPlayer_C* player = ClntObjMgrGetActivePlayerObj();
    if (!player) {
        return false;
    }

    center = player->GetPosition();
    return true;
}

// HarnessUnits([radius[, x, y, z]]): every loaded unit within radius (0 = all), as a list of tables
static int32_t Script_Units(lua_State* L) {
    EnumState state = { L, C3Vector(), static_cast<float>(luaL_optnumber(L, 1, 0)), TYPE_UNIT, 0 };
    lua_newtable(L);
    if (!SearchCenter(L, 2, state.center) && state.radius > 0.0f) {
        return 1;
    }

    ClntObjMgrEnumVisibleObjects(CollectUnit, &state);
    return 1;
}

// HarnessGameObjects([radius[, x, y, z]]): every loaded game object within radius (0 = all)
static int32_t Script_GameObjects(lua_State* L) {
    EnumState state = { L, C3Vector(), static_cast<float>(luaL_optnumber(L, 1, 0)), TYPE_GAMEOBJECT, 0 };
    lua_newtable(L);
    if (!SearchCenter(L, 2, state.center) && state.radius > 0.0f) {
        return 1;
    }

    ClntObjMgrEnumVisibleObjects(CollectGameObject, &state);
    return 1;
}

// HarnessRay(x1, y1, z1, x2, y2, z2[, "collision" | "render" | "object"]): the first hit along the segment, as x, y, z, or nil.
// "collision" is what units walk and collide on, "render" is what the eye sees (terrain included in both), "object" only
// game objects, to tell a spawned object from the map around it.
static int32_t Script_Ray(lua_State* L) {
    C3Vector start(static_cast<float>(luaL_checknumber(L, 1)), static_cast<float>(luaL_checknumber(L, 2)), static_cast<float>(luaL_checknumber(L, 3)));
    C3Vector end(static_cast<float>(luaL_checknumber(L, 4)), static_cast<float>(luaL_checknumber(L, 5)), static_cast<float>(luaL_checknumber(L, 6)));
    const char* mode = luaL_optstring(L, 7, "collision");
    uint32_t flags = WORLD_QUERY_COLLISION_MASK;
    if (strcmp(mode, "render") == 0) {
        flags = WORLD_QUERY_RENDER_MASK | WORLD_QUERY_TERRAIN;
    } else if (strcmp(mode, "object") == 0) {
        flags = WORLD_QUERY_OBJECT_MASK | WORLD_QUERY_ENTITY_MASK;  // game objects only, no WMO or terrain
    }

    C3Vector hit;
    float distance = 1.0f;
    if (!World::Intersect(start, end, &hit, &distance, flags, nullptr)) {
        return 0;
    }

    lua_pushnumber(L, hit.x);
    lua_pushnumber(L, hit.y);
    lua_pushnumber(L, hit.z);
    return 3;
}

// HarnessUse(guid): right-click an object by its "0x..." guid, as clicking it in the world does (game objects included)
static int32_t Script_Use(lua_State* L) {
    WOWGUID guid;
    guid.m_guid = strtoull(luaL_checkstring(L, 1), nullptr, 16);
    bool found = ClntObjMgrObjectPtr(guid, TYPE_OBJECT, __FILE__, __LINE__) != nullptr;
    if (found) {
        CGGameUI::OnSpriteRightClick(guid);
    }
    lua_pushboolean(L, found);
    return 1;
}

// HarnessFileExists(path): true when the client's file system (archives and streamed data) has the file.
// HarnessPacket(opcode, format, ...): the client handles a message as if the server sent it. i int32, f float, s string
static int32_t Script_Packet(lua_State* L) {
    uint32_t opcode = static_cast<uint32_t>(lua_tonumber(L, 1));
    const char* format = lua_tostring(L, 2);
    ClientConnection* connection = ClientServices::Connection();

    if (!format || !connection || opcode >= Net::NUM_HANDLER_SLOTS || !connection->m_handlers[opcode]) {
        lua_pushboolean(L, 0);
        return 1;
    }

    CDataStore msg;

    for (int32_t i = 0; format[i]; i++) {
        if (format[i] == 's') {
            const char* text = lua_tostring(L, 3 + i);
            msg.PutString(text ? text : "");
        } else if (format[i] == 'f') {
            msg.Put(static_cast<float>(lua_tonumber(L, 3 + i)));
        } else {
            msg.Put(static_cast<uint32_t>(static_cast<int32_t>(lua_tonumber(L, 3 + i))));
        }
    }

    msg.Finalize();
    connection->m_handlers[opcode](connection->m_handlerParams[opcode], static_cast<NETMESSAGE>(opcode), static_cast<uint32_t>(OsGetAsyncTimeMs()), &msg);
    lua_pushboolean(L, 1);
    return 1;
}

static int32_t Script_FileExists(lua_State* L) {
    const char* path = luaL_checkstring(L, 1);
    lua_pushboolean(L, SFile::FileExistsEx(path, 0) ? 1 : 0);
    return 1;
}

// HarnessFileHash(path): size and FNV-1a hash of the file as the client reads it, or nil.
static int32_t Script_FileHash(lua_State* L) {
    const char* path = luaL_checkstring(L, 1);
    void* data = nullptr;
    uint32_t size = 0;
    if (!SFile::LoadFile(path, &data, &size, 0, nullptr) || !data) {
        return 0;
    }
    uint32_t hash = 2166136261u;
    const uint8_t* bytes = static_cast<const uint8_t*>(data);
    for (uint32_t i = 0; i < size; ++i) {
        hash = (hash ^ bytes[i]) * 16777619u;
    }
    SFile::Unload(data);
    lua_pushnumber(L, size);
    lua_pushnumber(L, hash);
    return 2;
}

// HarnessServeFile(name, diskPath): serves a file from disk under a game path (HoTEditor\Preview\...), for testing
// variants of a model without publishing them. Returns its size, or nil if the disk file cannot be read.
static int32_t Script_ServeFile(lua_State* L) {
    const char* name = luaL_checkstring(L, 1);
    const char* diskPath = luaL_checkstring(L, 2);
    std::ifstream in(diskPath, std::ios::binary);
    if (!in) {
        return 0;
    }
    auto bytes = std::make_shared<std::vector<uint8_t>>(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    lua_pushnumber(L, static_cast<double>(bytes->size()));
    HoT::Editor::Resources::AddPreviewFile(name, bytes);
    return 1;
}

// HarnessSpell(id): the client's own Spell.dbc record, so the audit sees what players get: name, attributes, texts
static int32_t Script_Spell(lua_State* L) {
    SpellRec spell;
    if (!g_spellDB.GetRecord(static_cast<int32_t>(luaL_checknumber(L, 1)), &spell)) {
        return 0;
    }

    lua_newtable(L);
    SetString(L, "name", spell.m_name);
    SetNumber(L, "attributes", static_cast<uint32_t>(spell.m_attributes));
    SetNumber(L, "cancelable", (static_cast<uint32_t>(spell.m_attributes) & 0x80000000u) ? 0 : 1);
    SetString(L, "description", spell.m_description);
    SetString(L, "tooltip", spell.m_auraDescription);
    SetNumber(L, "icon", spell.m_spellIconID);
    // Effects 6 (apply aura) and 35/65/119/128/129 (area auras) leave something on the target
    bool aura = false;
    for (int32_t i = 0; i < NUM_SPELL_EFFECTS; i++) {
        int32_t effect = spell.m_effect[i];
        aura = aura || effect == 6 || effect == 35 || effect == 65 || effect == 119 || effect == 128 || effect == 129;
    }
    SetNumber(L, "aura", aura ? 1 : 0);
    return 1;
}

// ---------------------------------------------------------------- jobs
// A command file is a job. Its Lua can schedule more Lua inside the client (HarnessAfter, HarnessUntil, HarnessScreenshot), so
// a whole test runs without a round trip per step; the result is written once nothing is left scheduled, or at its deadline.

struct Continuation {
    enum class Kind { After, Until, Screenshot };
    Kind kind;
    int32_t fn = LUA_NOREF;
    int32_t cond = LUA_NOREF;
    uint32_t at = 0;        // After: when it runs; Until and Screenshot: when they give up
};

static std::vector<Continuation> s_pending;
static bool s_jobRunning = false;
static uint32_t s_jobStarted = 0;
static uint32_t s_jobDeadline = 0;
static lua_State* s_jobState = nullptr;
static uint32_t s_frames = 0;

// Screenshot in flight: requested, the frame captured (the writer thread then saves the png), and the file found
static bool s_shotRequested = false;
static bool s_shotCaptured = false;
static uint32_t s_shotTime = 0;
static int64_t s_shotSince = 0;
static std::string s_shotPath;
static uintmax_t s_shotSize = 0;
static uint32_t s_shotStableSince = 0;

// Camera override: placed every frame after the game's camera update, until cleared
static bool s_cameraOn = false;
static C3Vector s_cameraEye;
static C3Vector s_cameraTarget;
static float s_cameraRoll = 0.0f;
static bool s_hidePlayer = false;

// Camera following a unit: an eye at a distance, height and angle from it, looking at a point above its feet
static WOWGUID s_followGuid;
static bool s_followOn = false;
static float s_followDistance = 10.0f;
static float s_followHeight = 3.0f;
static float s_followAngle = 0.0f;
static float s_followLook = 1.5f;
static uint32_t s_shotCount = 0;

static void Unref(lua_State* L, int32_t& ref) {
    if (ref != LUA_NOREF && L) {
        luaL_unref(L, LUA_REGISTRYINDEX, ref);
    }
    ref = LUA_NOREF;
}

static void ClearPending(lua_State* L) {
    for (Continuation& c : s_pending) {
        Unref(L, c.fn);
        Unref(L, c.cond);
    }
    s_pending.clear();
    s_shotRequested = false;
}

// Calls a registry function with up to one argument already pushed; errors go into the job's output
static void CallRef(lua_State* L, int32_t ref, int32_t args) {
    lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
    if (args > 0) {
        lua_insert(L, -1 - args);
    }
    if (lua_pcall(L, args, 0, 0)) {
        const char* error = lua_tostring(L, -1);
        s_output.append("ERROR: ");
        s_output.append(error ? error : "(no message)");
        s_output.push_back('\n');
        lua_pop(L, 1);
    }
}

static int32_t RefFunction(lua_State* L, int32_t index) {
    luaL_checktype(L, index, LUA_TFUNCTION);
    lua_pushvalue(L, index);
    return luaL_ref(L, LUA_REGISTRYINDEX);
}

// HarnessAfter(ms, fn): runs fn ms from now, in the same job
static int32_t Script_After(lua_State* L) {
    Continuation c;
    c.kind = Continuation::Kind::After;
    c.at = OsGetAsyncTimeMs() + static_cast<uint32_t>(luaL_checknumber(L, 1));
    c.fn = RefFunction(L, 2);
    s_pending.push_back(c);
    return 0;
}

// HarnessUntil(cond, timeoutMs, fn): checks cond every frame; calls fn(true) once it returns true, or fn(false) at the timeout
static int32_t Script_Until(lua_State* L) {
    Continuation c;
    c.kind = Continuation::Kind::Until;
    c.cond = RefFunction(L, 1);
    c.at = OsGetAsyncTimeMs() + static_cast<uint32_t>(luaL_checknumber(L, 2));
    c.fn = RefFunction(L, 3);
    s_pending.push_back(c);
    return 0;
}

// HarnessTimeout(ms): how long the running job may take in all before its result is written anyway (default 60 s)
static int32_t Script_Timeout(lua_State* L) {
    s_jobDeadline = s_jobStarted + static_cast<uint32_t>(luaL_checknumber(L, 1));
    return 0;
}

// HarnessTime(): milliseconds since the job started, and the frames drawn since the client started
static int32_t Script_Time(lua_State* L) {
    lua_pushnumber(L, OsGetAsyncTimeMs() - s_jobStarted);
    lua_pushnumber(L, s_frames);
    return 2;
}

static void ShotCallback(int32_t success) {
    s_shotCaptured = true;
    if (!success) {
        s_shotPath.clear();
    }
}

static int64_t NowFileTime() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(fs::file_time_type::clock::now().time_since_epoch()).count();
}

// HarnessScreenshot(fn): captures the next frame to Screenshots\ and calls fn(path) once the png is written, fn(nil) on failure
static int32_t Script_Screenshot(lua_State* L) {
    if (s_shotRequested) {
        return luaL_error(L, "a screenshot is already being taken");
    }
    Continuation c;
    c.kind = Continuation::Kind::Screenshot;
    c.fn = RefFunction(L, 1);
    c.at = OsGetAsyncTimeMs() + 15000;
    s_pending.push_back(c);
    s_shotRequested = true;
    s_shotCaptured = false;
    s_shotPath.clear();
    s_shotSize = 0;
    s_shotStableSince = 0;
    s_shotTime = OsGetAsyncTimeMs();
    s_shotSince = NowFileTime() - 1000;
    ScrnScreenshot(ShotCallback);
    return 0;
}

// The newest png written since the request, once its size has held for 300 ms (the writer thread has finished)
static bool ShotReady() {
    if (!s_shotCaptured) {
        return false;
    }
    std::error_code ec;
    if (s_shotPath.empty()) {
        int64_t newest = s_shotSince;
        for (const auto& entry : fs::directory_iterator("Screenshots", ec)) {
            // Only the client's own names: shots already handed out are renamed harness_*.png
            if (entry.path().extension() != ".png" || entry.path().filename().string().rfind("WoWScrnShot_", 0) != 0) {
                continue;
            }
            int64_t written = std::chrono::duration_cast<std::chrono::milliseconds>(entry.last_write_time(ec).time_since_epoch()).count();
            if (written >= newest) {
                newest = written;
                s_shotPath = entry.path().string();
            }
        }
        if (s_shotPath.empty()) {
            return false;
        }
    }
    uintmax_t size = fs::file_size(s_shotPath, ec);
    uint32_t now = OsGetAsyncTimeMs();
    if (ec || size == 0 || size != s_shotSize) {
        s_shotSize = ec ? 0 : size;
        s_shotStableSince = now;
        return false;
    }
    return now - s_shotStableSince >= 300;
}

// HarnessCamera(x, y, z, tx, ty, tz[, roll]): holds the camera at an eye looking at a target until HarnessCamera() clears it
static int32_t Script_Camera(lua_State* L) {
    s_followOn = false;
    if (lua_gettop(L) == 0 || lua_isnil(L, 1)) {
        s_cameraOn = false;
        return 0;
    }
    s_cameraEye = C3Vector(static_cast<float>(luaL_checknumber(L, 1)), static_cast<float>(luaL_checknumber(L, 2)), static_cast<float>(luaL_checknumber(L, 3)));
    s_cameraTarget = C3Vector(static_cast<float>(luaL_checknumber(L, 4)), static_cast<float>(luaL_checknumber(L, 5)), static_cast<float>(luaL_checknumber(L, 6)));
    s_cameraRoll = static_cast<float>(luaL_optnumber(L, 7, 0));
    s_cameraOn = true;
    return 0;
}

// HarnessCameraFollow(guid, distance, height, angle[, lookHeight]): keeps the camera on a unit as it moves, the eye at the angle
// (radians, world) and distance from it; HarnessCamera() clears it
static int32_t Script_CameraFollow(lua_State* L) {
    s_followGuid.m_guid = strtoull(luaL_checkstring(L, 1), nullptr, 16);
    s_followDistance = static_cast<float>(luaL_checknumber(L, 2));
    s_followHeight = static_cast<float>(luaL_checknumber(L, 3));
    s_followAngle = static_cast<float>(luaL_checknumber(L, 4));
    s_followLook = static_cast<float>(luaL_optnumber(L, 5, 1.5));
    s_followOn = true;
    s_cameraOn = false;
    return 0;
}

// HarnessHidePlayer(hide): keeps the player's own character out of the picture
static int32_t Script_HidePlayer(lua_State* L) {
    s_hidePlayer = lua_toboolean(L, 1) != 0;
    if (!s_hidePlayer) {
        Player_C_SetPlayerRenderDisabled(1);
    }
    return 0;
}

static const char* LoginStateName(int32_t state) {
    static const char* names[] = { "INITIALIZED", "CONNECTING", "HANDSHAKING", "AUTHENTICATING", "AUTHENTICATED", "FAILED", "DOWNLOADFILE",
        "FIRST_SECURITY", "PIN", "PIN_WAIT", "MATRIX", "MATRIX_WAIT", "TOKEN", "TOKEN_WAIT", "CHECKINGVERSIONS", "RESPONSE_CONNECTED", "DISCONNECTED", "SURVEY" };
    return state >= 0 && state < static_cast<int32_t>(std::size(names)) ? names[state] : "?";
}

static const char* LoginResultName(int32_t result) {
    static const char* names[] = { "OK", "INVALID_CHALLENGE_MESSAGE", "SRP_ERROR", "INVALID_PROOF_MESSAGE", "BAD_SERVER_PROOF", "INVALID_RECODE_MESSAGE",
        "BAD_SERVER_RECODE_PROOF", "UNKNOWN_ACCOUNT", "UNKNOWN_ACCOUNT_PIN", "UNKNOWN_ACCOUNT_CALL", "INCORRECT_PASSWORD", "FAILED", "SERVER_DOWN",
        "BANNED", "BADVERSION", "ALREADYONLINE", "NOTIME", "DBBUSY", "SUSPENDED", "PARENTALCONTROL", "LOCKED_ENFORCED", "DISCONNECTED",
        "ACCOUNT_CONVERTED", "ANTI_INDULGENCE", "EXPIRED", "TRIAL_EXPIRED", "NO_GAME_ACCOUNT", "AUTH_OUTAGE", "GAME_ACCOUNT_LOCKED",
        "NO_BATTLENET_MANAGER", "NO_BATTLENET_APPLICATION", "MALFORMED_ACCOUNT_NAME", "USE_GRUNT", "TOO_FAST", "CHARGEBACK", "IGR_WITHOUT_BNET",
        "UNLOCKABLE_LOCK", "CONVERSION_REQUIRED", "UNABLE_TO_DOWNLOAD_MODULE", "NO_GAME_ACCOUNTS_IN_REGION", "ACCOUNT_LOCKED" };
    return result >= 0 && result < static_cast<int32_t>(std::size(names)) ? names[result] : "?";
}

// HarnessLoginState(): the realm login's state and last result, by name ("FAILED", "BADVERSION"), from the glue manager
static int32_t Script_LoginState(lua_State* L) {
    lua_pushstring(L, LoginStateName(CGlueMgr::m_loginState));
    lua_pushstring(L, LoginResultName(CGlueMgr::m_loginResult));
    return 2;
}

static void FinishJob() {
    if (s_output.empty()) {
        s_output = "(no output)\n";
    }
    char footer[64];
    snprintf(footer, sizeof(footer), "-- %u ms\n", OsGetAsyncTimeMs() - s_jobStarted);
    s_output.append(footer);
    WriteFile("result.txt", s_output);
    s_jobRunning = false;
}

// Runs one command file in the current Lua state, untainted; it stays the running job while it has anything scheduled
static void StartJob(const std::string& source) {
    lua_State* L = FrameScript_GetContext();
    s_output.clear();
    s_jobStarted = OsGetAsyncTimeMs();
    s_jobDeadline = s_jobStarted + 60000;
    s_jobRunning = true;
    s_jobState = L;
    if (!L) {
        s_output = "ERROR: no Lua state\n";
        FinishJob();
        return;
    }

    const char* savedTaint = lua_tainted;
    lua_tainted = nullptr;
    int32_t top = lua_gettop(L);
    if (luaL_loadbuffer(L, source.data(), source.size(), "=harness") || lua_pcall(L, 0, 0, 0)) {
        const char* error = lua_tostring(L, -1);
        s_output.append("ERROR: ");
        s_output.append(error ? error : "(no message)");
        s_output.push_back('\n');
    }
    lua_settop(L, top);
    lua_tainted = savedTaint;
    if (s_pending.empty()) {
        FinishJob();
    }
}

// Runs whatever is due this frame
static void StepJob() {
    lua_State* L = FrameScript_GetContext();
    if (L != s_jobState) {
        // The UI reloaded (glue to game, or a reload): what was scheduled is gone with the old state
        s_pending.clear();
        s_shotRequested = false;
        s_output.append("ERROR: the Lua state changed while the job was running\n");
        FinishJob();
        return;
    }

    const char* savedTaint = lua_tainted;
    lua_tainted = nullptr;
    int32_t top = lua_gettop(L);
    uint32_t now = OsGetAsyncTimeMs();
    // Take the list: callbacks may schedule more
    std::vector<Continuation> due;
    std::vector<Continuation> keep;
    for (Continuation& c : s_pending) {
        bool fire = false;
        if (c.kind == Continuation::Kind::After) {
            fire = now >= c.at;
        } else if (c.kind == Continuation::Kind::Screenshot) {
            fire = ShotReady() || now >= c.at;
        } else {
            fire = true;
        }
        (fire ? due : keep).push_back(c);
    }
    s_pending = std::move(keep);

    for (Continuation& c : due) {
        if (c.kind == Continuation::Kind::After) {
            CallRef(L, c.fn, 0);
            Unref(L, c.fn);
        } else if (c.kind == Continuation::Kind::Screenshot) {
            bool ready = ShotReady();
            s_shotRequested = false;
            if (ready) {
                // The client names shots to the second: each gets its own name so the next cannot overwrite it
                char unique[64];
                snprintf(unique, sizeof(unique), "Screenshots\\harness_%u_%u.png", static_cast<uint32_t>(std::time(nullptr)), ++s_shotCount);
                std::error_code ec;
                fs::remove(unique, ec);
                fs::rename(s_shotPath, unique, ec);
                lua_pushstring(L, ec ? s_shotPath.c_str() : unique);
            } else {
                lua_pushnil(L);
            }
            CallRef(L, c.fn, 1);
            Unref(L, c.fn);
        } else {
            lua_rawgeti(L, LUA_REGISTRYINDEX, c.cond);
            bool met = false;
            if (lua_pcall(L, 0, 1, 0)) {
                const char* error = lua_tostring(L, -1);
                s_output.append("ERROR: ");
                s_output.append(error ? error : "(no message)");
                s_output.push_back('\n');
            } else {
                met = lua_toboolean(L, -1) != 0;
            }
            lua_settop(L, top);
            if (met || now >= c.at) {
                lua_pushboolean(L, met);
                CallRef(L, c.fn, 1);
                Unref(L, c.fn);
                Unref(L, c.cond);
            } else {
                s_pending.push_back(c);
            }
        }
        lua_settop(L, top);
    }
    lua_tainted = savedTaint;

    if (s_pending.empty()) {
        FinishJob();
    } else if (now >= s_jobDeadline) {
        ClearPending(L);
        s_output.append("TIMEOUT: the job still had steps scheduled at its deadline\n");
        FinishJob();
    }
}

static void PollCommand() {
    fs::path command = s_dir / "cmd.lua";
    std::error_code ec;
    if (!fs::exists(command, ec)) {
        return;
    }

    std::string source;
    {
        std::ifstream in(command, std::ios::binary);
        std::ostringstream text;
        text << in.rdbuf();
        source = text.str();
    }
    fs::remove(command, ec);
    StartJob(source);
}

static void WriteStatus() {
    std::ostringstream text;
    text << "time " << std::time(nullptr) << "\n";
    text << "state " << (Lua::CurrentState() == Lua::State::Glue ? "glue" : "game") << "\n";
    text << "login " << LoginStateName(CGlueMgr::m_loginState) << " " << LoginResultName(CGlueMgr::m_loginResult) << "\n";
    text << "frames " << s_frames << "\n";
    text << "job " << (s_jobRunning ? "running" : "idle") << "\n";

    CGPlayer_C* player = ClntObjMgrGetActivePlayerObj();
    if (player) {
        C3Vector position = player->GetPosition();
        text << "map " << ClntObjMgrGetMapID() << "\n";
        text << "position " << position.x << " " << position.y << " " << position.z << " " << player->GetFacing() << "\n";
    }

    WriteFile("status.txt", text.str());
}

void OnCameraUpdated(CGCamera* camera) {
    if (s_dir.empty() || !camera) {
        return;
    }
    if (s_followOn) {
        CGUnit_C* unit = static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(s_followGuid, TYPE_UNIT, __FILE__, __LINE__));
        if (unit) {
            C3Vector at = unit->GetPosition();
            C3Vector eye(at.x + s_followDistance * cosf(s_followAngle), at.y + s_followDistance * sinf(s_followAngle), at.z + s_followHeight);
            C3Vector target(at.x, at.y, at.z + s_followLook);
            // Pulled in short of any wall, ceiling or floor between the unit and the eye, as the game camera does
            C3Vector hit;
            float distance = 1.0f;
            // From a little above the target, so looking at a unit's feet does not hit the floor it stands on
            C3Vector from(target.x, target.y, target.z + 1.0f);
            if (World::Intersect(from, eye, &hit, &distance, WORLD_QUERY_COLLISION_MASK, nullptr)) {
                float keep = distance > 0.1f ? distance - 0.05f : 0.05f;
                eye = C3Vector(from.x + (eye.x - from.x) * keep, from.y + (eye.y - from.y) * keep, from.z + (eye.z - from.z) * keep);
            }
            camera->SetPositionAndTargetWithRoll(eye, target, 0.0f);
        }
    } else if (s_cameraOn) {
        camera->SetPositionAndTargetWithRoll(s_cameraEye, s_cameraTarget, s_cameraRoll);
    }
    if (s_hidePlayer) {
        // The camera fade rewrites this every frame, so it is set again each time
        Player_C_SetPlayerRenderDisabled(0);
    }
}

class TestHarnessModule : public Module {
    public:
    const char* Name() const override {
        return "TestHarness";
    }

    void OnInitializeGlobal() override {
        const char* dir = getenv("HOT_HARNESS_DIR");
        if (!dir || !*dir) {
            return;
        }

        s_dir = dir;
        std::error_code ec;
        fs::create_directories(s_dir, ec);
        // A command left from a previous run would start as soon as the UI loads
        fs::remove(s_dir / "cmd.lua", ec);

        Lua::RegisterFunction("HarnessWrite", Script_Write, Lua::State::Any);
        Lua::RegisterFunction("HarnessUnits", Script_Units, Lua::State::Game);
        Lua::RegisterFunction("HarnessGameObjects", Script_GameObjects, Lua::State::Game);
        Lua::RegisterFunction("HarnessRay", Script_Ray, Lua::State::Game);
        Lua::RegisterFunction("HarnessPacket", Script_Packet, Lua::State::Game);
        Lua::RegisterFunction("HarnessUse", Script_Use, Lua::State::Game);
        Lua::RegisterFunction("HarnessSpell", Script_Spell, Lua::State::Any);
        Lua::RegisterFunction("HarnessFileExists", Script_FileExists, Lua::State::Any);
        Lua::RegisterFunction("HarnessFileHash", Script_FileHash, Lua::State::Any);
        Lua::RegisterFunction("HarnessServeFile", Script_ServeFile, Lua::State::Any);
        Lua::RegisterFunction("HarnessAfter", Script_After, Lua::State::Any);
        Lua::RegisterFunction("HarnessUntil", Script_Until, Lua::State::Any);
        Lua::RegisterFunction("HarnessTimeout", Script_Timeout, Lua::State::Any);
        Lua::RegisterFunction("HarnessTime", Script_Time, Lua::State::Any);
        Lua::RegisterFunction("HarnessScreenshot", Script_Screenshot, Lua::State::Any);
        Lua::RegisterFunction("HarnessLoginState", Script_LoginState, Lua::State::Any);
        Lua::RegisterFunction("HarnessCamera", Script_Camera, Lua::State::Game);
        Lua::RegisterFunction("HarnessHidePlayer", Script_HidePlayer, Lua::State::Game);
        Lua::RegisterFunction("HarnessCameraFollow", Script_CameraFollow, Lua::State::Game);
    }

    void OnIdle() override {
        if (s_dir.empty()) {
            return;
        }

        s_frames++;
        // Every frame: a command starts the frame it arrives, and scheduled steps run on time
        if (s_jobRunning) {
            StepJob();
        } else {
            PollCommand();
        }

        uint32_t now = OsGetAsyncTimeMs();
        if (now - s_lastStatus >= 250) {
            s_lastStatus = now;
            WriteStatus();
        }
    }
};

bool Active() {
    const char* dir = getenv("HOT_HARNESS_DIR");
    return dir && *dir;
}

Module* GetModule() {
    static TestHarnessModule module;
    return &module;
}

}
