#include "HoT/Editor/Collision/CollisionEditor.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <string>
#include "Engine/Source/Os/Input.h"
#include "Engine/Source/Os/OsClipboard.h"
#include "Engine/Source/Os/OsFile.h"
#include "HoT/Editor/Collision/CollisionFiles.h"
#include "HoT/Editor/Collision/NavMeshStore.h"
#include "HoT/Editor/Collision/Overlay.h"
#include "HoT/Editor/Collision/PathTest.h"
#include "HoT/Editor/Collision/TileBuilder.h"
#include "HoT/Editor/Collision/VMapStore.h"
#include "HoT/Editor/Map/Runtime.h"
#include "HoT/Editor/Map/TerrainEdit.h"
#include "HoT/Editor/Mode.h"
#include "HoT/Lua/Script.h"
#include "WoW/Source/Object/ObjectClient/Player_C.h"
#include "WoW/Source/ObjectMgrClient/ObjectMgrClient.h"
#include "WoW/Source/UIUtil/Camera.h"
#include "WoW/Source/Ui/WorldFrame.h"

namespace HoT::Editor::Collision {

namespace Runtime = Map::Runtime;

static const uint32_t kNoMap = 0xFFFFFFFF;
static const float kMaxRayLength = 2000.0f;
static const int32_t kStreamRange = 1;
static const char* const kDebugReportFile = "Logs\\CollisionDebug.txt";

enum PICK_KIND {
    PICK_NONE = 0,
    PICK_POLY = 1,
    PICK_SPAWN = 2,
    PICK_TERRAIN = 3,
};

struct Display {
    bool m_navPolys = true;
    bool m_navEdges = true;
    bool m_vmapFill = false;
    bool m_vmapWire = false;
    bool m_xray = false;
    bool m_corridor = true;
    int32_t m_colorMode = VMap::COLOR_KIND;
    float m_radius = 120.0f;
};

struct Pick {
    int32_t m_kind = PICK_NONE;
    C3Vector m_point;
    NavMesh::PolyInfo m_poly;
    VMap::SpawnInfo m_spawn;
};

struct State {
    bool m_active = false;
    uint32_t m_mapId = kNoMap;
    uint32_t m_revision = 1;
    Display m_display;
    PathTest::Settings m_path = { NavMesh::NAV_GROUND | NavMesh::NAV_SHALLOW_LIQUID, 0, false, false, PathTest::kMaxPointPathLength };
    bool m_hasStart = false;
    bool m_hasEnd = false;
    C3Vector m_start;
    C3Vector m_end;
    PathTest::Result m_result;
    bool m_pathDirty = false;
    uint32_t m_navTiles = 0;
    Pick m_hover;
    Pick m_selection;
    uint32_t m_updateFrames = 0;
    uint32_t m_renderFrames = 0;
    C3Vector m_renderCamera;
};

static State s_state;

static bool HasAccess() {
    return Runtime::HasAccess();
}

static bool ShiftDown() {
    return OsInputIsKeyDown(KEY_LSHIFT) || OsInputIsKeyDown(KEY_RSHIFT);
}

static void Changed() {
    s_state.m_revision++;
}

static void ApplyBuildOptions() {
    VMap::SetBuildOptions(s_state.m_display.m_vmapWire, s_state.m_display.m_colorMode);
}

static void OpenMap(uint32_t mapId) {
    s_state.m_mapId = mapId;
    s_state.m_hover = Pick();
    s_state.m_selection = Pick();
    s_state.m_navTiles = 0;

    if (mapId == kNoMap) {
        NavMesh::Close();
        VMap::Close();
    } else {
        NavMesh::Open(mapId);
        VMap::Open(mapId);
        ApplyBuildOptions();
    }

    s_state.m_pathDirty = true;
    Changed();
}

static void CloseAll() {
    NavMesh::Close();
    VMap::Close();
    s_state.m_mapId = kNoMap;
    s_state.m_hover = Pick();
    s_state.m_selection = Pick();
    s_state.m_hasStart = false;
    s_state.m_hasEnd = false;
    s_state.m_result = PathTest::Result();
    Changed();
}

static void ComputePath() {
    s_state.m_pathDirty = false;

    if (!s_state.m_hasStart || !s_state.m_hasEnd) {
        s_state.m_result = PathTest::Result();
        Changed();
        return;
    }

    PathTest::Compute(NavMesh::Mesh(), NavMesh::Query(), s_state.m_start, s_state.m_end, s_state.m_path, s_state.m_result);
    float length = 0.0f;
    const std::vector<C3Vector>& points = s_state.m_result.m_points;

    for (size_t i = 1; i < points.size(); i++) {
        length += C3Vector::Distance(points[i - 1], points[i]);
    }

    s_state.m_result.m_length = length;
    Changed();
}

static bool MouseRay(C3Vector& start, C3Vector& dir, float& length) {
    C3Vector end;

    if (!Mode::GetMouseRay(start, end)) {
        return false;
    }

    dir = C3Vector(end.x - start.x, end.y - start.y, end.z - start.z);
    length = sqrtf(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);

    if (length < 0.001f) {
        return false;
    }

    dir.x /= length;
    dir.y /= length;
    dir.z /= length;
    length = std::min(length, kMaxRayLength);
    return true;
}

// Nearest of the shown navmesh, the shown vmaps and the client terrain under the mouse.
static Pick PickUnderMouse(bool terrain) {
    Pick pick;
    C3Vector start, dir;
    float length;

    if (!MouseRay(start, dir, length)) {
        return pick;
    }

    float distance = length;

    if (s_state.m_display.m_navPolys || s_state.m_display.m_navEdges) {
        NavMesh::PolyInfo poly;

        if (NavMesh::Pick(start, dir, distance, poly)) {
            pick.m_kind = PICK_POLY;
            pick.m_poly = poly;
            pick.m_point = poly.m_hit;
        }
    }

    if (s_state.m_display.m_vmapFill || s_state.m_display.m_vmapWire) {
        VMap::SpawnInfo spawn;

        if (VMap::Pick(start, dir, distance, spawn)) {
            pick.m_kind = PICK_SPAWN;
            pick.m_spawn = spawn;
            pick.m_point = spawn.m_hit;
        }
    }

    C3Vector hit;

    if (terrain && pick.m_kind == PICK_NONE && Map::TerrainEdit::Raycast(start, dir, length, &hit)) {
        pick.m_kind = PICK_TERRAIN;
        pick.m_point = hit;
    }

    return pick;
}

class CollisionHandler : public Mode::Handler {
    public:
    bool OwnsTool(const char* tool) const override {
        return tool && !strncmp(tool, "collision.", 10);
    }

    bool OnMouseDown(MOUSEBUTTON button, uint32_t metaKeys, float x, float y) override {
        if (button != MOUSE_BUTTON_LEFT || !s_state.m_active || !HasAccess() || !Mode::IsMouseOverWorld()) {
            return false;
        }

        Pick pick = PickUnderMouse(true);

        if (Mode::ToolIs("collision.path")) {
            if (pick.m_kind == PICK_NONE) {
                return true;
            }

            if (ShiftDown()) {
                s_state.m_start = pick.m_point;
                s_state.m_hasStart = true;
            } else {
                s_state.m_end = pick.m_point;
                s_state.m_hasEnd = true;
            }

            ComputePath();
            return true;
        }

        s_state.m_selection = pick.m_kind == PICK_TERRAIN ? Pick() : pick;
        Changed();
        return true;
    }

    bool OnMouseUp(MOUSEBUTTON button, uint32_t metaKeys, float x, float y) override {
        return button == MOUSE_BUTTON_LEFT && s_state.m_active;
    }

    void OnUpdate(float seconds) override {
        if (!s_state.m_active || !HasAccess()) {
            return;
        }

        s_state.m_updateFrames++;
        TileBuilder::Result built;

        if (TileBuilder::Update(built)) {
            OnTileBuilt(built);
        }

        uint32_t mapId = Runtime::IsMapLoaded() ? Runtime::MapId() : kNoMap;

        if (mapId != s_state.m_mapId) {
            OpenMap(mapId);
        }

        if (mapId == kNoMap) {
            return;
        }

        C3Vector camera = Runtime::CameraPosition();
        NavMesh::Stream(camera, kStreamRange);

        if (s_state.m_display.m_vmapFill || s_state.m_display.m_vmapWire) {
            VMap::Stream(camera, kStreamRange);
        }

        uint32_t navTiles = NavMesh::LoadedTiles();

        if (navTiles != s_state.m_navTiles) {
            s_state.m_navTiles = navTiles;
            s_state.m_pathDirty = true;
            Changed();
        }

        if (s_state.m_pathDirty) {
            ComputePath();
        }

        bool hovering = Mode::ToolHasPrefix("collision.") && Mode::IsMouseOverWorld() && !Mode::IsMouseButtonDown(MOUSE_BUTTON_RIGHT);
        Pick hover = hovering ? PickUnderMouse(false) : Pick();

        if (hover.m_kind != s_state.m_hover.m_kind || hover.m_poly.m_ref != s_state.m_hover.m_poly.m_ref
            || hover.m_spawn.m_treeIndex != s_state.m_hover.m_spawn.m_treeIndex) {
            Changed();
        }

        s_state.m_hover = hover;
    }

    void OnWorldRender(CGWorldFrame* frame) override {
        if (!s_state.m_active || !HasAccess() || !frame || !frame->m_camera || s_state.m_mapId == kNoMap) {
            return;
        }

        const C3Vector& camera = frame->m_camera->m_position;
        const Display& display = s_state.m_display;
        s_state.m_renderFrames++;
        s_state.m_renderCamera = camera;
        Overlay::Begin();

        NavMesh::DrawOptions navOptions = { display.m_navPolys, display.m_navEdges, display.m_radius };
        NavMesh::Draw(camera, navOptions);

        VMap::DrawOptions vmapOptions = { display.m_vmapFill, display.m_vmapWire, display.m_radius };
        VMap::Draw(camera, vmapOptions);

        DrawPick(s_state.m_hover, Overlay::Color(0xFF, 0xFF, 0xFF, 0x50));
        DrawPick(s_state.m_selection, Overlay::Color(0xFF, 0xE0, 0x40, 0x90));
        DrawPath();

        Overlay::End(camera, display.m_xray);
    }

    void OnDeactivate() override {
        s_state.m_hover = Pick();
    }

    void OnWorldUnloaded() override {
        CloseAll();
    }

    private:
    static void OnTileBuilt(const TileBuilder::Result& built) {
        if (built.m_written && built.m_mapId == s_state.m_mapId) {
            NavMesh::DropTile(built.m_gx, built.m_gy);
            s_state.m_hover = Pick();

            if (s_state.m_selection.m_kind == PICK_POLY) {
                s_state.m_selection = Pick();
            }

            s_state.m_navTiles = 0;
            s_state.m_pathDirty = true;
        }

        Changed();
    }

    static void DrawPick(const Pick& pick, CImVector color) {
        if (pick.m_kind == PICK_POLY) {
            NavMesh::DrawPoly(pick.m_poly.m_ref, color);
        } else if (pick.m_kind == PICK_SPAWN) {
            VMap::DrawSpawn(pick.m_spawn.m_tileX, pick.m_spawn.m_tileY, pick.m_spawn.m_index, color);
        }
    }

    static void DrawPath() {
        const PathTest::Result& result = s_state.m_result;
        CImVector startColor = Overlay::Color(0x40, 0xFF, 0x40, 0xFF);
        CImVector endColor = Overlay::Color(0xFF, 0x50, 0x50, 0xFF);

        if (s_state.m_display.m_corridor) {
            CImVector corridor = Overlay::Color(0xFF, 0xE0, 0x40, 0x40);

            for (dtPolyRef ref : result.m_polys) {
                NavMesh::DrawPoly(ref, corridor);
            }
        }

        bool failed = (result.m_type & (PathTest::PATHFIND_NOPATH | PathTest::PATHFIND_NOT_USING_PATH)) != 0;
        bool partial = (result.m_type & (PathTest::PATHFIND_INCOMPLETE | PathTest::PATHFIND_SHORT)) != 0;
        CImVector line = failed ? Overlay::Color(0xFF, 0x40, 0x40, 0xFF)
                                : (partial ? Overlay::Color(0xFF, 0xA0, 0x30, 0xFF) : Overlay::Color(0x40, 0xC0, 0xFF, 0xFF));
        CImVector node = Overlay::Color(0xFF, 0xFF, 0xFF, 0xE0);
        const std::vector<C3Vector>& points = result.m_points;

        for (size_t i = 0; i < points.size(); i++) {
            C3Vector p(points[i].x, points[i].y, points[i].z + 0.25f);

            if (i > 0) {
                C3Vector prev(points[i - 1].x, points[i - 1].y, points[i - 1].z + 0.25f);
                Overlay::Line(prev, p, line);
            }

            Overlay::Circle(p, 0.3f, node);
        }

        if (s_state.m_hasStart) {
            Overlay::Marker(s_state.m_start, 0.8f, startColor);
        }

        if (s_state.m_hasEnd) {
            Overlay::Marker(s_state.m_end, 0.8f, endColor);

            if (!points.empty() && C3Vector::Distance(result.m_actualEnd, s_state.m_end) > 0.5f) {
                Overlay::Line(result.m_actualEnd, s_state.m_end, Overlay::Color(0xFF, 0x50, 0x50, 0x80));
            }
        }
    }
};

static CollisionHandler s_handler;

// Lua.

static void SetField(lua_State* L, const char* name, double value) {
    lua_pushnumber(L, value);
    lua_setfield(L, -2, name);
}

static void SetField(lua_State* L, const char* name, bool value) {
    lua_pushboolean(L, value ? 1 : 0);
    lua_setfield(L, -2, name);
}

static void SetField(lua_State* L, const char* name, const std::string& value) {
    lua_pushstring(L, value.c_str());
    lua_setfield(L, -2, name);
}

static void SetVector(lua_State* L, const char* prefix, const C3Vector& v) {
    std::string base(prefix);
    SetField(L, (base + "X").c_str(), static_cast<double>(v.x));
    SetField(L, (base + "Y").c_str(), static_cast<double>(v.y));
    SetField(L, (base + "Z").c_str(), static_cast<double>(v.z));
}

static void PushPick(lua_State* L, const Pick& pick) {
    if (pick.m_kind == PICK_NONE || pick.m_kind == PICK_TERRAIN) {
        lua_pushnil(L);
        return;
    }

    lua_createtable(L, 0, 16);
    SetVector(L, "hit", pick.m_point);

    if (pick.m_kind == PICK_POLY) {
        const NavMesh::PolyInfo& poly = pick.m_poly;
        char ref[32];
        snprintf(ref, sizeof(ref), "0x%llX", static_cast<unsigned long long>(poly.m_ref));
        SetField(L, "kind", std::string("poly"));
        SetField(L, "ref", std::string(ref));
        SetField(L, "area", static_cast<double>(poly.m_area));
        SetField(L, "areaName", std::string(NavMesh::AreaName(poly.m_area)));
        SetField(L, "flags", static_cast<double>(poly.m_flags));
        SetField(L, "tileX", static_cast<double>(poly.m_tileX));
        SetField(L, "tileY", static_cast<double>(poly.m_tileY));
        SetField(L, "index", static_cast<double>(poly.m_index));
        SetField(L, "verts", static_cast<double>(poly.m_vertCount));
        SetField(L, "offMesh", poly.m_offMesh);
        return;
    }

    const VMap::SpawnInfo& spawn = pick.m_spawn;
    SetField(L, "kind", std::string("spawn"));
    SetField(L, "name", spawn.m_name);
    SetField(L, "id", static_cast<double>(spawn.m_id));
    SetField(L, "flags", static_cast<double>(spawn.m_flags));
    SetField(L, "adtId", static_cast<double>(spawn.m_adtId));
    SetField(L, "treeIndex", static_cast<double>(spawn.m_treeIndex));
    SetField(L, "triangles", static_cast<double>(spawn.m_triangles));
    SetField(L, "m2", spawn.m_m2);
    SetField(L, "modelMissing", spawn.m_modelMissing);
    SetField(L, "tileX", static_cast<double>(spawn.m_tileX));
    SetField(L, "tileY", static_cast<double>(spawn.m_tileY));
    SetField(L, "scale", static_cast<double>(spawn.m_scale));
    SetVector(L, "pos", VMap::SpawnWorldPosition(spawn.m_position));
    SetVector(L, "rot", spawn.m_rotation);
}

static int32_t Script_SetActive(lua_State* L) {
    bool active = lua_toboolean(L, 1) != 0;

    if (active == s_state.m_active) {
        return 0;
    }

    // Leaving the workspace keeps the loaded tiles and the test path, a world unload drops them.
    s_state.m_active = active;
    s_state.m_hover = Pick();
    return 0;
}

static int32_t Script_GetRevision(lua_State* L) {
    lua_pushnumber(L, s_state.m_revision);
    return 1;
}

static int32_t Script_GetDataPath(lua_State* L) {
    lua_pushstring(L, Files::Root().c_str());
    return 1;
}

static int32_t Script_SetDataPath(lua_State* L) {
    const char* path = lua_tostring(L, 1);
    Files::SetRoot(path ? path : "");

    if (s_state.m_mapId != kNoMap) {
        OpenMap(s_state.m_mapId);
    }

    bool found = OsDirectoryExists((Files::Root() + "mmaps").c_str()) || OsDirectoryExists((Files::Root() + "vmaps").c_str());
    lua_pushboolean(L, found ? 1 : 0);
    return 1;
}

static int32_t Script_Reload(lua_State* L) {
    if (s_state.m_mapId != kNoMap) {
        OpenMap(s_state.m_mapId);
    }

    return 0;
}

static int32_t Script_GetState(lua_State* L) {
    lua_createtable(L, 0, 16);
    SetField(L, "mapId", static_cast<double>(s_state.m_mapId == kNoMap ? -1.0 : s_state.m_mapId));
    SetField(L, "dataPath", Files::Root());
    SetField(L, "navOpen", NavMesh::IsOpen());
    SetField(L, "navError", NavMesh::Error());
    SetField(L, "navTiles", static_cast<double>(NavMesh::LoadedTiles()));
    SetField(L, "navMissing", static_cast<double>(NavMesh::MissingTiles()));
    SetField(L, "vmapOpen", VMap::IsOpen());
    SetField(L, "vmapError", VMap::Error());
    SetField(L, "vmapTiles", static_cast<double>(VMap::LoadedTiles()));
    SetField(L, "vmapSpawns", static_cast<double>(VMap::SpawnCount()));
    SetField(L, "vmapModels", static_cast<double>(VMap::ModelCount()));
    SetField(L, "vmapMissing", static_cast<double>(VMap::MissingModels()));

    C3Vector camera = Runtime::CameraPosition();
    SetField(L, "gridX", static_cast<double>(Files::GridX(camera.x)));
    SetField(L, "gridY", static_cast<double>(Files::GridY(camera.y)));
    return 1;
}

static int32_t Script_GetDisplay(lua_State* L) {
    const Display& display = s_state.m_display;
    lua_createtable(L, 0, 8);
    SetField(L, "navPolys", display.m_navPolys);
    SetField(L, "navEdges", display.m_navEdges);
    SetField(L, "vmapFill", display.m_vmapFill);
    SetField(L, "vmapWire", display.m_vmapWire);
    SetField(L, "xray", display.m_xray);
    SetField(L, "corridor", display.m_corridor);
    SetField(L, "slopeColors", display.m_colorMode == VMap::COLOR_SLOPE);
    SetField(L, "radius", static_cast<double>(display.m_radius));
    return 1;
}

static int32_t Script_SetDisplay(lua_State* L) {
    const char* name = lua_tostring(L, 1);
    Display& display = s_state.m_display;

    if (!name) {
        return 0;
    }

    bool flag = lua_toboolean(L, 2) != 0;

    if (!strcmp(name, "navPolys")) {
        display.m_navPolys = flag;
    } else if (!strcmp(name, "navEdges")) {
        display.m_navEdges = flag;
    } else if (!strcmp(name, "vmapFill")) {
        display.m_vmapFill = flag;
    } else if (!strcmp(name, "vmapWire")) {
        display.m_vmapWire = flag;
        ApplyBuildOptions();
    } else if (!strcmp(name, "xray")) {
        display.m_xray = flag;
    } else if (!strcmp(name, "corridor")) {
        display.m_corridor = flag;
    } else if (!strcmp(name, "slopeColors")) {
        display.m_colorMode = flag ? VMap::COLOR_SLOPE : VMap::COLOR_KIND;
        ApplyBuildOptions();
    } else if (!strcmp(name, "radius")) {
        display.m_radius = std::clamp(static_cast<float>(lua_tonumber(L, 2)), 20.0f, 1000.0f);
    }

    Changed();
    return 0;
}

static int32_t Script_GetPathSettings(lua_State* L) {
    const PathTest::Settings& path = s_state.m_path;
    lua_createtable(L, 0, 5);
    SetField(L, "include", static_cast<double>(path.m_includeFlags));
    SetField(L, "exclude", static_cast<double>(path.m_excludeFlags));
    SetField(L, "straight", path.m_straight);
    SetField(L, "raycast", path.m_raycast);
    SetField(L, "limit", static_cast<double>(path.m_pointLimit));
    return 1;
}

static int32_t Script_SetPathSetting(lua_State* L) {
    const char* name = lua_tostring(L, 1);
    PathTest::Settings& path = s_state.m_path;

    if (!name) {
        return 0;
    }

    if (!strcmp(name, "include")) {
        path.m_includeFlags = static_cast<uint16_t>(lua_tonumber(L, 2));
    } else if (!strcmp(name, "exclude")) {
        path.m_excludeFlags = static_cast<uint16_t>(lua_tonumber(L, 2));
    } else if (!strcmp(name, "straight")) {
        path.m_straight = lua_toboolean(L, 2) != 0;
    } else if (!strcmp(name, "raycast")) {
        path.m_raycast = lua_toboolean(L, 2) != 0;
    } else if (!strcmp(name, "limit")) {
        path.m_pointLimit = std::clamp<uint32_t>(static_cast<uint32_t>(lua_tonumber(L, 2)), 2, PathTest::kMaxPointPathLength);
    }

    ComputePath();
    return 0;
}

static int32_t Script_GetPath(lua_State* L) {
    const PathTest::Result& result = s_state.m_result;
    char typeText[160];
    PathTest::TypeText(result.m_type, typeText, sizeof(typeText));

    lua_createtable(L, 0, 20);
    SetField(L, "hasStart", s_state.m_hasStart);
    SetField(L, "hasEnd", s_state.m_hasEnd);
    SetVector(L, "start", s_state.m_start);
    SetVector(L, "end", s_state.m_end);
    SetVector(L, "actual", result.m_actualEnd);
    SetField(L, "type", static_cast<double>(result.m_type));
    SetField(L, "typeText", std::string(typeText));
    SetField(L, "points", static_cast<double>(result.m_points.size()));
    SetField(L, "polys", static_cast<double>(result.m_polys.size()));
    SetField(L, "length", static_cast<double>(result.m_length));
    SetField(L, "startDistance", static_cast<double>(result.m_startDistance));
    SetField(L, "endDistance", static_cast<double>(result.m_endDistance));
    SetField(L, "budgetExhausted", result.m_budgetExhausted);
    SetField(L, "noTile", result.m_noTile);
    return 1;
}

static int32_t Script_GetPathPoints(lua_State* L) {
    const std::vector<C3Vector>& points = s_state.m_result.m_points;
    lua_createtable(L, static_cast<int32_t>(points.size()), 0);

    for (size_t i = 0; i < points.size(); i++) {
        lua_createtable(L, 0, 3);
        SetField(L, "x", static_cast<double>(points[i].x));
        SetField(L, "y", static_cast<double>(points[i].y));
        SetField(L, "z", static_cast<double>(points[i].z));
        lua_rawseti(L, -2, static_cast<int32_t>(i + 1));
    }

    return 1;
}

static int32_t Script_SetPathPoint(lua_State* L) {
    const char* which = lua_tostring(L, 1);
    C3Vector point(static_cast<float>(lua_tonumber(L, 2)), static_cast<float>(lua_tonumber(L, 3)), static_cast<float>(lua_tonumber(L, 4)));

    if (which && !strcmp(which, "start")) {
        s_state.m_start = point;
        s_state.m_hasStart = true;
    } else if (which && !strcmp(which, "end")) {
        s_state.m_end = point;
        s_state.m_hasEnd = true;
    }

    ComputePath();
    return 0;
}

static int32_t Script_PathFromPlayer(lua_State* L) {
    CGPlayer_C* player = ClntObjMgrGetActivePlayerObj();

    if (!player) {
        lua_pushboolean(L, 0);
        return 1;
    }

    s_state.m_start = player->GetPosition();
    s_state.m_hasStart = true;
    ComputePath();
    lua_pushboolean(L, 1);
    return 1;
}

static int32_t Script_SwapPath(lua_State* L) {
    std::swap(s_state.m_start, s_state.m_end);
    std::swap(s_state.m_hasStart, s_state.m_hasEnd);
    ComputePath();
    return 0;
}

static int32_t Script_ClearPath(lua_State* L) {
    s_state.m_hasStart = false;
    s_state.m_hasEnd = false;
    ComputePath();
    return 0;
}

static int32_t Script_GetHover(lua_State* L) {
    PushPick(L, s_state.m_hover);
    return 1;
}

static int32_t Script_GetSelection(lua_State* L) {
    PushPick(L, s_state.m_selection);
    return 1;
}

static int32_t Script_ClearSelection(lua_State* L) {
    s_state.m_selection = Pick();
    Changed();
    return 0;
}

static const char* YesNo(bool value) {
    return value ? "yes" : "no";
}

static std::string BuildDebugReport() {
    std::string out = "HoT collision editor debug report\n";
    time_t now = time(nullptr);
    char stamp[64] = "";
    strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", localtime(&now));
    Files::Appendf(out, "time %s\n", stamp);

    char directory[1024] = "";
    OsGetCurrentDirectory(sizeof(directory), directory);
    const std::string& root = Files::Root();
    Files::Appendf(out, "data folder %s (game folder %s)\n", root.c_str(), directory);
    Files::Appendf(out, "folders: maps %s, vmaps %s, mmaps %s\n", YesNo(OsDirectoryExists((root + "maps").c_str())),
        YesNo(OsDirectoryExists((root + "vmaps").c_str())), YesNo(OsDirectoryExists((root + "mmaps").c_str())));

    bool loaded = Runtime::IsMapLoaded();
    Files::Appendf(out, "client map loaded %s, id %d, directory %s, editor map %d\n", YesNo(loaded), loaded ? static_cast<int32_t>(Runtime::MapId()) : -1,
        loaded && Runtime::MapDirectory() ? Runtime::MapDirectory() : "", s_state.m_mapId == kNoMap ? -1 : static_cast<int32_t>(s_state.m_mapId));
    Files::Appendf(out, "editor mode %s%s, tool %s, collision workspace %s, access %s\n", YesNo(Mode::IsActive()), Mode::IsMini() ? " (mini)" : "",
        Mode::ActiveTool() ? Mode::ActiveTool() : "", YesNo(s_state.m_active), YesNo(HasAccess()));

    C3Vector camera = Runtime::CameraPosition();
    Files::Appendf(out, "camera (%.2f, %.2f, %.2f) grid %d,%d\n", camera.x, camera.y, camera.z, Files::GridX(camera.x), Files::GridY(camera.y));
    Files::Appendf(out, "render camera (%.2f, %.2f, %.2f)\n", s_state.m_renderCamera.x, s_state.m_renderCamera.y, s_state.m_renderCamera.z);

    CGPlayer_C* player = ClntObjMgrGetActivePlayerObj();
    C3Vector playerPosition;

    if (player) {
        playerPosition = player->GetPosition();
        Files::Appendf(out, "character (%.2f, %.2f, %.2f) grid %d,%d\n", playerPosition.x, playerPosition.y, playerPosition.z,
            Files::GridX(playerPosition.x), Files::GridY(playerPosition.y));
    } else {
        out += "character not available\n";
    }

    const Display& display = s_state.m_display;
    Files::Appendf(out, "display navPolys %d navEdges %d vmapFill %d vmapWire %d xray %d corridor %d colorMode %d radius %.0f\n", display.m_navPolys,
        display.m_navEdges, display.m_vmapFill, display.m_vmapWire, display.m_xray, display.m_corridor, display.m_colorMode, display.m_radius);

    const Overlay::FrameStats& frame = Overlay::LastFrame();
    Files::Appendf(out, "frames: update %u, render %u, overlay %u, last overlay %u fill and %u line vertices\n", s_state.m_updateFrames,
        s_state.m_renderFrames, frame.m_frames, frame.m_fillVertices, frame.m_lineVertices);

    if (s_state.m_hasStart || s_state.m_hasEnd) {
        Files::Appendf(out, "path start %s (%.2f, %.2f, %.2f) end %s (%.2f, %.2f, %.2f) type 0x%X, %zu points\n", YesNo(s_state.m_hasStart),
            s_state.m_start.x, s_state.m_start.y, s_state.m_start.z, YesNo(s_state.m_hasEnd), s_state.m_end.x, s_state.m_end.y, s_state.m_end.z,
            s_state.m_result.m_type, s_state.m_result.m_points.size());
    }

    const TileBuilder::Result& built = TileBuilder::Last();

    if (built.m_id) {
        Files::Appendf(out, "last rebuild map %u tile %d,%d ok %s written %s in %.1fs: %s\n", built.m_mapId, built.m_gx, built.m_gy, YesNo(built.m_ok),
            YesNo(built.m_written), built.m_seconds, built.m_message.c_str());
    }

    NavMesh::AppendDebug(out, camera, player ? &playerPosition : nullptr, display.m_radius);

    if (!display.m_vmapFill && !display.m_vmapWire) {
        out += "\nvmap display is off, so vmap tiles only stream once it is turned on\n";
    }

    VMap::AppendDebug(out, camera, display.m_radius);
    return out;
}

static int32_t Script_DebugReport(lua_State* L) {
    std::string report = BuildDebugReport();
    OsCreateDirectory("Logs", 0);
    FILE* file = OsFileOpenStdio(kDebugReportFile, "wb");

    if (file) {
        fwrite(report.data(), 1, report.size(), file);
        fclose(file);
    }

    bool copied = OsClipboardPutString(report.c_str()) != 0;
    lua_pushstring(L, file ? kDebugReportFile : "");
    lua_pushboolean(L, copied ? 1 : 0);
    return 2;
}

static int32_t Script_RebuildTiles(lua_State* L) {
    int32_t radius = std::clamp(static_cast<int32_t>(lua_tonumber(L, 1)), 0, 2);

    if (s_state.m_mapId == kNoMap) {
        lua_pushnumber(L, 0);
        return 1;
    }

    C3Vector camera = Runtime::CameraPosition();
    int32_t cx = Files::GridX(camera.x);
    int32_t cy = Files::GridY(camera.y);
    int32_t queued = 0;

    for (int32_t ring = 0; ring <= radius; ring++) {
        for (int32_t gx = cx - ring; gx <= cx + ring; gx++) {
            for (int32_t gy = cy - ring; gy <= cy + ring; gy++) {
                if (std::max(std::abs(gx - cx), std::abs(gy - cy)) != ring) {
                    continue;
                }

                TileBuilder::Enqueue(s_state.m_mapId, gx, gy);
                queued++;
            }
        }
    }

    Changed();
    lua_pushnumber(L, queued);
    return 1;
}

static int32_t Script_CancelBuilds(lua_State* L) {
    TileBuilder::ClearQueue();
    Changed();
    return 0;
}

static int32_t Script_GetBuild(lua_State* L) {
    lua_createtable(L, 0, 12);
    uint32_t mapId = 0;
    int32_t gx = 0;
    int32_t gy = 0;
    bool busy = TileBuilder::Current(mapId, gx, gy);
    SetField(L, "busy", busy);
    SetField(L, "gridX", static_cast<double>(gx));
    SetField(L, "gridY", static_cast<double>(gy));
    SetField(L, "queued", static_cast<double>(TileBuilder::Queued()));

    const TileBuilder::Result& last = TileBuilder::Last();
    SetField(L, "lastId", static_cast<double>(last.m_id));
    SetField(L, "lastOk", last.m_ok);
    SetField(L, "lastWritten", last.m_written);
    SetField(L, "lastMessage", last.m_message);
    SetField(L, "lastSeconds", static_cast<double>(last.m_seconds));
    return 1;
}

template <lua_CFunction Function>
static int32_t Gated(lua_State* L) {
    if (!HasAccess()) {
        return 0;
    }

    return Function(L);
}

void Apply() {
    Files::LoadSettings();
    Mode::RegisterHandler(&s_handler);

    Lua::RegisterFunction("CollisionEditor_SetActive", Gated<Script_SetActive>);
    Lua::RegisterFunction("CollisionEditor_GetRevision", Gated<Script_GetRevision>);
    Lua::RegisterFunction("CollisionEditor_GetDataPath", Gated<Script_GetDataPath>);
    Lua::RegisterFunction("CollisionEditor_SetDataPath", Gated<Script_SetDataPath>);
    Lua::RegisterFunction("CollisionEditor_Reload", Gated<Script_Reload>);
    Lua::RegisterFunction("CollisionEditor_GetState", Gated<Script_GetState>);
    Lua::RegisterFunction("CollisionEditor_GetDisplay", Gated<Script_GetDisplay>);
    Lua::RegisterFunction("CollisionEditor_SetDisplay", Gated<Script_SetDisplay>);
    Lua::RegisterFunction("CollisionEditor_GetPathSettings", Gated<Script_GetPathSettings>);
    Lua::RegisterFunction("CollisionEditor_SetPathSetting", Gated<Script_SetPathSetting>);
    Lua::RegisterFunction("CollisionEditor_GetPath", Gated<Script_GetPath>);
    Lua::RegisterFunction("CollisionEditor_GetPathPoints", Gated<Script_GetPathPoints>);
    Lua::RegisterFunction("CollisionEditor_SetPathPoint", Gated<Script_SetPathPoint>);
    Lua::RegisterFunction("CollisionEditor_PathFromPlayer", Gated<Script_PathFromPlayer>);
    Lua::RegisterFunction("CollisionEditor_SwapPath", Gated<Script_SwapPath>);
    Lua::RegisterFunction("CollisionEditor_ClearPath", Gated<Script_ClearPath>);
    Lua::RegisterFunction("CollisionEditor_GetHover", Gated<Script_GetHover>);
    Lua::RegisterFunction("CollisionEditor_GetSelection", Gated<Script_GetSelection>);
    Lua::RegisterFunction("CollisionEditor_ClearSelection", Gated<Script_ClearSelection>);
    Lua::RegisterFunction("CollisionEditor_DebugReport", Gated<Script_DebugReport>);
    Lua::RegisterFunction("CollisionEditor_RebuildTiles", Gated<Script_RebuildTiles>);
    Lua::RegisterFunction("CollisionEditor_CancelBuilds", Gated<Script_CancelBuilds>);
    Lua::RegisterFunction("CollisionEditor_GetBuild", Gated<Script_GetBuild>);
}

}
