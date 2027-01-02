#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "HoT/Animation/UnitAnimKits.h"
#include "HoT/Character/AnimationFixes.h"
#include "Engine/Source/Model2/M2Model.h"
#include "WoW/Source/Object/ObjectClient/Object_C.h"
#include "WoW/Source/Object/ObjectClient/Types.h"
#include "WoW/Source/Object/ObjectClient/Unit_C.h"
#include "WoW/Source/ObjectMgrClient/ObjectMgrClient.h"

namespace HoT::AnimKit {

static const uint32_t ROOT_BONE = 0xFFFFFFFF;
static const int32_t FULL_BODY = 0;

struct UnitEntry {
    CAnimKitManager* m_manager;
    CM2Model* m_model;
    uint32_t m_kits;
};

static std::unordered_map<uint64_t, UnitEntry> s_units;
static std::unordered_set<uint64_t> s_refresh;

static CGUnit_C* FindUnit(uint64_t guid) {
    WOWGUID id;
    id.m_guid = guid;
    return static_cast<CGUnit_C*>(ClntObjMgrObjectPtr(id, TYPE_UNIT, __FILE__, __LINE__));
}

static void KitDestroyed(CAnimKitInst** inst, void* data) {
    (void)inst;
    uint64_t guid = static_cast<const uint64_t*>(data)[0];
    auto found = s_units.find(guid);

    if (found != s_units.end() && found->second.m_kits) {
        found->second.m_kits--;
    }

    s_refresh.insert(guid);
}

static void BindModel(UnitEntry& entry, CM2Model* model) {
    if (entry.m_model == model) {
        return;
    }

    AnimKitModelOptions options;
    options.m_hookSequences = 1;
    AnimKitManagerSetModel(entry.m_manager, model, &options);
    entry.m_model = model;
}

CAnimKitManager* UnitAnimKitManager(CGUnit_C* unit, bool create) {
    if (!unit || !unit->m_worldModel) {
        return nullptr;
    }

    uint64_t guid = unit->m_obj->m_guid.m_guid;
    auto found = s_units.find(guid);

    if (found == s_units.end()) {
        if (!create) {
            return nullptr;
        }

        found = s_units.emplace(guid, UnitEntry{ AnimKitManagerCreate(), nullptr, 0 }).first;
    }

    BindModel(found->second, unit->m_worldModel);
    return found->second.m_manager;
}

AnimKitHandle UnitPlayAnimKit(CGUnit_C* unit, int32_t animKitID, int32_t instanceID, bool hold) {
    AnimKitHandle handle;
    CAnimKitManager* manager = animKitID > 0 ? UnitAnimKitManager(unit, true) : nullptr;

    if (!manager) {
        return handle;
    }

    AnimKitParams params;
    params.m_instanceID = instanceID;
    handle = AnimKitManagerPlay(manager, animKitID, 0xFFFF, &params);

    if (!handle.m_instID) {
        return handle;
    }

    uint64_t data[2] = { unit->m_obj->m_guid.m_guid, 0 };
    s_units[data[0]].m_kits++;
    AnimKitManagerAddDestroyCallback(manager, &handle, &KitDestroyed, data);

    if (!hold) {
        AnimKitManagerRelease(manager, &handle);
    }

    return handle;
}

void UnitStopAnimKit(uint64_t guid, AnimKitHandle& handle) {
    auto found = s_units.find(guid);

    if (found != s_units.end() && handle.m_instID) {
        AnimKitManagerStop(found->second.m_manager, &handle);
    }

    handle = AnimKitHandle();
}

static bool HeldSlot(const CAnimKitManager* manager, uint32_t slot) {
    if (slot >= manager->m_boneSets.size()) {
        return false;
    }

    const AnimKitBoneSetInst& boneSet = manager->m_boneSets[slot];
    return boneSet.m_bones[0] || boneSet.m_bones[1];
}

bool UnitAnimKitHoldsBone(CGUnit_C* unit, CM2Model* model, uint32_t boneId) {
    if (s_units.empty() || !unit) {
        return false;
    }

    auto found = s_units.find(unit->m_obj->m_guid.m_guid);

    if (found == s_units.end() || !found->second.m_kits || found->second.m_model != model) {
        return false;
    }

    const CAnimKitManager* manager = found->second.m_manager;
    int32_t set = (boneId == ROOT_BONE || boneId == KEY_BONE_ROOT) ? FULL_BODY : AnimKitResolveBoneSetForBone(boneId);
    const AnimKitBoneSetInfo* info = set >= 0 ? AnimKitBoneSetGetInfo(static_cast<uint32_t>(set)) : nullptr;

    if (!info) {
        return false;
    }

    // Retail movement outranks the full body part of a spell kit, so the legs keep running under it.
    bool moving = HoT::Animation::MovesLowerBody(unit);
    uint32_t mask = info->m_ancestors | (1u << static_cast<uint32_t>(set));

    for (uint32_t slot = 0; slot < 32; slot++) {
        if (!(mask & (1u << slot)) || (moving && slot == FULL_BODY)) {
            continue;
        }

        if (HeldSlot(manager, slot)) {
            return true;
        }
    }

    return false;
}

void UnitAnimKitsUpdate() {
    for (auto it = s_units.begin(); it != s_units.end();) {
        CGUnit_C* unit = FindUnit(it->first);

        if (!unit || !unit->m_worldModel) {
            AnimKitManagerDelete(it->second.m_manager);
            s_refresh.erase(it->first);
            it = s_units.erase(it);
            continue;
        }

        BindModel(it->second, unit->m_worldModel);
        ++it;
    }

    if (s_refresh.empty()) {
        return;
    }

    std::vector<uint64_t> refresh(s_refresh.begin(), s_refresh.end());
    s_refresh.clear();

    for (uint64_t guid : refresh) {
        CGUnit_C* unit = FindUnit(guid);

        if (unit) {
            unit->UpdateBaseAnimation(PLAY_NONE, ALL);
        }
    }
}

void UnitAnimKitsShutdown() {
    for (auto& entry : s_units) {
        AnimKitManagerDelete(entry.second.m_manager);
    }

    s_units.clear();
    s_refresh.clear();
}

}
