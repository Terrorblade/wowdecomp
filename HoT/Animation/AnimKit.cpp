#include "HoT/Animation/AnimKit.h"
#include "HoT/Animation/UnitAnimKits.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include "Engine/Source/Model2/M2Data.h"
#include "Engine/Source/Model2/M2Model.h"
#include "Engine/Source/Model2/M2Scene.h"
#include "Engine/Source/Model2/M2Shared.h"
#include "Engine/Source/Model2/Types.h"
#include "Engine/Source/Os/TimeManager.h"
#include "Engine/Source/Tempest/CRandom.h"
#include "HoT/Core/Log.h"
#include "HoT/Core/Modules.h"
#include "HoT/DB/Custom.h"
#include "HoT/DB/Tables.h"
#include "WoW/Source/DB/DBClient/DBClient.h"
#include "WoW/Source/DB/Rec/AnimationDataRec.h"

namespace HoT::AnimKit {

using HoT::DB::RetailAnimKitBoneSetAliasRec;
using HoT::DB::RetailAnimKitBoneSetRec;
using HoT::DB::RetailAnimKitConfigBoneSetRec;
using HoT::DB::RetailAnimKitConfigRec;
using HoT::DB::RetailAnimKitPriorityRec;
using HoT::DB::RetailAnimKitRec;
using HoT::DB::RetailAnimKitSegmentRec;
using HoT::DB::g_retailAnimKitBoneSetAliasDB;
using HoT::DB::g_retailAnimKitBoneSetDB;
using HoT::DB::g_retailAnimKitConfigBoneSetDB;
using HoT::DB::g_retailAnimKitConfigDB;
using HoT::DB::g_retailAnimKitDB;
using HoT::DB::g_retailAnimKitPriorityDB;
using HoT::DB::g_retailAnimKitSegmentDB;

struct AnimFallbackEntry {
    uint16_t m_anim;
    uint16_t m_flags;
};

struct AnimFallbackPath {
    uint16_t m_anim;
    uint8_t m_count;
    uint8_t m_required;
    const AnimFallbackEntry* m_entries;
};

struct AnimKitResolvedSequence {
    uint16_t m_id = 0;
    uint8_t m_direction = 0;
    uint8_t m_flag80 = 0;
    uint8_t m_fallback = 0;
};

// Retail M2AnimationInfo, the per bone state AnimKit reads back from the model.
struct AnimKitAnimInfo {
    uint32_t m_animation = 0xFFFFFFFF;
    uint32_t m_variation = 0;
    uint32_t m_time = 0;
    uint32_t m_lastTime = 0;
    float m_speed = 0.0f;
    int32_t m_startTime = 0;
    int32_t m_endTime = 0;
    uint16_t m_blendRemaining = 0;
    uint16_t m_sequence = 0xFFFF;
    uint32_t m_sequenceFlags = 0;
    uint8_t m_flags = 0;
    int32_t m_loops = 0;
    C44Matrix m_matrix;
    uint8_t m_blendType = 0;
    uint16_t m_blendTime = 0;
    float m_blendWeight = 0.0f;
};

struct AnimKitBoneSetLayer {
    uint8_t m_flags = 0;
    std::vector<AnimKitSegmentBoneSetInst*> m_list;
};

struct AnimKitBoneSetWork {
    AnimKitBoneSetLayer m_layers[2];
};

struct AnimKitBoneGroup {
    uint32_t m_bone;
    const uint32_t* m_begin;
    const uint32_t* m_end;
};

using AnimKitSegmentQueue = std::vector<AnimKitSegmentInst*>;
using AnimKitBoneSetWorkArray = std::vector<AnimKitBoneSetWork>;
using AnimKitSegmentList = std::vector<AnimKitSegmentInst*>;
using AnimKitInstList = std::vector<CAnimKitInst*>;

static const float s_tempestEpsilon = 2.3841858e-7f;

static AnimKitList<CAnimKitInst> s_animKitPendingInsts;
static AnimKitList<AnimKitSegmentInst> s_animKitPendingSegments;
static AnimKitList<AnimKitSegmentBoneSetInst> s_animKitPendingSegmentBoneSets;
static AnimKitList<CAnimKitManager> s_animKitActiveManagers;
static AnimKitList<CAnimKitManager> s_animKitIdleManagers;
static int32_t s_animKitInitialized;
static bool s_animKitUpdating;
static uint32_t s_animKitUpdateTime;
static uint32_t s_animKitNextManagerID;
static int32_t s_animKitStopNested;
static int32_t s_animKitBoneSetIndex[0x12A];
static uint32_t s_animKitBoneSetCount;
static AnimKitBoneSetInfo s_animKitBoneSets[32];
static uint16_t s_animationCount;
static std::vector<uint16_t> s_animKitBehaviorTiers[5];
static const uint8_t s_animKitBehaviorTierFallback[5] = { 0, 0, 3, 0, 0 };
static uint32_t s_visualInstanceKindMask;
static uint32_t s_visualInstanceKindShift;
static uint32_t s_visualInstanceCounterMask;

static const AnimFallbackEntry s_fallback229[] = { { 229, 0 }, { 193, 0 }, { 548, 0 }, { 41, 0 }, { 532, 0 }, { 0, 0 } };
static const AnimFallbackEntry s_fallback422[] = { { 422, 0 }, { 229, 0 }, { 193, 0 }, { 548, 0 }, { 41, 0 }, { 532, 0 }, { 0, 0 } };
static const AnimFallbackEntry s_fallback240[] = { { 240, 0 }, { 229, 0 }, { 193, 0 }, { 548, 0 }, { 41, 0 }, { 532, 0 }, { 0, 0 } };
static const AnimFallbackEntry s_fallback241[] = { { 241, 0 }, { 229, 0 }, { 193, 0 }, { 548, 0 }, { 41, 0 }, { 532, 0 }, { 0, 0 } };
static const AnimFallbackEntry s_fallback320[] = { { 320, 0 }, { 91, 0 }, { 0, 0 } };
static const AnimFallbackEntry s_fallback364[] = { { 364, 0 }, { 271, 0 }, { 233, 0 }, { 229, 0 }, { 135, 0 }, { 556, 0 }, { 560, 0 }, { 558, 0 }, { 42, 0 }, { 540, 0 }, { 544, 0 }, { 542, 0 }, { 4, 0 }, { 0, 0 } };
static const AnimFallbackEntry s_fallback558[] = { { 558, 0 }, { 556, 0 }, { 560, 0 }, { 542, 0 }, { 540, 0 }, { 544, 0 }, { 364, 0 }, { 135, 0 }, { 531, 0 }, { 525, 0 }, { 527, 0 }, { 530, 0 }, { 524, 0 }, { 526, 0 }, { 42, 0 }, { 229, 0 }, { 0, 0 } };
static const AnimFallbackEntry s_fallback360[] = { { 360, 0 }, { 230, 0 }, { 131, 0 }, { 1, 0 }, { 0, 0 } };
static const AnimFallbackEntry s_fallback361[] = { { 361, 0 }, { 360, 0x20 }, { 235, 0xFFFF }, { 230, 0x20 }, { 132, 0xFFFF }, { 131, 0x20 }, { 6, 0xFFFF }, { 1, 0x20 }, { 0, 0 } };
static const AnimFallbackEntry s_fallbackMounted148[] = { { 148, 0 }, { 146, 0x10 }, { 150, 0xFFFF }, { 0, 0 } };
static const AnimFallbackEntry s_fallbackMounted146[] = { { 146, 0 }, { 148, 0x10 }, { 0, 0xFFFF } };
static const AnimFallbackEntry s_fallbackMounted149[] = { { 149, 0 }, { 148, 0x20 }, { 146, 0x10 }, { 151, 0xFFFF }, { 0, 0 } };
static const AnimFallbackEntry s_fallbackMounted147[] = { { 147, 0 }, { 146, 0x20 }, { 148, 0x10 }, { 0, 0xFFFF }, { 0, 0 } };

static const AnimFallbackPath s_animFallbackPaths[] = {
    { 229, 6, 1, s_fallback229 },
    { 422, 7, 3, s_fallback422 },
    { 240, 7, 2, s_fallback240 },
    { 241, 7, 2, s_fallback241 },
    { 320, 3, 2, s_fallback320 },
    { 364, 14, 6, s_fallback364 },
    { 558, 17, 5, s_fallback558 },
    { 360, 5, 3, s_fallback360 },
    { 361, 9, 5, s_fallback361 },
};

static const AnimFallbackPath s_animFallbackPathsMounted[] = {
    { 148, 4, 4, s_fallbackMounted148 },
    { 146, 3, 3, s_fallbackMounted146 },
    { 149, 5, 5, s_fallbackMounted149 },
    { 147, 5, 5, s_fallbackMounted147 },
};

static const uint32_t s_animKitBoneGroup8[] = { 8, 9, 10, 11, 12, 86, 87 };
static const uint32_t s_animKitBoneGroup13[] = { 13, 14, 15, 16, 17, 88, 89 };
static const uint32_t s_animKitBoneGroup193[] = { 193, 194, 195, 196, 197, 198, 199, 200, 201, 202, 203, 204, 205, 206, 207, 208, 209, 210, 211, 212, 213, 214, 215, 216, 217, 218, 219, 220, 221, 222, 223, 224, 225, 226, 227 };
static const uint32_t s_animKitBoneGroup228[] = { 228, 229, 230, 231, 232, 233, 234, 235, 236, 237, 238, 239, 240, 241, 242, 243, 244, 245, 246, 247, 248, 249, 250, 251, 252, 253, 254, 255, 256, 257, 258, 259, 260, 261, 262, 263, 264 };

static const AnimKitModelOptions s_animKitDefaultModelOptions;
static const int32_t s_animKitLowerBoneSets[8] = { 8, 13, 1, 0, 3, 2, 4, -1 };
static const int32_t s_animKitUpperBoneSets[2] = { 4, -1 };

extern const int32_t s_cloneBoneSets[9] = { -1, 0, 1, 2, 3, 4, 5, 6, 7 };

// Lookups retail keeps in the DB2 parent indexes, built once from the client tables and again on a reload.
static std::unordered_map<int32_t, std::vector<const RetailAnimKitSegmentRec*>> s_segmentsByKit;
static std::unordered_map<int32_t, std::vector<const RetailAnimKitConfigBoneSetRec*>> s_configBoneSetsByConfig;
static std::unordered_map<int32_t, int32_t> s_boneSetAliases;
static std::unordered_map<int32_t, RetailAnimKitRec> s_animKitRows;
static std::unordered_map<int32_t, RetailAnimKitConfigRec> s_animKitConfigRows;
static std::unordered_map<int32_t, RetailAnimKitSegmentRec> s_animKitSegmentRows;

static const std::vector<const RetailAnimKitSegmentRec*> s_noSegments;
static const std::vector<const RetailAnimKitConfigBoneSetRec*> s_noConfigBoneSets;

static uint32_t AnimKitRotl(uint32_t value, int32_t count) {
    count &= 31;
    return count ? (value << count) | (value >> (32 - count)) : value;
}

static uint32_t AnimKitRotr(uint32_t value, int32_t count) {
    count &= 31;
    return count ? (value >> count) | (value << (32 - count)) : value;
}

// ClientDbRead widths for the retail tables, a missing record reads as zero like the retail readers.
static int32_t AnimKitDuration(const RetailAnimKitRec* record) {
    return record ? int32_t(record->m_oneShotDuration) : 0;
}

static uint16_t AnimKitStopKit(const RetailAnimKitRec* record) {
    return record ? uint16_t(record->m_oneShotStopAnimKitID) : 0;
}

static uint16_t SegmentParent(const RetailAnimKitSegmentRec* record) {
    return record ? uint16_t(record->m_parentAnimKitID) : 0;
}

static uint8_t SegmentOrder(const RetailAnimKitSegmentRec* record) {
    return record ? uint8_t(record->m_orderIndex) : 0;
}

static uint16_t SegmentAnim(const RetailAnimKitSegmentRec* record) {
    return record ? uint16_t(record->m_animID) : 0;
}

static int32_t SegmentStartTime(const RetailAnimKitSegmentRec* record) {
    return record ? int32_t(record->m_animStartTime) : 0;
}

static uint16_t SegmentConfig(const RetailAnimKitSegmentRec* record) {
    return record ? uint16_t(record->m_animKitConfigID) : 0;
}

static uint8_t SegmentStartCondition(const RetailAnimKitSegmentRec* record) {
    return record ? uint8_t(record->m_startCondition) : 0;
}

static uint8_t SegmentStartParam(const RetailAnimKitSegmentRec* record) {
    return record ? uint8_t(record->m_startConditionParam) : 0;
}

static int32_t SegmentStartDelay(const RetailAnimKitSegmentRec* record) {
    return record ? int32_t(record->m_startConditionDelay) : 0;
}

static uint8_t SegmentEndCondition(const RetailAnimKitSegmentRec* record) {
    return record ? uint8_t(record->m_endCondition) : 0;
}

static int32_t SegmentEndParam(const RetailAnimKitSegmentRec* record) {
    return record ? int32_t(record->m_endConditionParam) : 0;
}

static int32_t SegmentEndDelay(const RetailAnimKitSegmentRec* record) {
    return record ? int32_t(record->m_endConditionDelay) : 0;
}

static float SegmentSpeed(const RetailAnimKitSegmentRec* record) {
    return record ? record->m_speed : 0.0f;
}

static int32_t SegmentFlags(const RetailAnimKitSegmentRec* record) {
    return record ? int32_t(record->m_segmentFlags) : 0;
}

static uint8_t SegmentForcedVariation(const RetailAnimKitSegmentRec* record) {
    return record ? uint8_t(record->m_forcedVariation) : 0;
}

static int32_t SegmentOverrideFlags(const RetailAnimKitSegmentRec* record) {
    return record ? int32_t(record->m_overrideConfigFlags) : 0;
}

static uint8_t SegmentLoopTo(const RetailAnimKitSegmentRec* record) {
    return record ? uint8_t(record->m_loopToSegmentIndex) : 0;
}

static uint16_t SegmentBlendIn(const RetailAnimKitSegmentRec* record) {
    return record ? uint16_t(record->m_blendInTimeMs) : 0;
}

static uint16_t SegmentBlendOut(const RetailAnimKitSegmentRec* record) {
    return record ? uint16_t(record->m_blendOutTimeMs) : 0;
}

static int32_t ConfigFlags(const RetailAnimKitConfigRec* record) {
    return record ? int32_t(record->m_configFlags) : 0;
}

static uint8_t ConfigBoneSetBoneSet(const RetailAnimKitConfigBoneSetRec* record) {
    return record ? uint8_t(record->m_animKitBoneSetID) : 0;
}

static uint16_t ConfigBoneSetPriority(const RetailAnimKitConfigBoneSetRec* record) {
    return record ? uint16_t(record->m_animKitPriorityID) : 0;
}

static int32_t BoneSetBoneData(const RetailAnimKitBoneSetRec* record) {
    return record ? record->m_boneDataID : 0;
}

static uint8_t BoneSetParent(const RetailAnimKitBoneSetRec* record) {
    return record ? uint8_t(record->m_parentAnimKitBoneSetID) : 0;
}

static uint8_t BoneSetAlt(const RetailAnimKitBoneSetRec* record) {
    return record ? uint8_t(record->m_altAnimKitBoneSetID) : 0;
}

static int32_t BoneSetAltBoneData(const RetailAnimKitBoneSetRec* record) {
    return record ? record->m_altBoneDataID : 0;
}

static uint8_t PriorityValue(const RetailAnimKitPriorityRec* record) {
    return record ? uint8_t(record->m_priority) : 0;
}

// Retail AnimationData fields 0 FallbackAnimationID, 1 BehaviorTier, 2 BehaviorID and Flags[0]. Flags[1] has no 3.3.5 column and AnimKit never reads it.
static uint16_t AnimationDataFallback(const AnimationDataRec* record) {
    return record ? uint16_t(record->m_fallback) : 0;
}

static uint8_t AnimationDataTier(const AnimationDataRec* record) {
    return record ? uint8_t(record->m_behaviorTier) : 0;
}

static uint16_t AnimationDataBehavior(const AnimationDataRec* record) {
    return record ? uint16_t(record->m_behaviorID) : 0;
}

static uint32_t AnimationDataGetFlags(const AnimationDataRec* record, uint32_t index) {
    return record && !index ? uint32_t(record->m_flags) : 0;
}

static const AnimationDataRec* AnimationDataFindRecord(int32_t id) {
    return g_animationDataDB.GetRecord(id);
}

static const std::vector<const RetailAnimKitSegmentRec*>& AnimKitSegmentsOf(int32_t animKitID) {
    auto it = s_segmentsByKit.find(animKitID);
    return it != s_segmentsByKit.end() ? it->second : s_noSegments;
}

static const std::vector<const RetailAnimKitConfigBoneSetRec*>& AnimKitConfigBoneSetsOf(int32_t configID) {
    auto it = s_configBoneSetsByConfig.find(configID);
    return it != s_configBoneSetsByConfig.end() ? it->second : s_noConfigBoneSets;
}

static uint32_t AnimKitSegmentCount(int32_t animKitID) {
    return uint32_t(AnimKitSegmentsOf(animKitID).size());
}

static void AnimKitBuildSegmentLookup() {
    s_segmentsByKit.clear();

    for (int32_t i = 0; i < g_retailAnimKitSegmentDB.m_numRecords; ++i) {
        const RetailAnimKitSegmentRec* record = g_retailAnimKitSegmentDB.GetRecordByIndex(i);

        if (record) {
            s_segmentsByKit[SegmentParent(record)].push_back(record);
        }
    }

    for (auto& entry : s_segmentsByKit) {
        std::stable_sort(entry.second.begin(), entry.second.end(), [](const RetailAnimKitSegmentRec* a, const RetailAnimKitSegmentRec* b) {
            if (SegmentOrder(a) != SegmentOrder(b)) {
                return SegmentOrder(a) < SegmentOrder(b);
            }

            return a->m_id < b->m_id;
        });
    }
}

static void AnimKitBuildConfigBoneSetLookup() {
    s_configBoneSetsByConfig.clear();

    for (int32_t i = 0; i < g_retailAnimKitConfigBoneSetDB.m_numRecords; ++i) {
        const RetailAnimKitConfigBoneSetRec* record = g_retailAnimKitConfigBoneSetDB.GetRecordByIndex(i);

        if (record) {
            s_configBoneSetsByConfig[record->m_parentAnimKitConfigID].push_back(record);
        }
    }

    for (auto& entry : s_configBoneSetsByConfig) {
        std::stable_sort(entry.second.begin(), entry.second.end(), [](const RetailAnimKitConfigBoneSetRec* a, const RetailAnimKitConfigBoneSetRec* b) {
            return a->m_id < b->m_id;
        });
    }
}

static void AnimKitBuildAliasLookup() {
    s_boneSetAliases.clear();

    for (int32_t i = 0; i < g_retailAnimKitBoneSetAliasDB.m_numRecords; ++i) {
        const RetailAnimKitBoneSetAliasRec* record = g_retailAnimKitBoneSetAliasDB.GetRecordByIndex(i);

        if (record) {
            s_boneSetAliases.emplace(record->m_boneDataID, record->m_animKitBoneSetID);
        }
    }
}

template <class Rec>
static void AnimKitSnapshotRows(const WowClientDB<Rec>& db, std::unordered_map<int32_t, Rec>& rows) {
    rows.clear();

    for (int32_t i = 0; i < db.m_numRecords; ++i) {
        const Rec* record = db.GetRecordByIndex(i);

        if (record) {
            rows[record->m_id] = *record;
        }
    }
}

// Ids whose row was added, removed or changed since the last snapshot, the rows the retail OnRecord callbacks fire for.
template <class Rec>
static std::vector<int32_t> AnimKitChangedRows(const WowClientDB<Rec>& db, std::unordered_map<int32_t, Rec>& rows) {
    std::unordered_map<int32_t, Rec> previous;
    previous.swap(rows);
    AnimKitSnapshotRows(db, rows);
    std::vector<int32_t> changed;

    for (const auto& entry : rows) {
        auto it = previous.find(entry.first);

        if (it == previous.end() || memcmp(&it->second, &entry.second, sizeof(Rec)) != 0) {
            changed.push_back(entry.first);
        }
    }

    for (const auto& entry : previous) {
        if (!rows.count(entry.first)) {
            changed.push_back(entry.first);
        }
    }

    std::sort(changed.begin(), changed.end());
    return changed;
}

// CM2Model adapter. Each helper stands in for one retail CM2Model virtual, named in the comment above it.
// Retail waits for the model to load inside most of these. The 3.3.5 engine would block the main thread there, so an unloaded model reads as empty.
static bool AnimKitModelLoaded(CM2Model* model) {
    return model && (model->m_fFlags & M2_INITIALIZED) != 0;
}

static int32_t AnimKitModelTime(CM2Model* model) {
    if (model && model->m_scene) {
        return int32_t(model->m_scene->m_time);
    }

    return 0;
}

static M2Data* AnimKitModelData(CM2Model* model) {
    return AnimKitModelLoaded(model) && model->m_shared ? model->m_shared->m_data : nullptr;
}

static uint32_t AnimKitModelBoneIndex(const M2Data* data, uint32_t bone) {
    if (bone == 0xFFFFFFFF) {
        return 0;
    }

    return bone < data->m_boneIndicesById.m_count ? data->m_boneIndicesById[bone] : 0xFFFF;
}

static bool AnimKitModelProcessing(CM2Model* model) {
    return (model->m_scene->m_flags & CM2Scene::PROCESSING_CALLBACKS) != 0;
}

// Unknown080
static bool AnimKitModelHasBone(CM2Model* model, uint32_t bone) {
    M2Data* data = AnimKitModelData(model);

    if (!data || !data->m_bones.m_count) {
        return false;
    }

    return bone == 0xFFFFFFFF || (bone < data->m_boneIndicesById.m_count && data->m_boneIndicesById[bone] != 0xFFFF);
}

// Unknown018 with 0x100 and 0xFFFF, the exact sequence and no fallback.
static bool AnimKitModelHasSequence(CM2Model* model, int32_t anim) {
    M2Data* data = AnimKitModelData(model);
    return data && model->HasSequence(data, uint32_t(anim)) != 0;
}

// Retail M2ResolveSequence: the AnimationData fallback chain bounded by the 0x74A retail animation count, with reverse, freeze and 0x80 flags.
static void AnimKitModelResolveSequence(CM2Model* model, const M2Data* data, uint32_t id, AnimKitResolvedSequence* resolved) {
    std::vector<uint8_t> visited(0x74A, 0);
    resolved->m_fallback = 0;
    uint8_t result = 0;
    uint8_t direction = 1;
    int32_t accumulated = 0;
    uint32_t flag80 = 0;
    int32_t sign = 1;
    bool resolvedDirection = false;

    while (!model->HasSequence(data, id)) {
        const AnimationDataRec* row = AnimationDataFindRecord(int32_t(id));

        if (id >= 0x74A || visited[id] || !row || id == AnimationDataFallback(row)) {
            if (!model->HasSequence(data, 0)) {
                id = 147;

                if (!model->HasSequence(data, 147)) {
                    id = data->m_sequences.m_count ? data->m_sequences[0].m_id : 0;
                }
            } else {
                id = 0;
            }

            direction = 0;
            resolved->m_fallback = 1;
            resolvedDirection = true;
            break;
        }

        visited[id] = 1;
        id = AnimationDataFallback(row);
        uint32_t flags = AnimationDataGetFlags(row, 0);
        int32_t total = (flags & 0x10) ? accumulated + sign : accumulated;
        int32_t next = (flags & 0x10) ? -sign : sign;
        accumulated = (flags & 0x20) ? next + total : total;
        sign = (flags & 0x20) ? 0 : next;
        direction = 1;

        if (flags & 0x80) {
            flag80 = 1;
        }
    }

    if (!resolvedDirection) {
        if (sign <= 0) {
            if (sign >= 0) {
                direction = uint8_t((accumulated > 0) + 2);
            }
        } else {
            direction = 0;
        }
    }

    if (id) {
        result = direction;
    }

    resolved->m_id = uint16_t(id);
    resolved->m_direction = result;
    resolved->m_flag80 = uint8_t(flag80);
}

// Unknown070
static int32_t AnimKitModelResolve(CM2Model* model, int32_t anim, AnimKitResolvedSequence* resolved) {
    if (uint32_t(anim) >= 0x74A) {
        return -1;
    }

    M2Data* data = AnimKitModelData(model);

    if (!data) {
        return -1;
    }

    AnimKitResolvedSequence local;
    AnimKitResolvedSequence* target = resolved ? resolved : &local;
    AnimKitModelResolveSequence(model, data, uint32_t(anim), target);

    if (target->m_fallback) {
        return -1;
    }

    return target->m_id;
}

// Unknown030
static int32_t AnimKitModelRepeatCount(CM2Model* model, int32_t anim, int32_t variation) {
    M2Data* data = AnimKitModelData(model);

    if (!data) {
        return -1;
    }

    uint16_t sequence = model->FindSequenceIndex(data, uint32_t(anim), variation);

    if (sequence == 0xFFFF) {
        return -1;
    }

    M2Sequence* entry = &data->m_sequences[sequence];
    uint32_t replayMin = entry->m_replay.m_l;
    uint32_t result = replayMin + int32_t(entry->m_replay.m_h - replayMin) * rand() / 0x8000;

    if (!result) {
        return 1;
    }

    return int32_t(result);
}

// Unknown040
static uint32_t AnimKitModelVariationCount(CM2Model* model, uint32_t anim) {
    M2Data* data = AnimKitModelData(model);

    if (!data) {
        return 0;
    }

    uint16_t index = model->FindSequenceIndex(data, anim, 0);

    if (index == 0xFFFF) {
        return 0;
    }

    uint32_t count = 1;

    for (uint16_t next = data->m_sequences[index].m_variationNext; next != 0xFFFF && next < data->m_sequences.m_count; next = data->m_sequences[next].m_variationNext) {
        ++count;
    }

    return count;
}

// Unknown048, only the move speed is read.
static float AnimKitModelMoveSpeed(CM2Model* model, int32_t anim, uint32_t variation) {
    M2Data* data = AnimKitModelData(model);

    if (!data) {
        return 0.0f;
    }

    AnimKitResolvedSequence resolved;
    AnimKitModelResolveSequence(model, data, uint32_t(anim), &resolved);
    uint16_t sequence = model->FindSequenceIndex(data, resolved.m_id, int32_t(variation));
    return sequence == 0xFFFF ? 0.0f : data->m_sequences[sequence].m_moveSpeed;
}

// Unknown058
static int32_t AnimKitModelDuration(CM2Model* model, int32_t anim, uint32_t variation) {
    M2Data* data = AnimKitModelData(model);

    if (!data) {
        return 0;
    }

    AnimKitResolvedSequence resolved;
    AnimKitModelResolveSequence(model, data, uint32_t(anim), &resolved);
    uint16_t sequence = model->FindSequenceIndex(data, resolved.m_id, int32_t(variation));

    if (sequence == 0xFFFF) {
        return 0;
    }

    return int32_t(data->m_sequences[sequence].m_duration);
}

// GetRandomSequenceVariation
static int32_t AnimKitModelRandomVariation(CM2Model* model, int32_t anim) {
    M2Data* data = AnimKitModelData(model);

    if (!data) {
        return -1;
    }

    uint32_t index = model->FindSequenceIndex(data, uint32_t(anim), 0);

    if (index >= data->m_sequences.m_count) {
        return -1;
    }

    int32_t variation = 0;
    int32_t roll = rand();

    while (roll >= int32_t(data->m_sequences[index].m_frequency)) {
        roll -= data->m_sequences[index].m_frequency;
        index = data->m_sequences[index].m_variationNext;
        ++variation;

        if (index == 0xFFFF || index >= data->m_sequences.m_count) {
            return 0;
        }
    }

    return variation;
}

// Unknown0C8
static int32_t AnimKitModelKeyBone(CM2Model* model, uint32_t index) {
    M2Data* data = AnimKitModelData(model);

    if (!data || index >= data->m_bones.m_count) {
        return -1;
    }

    return data->m_bones[index].m_boneId;
}

// Unknown0D0
static uint16_t AnimKitModelBoneIndexOf(CM2Model* model, uint32_t bone) {
    M2Data* data = AnimKitModelData(model);

    if (!data) {
        return 0xFFFF;
    }

    return uint16_t(AnimKitModelBoneIndex(data, bone));
}

// Unknown0D8
static bool AnimKitModelBoneHasIndex(CM2Model* model, uint32_t bone) {
    M2Data* data = AnimKitModelData(model);

    if (!data || bone == 0xFFFFFFFF) {
        return false;
    }

    uint32_t index = AnimKitModelBoneIndex(data, bone);
    return index && index < data->m_bones.m_count;
}

// Unknown0F8
static uint32_t AnimKitModelBoneFlags(CM2Model* model, uint32_t bone) {
    M2Data* data = AnimKitModelData(model);

    if (!data) {
        return 0;
    }

    uint32_t index = AnimKitModelBoneIndex(data, bone);
    return index < data->m_bones.m_count ? model->m_bones[index].m_flags : 0;
}

// Unknown108
static void AnimKitModelSetBoneFlags(CM2Model* model, uint32_t bone, uint32_t flags, uint32_t mask) {
    model->SetBoneFlags(bone, flags, mask);
}

// Unknown1A8
static void AnimKitModelSetTransform(CM2Model* model, uint32_t bone, const C44Matrix* matrix) {
    model->SetBoneProceduralTransform(bone, *matrix);
}

// Unknown1B0
static const C44Matrix* AnimKitModelGetTransform(CM2Model* model, C44Matrix* matrix, uint32_t bone) {
    M2Data* data = AnimKitModelData(model);

    if (data) {
        uint32_t index = AnimKitModelBoneIndex(data, bone);

        if (index < data->m_bones.m_count && model->m_bones[index].m_proceduralTransform) {
            *matrix = *model->m_bones[index].m_proceduralTransform;
        }
    }

    return matrix;
}

// The time a bone sequence shows now, retail uses the start offset as the wrap period.
static uint32_t AnimKitModelSequenceTime(CM2Model* model, const M2ModelBoneSeq* sequence, int32_t now) {
    int32_t period = int32_t(sequence->m_startOffset);
    int32_t start = int32_t(sequence->m_startTime);
    int32_t time;

    if (sequence->m_speed == 1.0f) {
        time = now + period - start;
    } else {
        time = period + int32_t(float(now - start) * sequence->m_speed);
    }

    if (period && time < 0) {
        do {
            time += period;
        } while (time < 0);
    }

    return time >= 0 ? uint32_t(time) : 0;
}

// Unknown118. The 3.3.5 bones keep no blend type or per call weight, the blend time reads back from the blend duration.
static int32_t AnimKitModelGetAnimInfo(CM2Model* model, uint32_t bone, AnimKitAnimInfo* info) {
    M2Data* data = AnimKitModelData(model);

    if (!data) {
        return 0;
    }

    uint32_t index = AnimKitModelBoneIndex(data, bone);

    if (index >= data->m_bones.m_count) {
        return 0;
    }

    M2ModelBone* state = &model->m_bones[index];
    const M2ModelBoneSeq* sequence = &state->m_sequence;
    bool own = sequence->m_sequenceIndex != 0xFFFF;
    info->m_animation = own ? state->m_sequenceId : 0xFFFFFFFF;
    uint8_t flags = uint8_t((info->m_flags & ~4) | (((state->m_flags >> 7) & 1) << 2));
    info->m_flags = flags;
    info->m_blendType = 0;
    info->m_blendTime = 0;

    if (state->m_secondarySequence.m_sequenceIndex != 0xFFFF && state->m_invBlendDuration > 0.0f) {
        info->m_blendTime = uint16_t(int32_t(1.0f / state->m_invBlendDuration));
    }

    info->m_blendWeight = state->m_blendWeightMax;
    info->m_variation = state->m_variationIndex;
    info->m_sequence = 0xFFFF;
    info->m_sequenceFlags = 0;

    if (!own) {
        uint32_t parent = data->m_bones[index].m_parentIndex;

        while (parent < data->m_bones.m_count && model->m_bones[parent].m_sequence.m_sequenceIndex == 0xFFFF) {
            parent = data->m_bones[parent].m_parentIndex;
        }

        if (parent >= data->m_bones.m_count) {
            parent = 0;
        }

        sequence = &model->m_bones[parent].m_sequence;
    }

    if (sequence->m_sequenceIndex != 0xFFFF || own) {
        int32_t now = AnimKitModelTime(model);
        uint32_t clamped = AnimKitModelSequenceTime(model, sequence, now);
        info->m_time = clamped;
        info->m_lastTime = sequence->m_currentTime;
        info->m_speed = sequence->m_speed;
        info->m_startTime = int32_t(sequence->m_startTime);
        info->m_endTime = int32_t(sequence->m_endTime);
        flags = uint8_t((flags & 0xFE) | (sequence->m_finished != 0));
        uint8_t done = 0;

        if (sequence->m_sequenceIndex < data->m_sequences.m_count && clamped >= data->m_sequences[sequence->m_sequenceIndex].m_duration) {
            done = 2;
        }

        info->m_flags = uint8_t(done | (flags & 0xFD));
        info->m_sequence = sequence->m_sequenceIndex;

        if (sequence->m_sequenceIndex < data->m_sequences.m_count) {
            info->m_sequenceFlags = data->m_sequences[sequence->m_sequenceIndex].m_flags;
        }

        info->m_blendRemaining = 0;

        if (int32_t(state->m_blendEndTime) > info->m_startTime) {
            info->m_blendRemaining = uint16_t(int32_t(state->m_blendEndTime) - info->m_startTime);
        }

        info->m_loops = int32_t(sequence->m_repeatCount);

        if (state->m_proceduralTransform) {
            info->m_matrix = *state->m_proceduralTransform;
        }
    }

    return 1;
}

// Unknown120
static int32_t AnimKitModelGetBoneAnim(CM2Model* model, uint32_t bone) {
    M2Data* data = AnimKitModelData(model);

    if (!data) {
        return 0;
    }

    uint32_t index = AnimKitModelBoneIndex(data, bone);

    if (index >= data->m_bones.m_count) {
        return 0;
    }

    M2ModelBone* state = &model->m_bones[index];
    return state->m_sequence.m_sequenceIndex != 0xFFFF ? int32_t(state->m_sequenceId) : -1;
}

// Unknown128
static int32_t AnimKitModelGetIndexAnim(CM2Model* model, uint32_t index) {
    M2Data* data = AnimKitModelData(model);

    if (!data || index >= data->m_bones.m_count) {
        return 0;
    }

    M2ModelBone* state = &model->m_bones[index];
    return state->m_sequence.m_sequenceIndex != 0xFFFF ? int32_t(state->m_sequenceId) : -1;
}

// Unknown148
static int32_t AnimKitModelPrimaryTime(CM2Model* model, uint32_t bone) {
    M2Data* data = AnimKitModelData(model);

    if (!data) {
        return 0;
    }

    uint32_t index = AnimKitModelBoneIndex(data, bone);

    if (index >= data->m_bones.m_count) {
        return 0;
    }

    uint32_t now = model->m_scene->m_time;
    int32_t time = AnimKitModelProcessing(model) ? int32_t(now) : int32_t(now + 1);
    const M2ModelBoneSeq* sequence = &model->m_bones[index].m_sequence;
    int32_t elapsed = time - int32_t(sequence->m_startTime);
    int32_t offset = int32_t(sequence->m_startOffset);

    if (sequence->m_speed != 1.0f) {
        elapsed = int32_t(float(elapsed) * sequence->m_speed);
    }

    elapsed += offset;

    if (offset) {
        while (elapsed < 0) {
            elapsed += offset;
        }
    }

    return elapsed >= 0 ? elapsed : 0;
}

// Unknown1B8
static bool AnimKitModelEventTime(CM2Model* model, int32_t anim, uint32_t hash, uint32_t* time) {
    M2Data* data = AnimKitModelData(model);

    if (!data) {
        return false;
    }

    uint16_t index = model->FindSequenceIndex(data, uint32_t(anim), 0);

    if (index >= data->m_sequences.m_count) {
        return false;
    }

    uint32_t count = data->m_events.m_count;
    uint32_t i = 0;

    for (; i < count; ++i) {
        if (data->m_events[i].m_eventId == hash) {
            break;
        }
    }

    if (i >= count) {
        return false;
    }

    const M2TrackBase& track = data->m_events[i].m_enabled;

    if (!track.m_sequenceTimes.m_count || index >= track.m_sequenceTimes.m_count) {
        return false;
    }

    const auto& entry = track.m_sequenceTimes[index];

    if (!entry.m_count) {
        return false;
    }

    *time = entry[0];
    return true;
}

// Unknown878
static uint16_t AnimKitModelBoneCount(CM2Model* model) {
    M2Data* data = AnimKitModelData(model);
    return data ? uint16_t(data->m_bones.m_count) : 0;
}

// SetPaused. Retail stores the pause time, or 1 for a zero clock, the 3.3.5 CM2Model::m_lastAnimTime is the same field.
static void AnimKitModelSetPaused(CM2Model* model, bool paused) {
    if (!model) {
        return;
    }

    if (paused) {
        uint32_t now = model->m_scene ? model->m_scene->m_time : 0;
        model->m_lastAnimTime = now ? now : 1;
    } else {
        model->m_lastAnimTime = 0;
    }
}

static bool AnimKitModelPaused(CM2Model* model) {
    return model && model->m_lastAnimTime != 0;
}

// Retail M2SequenceBlendTime. The 3.3.5 sequences carry one blend time and no separate blend out, so the previous sequence never shortens it.
static uint32_t AnimKitModelBlendTime(const M2Data* data, uint16_t sequence, uint8_t blendType, uint16_t blendTime) {
    if (blendType == 5) {
        return 0;
    }

    if (blendType == 1) {
        return blendTime;
    }

    uint32_t time = sequence < data->m_sequences.m_count ? data->m_sequences[sequence].m_blendTime : 0;

    if (blendType == 2) {
        return blendTime < time ? blendTime : time;
    }

    if (blendType != 3) {
        return time;
    }

    return blendTime <= time ? time : blendTime;
}

// Retail M2SeqStateSetTime over the 3.3.5 bone sequence.
static void AnimKitModelSetSequenceTime(CM2Model* model, const M2Data* data, M2ModelBoneSeq* state, const AnimKitResolvedSequence* resolved, int32_t time, float speed) {
    int32_t duration = int32_t(state->m_repeatCount) * int32_t(data->m_sequences[state->m_sequenceIndex].m_duration);
    int32_t offset = 0;
    bool stopped = false;

    if (speed <= 10000.0f) {
        if (speed >= -10000.0f) {
            if (speed == 0.0f) {
                offset = time;
                stopped = true;
            }
        } else {
            speed = -1.0f;
        }
    } else {
        speed = 1.0f;
    }

    if (!stopped) {
        uint8_t direction = resolved->m_direction;

        if (direction == 1 || direction == 3) {
            speed = -speed;
        }

        if (duration && speed < 0.0f) {
            offset = duration;
            time = int32_t(uint32_t(duration - time) % uint32_t(duration));
        }

        if (uint8_t(direction - 2) <= 1) {
            speed = 0.0f;
        }
    }

    float timeScale = fabsf(speed) <= 0.0000099999997f ? 0.0f : 1.0f / speed;
    int32_t start = AnimKitModelTime(model) - int32_t(float(time) * fabsf(timeScale));

    if (!AnimKitModelProcessing(model) && speed >= 0.0f) {
        ++start;
    }

    state->m_speed = speed;
    state->m_invSpeed = timeScale;
    state->m_startTime = uint32_t(start);
    state->m_startOffset = uint32_t(offset);
    state->m_endTime = uint32_t(start + int32_t(float(duration) * fabsf(timeScale)));
}

// Unknown168. The engine stop always blends 150 ms, the retail blend from the nearest animated ancestor is written over it.
static void AnimKitModelStop(CM2Model* model, uint32_t bone, uint8_t blendType, uint32_t primary, uint32_t require, uint32_t anim, uint16_t blendTime) {
    if (!model) {
        return;
    }

    if (!AnimKitModelLoaded(model)) {
        model->UnsetBoneSequence(bone, blendType != 5, int32_t(primary));
        return;
    }

    if (model->m_fFlags & 0x800) {
        blendType = 5;
    }

    M2Data* data = model->m_shared->m_data;

    if (require && !model->HasSequence(data, anim)) {
        return;
    }

    uint32_t boneIndex = AnimKitModelBoneIndex(data, bone);

    if (boneIndex >= data->m_bones.m_count || !boneIndex || data->m_bones[boneIndex].m_parentIndex == 0xFFFF) {
        return;
    }

    int32_t blend = 0;

    if (primary) {
        M2ModelBone* ancestor = nullptr;

        for (uint32_t parent = data->m_bones[boneIndex].m_parentIndex; parent < data->m_bones.m_count; parent = data->m_bones[parent].m_parentIndex) {
            if (model->m_bones[parent].m_sequence.m_sequenceIndex != 0xFFFF) {
                ancestor = &model->m_bones[parent];
                break;
            }
        }

        if (ancestor) {
            int32_t blendEnd = int32_t(ancestor->m_blendEndTime);

            if (ancestor->m_secondarySequence.m_sequenceIndex != 0xFFFF && ancestor->m_blendWeightMax > 0.0f && blendEnd) {
                int32_t now = AnimKitModelTime(model);
                blend = blendEnd <= now ? 0 : blendEnd - now;
            } else {
                blend = int32_t(AnimKitModelBlendTime(data, ancestor->m_sequence.m_sequenceIndex, blendType, blendTime));
            }
        }
    }

    bool blended = primary && uint32_t(blend) >= 16;
    model->UnsetBoneSequence(bone, blended ? 1 : 0, int32_t(primary));

    if (blended && model->m_bones[boneIndex].m_sequence.m_sequenceIndex == 0xFFFF) {
        M2ModelBone* state = &model->m_bones[boneIndex];
        state->m_blendWeightMax = 1.0f;
        state->m_blendEndTime = uint32_t(blend + AnimKitModelTime(model));
        state->m_invBlendDuration = 1.0f / float(blend);
    }
}

// Unknown170. The engine starts the sequence the retail resolver picked, then the retail timing, loop count and blend are written over what it set up.
static void AnimKitModelSetSequence(CM2Model* model, uint32_t bone, uint32_t anim, uint32_t variation, uint32_t time, float speed, uint32_t primary, uint32_t loops, uint8_t blendType, uint16_t blendTime, uint32_t require, float weight) {
    if (!model) {
        return;
    }

    if (anim == 0xFFFFFFFF) {
        AnimKitModelStop(model, bone, blendType, primary, 0, 0, 150);
        return;
    }

    if (!AnimKitModelLoaded(model)) {
        model->SetBoneSequence(bone, anim, variation, time, speed, blendType != 5, int32_t(primary));
        return;
    }

    if (model->m_fFlags & 0x800) {
        blendType = 5;
    }

    M2Data* data = model->m_shared->m_data;

    if (require && !model->HasSequence(data, anim)) {
        return;
    }

    uint32_t boneIndex = AnimKitModelBoneIndex(data, bone);

    if (boneIndex >= data->m_bones.m_count) {
        return;
    }

    AnimKitResolvedSequence resolved;
    AnimKitModelResolveSequence(model, data, anim, &resolved);
    bool randomVariation = false;
    bool pick = false;

    if (resolved.m_fallback) {
        variation = 0;
    } else {
        randomVariation = variation == 0xFFFFFFFF;

        if (variation > 0xFFFFFFFD) {
            pick = true;
        }
    }

    uint16_t sequence = 0xFFFF;

    if (!pick) {
        sequence = model->FindSequenceIndex(data, resolved.m_id, int32_t(variation));
        pick = sequence == 0xFFFF;
    }

    if (pick) {
        sequence = model->FindSequenceIndex(data, resolved.m_id, 0);

        if (sequence == 0xFFFF) {
            return;
        }

        variation = 0;
        uint32_t roll = uint32_t(rand());
        uint32_t count = 0;

        for (uint32_t candidate = sequence; candidate < data->m_sequences.m_count; ++count) {
            uint32_t frequency = data->m_sequences[candidate].m_frequency;

            if (roll < frequency) {
                sequence = uint16_t(candidate);
                variation = count;
                break;
            }

            candidate = data->m_sequences[candidate].m_variationNext;
            roll -= frequency;
        }
    }

    bool loaded = (data->m_sequences[sequence].m_flags & M2Sequence::LOADED) != 0;
    uint32_t blend = AnimKitModelBlendTime(data, sequence, blendType, blendTime);
    M2ModelBone* state = &model->m_bones[boneIndex];

    if (primary && loaded && state->m_sequence.m_sequenceIndex == sequence) {
        M2ModelBoneSeq* current = &state->m_sequence;
        uint32_t difference = current->m_currentTime - time;

        if (difference >= time - current->m_currentTime) {
            difference = time - current->m_currentTime;
        }

        if (difference <= blend) {
            if (!model->OnSequenceInterrupted(bone, uint16_t(boneIndex))) {
                return;
            }

            model->CancelDeferredSequences(uint16_t(boneIndex), true);
            current = &model->m_bones[boneIndex].m_sequence;

            if (difference < blend || fabsf(current->m_speed - speed) >= s_tempestEpsilon) {
                AnimKitModelSetSequenceTime(model, data, current, &resolved, int32_t(time), speed);
            }

            if (AnimKitModelTime(model) - int32_t(current->m_endTime) < 0) {
                current->m_finished = 0;
            }

            return;
        }
    }

    uint32_t passed = variation == 0xFFFFFFFF ? 0 : variation;
    model->SetBoneSequence(bone, resolved.m_id, passed, time, speed, blend >= 16 ? 1 : 0, int32_t(primary));

    if (!loaded || model->HasDeferredSequence(uint16_t(boneIndex), primary != 0)) {
        return;
    }

    state = &model->m_bones[boneIndex];
    M2ModelBoneSeq* target = primary ? &state->m_sequence : &state->m_secondarySequence;

    if (target->m_sequenceIndex != sequence) {
        return;
    }

    target->m_pickRandomVariation = uint8_t(randomVariation);

    if (loops) {
        target->m_repeatCount = loops;
    }

    AnimKitModelSetSequenceTime(model, data, target, &resolved, int32_t(time), speed);

    if (!primary) {
        return;
    }

    // The engine re-picks a random variation on loop by the stored id, through its own fallback that stops at the stock animation count.
    if (!randomVariation || anim == resolved.m_id || anim < ANIM_COUNT) {
        state->m_sequenceId = anim;
    }

    int32_t now = AnimKitModelTime(model);
    target->m_finished = 0;

    if (target->m_startTime == target->m_endTime || ((data->m_sequences[sequence].m_flags & M2Sequence::NON_LOOPING) && now - int32_t(target->m_endTime) >= 0)) {
        target->m_finished = 1;
    }

    if (blend >= 16) {
        int32_t end = int32_t(blend) + now;
        state->m_blendEndTime = uint32_t(AnimKitModelProcessing(model) ? end : end + 1);
        state->m_blendWeightMax = 1.0f;
        state->m_invBlendDuration = 1.0f / float(int32_t(blend));
    }

    (void)weight;
}

static void AnimKitManagerSequenceStopCallback(CM2Model* model, uint32_t boneId, uint32_t sequenceId, int32_t interrupted, uint32_t time, uint64_t param);

static AnimKitBoneGroup* AnimKitBoneGroupInit(AnimKitBoneGroup* group, uint32_t bone) {
    group->m_bone = bone;

    switch (bone) {
        case 8:
            group->m_begin = s_animKitBoneGroup8;
            group->m_end = s_animKitBoneGroup8 + 7;
            return group;
        case 13:
            group->m_begin = s_animKitBoneGroup13;
            group->m_end = s_animKitBoneGroup13 + 7;
            return group;
        case 193:
            group->m_begin = s_animKitBoneGroup193;
            group->m_end = s_animKitBoneGroup193 + 35;
            return group;
        case 228:
            group->m_begin = s_animKitBoneGroup228;
            group->m_end = s_animKitBoneGroup228 + 37;
            return group;
        default:
            group->m_begin = &group->m_bone;
            group->m_end = &group->m_bone + 1;
            return group;
    }
}

static void AnimKitBoneSetDropOverridden(uint8_t slot, uint32_t layerIndex, AnimKitSegmentList* segments, AnimKitBoneSetWorkArray* work, int32_t maxSlot);
static void AnimKitBoneSetRemoveSegments(CAnimKitManager* manager, AnimKitSegmentList* segments, AnimKitBoneSetWorkArray* work, AnimKitInstList* insts, uint32_t count);
static uint32_t AnimKitBoneSetApply(CAnimKitManager* manager, AnimKitSegmentBoneSetInst* boneSet, AnimKitSegmentBoneSetInst** current, uint8_t* mode, uint16_t* blendTime, AnimKitBoneSetWorkArray* work, AnimKitInstList* insts, uint32_t slot, int32_t layerIndex, uint8_t flags);
static void AnimKitManagerQueueSegmentEnd(CAnimKitManager* manager, AnimKitSegmentInst* segment, AnimKitInstList* insts);
static void AnimKitManagerQueueSegment(CAnimKitManager* manager, AnimKitSegmentInst* segment, AnimKitSegmentQueue* starts, AnimKitSegmentQueue* stops);

void AnimKitDestroyPending() {
    for (CAnimKitInst* inst = s_animKitPendingInsts.Head(); inst;) {
        CAnimKitInst* next = s_animKitPendingInsts.Next(inst);
        inst->m_link.Unlink();
        delete inst;
        inst = next;
    }

    for (AnimKitSegmentInst* segment = s_animKitPendingSegments.Head(); segment;) {
        AnimKitSegmentInst* next = s_animKitPendingSegments.Next(segment);
        segment->m_link.Unlink();
        delete segment;
        segment = next;
    }

    for (AnimKitSegmentBoneSetInst* boneSet = s_animKitPendingSegmentBoneSets.Head(); boneSet;) {
        AnimKitSegmentBoneSetInst* next = s_animKitPendingSegmentBoneSets.Next(boneSet);
        boneSet->m_link.Unlink();
        delete boneSet;
        boneSet = next;
    }
}

static void AnimKitInstSegmentStopped(CAnimKitInst* inst) {
    uint32_t state = inst->m_segmentState;
    inst->m_segmentState = state ^ ((uint16_t(state) ^ uint16_t(state + 0x40)) & 0xFC0);
}

static void AnimKitInstSegmentRestarted(CAnimKitInst* inst) {
    uint32_t state = inst->m_segmentState;
    inst->m_segmentState = state ^ ((uint16_t(state) ^ uint16_t((uint16_t(state >> 6) - 1) << 6)) & 0xFC0);
}

static bool AnimKitInstAllStopped(CAnimKitInst* inst) {
    return ((uint8_t(inst->m_segmentState) ^ uint8_t(inst->m_segmentState >> 6)) & 0x3F) == 0;
}

static int32_t AnimKitSegmentNextTime(AnimKitSegmentInst* segment) {
    int32_t start = segment->m_startTimer;
    int32_t stop = segment->m_stopTimer;

    if (start != -1) {
        if (stop == -1) {
            stop = start;
        } else if (start - stop < 0) {
            stop = start;
        }
    }

    return stop;
}

void AnimKitManagerUpdateNextInstTime(CAnimKitManager* manager) {
    CAnimKitInst* head = manager->m_insts.Head();

    if (!head || head->m_endTime == -1) {
        manager->m_flags &= ~1u;
        manager->m_nextInstTime = -1;
    } else {
        manager->m_nextInstTime = head->m_endTime;
        AnimKitManagerSetPending(manager, 1);
    }
}

static void AnimKitQueueBoneSetSegment(AnimKitSegmentBoneSetInst* boneSet, AnimKitSegmentList* segments) {
    if (boneSet->m_flags & 1) {
        segments->push_back(boneSet->m_segment);
        boneSet->m_segment->m_pendingBoneSetMask |= 1u << boneSet->m_boneSet;
    }
}

static AnimKitSegmentBoneSetInst* AnimKitBoneSetLayerTop(AnimKitBoneSetLayer* layer) {
    for (int32_t i = int32_t(layer->m_list.size()); i > 0;) {
        --i;
        AnimKitSegmentBoneSetInst* boneSet = layer->m_list[i];

        if (boneSet && !(boneSet->m_flags & 0x10)) {
            return boneSet;
        }
    }

    return nullptr;
}

uint32_t AnimKitInstStart(CAnimKitInst* inst) {
    uint16_t flags = inst->m_flags;

    if (flags & 0x80) {
        return 0;
    }

    if (flags & 2) {
        AnimKitDeferredCommand command;
        command.m_type = 3;
        inst->m_deferred.push_back(command);
        return 1;
    }

    inst->m_flags = flags & 0xFFF7;
    int32_t duration = AnimKitDuration(inst->m_record);
    CAnimKitManager* manager = inst->m_manager;

    if (duration) {
        AnimKitManagerScheduleInst(manager, inst, AnimKitModelTime(manager->m_model), duration);
    } else {
        manager->m_insts.LinkToTail(inst);

        if (!(inst->m_flags & 1)) {
            inst->m_flags |= 0x10;
        }
    }

    uint32_t count = uint32_t(inst->m_segments.size());
    AnimKitSegmentQueue starts;
    AnimKitSegmentQueue stops;
    starts.reserve(count);
    stops.reserve(count);

    for (uint32_t i = 0; i < count; ++i) {
        AnimKitSegmentInst* segment = inst->m_segments[i];

        if (!segment) {
            continue;
        }

        segment->m_link.Unlink();
        uint16_t segmentFlags = segment->m_flags;
        segment->m_startTimer = -1;
        segment->m_stopTimer = -1;

        if (segmentFlags & 3) {
            CAnimKitInst* owner = segment->m_inst;
            segment->m_flags = segmentFlags & 0xFFFC;

            if (segmentFlags & 2) {
                AnimKitInstSegmentRestarted(owner);
            }

            if (AnimKitInstAllStopped(owner)) {
                AnimKitInstStop(owner, 1, nullptr);
            }
        }

        AnimKitManagerQueueSegment(inst->m_manager, segment, &starts, &stops);

        for (uint32_t j = 0; j < segment->m_boneSets.size(); ++j) {
            AnimKitSegmentBoneSetInst* boneSet = segment->m_boneSets[j];

            if (boneSet) {
                boneSet->m_flags |= 2;
            }
        }
    }

    AnimKitManagerUpdateNextSegmentTime(inst->m_manager);
    AnimKitManagerSetPending(inst->m_manager, 4);

    for (uint32_t i = 0; i < starts.size(); ++i) {
        CAnimKitManager* owner = inst->m_manager;
        AnimKitSegmentInst* segment = starts[i];
        uint16_t state = segment->m_flags & 3;

        if (state == 1) {
            continue;
        }

        segment->m_flags = (segment->m_flags & 0xFFFC) | 1;

        if (!AnimKitManagerStartSegment(owner, segment, 0, 0)) {
            return AnimKitInstStop(inst, 1, nullptr);
        }

        CAnimKitInst* segmentInst = segment->m_inst;

        if (state & 2) {
            AnimKitInstSegmentRestarted(segmentInst);
        }

        if (AnimKitInstAllStopped(segmentInst)) {
            return AnimKitInstStop(inst, 1, nullptr);
        }
    }

    for (uint32_t i = 0; i < stops.size(); ++i) {
        CAnimKitManager* owner = inst->m_manager;
        AnimKitSegmentInst* segment = stops[i];
        uint16_t state = segment->m_flags & 3;

        if (state == 2) {
            continue;
        }

        segment->m_flags = (segment->m_flags & 0xFFFC) | 2;

        if (!AnimKitManagerStopSegment(owner, segment, 0)) {
            return AnimKitInstStop(inst, 1, nullptr);
        }

        CAnimKitInst* segmentInst = segment->m_inst;

        if (!(state & 2)) {
            AnimKitInstSegmentStopped(segmentInst);
        }

        if (AnimKitInstAllStopped(segmentInst)) {
            return AnimKitInstStop(inst, 1, nullptr);
        }
    }

    return 1;
}

uint32_t AnimKitInstStop(CAnimKitInst* inst, int32_t chain, AnimKitHandle* next) {
    uint16_t flags = inst->m_flags;

    if (flags & 0x80) {
        return 0;
    }

    if (flags & 2) {
        AnimKitDeferredCommand command;
        command.m_arg = chain;
        command.m_type = 4;
        inst->m_deferred.push_back(command);
        return 1;
    }

    if (flags & 8) {
        return 1;
    }

    inst->m_flags = flags | 0xC;
    uint32_t count = uint32_t(inst->m_segments.size());

    for (uint32_t i = 0; i < count; ++i) {
        AnimKitSegmentInst* segment = inst->m_segments[i];

        if (!segment) {
            continue;
        }

        CAnimKitManager* manager = inst->m_manager;
        uint16_t state = segment->m_flags & 3;

        if (state == 2) {
            continue;
        }

        segment->m_flags = (segment->m_flags & 0xFFFC) | 2;

        if (AnimKitManagerStopSegment(manager, segment, 0) && !(state & 2)) {
            AnimKitInstSegmentStopped(segment->m_inst);
        }
    }

    CAnimKitManager* manager = inst->m_manager;
    manager->m_insts.LinkToTail(inst);
    AnimKitManagerUpdateNextInstTime(inst->m_manager);

    if (chain) {
        const RetailAnimKitRec* record = inst->m_record;

        if (AnimKitStopKit(record)) {
            uint16_t nextID = AnimKitStopKit(record);
            CAnimKitInst* created = AnimKitManagerCreateInst(inst->m_manager, nextID, 0, 0xFFFF, nullptr, nullptr);

            if (created && next) {
                uint32_t managerID = inst->m_manager->m_id;
                next->m_instID = created->m_id;
                next->m_managerID = managerID;
            }
        }
    }

    if (inst->m_callback.m_functionRef) {
        CAnimKitInst* self = inst;
        inst->m_callback.m_functionRef(&self, inst->m_callback.m_data);
    } else if (inst->m_callback.m_function) {
        inst->m_callback.m_function(inst, inst->m_callback.m_data);
    }

    if (!(inst->m_flags & 1)) {
        AnimKitManagerReleaseInst(inst->m_manager, inst);
        return 0;
    }

    inst->m_flags &= 0xFFFB;
    return 1;
}

void AnimKitInstAddDestroyCallback(CAnimKitInst* inst, void (*callback)(CAnimKitInst** inst, void* data), const uint64_t* data) {
    CAnimKitInst::DestroyCallbackData entry;
    entry.m_callback = callback;
    entry.m_data[0] = data[0];
    entry.m_data[1] = data[1];
    inst->m_destroyCallbacks.push_back(entry);
}

int32_t AnimKitManagerGetAnimTime(CAnimKitManager* manager, uint32_t anim) {
    uint32_t index = 0;

    if (anim <= 0x129) {
        int32_t boneSet = s_animKitBoneSetIndex[anim];

        if (boneSet != -1) {
            index = uint32_t(boneSet);
        }
    }

    if (index >= manager->m_boneSets.size()) {
        return 0;
    }

    AnimKitSegmentBoneSetInst* bone = manager->m_boneSets[index].m_bones[0];

    if (bone && bone->m_segment && bone->m_segment->m_inst) {
        return bone->m_segment->m_inst->m_instanceID;
    }

    return 0;
}

// The 3.3.5 client has no AnimReplacementSet table, every id reads as missing and the manager never holds a set.
void AnimKitManagerSetReplacementSets(CAnimKitManager* manager, int32_t count, const int32_t* ids) {
    if (!count && manager->m_replacementSets.empty()) {
        return;
    }

    std::vector<const AnimReplacementSet*> sorted;
    uint16_t flags = 0;
    (void)ids;
    int32_t used = int32_t(sorted.size());
    bool changed = uint32_t(used) != manager->m_replacementSets.size() || flags != manager->m_conditionalFlags;

    if (!changed) {
        if (!used) {
            return;
        }

        for (int32_t i = 0; i < used; ++i) {
            if (manager->m_replacementSets[i] != sorted[i]) {
                changed = true;
                break;
            }
        }

        if (!changed) {
            return;
        }
    }

    manager->m_replacementSets = sorted;
    manager->m_conditionalFlags = flags;
    AnimKitManagerRefreshAll(manager);
}

void AnimKitManagerSetConditional(CAnimKitManager* manager, bool set, uint16_t flags, uint16_t mask) {
    uint16_t old = manager->m_conditionalMask;
    uint16_t value = old & ~(mask | flags);

    if (set) {
        mask = flags;
    }

    value |= mask;
    manager->m_conditionalMask = value;

    if (!manager->m_conditionalFlags || value == old) {
        return;
    }

    bool dirty = false;

    for (CAnimKitInst* inst = manager->m_insts.Head(); inst;) {
        CAnimKitInst* next = manager->m_insts.Next(inst);

        if (!(inst->m_flags & 0x200)) {
            uint32_t count = uint32_t(inst->m_segments.size());

            for (uint32_t i = 0; i < count; ++i) {
                AnimKitSegmentInst* segment = inst->m_segments[i];

                if (segment && uint16_t(segment->m_anim) != AnimKitManagerReplaceAnim(manager, uint16_t(segment->m_anim))) {
                    dirty = true;
                    break;
                }
            }
        }

        inst = next;
    }

    if (dirty) {
        AnimKitManagerRefreshAll(manager);
    }
}

void AnimKitUpdate(uint32_t elapsedMs) {
    if (!s_animKitInitialized) {
        return;
    }

    s_animKitUpdating = true;
    s_animKitUpdateTime = elapsedMs;
    CAnimKitManager* manager = s_animKitActiveManagers.Head();

    while (manager) {
        CAnimKitManager* next = s_animKitActiveManagers.Next(manager);

        if (!AnimKitManagerUpdate(manager)) {
            s_animKitIdleManagers.LinkToTail(manager);
        }

        manager = next;
    }

    s_animKitUpdateTime = 0;
    s_animKitUpdating = false;
}

uint32_t AnimKitManagerResolveBoneSet(CAnimKitManager* manager, const RetailAnimKitBoneSetRec* boneSetRecord) {
    if (!boneSetRecord) {
        return 0;
    }

    CM2Model* model = manager->m_model;

    if (!AnimKitModelLoaded(model)) {
        return 0;
    }

    if (AnimKitModelHasBone(model, uint32_t(BoneSetBoneData(boneSetRecord)))) {
        return uint32_t(BoneSetBoneData(boneSetRecord));
    }

    if (BoneSetAltBoneData(boneSetRecord) > -1 && AnimKitModelHasBone(manager->m_model, uint32_t(BoneSetAltBoneData(boneSetRecord)))) {
        return uint32_t(BoneSetAltBoneData(boneSetRecord));
    }

    return 0;
}

uint16_t AnimKitManagerReplaceAnim(CAnimKitManager* manager, uint16_t anim) {
    (void)manager;
    return anim;
}

uint16_t AnimKitManagerResolveAnim(CAnimKitManager* manager, uint16_t anim, int32_t exact, uint32_t seed, int32_t* changed, uint16_t* flags, bool noReplacement) {
    int8_t tier = manager->m_behaviorTier;
    int32_t current = int16_t(anim);

    if (anim > 0x749) {
        return anim;
    }

    CM2Model* model = manager->m_model;

    if (!AnimKitModelLoaded(model)) {
        return 0;
    }

    const AnimationDataRec* record = AnimationDataFindRecord(int16_t(anim));
    uint16_t alternate = 0;
    bool pick = true;

    switch (current) {
        case 1700:
            current = 1640;
            alternate = 1642;
            break;
        case 1698:
            current = 1600;
            alternate = 1602;
            break;
        case 1288:
            current = 1106;
            alternate = 1108;
            break;
        case 1289:
            current = 1107;
            alternate = 1109;
            break;
        case 1290:
            current = 1112;
            alternate = 1110;
            break;
        case 1291:
            current = 1113;
            alternate = 1111;
            break;
        case 1292:
            current = 1116;
            alternate = 1114;
            break;
        case 1293:
            current = 1117;
            alternate = 1115;
            break;
        case 1294:
            current = 1118;
            alternate = 1148;
            break;
        case 1295:
            current = 1119;
            alternate = 1149;
            break;
        default:
            pick = false;
            break;
    }

    if (pick && manager->m_randomVariant != 1) {
        CRndSeed random;
        bool useAlternate = manager->m_randomVariant == 2;

        if (!useAlternate) {
            random.SetSeed(seed);
            useAlternate = !seed || !(CRandom::uint32_(random) & 1);
        }

        if (useAlternate) {
            current = alternate;
        }
    }

    if (!noReplacement) {
        current = AnimKitManagerReplaceAnim(manager, uint16_t(current));
    }

    uint16_t fallbackFlags = 0;
    const AnimationDataRec* resolvedRecord = AnimationDataFindRecord(int16_t(current));
    AnimKitResolvedSequence resolved;
    resolved.m_id = s_animationCount;
    uint16_t result;
    bool different;

    if (exact || AnimationDataTier(record) == uint8_t(tier) || AnimationDataTier(resolvedRecord) == uint8_t(tier)) {
        result = AnimKitManagerFindFallback(manager, uint16_t(current), &fallbackFlags);

        if (result == 0xFFFF) {
            result = uint16_t(AnimKitModelResolve(manager->m_model, int16_t(current), &resolved));
        }

        different = int16_t(result) != int16_t(current);
    } else {
        uint16_t base = AnimationDataBehavior(resolvedRecord);
        uint8_t level = uint8_t(tier);
        auto tierAnim = [&](uint8_t index) -> uint16_t {
            const std::vector<uint16_t>& table = s_animKitBehaviorTiers[index < 5 ? index : 0];
            return base < table.size() ? table[base] : 0xFFFF;
        };
        result = AnimKitManagerFindFallback(manager, tierAnim(level), &fallbackFlags);

        while (result == 0xFFFF) {
            resolved.m_id = s_animationCount;
            result = uint16_t(AnimKitModelResolve(manager->m_model, int16_t(tierAnim(level)), &resolved));

            if (result != 0xFFFF) {
                break;
            }

            uint8_t fallbackLevel = level < 5 ? s_animKitBehaviorTierFallback[level] : 0;

            if (level == fallbackLevel) {
                if (changed) {
                    *changed = 1;
                }

                return 0xFFFF;
            }

            level = fallbackLevel;
        }

        const AnimationDataRec* finalRecord = AnimationDataFindRecord(int16_t(result));
        different = (finalRecord && base != AnimationDataBehavior(finalRecord)) || level != uint8_t(tier);
    }

    if (changed) {
        *changed = different;
    }

    if (flags) {
        if (resolved.m_id < s_animationCount) {
            uint8_t direction = resolved.m_direction;

            if (uint8_t(direction - 1) <= 1) {
                *flags |= 0x40;
            }

            uint16_t value = *flags;

            if (direction == 3 || direction == 2) {
                value |= 0x20;
                *flags = value;
            }

            if (resolved.m_flag80) {
                *flags = value | 0x100;
            }
        }

        *flags &= 0xF9FF;
        *flags |= fallbackFlags;
    }

    if (manager->m_swimFix && ((uint16_t(current) - 524) & 0xFFFD) == 0 && different && result == 42) {
        return uint16_t((uint16_t(current) == 524) + 4);
    }

    return result;
}

uint16_t AnimKitManagerFindFallback(CAnimKitManager* manager, uint16_t anim, uint16_t* flags) {
    const AnimFallbackPath* paths;
    size_t pathCount;

    if (manager->m_fallbackType == 1) {
        paths = s_animFallbackPaths;
        pathCount = sizeof(s_animFallbackPaths) / sizeof(s_animFallbackPaths[0]);
    } else if (manager->m_fallbackType == 2) {
        paths = s_animFallbackPathsMounted;
        pathCount = sizeof(s_animFallbackPathsMounted) / sizeof(s_animFallbackPathsMounted[0]);
    } else {
        if (manager->m_fallbackType != 3) {
            return 0xFFFF;
        }

        const AnimationDataRec* record = AnimationDataGetRecord(int16_t(anim));

        if (!record || !(AnimationDataGetFlags(record, 0) & 0x18000000)) {
            return 0;
        }

        return anim;
    }

    uint32_t key = uint32_t(int32_t(int16_t(anim)));
    const AnimFallbackPath* path = nullptr;

    for (size_t i = 0; i < pathCount; ++i) {
        if (paths[i].m_anim == key) {
            path = &paths[i];
            break;
        }
    }

    if (!path || !path->m_count) {
        return 0xFFFF;
    }

    *flags = 0x600;

    for (uint32_t i = 0; i < path->m_count; ++i) {
        uint16_t entryFlags = path->m_entries[i].m_flags;

        if (entryFlags == 0xFFFF) {
            *flags &= 0xFE9F;
        } else {
            if (entryFlags & 0x10) {
                *flags ^= 0x40;
            }

            if (entryFlags & 0x20) {
                *flags |= 0x20;
            }

            if (entryFlags & 0x80) {
                *flags |= 0x100;
            }
        }

        int16_t entryAnim = int16_t(path->m_entries[i].m_anim);
        CM2Model* model = manager->m_model;

        if (model && AnimKitModelHasSequence(model, entryAnim)) {
            uint16_t value = *flags & 0xFBFF;
            *flags = value;

            if (i < path->m_required) {
                *flags = value & 0xFDFF;
            }

            return uint16_t(entryAnim);
        }
    }

    return 0xFFFF;
}

uint32_t AnimKitManagerUpdate(CAnimKitManager* manager) {
    int32_t elapsed = int32_t(s_animKitUpdateTime);
    uint16_t anim = 0;

    if (s_animKitUpdating && s_animKitUpdateTime) {
        int32_t now = AnimKitModelTime(manager->m_model);

        if (manager->m_lastUpdateTime != now) {
            manager->m_lastUpdateTime = now;
            manager->m_updateCount = 0;
        }

        if (++manager->m_updateCount > 4) {
            return manager->m_flags & 7;
        }
    }

    uint32_t flags = manager->m_flags | 0x800;
    manager->m_flags = flags;

    if (!(flags & 0x80)) {
        int32_t now = elapsed + AnimKitModelTime(manager->m_model);

        for (; (flags & 1) && now - manager->m_nextInstTime >= 0; flags = manager->m_flags) {
            AnimKitManagerFireInstTimer(manager);
        }

        if (flags & 2) {
            do {
                if (now - manager->m_nextSegmentTime < 0) {
                    break;
                }

                AnimKitManagerFireSegmentTimer(manager);
            } while (manager->m_flags & 2);
        }
    }

    if (manager->m_conditionalFlags & 0x30) {
        bool differ = false;
        uint32_t maxBoneSet = uint32_t(manager->m_maxBoneSet);

        if (maxBoneSet - 1 <= 0xFFFFFFFD) {
            AnimKitBoneSetInst* boneSets = manager->m_boneSets.data();

            if (boneSets[0].m_bones[0] && boneSets[0].m_bones[0]->m_segment) {
                anim = uint16_t(boneSets[0].m_bones[0]->m_segment->m_anim);
            }

            for (uint32_t i = 1; i <= maxBoneSet && i < manager->m_boneSets.size(); ++i) {
                AnimKitSegmentBoneSetInst* boneSet = manager->m_boneSets[i].m_bones[0];

                if (boneSet && boneSet->m_segment && int32_t(boneSet->m_segment->m_anim) != anim) {
                    differ = true;
                    break;
                }
            }
        }

        AnimKitManagerSetConditional(manager, differ, 0x10, 0x20);
    }

    if (manager->m_flags & 4) {
        AnimKitManagerEvaluate(manager, 0);
    }

    return manager->m_flags & 7;
}

static void AnimKitBoneSetPropagate(int32_t index, uint32_t ancestors) {
    uint32_t mask = (1u << index) | ancestors;
    s_animKitBoneSets[index].m_ancestors = ancestors;
    int32_t child = 1;
    uint32_t bit = 2;

    for (uint32_t children = s_animKitBoneSets[index].m_children; children; bit *= 2) {
        if (bit & children) {
            AnimKitBoneSetPropagate(child, mask);
            children &= ~bit;
        }

        ++child;
    }
}

static void AnimKitOnTableReloaded(const char* stem);

void AnimKitInitialize() {
    if (s_animKitInitialized) {
        return;
    }

    memset(s_animKitBoneSetIndex, 0xFF, sizeof(s_animKitBoneSetIndex));
    s_animKitBoneSetCount = g_retailAnimKitBoneSetDB.m_numRecords ? uint32_t(g_retailAnimKitBoneSetDB.m_maxID + 1) : 1;

    // The bone set masks are 32 bits wide in retail too.
    if (s_animKitBoneSetCount > 32) {
        LOG_ERROR << "AnimKit: " << s_animKitBoneSetCount << " bone sets, only the first 32 are used";
        s_animKitBoneSetCount = 32;
    }

    memset(s_animKitBoneSets, 0, sizeof(s_animKitBoneSets));
    int32_t order = 0;

    for (int32_t i = 0; i < g_retailAnimKitBoneSetDB.m_numRecords; ++i) {
        const RetailAnimKitBoneSetRec* fields = g_retailAnimKitBoneSetDB.GetRecordByIndex(i);

        if (!fields) {
            continue;
        }

        uint32_t id = uint32_t(fields->m_id);

        if (id < s_animKitBoneSetCount) {
            s_animKitBoneSets[id].m_parent = -1;

            if (uint32_t(int8_t(BoneSetParent(fields))) < s_animKitBoneSetCount) {
                int32_t parent = int8_t(BoneSetParent(fields));
                s_animKitBoneSets[id].m_parent = parent;
                uint32_t bit = 1u << id;
                s_animKitBoneSets[BoneSetParent(fields)].m_children |= bit;
            }
        }

        if (uint32_t(BoneSetBoneData(fields)) <= 0x129) {
            s_animKitBoneSetIndex[BoneSetBoneData(fields)] = order;
        }

        if (uint32_t(BoneSetAltBoneData(fields)) <= 0x129) {
            s_animKitBoneSetIndex[BoneSetAltBoneData(fields)] = order;
        }

        ++order;
    }

    s_animKitBoneSets[0].m_ancestors = 0;
    int32_t child = 1;
    uint32_t bit = 2;

    for (uint32_t children = s_animKitBoneSets[0].m_children; children; bit *= 2) {
        if (bit & children) {
            AnimKitBoneSetPropagate(child, 1);
            children &= ~bit;
        }

        ++child;
    }

    uint32_t count = uint32_t(g_animationDataDB.m_maxID + 1);
    s_animationCount = uint16_t(count);

    for (uint32_t tier = 0; tier != 5; ++tier) {
        s_animKitBehaviorTiers[tier].assign(uint16_t(count), 0xFFFF);
    }

    for (int32_t i = 0; i < g_animationDataDB.m_numRecords; ++i) {
        const AnimationDataRec* record = g_animationDataDB.GetRecordByIndex(i);

        if (!record) {
            continue;
        }

        uint32_t id = uint32_t(record->m_id);
        uint16_t behavior = AnimationDataBehavior(record);
        int8_t tier = int8_t(AnimationDataTier(record));

        if (uint8_t(tier) < 5 && behavior < s_animKitBehaviorTiers[tier].size()) {
            s_animKitBehaviorTiers[tier][behavior] = uint16_t(id);
        }
    }

    AnimKitBuildSegmentLookup();
    AnimKitBuildConfigBoneSetLookup();
    AnimKitBuildAliasLookup();
    AnimKitSnapshotRows(g_retailAnimKitDB, s_animKitRows);
    AnimKitSnapshotRows(g_retailAnimKitConfigDB, s_animKitConfigRows);
    AnimKitSnapshotRows(g_retailAnimKitSegmentDB, s_animKitSegmentRows);

    static bool s_listening = false;

    if (!s_listening) {
        s_listening = true;
        HoT::DB::OnTableReloaded("RetailAnimKit", AnimKitOnTableReloaded);
        HoT::DB::OnTableReloaded("RetailAnimKitSegment", AnimKitOnTableReloaded);
        HoT::DB::OnTableReloaded("RetailAnimKitConfig", AnimKitOnTableReloaded);
        HoT::DB::OnTableReloaded("RetailAnimKitConfigBoneSet", AnimKitOnTableReloaded);
        HoT::DB::OnTableReloaded("RetailAnimKitBoneSetAlias", AnimKitOnTableReloaded);
    }

    s_animKitInitialized = 1;
}

void AnimKitShutdown() {
    if (!s_animKitInitialized) {
        return;
    }

    AnimKitDestroyPending();
    s_animKitInitialized = 0;
}

static void AnimKitManagerRefreshSegment(CAnimKitManager* manager, const AnimKitSegmentKey* key) {
    AnimKitInstList insts;

    for (CAnimKitInst* inst = manager->m_insts.Head(); inst; inst = manager->m_insts.Next(inst)) {
        insts.push_back(inst);
    }

    for (uint32_t i = 0; i < insts.size(); ++i) {
        CAnimKitInst* inst = insts[i];

        for (uint32_t j = 0; j < inst->m_segments.size(); ++j) {
            AnimKitSegmentInst* segment = inst->m_segments[j];

            if (segment && int32_t(segment->m_inst->m_animKitID) == key->m_animKitID && segment->m_index == key->m_index) {
                AnimKitManagerReleaseInst(manager, insts[i]);
                AnimKitManagerCreateInst(manager, int32_t(inst->m_requestedID), inst->m_flags & 1, 0xFFFF, nullptr, inst);
                AnimKitManagerSetPending(manager, 4);
                break;
            }
        }
    }
}

// Retail walks the world units and their mount managers, only while world objects are active. The port has no unit integration and walks every manager.
static std::vector<CAnimKitManager*> AnimKitAllManagers() {
    std::vector<CAnimKitManager*> managers;

    for (CAnimKitManager* manager = s_animKitActiveManagers.Head(); manager; manager = s_animKitActiveManagers.Next(manager)) {
        managers.push_back(manager);
    }

    for (CAnimKitManager* manager = s_animKitIdleManagers.Head(); manager; manager = s_animKitIdleManagers.Next(manager)) {
        managers.push_back(manager);
    }

    return managers;
}

static void AnimKitOnRecord(int32_t id) {
    std::vector<int32_t> ids = { id };

    for (CAnimKitManager* manager : AnimKitAllManagers()) {
        AnimKitManagerRefreshAnimKits(manager, &ids);
    }
}

static void AnimKitConfigOnRecord(int32_t id) {
    std::vector<int32_t> ids;

    for (int32_t i = 0; i < g_retailAnimKitSegmentDB.m_numRecords; ++i) {
        const RetailAnimKitSegmentRec* record = g_retailAnimKitSegmentDB.GetRecordByIndex(i);

        if (record && SegmentConfig(record) == uint32_t(id)) {
            ids.push_back(int32_t(SegmentParent(record)));
        }
    }

    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());

    for (CAnimKitManager* manager : AnimKitAllManagers()) {
        AnimKitManagerRefreshAnimKits(manager, &ids);
    }
}

static void AnimKitSegmentOnRecord(const RetailAnimKitSegmentRec* record) {
    if (!record) {
        return;
    }

    AnimKitSegmentKey key;
    key.m_animKitID = SegmentParent(record);
    key.m_index = SegmentOrder(record);

    for (CAnimKitManager* manager : AnimKitAllManagers()) {
        AnimKitSegmentKey copy = key;
        AnimKitManagerRefreshSegment(manager, &copy);
    }
}

// The HoT table reload stands in for the retail DB2 record callbacks. It diffs the rows so the callbacks fire for the rows that changed.
static void AnimKitOnTableReloaded(const char* stem) {
    if (!s_animKitInitialized) {
        return;
    }

    std::string name = stem ? stem : "";

    if (name == "retailanimkit") {
        for (int32_t id : AnimKitChangedRows(g_retailAnimKitDB, s_animKitRows)) {
            AnimKitOnRecord(id);
        }
    } else if (name == "retailanimkitconfig") {
        for (int32_t id : AnimKitChangedRows(g_retailAnimKitConfigDB, s_animKitConfigRows)) {
            AnimKitConfigOnRecord(id);
        }
    } else if (name == "retailanimkitsegment") {
        AnimKitBuildSegmentLookup();

        for (int32_t id : AnimKitChangedRows(g_retailAnimKitSegmentDB, s_animKitSegmentRows)) {
            AnimKitSegmentOnRecord(g_retailAnimKitSegmentDB.GetRecord(id));
        }
    } else if (name == "retailanimkitconfigboneset") {
        AnimKitBuildConfigBoneSetLookup();
    } else if (name == "retailanimkitbonesetalias") {
        AnimKitBuildAliasLookup();
    }
}

void AnimKitManagerRefreshAnimKits(CAnimKitManager* manager, const std::vector<int32_t>* ids) {
    AnimKitInstList insts;

    for (CAnimKitInst* inst = manager->m_insts.Head(); inst; inst = manager->m_insts.Next(inst)) {
        insts.push_back(inst);
    }

    for (uint32_t i = 0; i < insts.size(); ++i) {
        CAnimKitInst* inst = insts[i];

        for (int32_t id : *ids) {
            if (int32_t(inst->m_animKitID) != id && int32_t(inst->m_requestedID) != id) {
                continue;
            }

            if (id >= g_retailAnimKitDB.m_minID && id <= g_retailAnimKitDB.m_maxID && g_retailAnimKitDB.GetRecord(id) && int32_t(AnimKitSegmentCount(id)) > 0) {
                AnimKitManagerReleaseInst(manager, inst);
                AnimKitManagerCreateInst(manager, int32_t(inst->m_requestedID), inst->m_flags & 1, 0xFFFF, nullptr, inst);
            } else {
                AnimKitInstStop(inst, 0, nullptr);
            }

            AnimKitManagerSetPending(manager, 4);
        }
    }
}

void AnimKitManagerSetPending(CAnimKitManager* manager, uint32_t flags) {
    uint32_t old = manager->m_flags;
    manager->m_flags = old | flags;

    if (!(old & 7)) {
        s_animKitActiveManagers.LinkToTail(manager);
    }
}

int32_t AnimKitManagerGetTime(CAnimKitManager* manager) {
    if (manager->m_flags & 0x80) {
        return manager->m_pausedTime;
    }

    return AnimKitModelTime(manager->m_model);
}

void AnimKitManagerScheduleInst(CAnimKitManager* manager, CAnimKitInst* inst, int32_t now, int32_t delay) {
    inst->m_link.Unlink();
    int32_t end = now + delay;
    inst->m_endTime = end;
    CAnimKitInst* it;

    for (it = manager->m_insts.Head(); it; it = manager->m_insts.Next(it)) {
        if (it->m_endTime == -1 || end - it->m_endTime < 0) {
            manager->m_insts.LinkBefore(inst, it);
            break;
        }
    }

    if (!it) {
        manager->m_insts.LinkToTail(inst);
    }

    AnimKitManagerUpdateNextInstTime(manager);
}

uint32_t AnimKitManagerScheduleSegment(CAnimKitManager* manager, AnimKitSegmentInst* segment, int32_t now, int32_t delay, int32_t stop, int32_t notify) {
    if (segment->m_inst->m_flags & 0x88) {
        return 0;
    }

    uint16_t flags = segment->m_flags;

    if (((flags & 2) && stop == 1) || ((flags & 1) && !stop)) {
        return 1;
    }

    if (delay <= 0) {
        return AnimKitManagerSetSegmentState(manager, segment, stop ? 2 : 1, uint32_t(notify), 0);
    }

    if (delay <= int32_t(s_animKitUpdateTime)) {
        delay = int32_t(s_animKitUpdateTime) + 1;
    }

    int32_t time = 0;

    if (now + delay != -1) {
        time = now + delay;
    }

    bool link = true;

    if (stop) {
        segment->m_stopTimer = time;

        if (stop == 1) {
            int32_t other = segment->m_startTimer;

            if (other != -1 && other - time < 0) {
                link = false;
            }
        }
    } else {
        int32_t other = segment->m_stopTimer;
        segment->m_startTimer = time;

        if (other != -1 && other - time < 0) {
            link = false;
        }
    }

    if (!link) {
        return 1;
    }

    segment->m_link.Unlink();
    AnimKitSegmentInst* it;

    for (it = manager->m_segments.Head(); it; it = manager->m_segments.Next(it)) {
        if (time - AnimKitSegmentNextTime(it) < 0) {
            manager->m_segments.LinkBefore(segment, it);
            break;
        }
    }

    if (!it) {
        manager->m_segments.LinkToTail(segment);
    }

    uint16_t state = segment->m_flags;

    if ((state & 2) && (state & 3)) {
        CAnimKitInst* inst = segment->m_inst;
        segment->m_flags = state & 0xFFFC;

        if (state & 2) {
            AnimKitInstSegmentRestarted(inst);
        }

        if (AnimKitInstAllStopped(inst)) {
            if (notify) {
                AnimKitInstStop(inst, 1, nullptr);
            }

            return 0;
        }
    }

    AnimKitManagerUpdateNextSegmentTime(manager);
    return 1;
}

void AnimKitManagerFireInstTimer(CAnimKitManager* manager) {
    CAnimKitInst* inst = manager->m_insts.Head();

    if (!inst) {
        AnimKitManagerUpdateNextInstTime(manager);
        return;
    }

    uint32_t stopped = AnimKitInstStop(inst, 1, nullptr);

    if (stopped) {
        inst->m_link.Unlink();
    }

    AnimKitManagerUpdateNextInstTime(manager);

    if (stopped) {
        manager->m_insts.LinkToTail(inst);
    }
}

void AnimKitManagerFireSegmentTimer(CAnimKitManager* manager) {
    AnimKitSegmentInst* segment = manager->m_segments.Head();

    if (!segment) {
        manager->m_flags &= ~2u;
        manager->m_nextSegmentTime = -1;
        return;
    }

    segment->m_link.Unlink();
    int32_t stop = segment->m_stopTimer;

    if (stop == -1) {
        segment->m_startTimer = -1;
        AnimKitManagerSetSegmentState(manager, segment, 1, 1, 0);
        AnimKitManagerUpdateNextSegmentTime(manager);
        return;
    }

    int32_t start = segment->m_startTimer;

    if (start == -1) {
        segment->m_stopTimer = -1;
    } else {
        if (stop - start >= 0) {
            int32_t now = AnimKitModelTime(manager->m_model);
            segment->m_startTimer = -1;
            segment->m_stopTimer = -1;

            if (AnimKitManagerSetSegmentState(manager, segment, 1, 1, 0) && !segment->m_link.IsLinked() && (segment->m_flags & 1)) {
                AnimKitManagerScheduleSegment(manager, segment, now, stop - now, 1, 1);
            }

            AnimKitManagerUpdateNextSegmentTime(manager);
            return;
        }

        segment->m_startTimer = -1;
        segment->m_stopTimer = -1;
    }

    uint16_t state = segment->m_flags & 3;

    if (state != 2) {
        segment->m_flags = (segment->m_flags & 0xFFFC) | 2;

        if (AnimKitManagerStopSegment(manager, segment, 1)) {
            CAnimKitInst* inst = segment->m_inst;

            if (!(state & 2)) {
                AnimKitInstSegmentStopped(inst);
            }

            if (AnimKitInstAllStopped(inst)) {
                AnimKitInstStop(inst, 1, nullptr);
                AnimKitManagerUpdateNextSegmentTime(manager);
                return;
            }
        }
    }

    AnimKitManagerUpdateNextSegmentTime(manager);
}

void AnimKitManagerUpdateNextSegmentTime(CAnimKitManager* manager) {
    AnimKitSegmentInst* head = manager->m_segments.Head();

    if (!head) {
        manager->m_flags &= ~2u;
        manager->m_nextSegmentTime = -1;
        return;
    }

    manager->m_nextSegmentTime = AnimKitSegmentNextTime(head);
    AnimKitManagerSetPending(manager, 2);
}

void AnimKitManagerEvaluate(CAnimKitManager* manager, uint32_t depth) {
    CM2Model* model = manager->m_model;

    if (!AnimKitModelLoaded(model) || (manager->m_flags & 0x90)) {
        manager->m_flags &= ~4u;

        if (manager->m_callback) {
            manager->m_callback(manager, manager->m_callbackData);
        }

        return;
    }

    AnimKitManagerUpdateSyncFlag(manager, 0);
    uint32_t workCount = s_animKitBoneSetCount;
    AnimKitBoneSetWorkArray work(workCount);
    AnimKitSegmentList segments;
    AnimKitInstList insts;
    uint32_t masks[2] = { 0, 0 };
    int32_t maxSlot = 0;
    bool changed = false;
    bool sync = false;

    for (AnimKitSegmentBoneSetInst* boneSet = manager->m_segmentBoneSets.Head(); boneSet;) {
        AnimKitSegmentBoneSetInst* next = manager->m_segmentBoneSets.Next(boneSet);

        if (boneSet->m_flags & 0x10) {
            boneSet = next;
            continue;
        }

        AnimKitSegmentInst* segment = boneSet->m_segment;

        if (manager->m_flags & 0x100) {
            int32_t slot = AnimKitManagerFindBoneSet(manager, boneSet->m_boneSet, segment->m_segmentFlags);

            if (slot != boneSet->m_slot && slot != -1) {
                boneSet->m_slot = uint8_t(slot);
            }
        }

        if (!(uint8_t(segment->m_flags) & 0x81) || boneSet->m_slot >= workCount) {
            boneSet = next;
            continue;
        }

        uint32_t slot = boneSet->m_slot;
        uint32_t layerIndex = (segment->m_segmentFlags >> 2) & 1;
        uint32_t bit = 1u << slot;
        AnimKitBoneSetLayer* layer = &work[slot].m_layers[layerIndex];

        if (layerIndex && (manager->m_flags & 0x200)) {
            AnimKitQueueBoneSetSegment(boneSet, &segments);
            boneSet = next;
            continue;
        }

        AnimKitSegmentBoneSetInst* top = AnimKitBoneSetLayerTop(layer);

        if (top) {
            AnimKitQueueBoneSetSegment(top, &segments);
        }

        layer->m_list.push_back(boneSet);
        uint32_t mask = masks[layerIndex] & ~bit;
        masks[layerIndex] = mask;

        if (segment->m_segmentFlags & 0x100) {
            uint32_t found = 0;
            uint32_t childBit = 1;

            for (int32_t j = 0; j <= maxSlot; ++j) {
                if (bit & s_animKitBoneSets[j].m_ancestors) {
                    AnimKitSegmentBoneSetInst* childTop = AnimKitBoneSetLayerTop(&work[j].m_layers[layerIndex]);

                    if (childTop) {
                        AnimKitQueueBoneSetSegment(childTop, &segments);
                    }

                    found |= childBit;
                }

                childBit = AnimKitRotl(childBit, 1);
            }

            changed |= found != 0;
            masks[layerIndex] = mask | found;
        }

        if (sync) {
            AnimKitBoneSetDropOverridden(uint8_t(slot), layerIndex, &segments, &work, maxSlot);
        }

        if (segment->m_segmentFlags & 0x20000) {
            sync = true;
            layer->m_flags |= 1;
        } else {
            layer->m_flags &= ~1;
        }

        if (maxSlot <= int32_t(slot)) {
            maxSlot = int32_t(slot);
        }

        boneSet = next;
    }

    if (changed && maxSlot >= 0) {
        uint32_t bit = AnimKitRotl(1u, maxSlot);

        for (int32_t j = maxSlot; j >= 0; --j) {
            bool any = false;

            for (uint32_t layerIndex = 0; layerIndex < 2; ++layerIndex) {
                AnimKitBoneSetLayer* layer = &work[j].m_layers[layerIndex];

                if (masks[layerIndex] & bit) {
                    layer->m_list.clear();
                } else {
                    any |= !layer->m_list.empty();
                }
            }

            if (!any && j == maxSlot && maxSlot > 0) {
                --maxSlot;
            }

            bit = AnimKitRotr(bit, 1);
        }
    }

    if (!segments.empty()) {
        AnimKitBoneSetRemoveSegments(manager, &segments, &work, &insts, uint32_t(maxSlot));
    }

    int32_t top = maxSlot;

    if (manager->m_maxBoneSet > top) {
        top = manager->m_maxBoneSet;
    }

    if (top >= int32_t(workCount)) {
        top = int32_t(workCount) - 1;
    }

    bool restarted = false;

    for (int32_t j = 0; j <= top; ++j) {
        for (uint32_t layerIndex = 0; layerIndex < 2; ++layerIndex) {
            AnimKitSegmentBoneSetInst* boneSet = AnimKitBoneSetLayerTop(&work[j].m_layers[layerIndex]);

            if (boneSet && (boneSet->m_segment->m_flags & 8)) {
                boneSet->m_segment->m_flags &= 0xFFF7;
                AnimKitInstStart(boneSet->m_segment->m_inst);
                restarted = true;
            }
        }
    }

    if (restarted && depth < 3) {
        AnimKitManagerEvaluate(manager, depth + 1);
        return;
    }

    uint32_t flags = manager->m_flags;
    manager->m_maxBoneSet = maxSlot;
    manager->m_flags = flags & 0xFFFFFEDB;

    for (int32_t j = 0; j <= top && j < int32_t(manager->m_boneSets.size()); ++j) {
        AnimKitBoneSetInst* boneSetInst = &manager->m_boneSets[j];

        for (uint32_t layerIndex = 0; layerIndex < 2; ++layerIndex) {
            AnimKitSegmentBoneSetInst* boneSet = AnimKitBoneSetLayerTop(&work[j].m_layers[layerIndex]);

            if (boneSetInst->m_bones[layerIndex] != boneSet || (boneSet && (boneSet->m_flags & 2)) || (boneSetInst->m_mode[layerIndex] & 1) || (flags & 0x100)) {
                AnimKitBoneSetApply(manager, boneSet, &boneSetInst->m_bones[layerIndex], &boneSetInst->m_mode[layerIndex], &boneSetInst->m_blendTime[layerIndex], &work, &insts, uint32_t(j), int32_t(layerIndex), uint8_t(flags));
            }
        }
    }

    uint32_t count = uint32_t(insts.size());

    for (uint32_t i = 0; i < count; ++i) {
        AnimKitInstStop(insts[i], 1, nullptr);
    }

    uint32_t managerFlags = manager->m_flags;

    if (managerFlags & 0x40) {
        CM2Model* current = manager->m_model;
        manager->m_flags = (managerFlags & 0xFFFFFF3F) | 0x80;

        if (current) {
            AnimKitModelSetPaused(current, true);
        }

        manager->m_pausedTime = AnimKitModelTime(manager->m_model);
    }

    AnimKitManagerUpdateSyncFlag(manager, 1);

    if (manager->m_callback) {
        manager->m_callback(manager, manager->m_callbackData);
    }
}

static void AnimKitBoneSetQueue(AnimKitSegmentBoneSetInst* boneSet, AnimKitSegmentList* segments) {
    AnimKitQueueBoneSetSegment(boneSet, segments);
}

static void AnimKitBoneSetDropOverridden(uint8_t slot, uint32_t layerIndex, AnimKitSegmentList* segments, AnimKitBoneSetWorkArray* work, int32_t maxSlot) {
    uint32_t bit = 1u << slot;

    for (int32_t j = 0; j <= maxSlot && j < int32_t(work->size()); ++j) {
        if (!(bit & s_animKitBoneSets[j].m_children)) {
            continue;
        }

        AnimKitBoneSetLayer* layer = &(*work)[j].m_layers[layerIndex];

        if (layer->m_flags & 1) {
            int32_t count = int32_t(layer->m_list.size());

            for (int32_t k = count - 1; k >= 0; --k) {
                AnimKitSegmentBoneSetInst* boneSet = layer->m_list[k];

                if (!(boneSet->m_segment->m_segmentFlags & 0x20000)) {
                    AnimKitSegmentBoneSetInst* keep = uint32_t(k) < layer->m_list.size() - 1 ? boneSet : nullptr;
                    layer->m_list.resize(size_t(k) + 1);

                    if (keep) {
                        AnimKitSegmentInst* segment = keep->m_segment;

                        for (int32_t index = int32_t(segments->size()) - 1; index >= 0; --index) {
                            if ((*segments)[index] == segment) {
                                segment->m_pendingBoneSetMask &= ~(1u << keep->m_boneSet);
                                uint32_t last = uint32_t(segments->size()) - 1;

                                if (uint32_t(index) != last) {
                                    (*segments)[index] = (*segments)[last];
                                }

                                segments->pop_back();
                                break;
                            }
                        }
                    }

                    break;
                }

                AnimKitBoneSetQueue(boneSet, segments);
            }
        }

        layer->m_flags &= ~1;
    }
}

static void AnimKitBoneSetRemoveSegments(CAnimKitManager* manager, AnimKitSegmentList* segments, AnimKitBoneSetWorkArray* work, AnimKitInstList* insts, uint32_t count) {
    uint32_t total = uint32_t(segments->size());

    if (count > work->size()) {
        count = uint32_t(work->size());
    }

    for (uint32_t i = 0; i < total; ++i) {
        AnimKitSegmentInst* segment = (*segments)[i];

        if (!segment) {
            continue;
        }

        uint32_t pending = segment->m_pendingBoneSetMask;

        if (!pending) {
            continue;
        }

        uint32_t segmentFlags = segment->m_segmentFlags;
        uint32_t all = segment->m_boneSetMask;
        segment->m_pendingBoneSetMask = 0;

        if ((segmentFlags & 0x100000) && pending == all) {
            segment->m_flags |= 8;
        } else if (segmentFlags & 0x2000) {
            segment->m_flags |= 0x10;
        }

        if (!((segmentFlags & 0xA00) || ((segmentFlags & 0x1400) && pending == all))) {
            continue;
        }

        for (uint32_t j = 0; j < count; ++j) {
            for (uint32_t layerIndex = 0; layerIndex < 2; ++layerIndex) {
                AnimKitBoneSetLayer* layer = &(*work)[j].m_layers[layerIndex];

                for (uint32_t k = 0; k < layer->m_list.size(); ++k) {
                    if (layer->m_list[k] && layer->m_list[k]->m_segment == segment) {
                        layer->m_list[k] = nullptr;
                    }
                }
            }
        }

        bool removeInst = false;
        uint16_t state = segment->m_flags & 3;

        if (state != 2) {
            segment->m_flags = (segment->m_flags & 0xFFFC) | 2;

            if (!AnimKitManagerStopSegment(manager, segment, 0)) {
                removeInst = true;
            } else {
                CAnimKitInst* owner = segment->m_inst;

                if (!(state & 2)) {
                    AnimKitInstSegmentStopped(owner);
                }

                if (AnimKitInstAllStopped(owner)) {
                    removeInst = true;
                }
            }
        }

        if (removeInst || (segmentFlags & 0x800) || ((segmentFlags & 0x1000) && pending == all)) {
            CAnimKitInst* inst = segment->m_inst;

            for (uint32_t j = 0; j < count; ++j) {
                for (uint32_t layerIndex = 0; layerIndex < 2; ++layerIndex) {
                    AnimKitBoneSetLayer* layer = &(*work)[j].m_layers[layerIndex];

                    for (uint32_t k = 0; k < layer->m_list.size(); ++k) {
                        if (layer->m_list[k] && layer->m_list[k]->m_segment->m_inst == inst) {
                            layer->m_list[k] = nullptr;
                        }
                    }
                }
            }

            for (uint32_t k = i + 1; k < total; ++k) {
                AnimKitSegmentInst* other = (*segments)[k];

                if (other && other->m_inst == inst) {
                    (*segments)[k] = nullptr;
                }
            }

            insts->push_back(inst);
        }
    }
}

static void AnimKitBoneSetBlend(uint8_t* mode, uint16_t* time, bool primary, AnimKitSegmentBoneSetInst* added, bool hadPrevious, AnimKitSegmentBoneSetInst* removed, uint8_t oldMode, uint16_t oldTime, uint8_t flags) {
    uint8_t current = *mode;

    if (current == 5) {
        return;
    }

    uint32_t inBlend = 0;
    AnimKitSegmentInst* addedSegment = nullptr;

    if (added) {
        addedSegment = added->m_segment;

        if (addedSegment && (!primary || hadPrevious || (flags & 0x20) || (addedSegment->m_resolveFlags & 1))) {
            *mode = 5;
            return;
        }
    }

    AnimKitSegmentInst* removedSegment = nullptr;

    if (removed) {
        removedSegment = removed->m_segment;

        if (removedSegment && (removed->m_flags & 4)) {
            *mode = 5;
            return;
        }
    }

    if ((oldMode & 3) == 3) {
        *mode = 5;
        return;
    }

    if (current == 1) {
        return;
    }

    int32_t addedFlags = addedSegment ? SegmentFlags(addedSegment->m_record) : 0;
    int32_t removedFlags = removedSegment ? SegmentFlags(removedSegment->m_record) : 0;
    uint32_t addedBlend = addedFlags & 0x500;
    bool outBlend = current != 4 && ((removedFlags & 0xA00) | (oldMode & 0xC));

    if (!addedBlend && !outBlend) {
        return;
    }

    uint16_t value = *time;
    uint16_t target = value;
    uint32_t outFlags = 0;

    if (outBlend) {
        inBlend = (oldMode & 4) | (removedFlags & 0x200);
        outFlags = (oldMode & 8) | (removedFlags & 0x800);
        uint16_t removedTime = removedSegment ? SegmentBlendOut(removedSegment->m_record) : oldTime;

        if (inBlend) {
            target = removedTime;

            if (value > removedTime) {
                target = value;
            }
        }

        if (outFlags) {
            if (target < removedTime) {
                removedTime = target;
            }

            target = removedTime;
        }
    }

    if (addedBlend) {
        uint32_t addedIn = addedFlags & 0x100;
        uint32_t addedOut = addedFlags & 0x400;
        inBlend |= addedIn;
        outFlags |= addedOut;
        uint16_t addedTime = SegmentBlendIn(addedSegment->m_record);

        if (addedIn) {
            uint16_t larger = addedTime;

            if (target > addedTime) {
                larger = target;
            }

            target = larger;
        }

        if (addedOut) {
            if (target < addedTime) {
                addedTime = target;
            }

            target = addedTime;
        }
    }

    if (current) {
        switch (current) {
            case 2:
                if (value >= target) {
                    value = target;
                }

                *time = value;

                if (inBlend) {
                    *mode = 1;
                    current = 1;
                }

                break;
            case 3:
                if (value <= target) {
                    value = target;
                }

                *time = value;

                if (outFlags) {
                    *mode = 1;
                    current = 1;
                }

                break;
            case 4:
                *time = target;
                current = 1;
                *mode = 1;
                break;
        }
    } else {
        *time = target;

        if (inBlend) {
            if (outFlags) {
                *mode = 1;
                current = 1;
            } else {
                *mode = 3;
                current = 3;
            }
        } else if (outFlags) {
            *mode = 2;
            current = 2;
        }
    }

    if (*time < 0x10 && ((current - 1) & 0xFD) == 0) {
        *mode = 5;
    }
}

static uint32_t AnimKitBoneSetApply(CAnimKitManager* manager, AnimKitSegmentBoneSetInst* boneSet, AnimKitSegmentBoneSetInst** current, uint8_t* mode, uint16_t* blendTime, AnimKitBoneSetWorkArray* work, AnimKitInstList* insts, uint32_t slot, int32_t layerIndex, uint8_t flags) {
    if (!manager->m_model) {
        return 0;
    }

    AnimKitSegmentBoneSetInst* previous = *current;
    uint8_t oldMode = *mode;
    uint16_t oldTime = *blendTime;
    *mode = oldMode & 0xF0;
    *blendTime = 0;
    *current = boneSet;
    const RetailAnimKitBoneSetRec* boneSetRecord = g_retailAnimKitBoneSetDB.GetRecord(int32_t(slot));

    if (!boneSetRecord || !manager->m_model) {
        return 0;
    }

    bool primary = layerIndex == 0;
    uint32_t bone = AnimKitManagerResolveBoneSet(manager, boneSetRecord);
    bool empty;
    bool applied;

    if (!boneSet || (boneSet->m_flags & 0x10)) {
        empty = true;
        applied = false;
    } else {
        empty = false;
        applied = true;
    }

    bool hadPrevious = boneSet && (boneSet->m_flags & 0x20);

    if (applied) {
        boneSet->m_flags &= ~2;
        boneSet->m_flags = (boneSet->m_flags & 0xD7) | 8;
        AnimKitSegmentInst* segment = boneSet->m_segment;

        if (segment && segment->m_anim < int16_t(s_animationCount)) {
            uint32_t parent = BoneSetParent(boneSetRecord);
            bool covered = false;

            while (parent < s_animKitBoneSetCount && parent < work->size()) {
                AnimKitSegmentBoneSetInst* top = AnimKitBoneSetLayerTop(&(*work)[parent].m_layers[layerIndex]);

                if (top) {
                    if (top->m_segment == boneSet->m_segment) {
                        boneSet->m_flags |= 0x22;
                        empty = true;
                        covered = true;
                    }

                    break;
                }

                const RetailAnimKitBoneSetRec* parentRecord = g_retailAnimKitBoneSetDB.GetRecord(int32_t(parent));
                parent = parentRecord ? BoneSetParent(parentRecord) : uint32_t(-1);
            }

            if (!covered) {
                if (segment->m_flags & 0x10) {
                    AnimKitManagerQueueSegmentEnd(manager, segment, insts);
                }

                int16_t anim = segment->m_anim;
                float speed = AnimKitManagerGetSegmentSpeed(manager, segment);
                const RetailAnimKitSegmentRec* segmentRecord = segment->m_record;
                int32_t time;

                if (SegmentFlags(segmentRecord) & 8) {
                    speed = 0.0f;
                    time = SegmentStartTime(segmentRecord);
                } else if (segment->m_flags & 0x24) {
                    if (speed < 0.0f) {
                        time = 0;
                    } else {
                        time = AnimKitModelDuration(manager->m_model, anim, segment->m_variation) * segment->m_loops;
                    }

                    speed = 0.0f;
                } else {
                    time = AnimKitManagerGetSegmentTime(manager, segment, speed);
                    AnimKitManagerWrapSegmentTime(manager, segment, speed, &time);
                }

                float weight = segment->m_blendWeight;

                if (time < 0) {
                    time = 0;
                }

                uint8_t blendMode = segment->m_blendMode;
                uint16_t blendValue = segment->m_blendTime;
                AnimKitBoneSetBlend(&blendMode, &blendValue, primary, boneSet, hadPrevious, previous, oldMode, oldTime, flags);

                if (segment->m_resolveFlags & 2) {
                    boneSet->m_flags |= 4;
                } else {
                    boneSet->m_flags &= 0xFB;
                }

                if (bone > 0x129) {
                    segment->m_flags &= 0xF9FF;
                    segment->m_speed = speed;
                    AnimKitManagerSetSequence(manager, 0xFFFFFFFF, uint32_t(int32_t(anim)), segment->m_variation, uint32_t(time), speed, primary, segment->m_loops, blendMode, blendValue, weight);
                } else {
                    segment->m_speed = speed;
                    segment->m_flags &= 0xF9FF;
                    AnimKitBoneGroup group;
                    AnimKitBoneGroupInit(&group, bone);

                    for (const uint32_t* it = group.m_begin; it != group.m_end; ++it) {
                        uint32_t id = *it;

                        if (AnimKitModelHasBone(manager->m_model, id)) {
                            AnimKitModelSetSequence(manager->m_model, id, uint32_t(int32_t(anim)), segment->m_variation, uint32_t(time), speed, primary, segment->m_loops, blendMode, blendValue, 0, weight);
                        }
                    }
                }
            }
        }
    }

    if (!empty) {
        if (previous && previous != boneSet) {
            previous->m_flags &= 0xD7;
        }

        return 0;
    }

    if (AnimKitModelHasBone(manager->m_model, bone)) {
        AnimKitAnimInfo info;
        AnimKitModelGetAnimInfo(manager->m_model, bone, &info);

        if (info.m_animation != 0xFFFFFFFF) {
            uint8_t blendMode = 0;
            uint16_t blendValue = 150;
            AnimKitBoneSetBlend(&blendMode, &blendValue, primary, nullptr, false, previous, oldMode, oldTime, flags);

            if (bone <= 0x129) {
                AnimKitBoneGroup group;
                AnimKitBoneGroupInit(&group, bone);

                for (const uint32_t* it = group.m_begin; it != group.m_end; ++it) {
                    uint32_t id = *it;

                    if (AnimKitModelHasBone(manager->m_model, id)) {
                        AnimKitModelStop(manager->m_model, id, blendMode, layerIndex == 0, 0, 0, blendValue);
                    }
                }
            } else if (!layerIndex) {
                uint16_t anim = AnimKitManagerResolveAnim(manager, 0, 0, 0, nullptr, nullptr, false);

                if (int16_t(anim) >= int16_t(s_animationCount)) {
                    anim = 0;
                }

                AnimKitModelSetSequence(manager->m_model, 0xFFFFFFFF, uint32_t(int32_t(int16_t(anim))), 0xFFFFFFFF, 0, 1.0f, 1, 0, blendMode, blendValue, 0, 1.0f);
            }
        }
    }

    if (previous && previous != boneSet) {
        previous->m_flags &= 0xD7;
    }

    return 0;
}

static void AnimKitManagerQueueSegmentEnd(CAnimKitManager* manager, AnimKitSegmentInst* segment, AnimKitInstList* insts) {
    segment->m_flags &= 0xFFEB;
    float speed = (SegmentFlags(segment->m_record) & 8) ? 0.0f : AnimKitManagerGetSegmentSpeed(manager, segment);
    int32_t start;

    if (fabsf(speed) <= 1e-5f) {
        start = SegmentStartTime(segment->m_record);
    } else {
        start = AnimKitManagerGetTime(manager);
    }

    segment->m_startTime = start;

    if (AnimKitManagerScheduleSegmentEnd(manager, segment, speed, 0)) {
        return;
    }

    CAnimKitInst* inst = segment->m_inst;

    if (std::find(insts->begin(), insts->end(), inst) == insts->end()) {
        insts->push_back(inst);
    }
}

CAnimKitInst* AnimKitManagerCreateInst(CAnimKitManager* manager, int32_t animKitID, int32_t replace, uint16_t anim, const AnimKitParams* params, CAnimKitInst* reuse) {
    if (!manager->m_model) {
        return nullptr;
    }

    int32_t id = animKitID;
    const RetailAnimKitRec* record = g_retailAnimKitDB.GetRecord(id);

    if (!record) {
        return nullptr;
    }

    CAnimKitInst* inst;

    if (reuse) {
        reuse->m_link.Unlink();
        inst = reuse;
        inst->m_id = ++manager->m_lastInstID;
    } else {
        inst = new CAnimKitInst();
        inst->m_id = ++manager->m_lastInstID;
    }

    manager->m_insts.LinkToTail(inst);
    manager->m_instMap.emplace(inst->m_id, inst);
    inst->m_segmentState &= 0xFFFFF000;
    inst->m_flags = replace != 0;

    if (!params) {
        inst->m_segmentFlags = 0;
        inst->m_speedOffset = 0.0f;
    } else {
        inst->m_segmentFlags = params->m_segmentFlags;
        inst->m_speedOffset = params->m_hasSpeedOffset ? params->m_speedOffset : 0.0f;

        if (params->m_noReplacement) {
            inst->m_flags |= 0x200;
        }

        if (params->m_noDuration && !AnimKitDuration(record)) {
            inst->m_flags |= 0x10;
        }
    }

    bool copy = false;

    if (!reuse) {
        inst->m_boneSet = (!params || params->m_boneSet == -1) ? 0xFF : uint8_t(params->m_boneSet);
        inst->m_variation = (params && params->m_variation < 0xFF) ? uint8_t(params->m_variation) : 0xFF;

        if (anim == 0xFFFF) {
            anim = s_animationCount;
        }

        inst->m_anim = anim;
        inst->m_blendTime = 0;
        inst->m_flags &= ~0x100;

        if (params) {
            if (params->m_blendSeconds <= 0.0f) {
                inst->m_blendTime = params->m_blendTime;
            } else {
                inst->m_blendTime = uint16_t(int32_t(params->m_blendSeconds * 65535.0f));
                inst->m_flags |= 0x100;
            }

            inst->m_blendOutMode = params->m_blendOutMode;
            copy = true;
        }
    } else if (params) {
        inst->m_blendOutMode = params->m_blendOutMode;
        copy = true;
    }

    if (copy) {
        inst->m_blendOutTime = params->m_blendOutTime;
        inst->m_blendOutTime2 = params->m_blendOutTime2;
        inst->m_blendOutWeight = params->m_blendOutWeight;
        inst->m_instanceID = params->m_instanceID;
        inst->unk_0068 = params->unk_002C;
    } else {
        inst->m_blendOutMode = 0;
        inst->m_blendOutTime = 0;
        inst->m_blendOutTime2 = 0;
        inst->m_blendOutWeight = 1.0f;
        inst->m_instanceID = 0;
        inst->unk_0068 = 0;
    }

    inst->m_manager = manager;
    inst->m_record = record;
    inst->m_animKitID = uint32_t(id);
    inst->m_requestedID = uint32_t(animKitID);

    if (!reuse) {
        inst->m_callback.m_function = nullptr;
        inst->m_callback.m_functionRef = nullptr;
    }

    inst->m_startTime = AnimKitManagerGetTime(manager);
    inst->m_endTime = -1;

    if (!AnimKitModelLoaded(manager->m_model)) {
        inst->m_flags |= 2;
        return inst;
    }

    if (AnimKitManagerStartInst(manager, inst, 0, params)) {
        return inst;
    }

    return nullptr;
}

uint32_t AnimKitManagerStartInst(CAnimKitManager* manager, CAnimKitInst* inst, uint32_t notify, const AnimKitParams* params) {
    int32_t duration = AnimKitDuration(inst->m_record);

    if (duration <= 0) {
        if (!(inst->m_flags & 1)) {
            inst->m_flags |= 0x10;
        }
    } else {
        AnimKitManagerScheduleInst(manager, inst, AnimKitModelTime(manager->m_model), duration);
    }

    // A copy, a refresh inside this call may rebuild the lookup.
    std::vector<const RetailAnimKitSegmentRec*> records = AnimKitSegmentsOf(int32_t(inst->m_animKitID));
    uint32_t count = uint32_t(records.size());
    std::vector<uint16_t> anims(count, 0);
    std::vector<uint16_t> flags(count, 0);
    std::vector<uint8_t> valid(count, 0);
    uint32_t i = 0;

    for (; i < count; ++i) {
        uint32_t result = AnimKitManagerCheckSegment(manager, records[i], inst, &anims[i], &flags[i]);

        if (result == 2) {
            break;
        }

        if (result != 1 && anims[i] != 0xFFFF) {
            valid[i] = 1;
        }
    }

    if (i == count) {
        AnimKitSegmentQueue starts;
        AnimKitSegmentQueue stops;
        starts.reserve(count);
        stops.reserve(count);

        for (uint32_t index = 0; index < count; ++index) {
            AnimKitSegmentInst* segment = nullptr;

            if (valid[index]) {
                segment = AnimKitManagerCreateSegment(manager, inst, index, int16_t(anims[index]), inst->m_anim, inst->m_boneSet, inst->m_variation, flags[index], inst->m_blendOutMode, inst->m_blendOutTime, inst->m_blendOutTime2, inst->m_blendOutWeight, params);

                if (segment) {
                    uint32_t state = inst->m_segmentState;
                    inst->m_blendOutMode = 0;
                    inst->m_blendOutTime = 0;
                    inst->m_blendOutTime2 = 0;
                    inst->m_blendOutWeight = 1.0f;
                    inst->m_segmentState = state ^ ((uint8_t(state) ^ uint8_t(state + 1)) & 0x3F);
                    AnimKitManagerQueueSegment(manager, segment, &starts, &stops);
                }
            }

            inst->m_segments.push_back(segment);
        }

        for (uint32_t index = 0; index < starts.size(); ++index) {
            AnimKitSegmentInst* segment = starts[index];
            uint16_t state = segment->m_flags & 3;

            if (state == 1) {
                continue;
            }

            segment->m_flags = (segment->m_flags & 0xFFFC) | 1;

            if (!AnimKitManagerStartSegment(manager, segment, 0, int32_t(notify))) {
                return AnimKitInstStop(inst, 0, nullptr);
            }

            CAnimKitInst* owner = segment->m_inst;

            if (state & 2) {
                AnimKitInstSegmentRestarted(owner);
            }

            if (AnimKitInstAllStopped(owner)) {
                return AnimKitInstStop(inst, 0, nullptr);
            }
        }

        for (uint32_t index = 0; index < stops.size(); ++index) {
            AnimKitSegmentInst* segment = stops[index];
            uint16_t state = segment->m_flags & 3;

            if (state == 2) {
                continue;
            }

            segment->m_flags = (segment->m_flags & 0xFFFC) | 2;

            if (!AnimKitManagerStopSegment(manager, segment, 0)) {
                return AnimKitInstStop(inst, 0, nullptr);
            }

            CAnimKitInst* owner = segment->m_inst;

            if (!(state & 2)) {
                AnimKitInstSegmentStopped(owner);
            }

            if (AnimKitInstAllStopped(owner)) {
                return AnimKitInstStop(inst, 0, nullptr);
            }
        }

        if ((inst->m_segmentState & 0x3F) && (inst->m_flags & 0x60)) {
            int32_t now = AnimKitModelTime(manager->m_model);

            for (uint32_t index = 0; index < count && index < inst->m_segments.size(); ++index) {
                if (inst->m_segments[index]) {
                    continue;
                }

                if ((inst->m_flags & 0x20) && !AnimKitManagerStartChainedSegments(manager, inst, uint8_t(index), now, 0)) {
                    return AnimKitInstStop(inst, 0, nullptr);
                }

                if ((inst->m_flags & 0x40) && !AnimKitManagerStopChainedSegments(manager, inst, uint8_t(index), now, 0)) {
                    return AnimKitInstStop(inst, 0, nullptr);
                }
            }
        }
    }

    if (!(inst->m_segmentState & 0x3F)) {
        return AnimKitInstStop(inst, 0, nullptr);
    }

    inst->m_blendTime = 0;
    return 1;
}

void AnimKitManagerReleaseInst(CAnimKitManager* manager, CAnimKitInst* inst) {
    uint32_t count = uint32_t(inst->m_segments.size());

    for (uint32_t i = 0; i < count; ++i) {
        AnimKitSegmentInst*& segment = inst->m_segments[i];

        if (segment) {
            AnimKitManagerReleaseSegment(manager, segment);
            segment = nullptr;
        }
    }

    // A destroy callback may add another one, so the list is walked by index.
    for (size_t i = 0; i < inst->m_destroyCallbacks.size(); ++i) {
        CAnimKitInst::DestroyCallbackData callback = inst->m_destroyCallbacks[i];

        if (callback.m_callback) {
            CAnimKitInst* self = inst;
            callback.m_callback(&self, callback.m_data);
        }
    }

    inst->m_destroyCallbacks.clear();
    inst->m_segments.clear();
    inst->m_flags |= 0x80;
    inst->m_link.Unlink();
    manager->m_instMap.erase(inst->m_id);
    s_animKitPendingInsts.LinkToTail(inst);
    AnimKitManagerUpdateNextInstTime(manager);
    AnimKitManagerUpdateNextSegmentTime(manager);
}

uint32_t AnimKitManagerStartChainedSegments(CAnimKitManager* manager, CAnimKitInst* inst, uint8_t index, int32_t now, int32_t notify) {
    uint32_t count = uint32_t(inst->m_segments.size());
    AnimKitSegmentInst* source = index < count ? inst->m_segments[index] : nullptr;

    for (uint32_t i = 0; i < count; ++i) {
        AnimKitSegmentInst* segment = inst->m_segments[i];

        if (!segment) {
            continue;
        }

        const RetailAnimKitSegmentRec* record = segment->m_record;

        if (index == SegmentStartParam(record) && segment->m_index != index && SegmentStartCondition(record) == 1) {
            if (source && (SegmentFlags(record) & 0x40)) {
                segment->m_variationOverride = source->m_variation;
            }

            if (!AnimKitManagerScheduleSegment(manager, segment, now, SegmentStartDelay(record), 0, notify)) {
                return 0;
            }
        }

        if (index == uint8_t(SegmentEndParam(record)) && SegmentEndCondition(record) == 4) {
            if (!AnimKitManagerScheduleSegment(manager, segment, now, SegmentEndDelay(record), 1, notify)) {
                return 0;
            }
        }
    }

    return 1;
}

uint32_t AnimKitManagerStopChainedSegments(CAnimKitManager* manager, CAnimKitInst* inst, uint8_t index, int32_t now, int32_t notify) {
    uint32_t count = uint32_t(inst->m_segments.size());
    AnimKitSegmentInst* source = index < count ? inst->m_segments[index] : nullptr;

    for (uint32_t i = 0; i < count; ++i) {
        AnimKitSegmentInst* segment = inst->m_segments[i];

        if (!segment) {
            continue;
        }

        const RetailAnimKitSegmentRec* record = segment->m_record;

        if (index == SegmentStartParam(record) && SegmentStartCondition(record) == 2) {
            if (source && (SegmentFlags(record) & 0x40)) {
                segment->m_variationOverride = source->m_variation;
            }

            if (!AnimKitManagerScheduleSegment(manager, segment, now, SegmentStartDelay(record), 0, notify)) {
                return 0;
            }
        }

        if (index == uint8_t(SegmentEndParam(record)) && segment->m_index != index && SegmentEndCondition(record) == 5) {
            if (!AnimKitManagerScheduleSegment(manager, segment, now, SegmentEndDelay(record), 1, notify)) {
                return 0;
            }
        }
    }

    return 1;
}

static void AnimKitSegmentDiscard(AnimKitSegmentInst* segment) {
    segment->m_link.Unlink();
    delete segment;
}

AnimKitSegmentInst* AnimKitManagerCreateSegment(CAnimKitManager* manager, CAnimKitInst* inst, uint32_t index, int16_t anim, uint16_t requestedAnim, uint8_t boneSet, uint8_t variation, uint16_t flags, uint8_t blendMode, uint16_t blendTime, uint16_t blendOutTime, float blendWeight, const AnimKitParams* params) {
    const RetailAnimKitSegmentRec* record = AnimKitSegmentGetByIndex(inst->m_animKitID, index);

    if (!record) {
        return nullptr;
    }

    uint16_t resolved = s_animationCount;

    if (requestedAnim != s_animationCount) {
        bool noReplacement = (inst->m_flags & 0x200) != 0;
        resolved = AnimKitManagerResolveAnim(manager, requestedAnim, SegmentFlags(record) & 1, uint32_t(inst->m_startTime), nullptr, &flags, noReplacement);
    }

    AnimKitSegmentInst* segment = new AnimKitSegmentInst();
    segment->m_index = uint8_t(index);
    segment->m_flags = flags;
    segment->m_instVariation = variation;
    segment->m_inst = inst;
    segment->m_record = record;
    segment->m_boneSetMask = 0;
    segment->m_pendingBoneSetMask = 0;
    segment->m_variation = 0;
    segment->m_loops = 0;
    segment->m_resolveFlags = 0;
    segment->m_speed = 1.0f;
    segment->m_loopsOverride = 0;
    segment->m_requestedAnim = requestedAnim;
    segment->m_speedMode = 0;
    segment->m_speedFactor = 0.0f;

    if (params) {
        segment->m_speedMode = params->m_speedMode;
        segment->m_speedFactor = params->m_speedFactor;
    }

    segment->m_variationOverride = 0xFF;

    if (int16_t(resolved) < int16_t(s_animationCount)) {
        anim = int16_t(resolved);
    }

    segment->m_anim = anim;
    const RetailAnimKitConfigRec* config = g_retailAnimKitConfigDB.GetRecord(SegmentConfig(record));

    if (!config) {
        AnimKitSegmentDiscard(segment);
        return nullptr;
    }

    const RetailAnimKitSegmentRec* segmentRecord = segment->m_record;
    segment->m_segmentFlags = uint32_t(SegmentOverrideFlags(segmentRecord)) | inst->m_segmentFlags | uint32_t(ConfigFlags(config));
    segment->m_blendMode = blendMode;
    segment->m_blendTime = blendTime;
    segment->m_blendOutTime = blendOutTime;
    segment->m_blendWeight = blendWeight;
    segment->m_startTime = 0;
    segment->m_startTimer = -1;
    segment->m_stopTimer = -1;

    for (const RetailAnimKitConfigBoneSetRec* configBoneSet : AnimKitConfigBoneSetsOf(SegmentConfig(segmentRecord))) {
        AnimKitManagerAddSegmentBoneSet(manager, segment, configBoneSet, boneSet);
    }

    if (!segment->m_boneSetMask) {
        AnimKitSegmentDiscard(segment);
        return nullptr;
    }

    return segment;
}

static void AnimKitManagerQueueSegment(CAnimKitManager* manager, AnimKitSegmentInst* segment, AnimKitSegmentQueue* starts, AnimKitSegmentQueue* stops) {
    int32_t now = AnimKitModelTime(manager->m_model);
    const RetailAnimKitSegmentRec* record = segment->m_record;
    CAnimKitInst* inst = segment->m_inst;
    uint8_t startType = SegmentStartCondition(record);

    if (startType) {
        if (startType == 1) {
            inst->m_flags |= 0x20;
        } else if (startType == 2) {
            inst->m_flags |= 0x40;
        }
    } else if (SegmentStartDelay(record)) {
        AnimKitManagerScheduleSegment(manager, segment, now, SegmentStartDelay(record), 0, 1);
    } else {
        starts->push_back(segment);
    }

    switch (SegmentEndCondition(record)) {
        case 2:
            if (SegmentEndDelay(record)) {
                AnimKitManagerScheduleSegment(manager, segment, now, SegmentEndDelay(record), 1, 1);
            } else {
                stops->push_back(segment);
            }

            break;
        case 4:
            inst->m_flags |= 0x20;
            break;
        case 5:
            inst->m_flags |= 0x40;
            break;
    }
}

void AnimKitManagerReleaseSegment(CAnimKitManager* manager, AnimKitSegmentInst* segment) {
    uint32_t count = uint32_t(segment->m_boneSets.size());

    for (uint32_t i = 0; i < count; ++i) {
        AnimKitSegmentBoneSetInst*& boneSet = segment->m_boneSets[i];

        if (boneSet) {
            AnimKitManagerReleaseSegmentBoneSet(manager, boneSet, segment->m_record);
            boneSet = nullptr;
        }
    }

    segment->m_boneSets.clear();
    segment->m_flags |= 0x80;
    segment->m_inst = nullptr;
    segment->m_link.Unlink();
    s_animKitPendingSegments.LinkToTail(segment);
}

uint32_t AnimKitManagerSetSegmentState(CAnimKitManager* manager, AnimKitSegmentInst* segment, uint32_t state, uint32_t notify, uint32_t restart) {
    uint32_t old = segment->m_flags & 3;

    if (state == old) {
        return 1;
    }

    segment->m_flags = uint16_t(state) | (segment->m_flags & 0xFFFC);

    if (state == 1) {
        if (!AnimKitManagerStartSegment(manager, segment, int32_t(notify), int32_t(restart))) {
            return 0;
        }
    } else if (state == 2) {
        if (!AnimKitManagerStopSegment(manager, segment, notify)) {
            return 0;
        }
    }

    CAnimKitInst* inst = segment->m_inst;

    if ((old & 2) != (state & 2)) {
        if (old & 2) {
            AnimKitInstSegmentRestarted(inst);
        } else {
            AnimKitInstSegmentStopped(inst);
        }
    }

    if (AnimKitInstAllStopped(inst)) {
        if (notify) {
            AnimKitInstStop(inst, 1, nullptr);
        }

        return 0;
    }

    return 1;
}

uint32_t AnimKitManagerStartSegment(CAnimKitManager* manager, AnimKitSegmentInst* segment, int32_t notify, int32_t restart) {
    AnimKitManagerSetPending(manager, 4);
    segment->m_flags &= 0xFFEB;
    int32_t now = AnimKitManagerGetTime(manager);
    float speed = AnimKitManagerGetSegmentSpeed(manager, segment);
    float absSpeed = fabsf(speed);

    if (absSpeed <= 1e-5f) {
        segment->m_startTime = SegmentStartTime(segment->m_record);
    } else if (restart) {
        segment->m_startTime = segment->m_inst->m_startTime;
    } else {
        segment->m_startTime = now;
    }

    AnimKitManagerChooseVariation(manager, segment);
    uint32_t count = uint32_t(segment->m_boneSets.size());

    for (uint32_t i = 0; i < count; ++i) {
        AnimKitSegmentBoneSetInst* boneSet = segment->m_boneSets[i];

        if (boneSet) {
            boneSet->m_flags |= 2;
        }
    }

    if (segment->m_inst->m_blendTime) {
        int32_t remaining = AnimKitManagerGetSegmentRemaining(manager, segment, speed);
        CAnimKitInst* inst = segment->m_inst;
        int32_t offset = 0;

        if (inst->m_flags & 0x100) {
            offset = int32_t(float(inst->m_blendTime) * (1.0f / 65535.0f) * float(remaining));
        } else if (remaining > 0) {
            int32_t blend = inst->m_blendTime;

            if (speed > 1e-4f && fabsf(speed - 1.0f) >= 0.001f) {
                blend = int32_t(float(blend) / speed);
            }

            offset = blend % remaining;
        }

        int32_t start = speed <= 0.0f ? segment->m_startTime + offset : segment->m_startTime - offset;

        if (start < 0) {
            CM2Model* model = manager->m_model;
            int32_t duration;

            if (AnimKitModelLoaded(model) && (duration = segment->m_loops * AnimKitModelDuration(model, segment->m_anim, segment->m_variation)) > 0 && absSpeed > FLT_EPSILON) {
                int32_t span = int32_t(float(duration) / absSpeed);
                start = span ? span + start % span : 0;
            } else {
                start = 0;
            }
        }

        segment->m_startTime = start;
    }

    const RetailAnimKitSegmentRec* record = segment->m_record;
    CAnimKitInst* inst = segment->m_inst;
    uint8_t endType = SegmentEndCondition(record);
    bool timed = false;

    if (!endType) {
        timed = true;
    } else if (endType == 1) {
        timed = (inst->m_flags & 0x10) != 0;
    } else if (endType == 3 || (endType == 4 && segment->m_index == SegmentStartParam(record))) {
        int32_t delay = SegmentEndDelay(record);

        if (segment->m_segmentFlags & 0x8000000) {
            delay = int32_t(float(delay) / manager->m_speed[1]);
        }

        if (!AnimKitManagerScheduleSegment(manager, segment, now, delay, 1, notify)) {
            return 0;
        }
    }

    if (timed && (absSpeed > 1e-5f || (inst->m_flags & 0x10))) {
        int32_t remaining = AnimKitManagerGetSegmentRemaining(manager, segment, speed);

        if (!SegmentEndCondition(record)) {
            remaining += SegmentEndDelay(record);
        }

        if (!AnimKitManagerScheduleSegment(manager, segment, now, remaining, 1, notify)) {
            return 0;
        }
    }

    if (inst->m_flags & 0x20) {
        return AnimKitManagerStartChainedSegments(manager, inst, segment->m_index, now, notify);
    }

    return 1;
}

uint32_t AnimKitManagerStopSegment(CAnimKitManager* manager, AnimKitSegmentInst* segment, uint32_t notify) {
    AnimKitManagerSetPending(manager, 4);
    segment->m_link.Unlink();
    segment->m_startTimer = -1;
    segment->m_stopTimer = -1;
    AnimKitManagerUpdateNextSegmentTime(manager);
    int32_t now = AnimKitModelTime(manager->m_model);
    CAnimKitInst* inst = segment->m_inst;

    if ((inst->m_flags & 0x40) && !AnimKitManagerStopChainedSegments(manager, inst, segment->m_index, now, int32_t(notify))) {
        return 0;
    }

    uint32_t result = 1;
    int8_t next = int8_t(SegmentLoopTo(segment->m_record));

    if (next != -1 && !(inst->m_flags & 0x10) && uint8_t(next) < inst->m_segments.size() && inst->m_segments[uint8_t(next)] && !s_animKitStopNested) {
        s_animKitStopNested = 1;
        AnimKitSegmentInst* target = inst->m_segments[uint8_t(next)];

        if (SegmentFlags(segment->m_record) & 4) {
            target->m_flags |= 0x800;
            target->m_variation = segment->m_variation;
        }

        result = AnimKitManagerSetSegmentState(manager, target, 1, notify, 0);

        if ((SegmentFlags(segment->m_record) & 4) && result) {
            target->m_flags &= ~0x800;
        }

        s_animKitStopNested = 0;
    }

    return result;
}

float AnimKitManagerGetSegmentSpeed(CAnimKitManager* manager, AnimKitSegmentInst* segment) {
    float speed = manager->m_speed[(segment->m_segmentFlags >> 27) & 1];

    if (int32_t(segment->m_segmentFlags) < 0 && segment->m_inst) {
        float scale = 1.0f - segment->m_inst->m_speedOffset;

        if (scale > 1e-4f) {
            speed /= scale;
        }
    }

    switch (segment->m_speedMode) {
        case 1:
            speed *= segment->m_speedFactor;
            break;
        case 2:
            speed = SegmentSpeed(segment->m_record) * speed * segment->m_speedFactor;
            break;
        case 3: {
            CM2Model* model = manager->m_model;

            if (model) {
                float moveSpeed = fabsf(AnimKitModelMoveSpeed(model, segment->m_anim, 0));

                if (moveSpeed > 1e-5f) {
                    speed = segment->m_speedFactor / moveSpeed;

                    if (speed > 2.0f) {
                        speed = (speed - 2.0f) * 0.25f + 2.0f;
                    }

                    break;
                }
            }

            speed *= SegmentSpeed(segment->m_record);
            break;
        }
        default:
            speed *= SegmentSpeed(segment->m_record);
            break;
    }

    if (std::isinf(speed) || std::isnan(speed)) {
        speed = 1.0f;
    } else if (segment->m_flags & 0x40) {
        speed = -speed;
    }

    return speed;
}

static bool AnimKitNotFinite(float value) {
    return std::isinf(value) || std::isnan(value);
}

int32_t AnimKitManagerGetSegmentTime(CAnimKitManager* manager, AnimKitSegmentInst* segment, float speed) {
    if (AnimKitNotFinite(speed)) {
        speed = 1.0f;
    }

    uint32_t flags = manager->m_flags;

    if ((flags & 0x40) && manager->m_syncTime != -1) {
        return manager->m_syncTime;
    }

    if (fabsf(speed) <= 1e-5f) {
        return segment->m_startTime;
    }

    int32_t now = (flags & 0x80) ? manager->m_pausedTime : AnimKitModelTime(manager->m_model);
    float elapsed = float(now - segment->m_startTime);

    if (AnimKitNotFinite(elapsed)) {
        elapsed = 0.0f;
    }

    float scaled = elapsed * speed;

    if (AnimKitNotFinite(scaled)) {
        scaled = 0.0f;
    }

    return int32_t(scaled) + SegmentStartTime(segment->m_record);
}

int32_t AnimKitManagerGetSegmentRemaining(CAnimKitManager* manager, AnimKitSegmentInst* segment, float speed) {
    CM2Model* model = manager->m_model;

    if (!model) {
        return 0;
    }

    float absSpeed = fabsf(speed);
    int32_t duration = segment->m_loops * AnimKitModelDuration(model, segment->m_anim, segment->m_variation);

    if (absSpeed <= 1e-5f || duration <= 0) {
        return 0;
    }

    int32_t time = AnimKitManagerGetSegmentTime(manager, segment, speed);

    if (speed <= 0.0f) {
        int32_t rest = (time - 1) % duration;

        if (rest < 0) {
            rest += duration;
        }

        return int32_t(float(rest + 1) / absSpeed);
    }

    int32_t rest = time % duration;

    if (rest < 0) {
        rest += duration;
    }

    return int32_t(float(duration - rest) / speed);
}

bool AnimKitManagerWrapSegmentTime(CAnimKitManager* manager, AnimKitSegmentInst* segment, float speed, int32_t* time) {
    CM2Model* model = manager->m_model;

    if (!model) {
        return false;
    }

    float absSpeed = fabsf(speed);

    if (absSpeed <= 1e-5f || segment->m_anim >= int16_t(s_animationCount) || !AnimKitModelLoaded(model)) {
        return false;
    }

    int32_t duration = segment->m_loops * AnimKitModelDuration(model, segment->m_anim, segment->m_variation);

    if (!duration) {
        return false;
    }

    int32_t value = *time;

    if (uint32_t(value) < uint32_t(duration)) {
        return false;
    }

    int32_t magnitude = value > 0 ? value : -value;
    int32_t wrapped = value % duration;
    *time = wrapped;

    if (wrapped < 0 && speed > 0.0f) {
        *time = wrapped + duration;
    } else if (wrapped > 0 && speed < 0.0f) {
        *time = wrapped - duration;
    }

    int32_t offset = SegmentStartTime(segment->m_record);
    int32_t start = AnimKitManagerGetTime(manager) - int32_t(float(*time - offset) / speed);

    if (start < 0) {
        int32_t span = int32_t(float(duration) / absSpeed);
        start = span ? span + start % span : 0;
    }

    segment->m_startTime = start;

    if (*time < 0) {
        *time += duration;
    }

    return magnitude >= duration;
}

void AnimKitManagerChooseVariation(CAnimKitManager* manager, AnimKitSegmentInst* segment) {
    const RetailAnimKitSegmentRec* record = segment->m_record;
    uint8_t instVariation = segment->m_instVariation;

    if (instVariation != 0xFF && !(segment->m_flags & 0x100)) {
        segment->m_variation = instVariation;
    } else if (segment->m_variationOverride != 0xFF) {
        segment->m_variation = segment->m_variationOverride;
    } else if (segment->m_flags & 0x100) {
        segment->m_variation = 0;
    } else if (SegmentFlags(record) & 2) {
        segment->m_variation = SegmentForcedVariation(record);
    } else if (AnimKitModelLoaded(manager->m_model)) {
        if (!(segment->m_flags & 0x800)) {
            segment->m_variation = uint8_t(AnimKitModelRandomVariation(manager->m_model, segment->m_anim));
        }
    } else {
        segment->m_variation = 0;
    }

    uint8_t loops = segment->m_loopsOverride;

    if (!loops) {
        if (!SegmentEndCondition(record) && SegmentEndParam(record)) {
            segment->m_loops = uint8_t(SegmentEndParam(record));
            return;
        }

        if (AnimKitModelLoaded(manager->m_model)) {
            int32_t repeat = AnimKitModelRepeatCount(manager->m_model, segment->m_anim, segment->m_variation);

            if (repeat == -1) {
                segment->m_loops = 0;
                return;
            }

            loops = uint8_t(repeat);
        } else {
            loops = 0;
        }
    }

    segment->m_loops = loops;
}

void AnimKitManagerRefreshAll(CAnimKitManager* manager) {
    for (CAnimKitInst* inst = manager->m_insts.Head(); inst;) {
        CAnimKitInst* next = manager->m_insts.Next(inst);
        uint32_t count = uint32_t(inst->m_segments.size());

        for (uint32_t i = 0; i < count && i < inst->m_segments.size(); ++i) {
            AnimKitSegmentInst* segment = inst->m_segments[i];

            if (segment && !AnimKitManagerRefreshSegment(manager, segment)) {
                break;
            }
        }

        inst = next;
    }

    AnimKitManagerUpdateNextInstTime(manager);
    AnimKitManagerUpdateNextSegmentTime(manager);
    manager->m_flags |= 0x100;
    AnimKitManagerSetPending(manager, 4);
}

uint32_t AnimKitManagerRefreshSegment(CAnimKitManager* manager, AnimKitSegmentInst* segment) {
    CAnimKitInst* inst = segment->m_inst;
    segment->m_flags &= 0xFE9F;
    uint16_t anim;
    uint32_t result = AnimKitManagerCheckSegment(manager, segment->m_record, inst, &anim, &segment->m_flags);

    if (anim == 0xFFFF) {
        AnimKitInstStop(segment->m_inst, 1, nullptr);
        return 0;
    }

    uint16_t requested = segment->m_requestedAnim;

    if (requested >= s_animationCount) {
        segment->m_anim = int16_t(anim);
    } else {
        CAnimKitInst* owner = segment->m_inst;
        uint32_t seed = uint32_t(owner->m_startTime);
        bool noReplacement = (owner->m_flags & 0x200) != 0;
        int32_t exact = ((SegmentFlags(segment->m_record) & 1) || (segment->m_resolveFlags & 8)) ? 1 : 0;
        uint16_t resolved = AnimKitManagerResolveAnim(manager, requested, exact, seed, nullptr, &segment->m_flags, noReplacement);
        segment->m_anim = int16_t(resolved);

        if (!(resolved < s_animationCount)) {
            segment->m_anim = int16_t(segment->m_requestedAnim);
        }
    }

    int32_t now = AnimKitModelTime(manager->m_model);

    if (result == 2) {
        AnimKitInstStop(segment->m_inst, 1, nullptr);
        return 0;
    }

    uint16_t flags = segment->m_flags;

    if (result == 1) {
        uint16_t state = flags & 3;

        if (state == 0) {
            if (!AnimKitManagerStartChainedSegments(manager, segment->m_inst, segment->m_index, now, 1)) {
                return 0;
            }
        }

        if (state <= 1) {
            if (!AnimKitManagerStopChainedSegments(manager, segment->m_inst, segment->m_index, now, 1)) {
                return 0;
            }
        }

        segment->m_inst->m_segments[segment->m_index] = nullptr;
        AnimKitManagerReleaseSegment(manager, segment);
        return 1;
    }

    if (!(flags & 1)) {
        return 1;
    }

    float speed = AnimKitManagerGetSegmentSpeed(manager, segment);
    int32_t time = AnimKitManagerGetSegmentTime(manager, segment, speed);
    AnimKitManagerWrapSegmentTime(manager, segment, speed, &time);

    do {
        AnimKitManagerChooseVariation(manager, segment);
    } while (AnimKitManagerWrapSegmentTime(manager, segment, speed, &time));

    return AnimKitManagerScheduleSegmentEnd(manager, segment, speed, 1) != 0;
}

uint32_t AnimKitManagerCheckSegment(CAnimKitManager* manager, const RetailAnimKitSegmentRec* segmentRecord, CAnimKitInst* inst, uint16_t* anim, uint16_t* flags) {
    uint16_t requested = inst->m_anim;
    uint8_t boneSet = inst->m_boneSet;
    const RetailAnimKitConfigRec* config = g_retailAnimKitConfigDB.GetRecord(SegmentConfig(segmentRecord));

    if (!config) {
        *anim = 0;
        return 2;
    }

    uint32_t configFlags = uint32_t(SegmentOverrideFlags(segmentRecord)) | uint32_t(ConfigFlags(config));
    uint16_t segmentAnim = SegmentAnim(segmentRecord);
    bool noReplacement = (inst->m_flags & 0x200) != 0;
    int32_t changed = 0;
    *anim = AnimKitManagerResolveAnim(manager, segmentAnim, SegmentFlags(segmentRecord) & 1, uint32_t(inst->m_startTime), &changed, flags, noReplacement);

    if (manager->m_options & 1) {
        const AnimationDataRec* record = AnimationDataGetRecord(int16_t(*anim));

        if (record && (AnimationDataGetFlags(record, 0) & 0x800000)) {
            return 1;
        }
    }

    if (!(configFlags & 0xC00D8)) {
        return 0;
    }

    uint16_t resolved = *anim;

    if (requested < s_animationCount) {
        changed = 0;
        resolved = AnimKitManagerResolveAnim(manager, requested, SegmentFlags(segmentRecord) & 1, uint32_t(inst->m_startTime), &changed, nullptr, ((inst->m_flags >> 9) & 1) != 0);
    }

    uint32_t count = s_animKitBoneSetCount;
    uint32_t slot = count;
    bool check = true;

    if (boneSet >= count) {
        for (const RetailAnimKitConfigBoneSetRec* configBoneSet : AnimKitConfigBoneSetsOf(SegmentConfig(segmentRecord))) {
            if (ConfigBoneSetBoneSet(configBoneSet)) {
                const RetailAnimKitBoneSetRec* boneSetRecord = g_retailAnimKitBoneSetDB.GetRecord(ConfigBoneSetBoneSet(configBoneSet));

                if (boneSetRecord) {
                    CM2Model* model = manager->m_model;

                    if (!model || !AnimKitModelHasBone(model, AnimKitManagerResolveBoneSet(manager, boneSetRecord))) {
                        slot = ConfigBoneSetBoneSet(configBoneSet);
                        break;
                    }
                }
            }
        }
    } else if (!boneSet) {
        check = false;
    } else {
        const RetailAnimKitBoneSetRec* boneSetRecord = g_retailAnimKitBoneSetDB.GetRecord(boneSet);

        if (boneSetRecord) {
            CM2Model* model = manager->m_model;

            if (!model || !AnimKitModelHasBone(model, AnimKitManagerResolveBoneSet(manager, boneSetRecord))) {
                slot = boneSet;
            }
        }
    }

    if (check) {
        count = s_animKitBoneSetCount;

        if (slot < count && (configFlags & 0x80)) {
            return 2;
        }
    }

    if (changed) {
        if (configFlags & 0x10) {
            return 2;
        }

        if (!resolved && (configFlags & 0x80000)) {
            return 2;
        }
    }

    if (slot < count && (configFlags & 0x40)) {
        return 1;
    }

    if (changed) {
        if (!(configFlags & 8)) {
            if (!resolved) {
                return (configFlags >> 18) & 1;
            }

            return 0;
        }

        return 1;
    }

    return 0;
}

uint32_t AnimKitManagerScheduleSegmentEnd(CAnimKitManager* manager, AnimKitSegmentInst* segment, float speed, int32_t notify) {
    uint8_t endType = SegmentEndCondition(segment->m_record);
    uint16_t noDuration = segment->m_inst->m_flags & 0x10;

    if (endType) {
        if (endType != 1 || !noDuration) {
            return 1;
        }
    } else if (!noDuration && fabsf(speed) <= 1e-5f) {
        return 1;
    }

    segment->m_link.Unlink();
    int32_t remaining = AnimKitManagerGetSegmentRemaining(manager, segment, speed);

    if (!endType) {
        remaining += SegmentEndDelay(segment->m_record);
    }

    return AnimKitManagerScheduleSegment(manager, segment, AnimKitModelTime(manager->m_model), remaining, 1, notify) != 0;
}

AnimKitSegmentBoneSetInst* AnimKitManagerAddSegmentBoneSet(CAnimKitManager* manager, AnimKitSegmentInst* segment, const RetailAnimKitConfigBoneSetRec* configBoneSet, uint8_t boneSet) {
    uint32_t index = boneSet;

    if (index >= s_animKitBoneSetCount) {
        index = ConfigBoneSetBoneSet(configBoneSet);
    }

    int32_t slot = AnimKitManagerFindBoneSet(manager, index, segment->m_segmentFlags);

    if (slot == -1) {
        return nullptr;
    }

    AnimKitSegmentBoneSetInst* inst = new AnimKitSegmentBoneSetInst();
    inst->m_flags = 0;
    inst->m_segment = segment;

    if (segment->m_segmentFlags & 0x103E00) {
        inst->m_flags = 1;
    }

    inst->m_boneSet = uint8_t(index);
    inst->m_slot = uint8_t(slot);
    const RetailAnimKitPriorityRec* priority = g_retailAnimKitPriorityDB.GetRecord(ConfigBoneSetPriority(configBoneSet));
    uint8_t value = priority ? PriorityValue(priority) : 0;
    inst->m_priority = value;
    AnimKitSegmentBoneSetInst* it;

    for (it = manager->m_segmentBoneSets.Head(); it; it = manager->m_segmentBoneSets.Next(it)) {
        if (value < it->m_priority) {
            manager->m_segmentBoneSets.LinkBefore(inst, it);
            break;
        }
    }

    if (!it) {
        manager->m_segmentBoneSets.LinkToTail(inst);
    }

    segment->m_boneSetMask |= 1u << (inst->m_boneSet & 31);
    segment->m_boneSets.push_back(inst);
    return inst;
}

static void AnimKitBoneSetRelease(uint8_t* mode, uint16_t* blendTime, AnimKitSegmentBoneSetInst* boneSet, const RetailAnimKitSegmentRec* segmentRecord) {
    *mode = 1;
    *blendTime = 0;

    if (boneSet->m_flags & 4) {
        *mode = 3;
    } else if (SegmentFlags(segmentRecord) & 0xA00) {
        *blendTime = SegmentBlendOut(segmentRecord);
        int32_t flags = SegmentFlags(segmentRecord);
        *mode = uint8_t((4 * ((flags & 0x200) != 0)) | (8 * ((SegmentFlags(segmentRecord) & 0x800) != 0)) | 1);
    } else {
        AnimKitSegmentInst* segment = boneSet->m_segment;

        if (segment && segment->m_blendOutTime) {
            *blendTime = segment->m_blendOutTime;
            *mode = 13;
        }
    }
}

void AnimKitManagerReleaseSegmentBoneSet(CAnimKitManager* manager, AnimKitSegmentBoneSetInst* boneSet, const RetailAnimKitSegmentRec* segmentRecord) {
    if (boneSet->m_slot < manager->m_boneSets.size()) {
        AnimKitBoneSetInst* boneSetInst = &manager->m_boneSets[boneSet->m_slot];

        if (boneSetInst->m_bones[0] == boneSet) {
            boneSetInst->m_bones[0] = nullptr;
            AnimKitBoneSetRelease(&boneSetInst->m_mode[0], &boneSetInst->m_blendTime[0], boneSet, segmentRecord);
        }

        if (boneSetInst->m_bones[1] == boneSet) {
            boneSetInst->m_bones[1] = nullptr;
            AnimKitBoneSetRelease(&boneSetInst->m_mode[1], &boneSetInst->m_blendTime[1], boneSet, segmentRecord);
        }
    }

    boneSet->m_flags |= 0x10;
    boneSet->m_segment = nullptr;
    boneSet->m_link.Unlink();
    s_animKitPendingSegmentBoneSets.LinkToTail(boneSet);
}

int32_t AnimKitManagerFindBoneSet(CAnimKitManager* manager, uint32_t boneSet, uint32_t flags) {
    uint32_t index = boneSet;

    while (index) {
        const RetailAnimKitBoneSetRec* fields = g_retailAnimKitBoneSetDB.GetRecord(int32_t(index));

        if (!(manager->m_boneSetMask & (1u << (index & 31)))) {
            if (flags & 0x4000) {
                break;
            }

            CM2Model* model = manager->m_model;

            if (model && AnimKitModelHasBone(model, AnimKitManagerResolveBoneSet(manager, fields))) {
                break;
            }
        }

        if (int8_t(BoneSetAlt(fields)) != -1 && !((1u << (BoneSetAlt(fields) & 31)) & manager->m_boneSetMask)) {
            if (!BoneSetAlt(fields)) {
                return 0;
            }

            const RetailAnimKitBoneSetRec* alternate = g_retailAnimKitBoneSetDB.GetRecord(BoneSetAlt(fields));

            if (alternate) {
                CM2Model* model = manager->m_model;

                if (model && AnimKitModelHasBone(model, AnimKitManagerResolveBoneSet(manager, alternate))) {
                    return BoneSetAlt(fields);
                }
            }
        }

        if (!(flags & 0x20)) {
            return -1;
        }

        index = BoneSetParent(fields);
    }

    return int32_t(index);
}

void AnimKitManagerUpdateSyncFlag(CAnimKitManager* manager, int32_t notify) {
    uint32_t sync = 0;

    for (uint32_t i = 0; i < s_animKitBoneSetCount && i < manager->m_boneSets.size(); ++i) {
        AnimKitSegmentBoneSetInst* boneSet = manager->m_boneSets[i].m_bones[0];

        if (boneSet && boneSet->m_segment) {
            sync |= boneSet->m_segment->m_segmentFlags & 0x8000;

            if (sync) {
                break;
            }
        }
    }

    if ((sync == 0) == ((manager->m_flags & 0x200) == 0)) {
        return;
    }

    uint32_t flags = sync ? manager->m_flags | 0x200 : manager->m_flags & 0xFFFFFDFF;
    manager->m_flags = flags;

    if (notify) {
        manager->m_flags = flags | 0x100;
        AnimKitManagerSetPending(manager, 4);
    }
}

void AnimKitManagerSetSequence(CAnimKitManager* manager, uint32_t bone, uint32_t anim, uint32_t variation, uint32_t time, float speed, uint32_t primary, uint32_t loops, uint8_t blendMode, uint16_t blendTime, float weight) {
    AnimKitModelSetSequence(manager->m_model, bone, anim, variation, time, speed, primary, loops, blendMode, blendTime, 0, weight);
}

const AnimationDataRec* AnimationDataGetRecord(int16_t anim) {
    const AnimationDataRec* record = AnimationDataFindRecord(anim);

    if (record && anim != int16_t(AnimationDataBehavior(record))) {
        const AnimationDataRec* parent = AnimationDataFindRecord(AnimationDataBehavior(record));

        if (parent) {
            return parent;
        }
    }

    return record;
}

const RetailAnimKitSegmentRec* AnimKitSegmentGetByIndex(uint32_t animKitID, uint32_t index) {
    const std::vector<const RetailAnimKitSegmentRec*>& segments = AnimKitSegmentsOf(int32_t(animKitID));
    auto it = std::lower_bound(segments.begin(), segments.end(), index, [](const RetailAnimKitSegmentRec* record, uint32_t value) {
        return SegmentOrder(record) < value;
    });

    if (it == segments.end() || SegmentOrder(*it) != index) {
        return nullptr;
    }

    return *it;
}

void AnimKitInstRelease(CAnimKitInst* inst) {
    uint16_t flags = inst->m_flags;

    if (flags & 0x80) {
        return;
    }

    flags &= 0xFFFE;
    inst->m_flags = flags;

    if (flags & 4) {
        return;
    }

    if (!(flags & 0x88) && !AnimKitDuration(inst->m_record)) {
        inst->m_flags = flags | 0x10;
        int32_t now = AnimKitModelTime(inst->m_manager->m_model);
        uint32_t count = uint32_t(inst->m_segments.size());

        for (uint32_t i = 0; i < count && i < inst->m_segments.size(); ++i) {
            AnimKitSegmentInst* segment = inst->m_segments[i];

            if (!segment) {
                continue;
            }

            uint8_t endType = SegmentEndCondition(segment->m_record);

            if (!(segment->m_flags & 1) || endType > 1) {
                continue;
            }

            float speed = AnimKitManagerGetSegmentSpeed(inst->m_manager, segment);
            int32_t remaining = AnimKitManagerGetSegmentRemaining(inst->m_manager, segment, speed);

            if (!endType) {
                remaining += SegmentEndDelay(segment->m_record);
            }

            if (!AnimKitManagerScheduleSegment(inst->m_manager, segment, now, remaining, 1, 1)) {
                return;
            }
        }
    }

    if (inst->m_flags & 0x88) {
        AnimKitManagerReleaseInst(inst->m_manager, inst);
    }
}

uint32_t AnimKitInstSetSegmentAnim(CAnimKitInst* inst, uint32_t index, uint16_t anim, uint8_t variation, uint8_t loops, uint8_t blendMode, uint16_t blendTime) {
    uint16_t flags = inst->m_flags;

    if (flags & 0x80) {
        return 0;
    }

    if (flags & 2) {
        AnimKitDeferredCommand command;
        command.m_loops = loops;
        command.m_blendMode = blendMode;
        command.m_arg = int32_t(index);
        command.m_blendTime = blendTime;
        command.m_type = 0;
        command.m_anim = anim;
        command.m_variation = variation;
        inst->m_deferred.push_back(command);
        return 1;
    }

    if (index >= inst->m_segments.size()) {
        return 1;
    }

    AnimKitSegmentInst* segment = inst->m_segments[index];

    if (!segment) {
        return 1;
    }

    uint8_t oldVariation = segment->m_instVariation;
    uint16_t count = s_animationCount;

    if (oldVariation == variation && segment->m_loopsOverride == loops) {
        uint16_t requested = segment->m_requestedAnim;

        if (requested == anim || (anim == 0xFFFF && int16_t(requested) >= int16_t(count))) {
            return 1;
        }
    }

    uint16_t oldAnim = uint16_t(segment->m_anim);
    bool restart = false;
    uint16_t current;

    if (int16_t(anim) < int16_t(count)) {
        segment->m_requestedAnim = anim;
        bool noReplacement = ((inst->m_flags >> 9) & 1) != 0;
        uint16_t resolved = AnimKitManagerResolveAnim(inst->m_manager, anim, SegmentFlags(segment->m_record) & 1, uint32_t(inst->m_startTime), nullptr, &segment->m_flags, noReplacement);
        segment->m_anim = int16_t(resolved);
        current = resolved;

        if (int16_t(resolved) >= int16_t(s_animationCount)) {
            segment->m_anim = int16_t(anim);
            current = anim;
        }
    } else {
        segment->m_requestedAnim = count;
        uint16_t base = SegmentAnim(segment->m_record);
        bool noReplacement = ((inst->m_flags >> 9) & 1) != 0;
        uint16_t resolved = AnimKitManagerResolveAnim(inst->m_manager, base, SegmentFlags(segment->m_record) & 1, uint32_t(inst->m_startTime), nullptr, &segment->m_flags, noReplacement);
        segment->m_anim = int16_t(resolved);
        current = resolved;

        if (int16_t(resolved) >= int16_t(s_animationCount)) {
            current = SegmentAnim(segment->m_record);
            segment->m_anim = int16_t(current);
        }
    }

    segment->m_blendMode = blendMode;
    segment->m_blendTime = blendTime;
    segment->m_instVariation = variation;
    segment->m_loopsOverride = loops;

    if (oldAnim != current || (variation != 0xFF && oldVariation != variation)) {
        restart = true;
    }

    if (!(segment->m_flags & 1)) {
        return 1;
    }

    if ((segment->m_segmentFlags & 0x10000) && !restart) {
        return 1;
    }

    AnimKitManagerChooseVariation(inst->m_manager, segment);
    float speed = AnimKitManagerGetSegmentSpeed(inst->m_manager, segment);

    if (fabsf(speed) > 1e-5f) {
        segment->m_startTime = AnimKitManagerGetTime(inst->m_manager);
    } else {
        segment->m_startTime = SegmentStartTime(segment->m_record);
    }

    return AnimKitInstRestartSegment(inst, segment, speed);
}

uint32_t AnimKitInstSetSegmentSpeed(CAnimKitInst* inst, uint32_t index, uint8_t speedMode, float speedFactor) {
    uint16_t flags = inst->m_flags;

    if (flags & 0x80) {
        return 0;
    }

    if (flags & 2) {
        AnimKitDeferredCommand command;
        command.m_index = int32_t(index);
        command.m_speedFactor = speedFactor;
        command.m_type = 1;
        command.m_speedMode = speedMode;
        inst->m_deferred.push_back(command);
        return 1;
    }

    if (index >= inst->m_segments.size()) {
        return 1;
    }

    AnimKitSegmentInst* segment = inst->m_segments[index];

    if (!segment || int8_t(SegmentFlags(segment->m_record)) < 0) {
        return 1;
    }

    if (!(segment->m_flags & 1)) {
        segment->m_speedFactor = speedFactor;
        segment->m_speedMode = speedMode;
        return 1;
    }

    float oldSpeed = AnimKitManagerGetSegmentSpeed(inst->m_manager, segment);
    int32_t time = AnimKitManagerGetSegmentTime(inst->m_manager, segment, oldSpeed);
    segment->m_speedFactor = speedFactor;
    segment->m_speedMode = speedMode;
    float speed = AnimKitManagerGetSegmentSpeed(inst->m_manager, segment);

    if (fabsf(oldSpeed - speed) < 1e-5f) {
        return 1;
    }

    if (fabsf(speed) > 1e-5f) {
        int32_t now = AnimKitManagerGetTime(inst->m_manager);
        float scale = 1.0f / speed;

        if (fabsf(oldSpeed) > 1e-5f) {
            float elapsed = float(now - segment->m_startTime) * (scale * oldSpeed);

            if (fabsf(elapsed) < 2147483648.0f) {
                segment->m_startTime = now - int32_t(elapsed);
            }
        } else {
            int32_t offset = SegmentStartTime(segment->m_record);
            segment->m_startTime = now - int32_t(float(segment->m_startTime - offset) * scale);
        }
    } else {
        segment->m_link.Unlink();
        segment->m_stopTimer = -1;
        segment->m_startTime = time;
        AnimKitManagerUpdateNextSegmentTime(inst->m_manager);
    }

    return AnimKitInstRestartSegment(inst, segment, speed);
}

uint32_t AnimKitInstSetSegmentResolveFlags(CAnimKitInst* inst, uint32_t index, uint8_t flags) {
    uint16_t instFlags = inst->m_flags;

    if (instFlags & 0x80) {
        return 0;
    }

    if (instFlags & 2) {
        AnimKitDeferredCommand command;
        command.m_type = 2;
        command.m_arg = int32_t(index);
        command.m_anim = flags;
        inst->m_deferred.push_back(command);
        return 1;
    }

    if (index >= inst->m_segments.size()) {
        return 1;
    }

    AnimKitSegmentInst* segment = inst->m_segments[index];

    if (!segment || segment->m_resolveFlags == flags) {
        return 1;
    }

    uint8_t changed = segment->m_resolveFlags ^ flags;
    segment->m_resolveFlags = flags;

    if ((changed & 8) && !AnimKitManagerRefreshSegment(inst->m_manager, segment)) {
        return 0;
    }

    bool locked = (segment->m_resolveFlags & 2) != 0;
    uint32_t count = uint32_t(segment->m_boneSets.size());

    for (uint32_t i = 0; i < count; ++i) {
        AnimKitSegmentBoneSetInst* boneSet = segment->m_boneSets[i];

        if (boneSet) {
            if (locked) {
                boneSet->m_flags |= 4;
            } else {
                boneSet->m_flags &= 0xFB;
            }
        }
    }

    return 1;
}

void AnimKitInstClearDeferredCallbacks(CAnimKitInst* inst) {
    for (uint32_t i = 0; i < inst->m_deferred.size(); ++i) {
        AnimKitDeferredCommand* command = &inst->m_deferred[i];

        if (command->m_type == 7 || command->m_type == 5) {
            command->m_data[0] = 0;
            command->m_data[1] = 0;
            command->m_function = nullptr;
        }
    }
}

void AnimKitInstSetCallback(CAnimKitInst* inst, void (*function)(CAnimKitInst* inst, void* data), const uint64_t* data) {
    uint16_t flags = inst->m_flags;

    if (flags & 0x80) {
        return;
    }

    if (flags & 2) {
        AnimKitInstClearDeferredCallbacks(inst);
        AnimKitDeferredCommand command;
        command.m_type = 5;
        command.m_function = reinterpret_cast<void*>(function);
        command.m_data[0] = data[0];
        command.m_data[1] = data[1];
        inst->m_deferred.push_back(command);
        return;
    }

    inst->m_callback.m_functionRef = nullptr;
    inst->m_callback.m_function = function;
    inst->m_callback.m_data[0] = data[0];
    inst->m_callback.m_data[1] = data[1];

    if (function && (flags & 8)) {
        function(inst, inst->m_callback.m_data);
    }
}

void AnimKitInstSetCallbackRef(CAnimKitInst* inst, void (*function)(CAnimKitInst** inst, void* data), const uint64_t* data) {
    uint16_t flags = inst->m_flags;

    if (flags & 0x80) {
        return;
    }

    if (flags & 2) {
        AnimKitInstClearDeferredCallbacks(inst);
        AnimKitDeferredCommand command;
        command.m_type = 7;
        command.m_function = reinterpret_cast<void*>(function);
        command.m_data[0] = data[0];
        command.m_data[1] = data[1];
        inst->m_deferred.push_back(command);
        return;
    }

    inst->m_callback.m_function = nullptr;
    inst->m_callback.m_functionRef = function;
    inst->m_callback.m_data[0] = data[0];
    inst->m_callback.m_data[1] = data[1];

    if (function && (flags & 8)) {
        CAnimKitInst* self = inst;
        function(&self, inst->m_callback.m_data);
    }
}

void AnimKitInstProcessDeferred(CAnimKitInst* inst) {
    uint16_t flags = inst->m_flags;

    if ((flags & 0x80) || !(flags & 2)) {
        return;
    }

    inst->m_flags = flags & 0xFFFD;

    if (!AnimKitManagerStartInst(inst->m_manager, inst, 1, nullptr)) {
        return;
    }

    // Replayed from a copy so a callback that touches the inst cannot invalidate the walk.
    std::vector<AnimKitDeferredCommand> commands = inst->m_deferred;

    for (uint32_t i = 0; i < commands.size(); ++i) {
        AnimKitDeferredCommand* command = &commands[i];

        switch (command->m_type) {
            case 0:
                if (!AnimKitInstSetSegmentAnim(inst, uint32_t(command->m_arg), command->m_anim, command->m_variation, command->m_loops, command->m_blendMode, command->m_blendTime)) {
                    return;
                }

                break;
            case 1:
                if (!AnimKitInstSetSegmentSpeed(inst, uint32_t(command->m_index), uint8_t(command->m_speedMode), command->m_speedFactor)) {
                    return;
                }

                break;
            case 2:
                if (!AnimKitInstSetSegmentResolveFlags(inst, uint32_t(command->m_arg), uint8_t(command->m_anim))) {
                    return;
                }

                break;
            case 3:
                if (!AnimKitInstStart(inst)) {
                    return;
                }

                break;
            case 4:
                if (!AnimKitInstStop(inst, command->m_arg, nullptr)) {
                    return;
                }

                break;
            case 5:
                AnimKitInstSetCallback(inst, reinterpret_cast<void (*)(CAnimKitInst*, void*)>(command->m_function), command->m_data);
                break;
            case 7:
                AnimKitInstSetCallbackRef(inst, reinterpret_cast<void (*)(CAnimKitInst**, void*)>(command->m_function), command->m_data);
                break;
        }

        if (inst->m_flags & 0x80) {
            return;
        }
    }

    inst->m_deferred.clear();
}

uint32_t AnimKitInstRestartSegment(CAnimKitInst* inst, AnimKitSegmentInst* segment, float speed) {
    if (inst->m_flags & 0x80) {
        return 0;
    }

    uint32_t count = uint32_t(segment->m_boneSets.size());

    for (uint32_t i = 0; i < count; ++i) {
        AnimKitSegmentBoneSetInst* boneSet = segment->m_boneSets[i];

        if (boneSet) {
            boneSet->m_flags |= 2;
        }
    }

    AnimKitManagerSetPending(inst->m_manager, 4);
    uint8_t endType = SegmentEndCondition(segment->m_record);
    uint16_t noDuration = segment->m_inst->m_flags & 0x10;

    if (endType) {
        if (endType != 1 || !noDuration) {
            return 1;
        }
    } else if (!noDuration && fabsf(speed) <= 1e-5f) {
        return 1;
    }

    int32_t remaining = AnimKitManagerGetSegmentRemaining(inst->m_manager, segment, speed);

    if (!endType) {
        remaining += SegmentEndDelay(segment->m_record);
    }

    if (AnimKitManagerScheduleSegment(inst->m_manager, segment, AnimKitModelTime(inst->m_manager->m_model), remaining, 1, 0)) {
        return 1;
    }

    return AnimKitInstStop(inst, 1, nullptr);
}

CAnimKitManager* AnimKitManagerCreate() {
    CAnimKitManager* manager = new CAnimKitManager();
    manager->m_lastInstID = 0;
    manager->m_options = 0;
    manager->m_model = nullptr;
    manager->m_flags &= ~0x400u;
    manager->m_id = ++s_animKitNextManagerID;
    manager->m_swimFix = 0;
    manager->unk_0436 = 0;
    AnimKitManagerInitialize(manager);
    return manager;
}

void AnimKitManagerDelete(CAnimKitManager* manager) {
    if (!manager) {
        return;
    }

    AnimKitManagerDestroy(manager);
    delete manager;
}

void AnimKitManagerDestroy(CAnimKitManager* manager) {
    uint32_t flags = manager->m_flags;

    if (flags & 0x400) {
        manager->m_flags = flags & ~0x400u;

        for (CAnimKitInst* inst = manager->m_insts.Head(); inst; inst = manager->m_insts.Head()) {
            AnimKitManagerReleaseInst(manager, inst);
        }

        manager->m_boneSets.clear();
        AnimKitManagerSetIdle(manager);

        if (manager->m_model) {
            CM2Model* model = manager->m_model;

            // Retail leaves the hook in place. The model can outlive the manager here, so a hook pointing at it is cleared.
            if (model->m_sequenceCallback == reinterpret_cast<void*>(&AnimKitManagerSequenceStopCallback) && model->m_sequenceCallbackParam == uint64_t(uintptr_t(manager))) {
                model->SetSequenceCallback(nullptr, 0);
            }

            model->Release();
            manager->m_model = nullptr;
        }
    }

    manager->m_link.Unlink();
    manager->m_replacementSets.clear();
    manager->m_boneSets.clear();
    manager->m_segmentBoneSets.Clear();
    manager->m_segments.Clear();
    manager->m_instMap.clear();
    manager->m_insts.Clear();
}

void AnimKitManagerSetFallbackType(CAnimKitManager* manager, uint16_t type) {
    if (type == manager->m_fallbackType) {
        return;
    }

    manager->m_fallbackType = type;

    if (AnimKitModelLoaded(manager->m_model)) {
        manager->m_flags |= 0x100;
        AnimKitManagerSetPending(manager, 4);
    }
}

// The 3.3.5 model calls one sequence callback when a sequence ends or is cut off, interrupted maps to the retail looped argument.
// Only primary sequences report, and there is no start callback, so AnimKitManagerOnSequenceStart never fires from the model.
static void AnimKitManagerSequenceStopCallback(CM2Model* model, uint32_t boneId, uint32_t sequenceId, int32_t interrupted, uint32_t time, uint64_t param) {
    (void)model;
    (void)time;
    CAnimKitManager* manager = reinterpret_cast<CAnimKitManager*>(uintptr_t(param));

    if (manager) {
        AnimKitManagerOnSequenceStop(manager, boneId, uint16_t(sequenceId), interrupted, 1);
    }
}

void AnimKitManagerSetModel(CAnimKitManager* manager, CM2Model* model, const AnimKitModelOptions* options) {
    const AnimKitModelOptions* settings = options ? options : &s_animKitDefaultModelOptions;

    if (model == manager->m_model && !settings->m_force) {
        return;
    }

    uint32_t count = uint32_t(manager->m_boneSets.size());

    for (uint32_t i = 0; i < count; ++i) {
        AnimKitBoneSetInst* boneSet = &manager->m_boneSets[i];

        if (boneSet->m_bones[0]) {
            boneSet->m_bones[0]->m_flags &= 0xF7;
            boneSet->m_bones[0] = nullptr;
        }

        if (boneSet->m_bones[1]) {
            boneSet->m_bones[1]->m_flags &= 0xF7;
            boneSet->m_bones[1] = nullptr;
        }
    }

    if (manager->m_model && model != manager->m_model) {
        for (AnimKitSegmentInst* segment = manager->m_segments.Head(); segment;) {
            AnimKitSegmentInst* next = manager->m_segments.Next(segment);

            if (segment->m_anim < int16_t(s_animationCount) && (segment->m_flags & 1) && segment->m_inst && !(segment->m_inst->m_flags & 1)) {
                uint32_t flags = segment->m_segmentFlags;

                if (flags & 0x100000) {
                    segment->m_flags |= 8;
                } else if (flags & 0x2000) {
                    segment->m_flags |= 0x10;
                }
            }

            segment = next;
        }

        manager->m_flags &= ~0x800u;
    }

    CM2Model* old = manager->m_model;
    manager->m_model = model;

    if (model) {
        model->m_refCount++;
        AnimKitManagerResetModel(manager, settings->m_keepBlend != 0);
        AnimKitManagerRefreshAll(manager);

        if (settings->m_hookSequences) {
            manager->m_model->SetSequenceCallback(reinterpret_cast<void*>(&AnimKitManagerSequenceStopCallback), uint64_t(uintptr_t(manager)));
        }
    } else {
        AnimKitManagerSetIdle(manager);
        AnimKitManagerInitialize(manager);
    }

    if (old) {
        // Retail clears both hooks outright. Only a hook that still points at this manager is cleared, so the model owner keeps its own.
        if (settings->m_hookSequences && old->m_sequenceCallback == reinterpret_cast<void*>(&AnimKitManagerSequenceStopCallback) && old->m_sequenceCallbackParam == uint64_t(uintptr_t(manager))) {
            old->SetSequenceCallback(nullptr, 0);
        }

        old->Release();
    }

    if (manager->m_flags & 0xC0) {
        AnimKitManagerResume(manager);
        uint32_t flags = (manager->m_flags & ~0x80u) | 0x40;

        if (manager->m_syncTime != -1) {
            flags |= 0x20;
        }

        manager->m_flags = flags | 0x100;
        AnimKitManagerSetPending(manager, 4);
    }
}

void AnimKitManagerResetModel(CAnimKitManager* manager, bool keepBlend) {
    CM2Model* model = manager->m_model;

    if (!AnimKitModelLoaded(model)) {
        return;
    }

    int32_t anim = int16_t(AnimKitManagerResolveAnim(manager, 0, 0, 0, nullptr, nullptr, false));

    if (AnimKitModelGetBoneAnim(manager->m_model, 0xFFFFFFFF) != anim) {
        AnimKitModelSetSequence(manager->m_model, 0xFFFFFFFF, uint32_t(anim), 0xFFFFFFFF, 0, 1.0f, 1, 0, keepBlend ? 0 : 5, 0, 0, 1.0f);
    }

    for (uint32_t i = 1; i < s_animKitBoneSetCount; ++i) {
        const RetailAnimKitBoneSetRec* record = g_retailAnimKitBoneSetDB.GetRecord(int32_t(i));

        if (!record) {
            continue;
        }

        uint32_t bone = AnimKitManagerResolveBoneSet(manager, record);

        if (!AnimKitModelHasBone(manager->m_model, bone) || AnimKitModelGetBoneAnim(manager->m_model, bone) == -1) {
            continue;
        }

        AnimKitBoneGroup group;
        AnimKitBoneGroupInit(&group, bone);

        for (const uint32_t* it = group.m_begin; it != group.m_end; ++it) {
            uint32_t id = *it;

            if (AnimKitModelHasBone(manager->m_model, id)) {
                AnimKitModelStop(manager->m_model, id, 5, 1, 0, 0, 150);
            }
        }
    }

    manager->m_flags |= 0x100;
    AnimKitManagerSetPending(manager, 4);

    if (!keepBlend) {
        manager->m_flags |= 0x20;
    }
}

void AnimKitManagerStopAll(CAnimKitManager* manager) {
    for (CAnimKitInst* inst = manager->m_insts.Head(); inst;) {
        CAnimKitInst* next = manager->m_insts.Next(inst);
        AnimKitInstStop(inst, 1, nullptr);
        AnimKitInstRelease(inst);
        inst = next;
    }
}

void AnimKitManagerProcessDeferred(CAnimKitManager* manager) {
    for (CAnimKitInst* inst = manager->m_insts.Head(); inst;) {
        CAnimKitInst* next = manager->m_insts.Next(inst);
        AnimKitInstProcessDeferred(inst);
        inst = next;
    }

    manager->m_flags |= 0x120;
    AnimKitManagerSetPending(manager, 4);
}

void AnimKitManagerOnSequenceStop(CAnimKitManager* manager, uint32_t bone, uint16_t anim, int32_t looped, int32_t primary) {
    if (looped) {
        return;
    }

    CM2Model* model = manager->m_model;

    if (!model || (manager->m_flags & 0x90)) {
        return;
    }

    uint32_t slot = 0;

    if (bone <= 0x129) {
        slot = uint32_t(s_animKitBoneSetIndex[bone]);

        if (slot == 0xFFFFFFFF) {
            return;
        }
    }

    if (slot >= manager->m_boneSets.size()) {
        return;
    }

    uint32_t layer = primary == 0;
    AnimKitSegmentBoneSetInst* boneSet = manager->m_boneSets[slot].m_bones[layer];

    if (!boneSet) {
        return;
    }

    AnimKitSegmentInst* segment = boneSet->m_segment;

    if (!segment || anim != uint16_t(segment->m_anim)) {
        return;
    }

    AnimKitAnimInfo info;
    AnimKitModelGetAnimInfo(model, bone, &info);
    const RetailAnimKitSegmentRec* record = segment->m_record;
    bool looping = (info.m_flags & 1) != 0;
    bool hold;

    if (segment->m_resolveFlags & 4) {
        hold = false;
    } else if (SegmentFlags(record) & 0x10) {
        hold = true;
    } else {
        hold = looping && !(SegmentFlags(record) & 0x20);
    }

    if (hold) {
        float speed = AnimKitManagerGetSegmentSpeed(manager, segment);
        segment->m_flags |= 4;

        if (looping) {
            return;
        }

        int32_t duration = AnimKitModelDuration(manager->m_model, int16_t(anim), segment->m_variation);
        int32_t time = speed < 0.0f ? 0 : duration - 1;
        segment->m_speed = 0.0f;
        AnimKitModelSetSequence(manager->m_model, bone, uint32_t(int32_t(int16_t(anim))), segment->m_variation, uint32_t(time), 0.0f, uint32_t(primary), 1, 5, 0, 0, 1.0f);
        return;
    }

    float speed = AnimKitManagerGetSegmentSpeed(manager, segment);
    int32_t time = AnimKitManagerGetSegmentTime(manager, segment, speed);
    float oldSpeed = segment->m_speed;
    uint8_t oldVariation = segment->m_variation;
    uint8_t oldLoops = segment->m_loops;

    if (SegmentFlags(record) & 4) {
        AnimKitManagerWrapSegmentTime(manager, segment, speed, &time);
    } else if (AnimKitManagerWrapSegmentTime(manager, segment, speed, &time)) {
        do {
            AnimKitManagerChooseVariation(manager, segment);
        } while (AnimKitManagerWrapSegmentTime(manager, segment, speed, &time));
    }

    if (looping || oldVariation != segment->m_variation || oldLoops != segment->m_loops || fabsf(oldSpeed - speed) >= 2.3841858e-07f) {
        AnimKitBoneSetInst* boneSetInst = &manager->m_boneSets[slot];
        uint8_t mode = 0;
        uint16_t blendTime = segment->m_blendTime;
        AnimKitBoneSetBlend(&mode, &blendTime, primary != 0, boneSet, (boneSet->m_flags >> 5) & 1, boneSet, boneSetInst->m_mode[layer], boneSetInst->m_blendTime[layer], uint8_t(manager->m_flags));
        segment->m_speed = speed;
        AnimKitManagerSetSequence(manager, bone, uint32_t(int32_t(int16_t(anim))), segment->m_variation, uint32_t(time), speed, uint32_t(primary), segment->m_loops, mode, blendTime, segment->m_blendWeight);
    }

    if (manager->m_sequenceCallback) {
        manager->m_sequenceCallback(manager, manager->m_sequenceCallbackData);
    }
}

uint32_t AnimKitManagerOnSequenceStart(CAnimKitManager* manager, uint32_t bone) {
    uint32_t slot = 0;

    if (bone <= 0x129) {
        slot = uint32_t(s_animKitBoneSetIndex[bone]);

        if (slot == 0xFFFFFFFF) {
            return 0;
        }
    }

    if (slot >= manager->m_boneSets.size()) {
        return 0;
    }

    AnimKitSegmentBoneSetInst* boneSet = manager->m_boneSets[slot].m_bones[0];

    if (!boneSet || !boneSet->m_segment) {
        return 0;
    }

    AnimKitSegmentInst* segment = boneSet->m_segment;

    if (manager->m_model && !(manager->m_flags & 0x90)) {
        float speed = AnimKitManagerGetSegmentSpeed(manager, segment);

        if (fabsf(speed) > 1e-5f) {
            int32_t current = AnimKitModelPrimaryTime(manager->m_model, bone);
            int32_t delta = int32_t(float(AnimKitManagerGetSegmentTime(manager, segment, speed) - current) / speed);

            if (delta > 0) {
                segment->m_startTime += delta;
                AnimKitManagerScheduleSegmentEnd(manager, segment, speed, 1);
            }
        }
    }

    return 1;
}

void AnimKitManagerSetIdle(CAnimKitManager* manager) {
    manager->m_link.Unlink();
    s_animKitIdleManagers.LinkToTail(manager);
    manager->m_flags &= ~7u;
}

bool AnimKitManagerHasSequenceEvent(CAnimKitManager* manager, int32_t animKitID, uint32_t unused) {
    (void)unused;

    if (!manager->m_model || !g_retailAnimKitDB.GetRecord(animKitID) || !AnimKitSegmentCount(animKitID)) {
        return false;
    }

    for (const RetailAnimKitSegmentRec* record : AnimKitSegmentsOf(animKitID)) {
        uint32_t time = 0;

        if (!AnimKitModelEventTime(manager->m_model, int16_t(SegmentAnim(record)), 0x364F4724, &time)) {
            continue;
        }

        if (time < uint32_t(SegmentStartTime(record))) {
            continue;
        }

        if (SegmentEndCondition(record) != 3) {
            return true;
        }

        if (time < uint32_t(SegmentEndDelay(record) + SegmentStartTime(record))) {
            return true;
        }
    }

    return false;
}

AnimKitHandle AnimKitManagerPlay(CAnimKitManager* manager, int32_t animKitID, uint16_t anim, const AnimKitParams* params) {
    AnimKitHandle handle;
    CAnimKitInst* inst = AnimKitManagerCreateInst(manager, animKitID, 1, anim, params, nullptr);

    if (inst) {
        handle.m_instID = inst->m_id;
        handle.m_managerID = manager->m_id;
    }

    return handle;
}

CAnimKitInst* AnimKitManagerFindInst(CAnimKitManager* manager, AnimKitHandle* handle) {
    if (handle->m_managerID == manager->m_id) {
        auto it = manager->m_instMap.find(handle->m_instID);

        if (it != manager->m_instMap.end()) {
            return it->second;
        }
    }

    handle->m_instID = 0;
    handle->m_managerID = 0;
    return nullptr;
}

CAnimKitInst* AnimKitManagerGetInst(CAnimKitManager* manager, const AnimKitHandle* handle) {
    if (handle->m_managerID != manager->m_id) {
        return nullptr;
    }

    auto it = manager->m_instMap.find(handle->m_instID);
    return it != manager->m_instMap.end() ? it->second : nullptr;
}

bool AnimKitManagerGetProgress(CAnimKitManager* manager, AnimKitHandle* handle, uint32_t unused, float* progress) {
    (void)unused;
    *progress = 0.0f;
    CAnimKitInst* inst = AnimKitManagerFindInst(manager, handle);

    if (!inst) {
        return false;
    }

    float value = 0.0f;

    if (!(inst->m_flags & 0x82) && !inst->m_segments.empty()) {
        AnimKitSegmentInst* segment = inst->m_segments[0];

        if (segment) {
            CAnimKitManager* owner = inst->m_manager;
            float speed = AnimKitManagerGetSegmentSpeed(owner, segment);
            int32_t time = AnimKitManagerGetSegmentTime(owner, segment, speed);

            if (time > 0) {
                value = 1.0f - float(AnimKitManagerGetSegmentRemaining(owner, segment, speed)) / float(time);
            }
        }
    }

    *progress = value;
    return true;
}

bool AnimKitManagerIsPlaying(CAnimKitManager* manager, AnimKitHandle* handle) {
    CAnimKitInst* inst = AnimKitManagerFindInst(manager, handle);

    if (!inst || (inst->m_flags & 0x88)) {
        return false;
    }

    for (uint32_t i = 0; i < inst->m_segments.size(); ++i) {
        AnimKitSegmentInst* segment = inst->m_segments[i];

        if (!segment) {
            continue;
        }

        for (uint32_t j = 0; j < segment->m_boneSets.size(); ++j) {
            AnimKitSegmentBoneSetInst* boneSet = segment->m_boneSets[j];

            if (boneSet && (boneSet->m_flags & 0xA)) {
                return true;
            }
        }
    }

    return false;
}

bool AnimKitManagerRelease(CAnimKitManager* manager, AnimKitHandle* handle) {
    CAnimKitInst* inst = AnimKitManagerFindInst(manager, handle);

    if (!inst) {
        return false;
    }

    AnimKitInstRelease(inst);
    handle->m_instID = 0;
    handle->m_managerID = 0;
    return true;
}

bool AnimKitManagerSetSegmentAnim(CAnimKitManager* manager, AnimKitHandle* handle, uint32_t index, uint16_t anim, uint8_t blendMode, uint16_t blendTime) {
    CAnimKitInst* inst = AnimKitManagerFindInst(manager, handle);

    if (!inst) {
        return false;
    }

    return AnimKitInstSetSegmentAnim(inst, index, anim, 0xFF, 0, blendMode, blendTime) != 0;
}

bool AnimKitManagerSetSegmentResolveFlags(CAnimKitManager* manager, AnimKitHandle* handle, uint32_t index, uint8_t flags) {
    CAnimKitInst* inst = AnimKitManagerFindInst(manager, handle);

    if (!inst) {
        return false;
    }

    AnimKitInstSetSegmentResolveFlags(inst, index, flags);
    return true;
}

bool AnimKitManagerStop(CAnimKitManager* manager, AnimKitHandle* handle) {
    CAnimKitInst* inst = AnimKitManagerFindInst(manager, handle);

    if (!inst) {
        return false;
    }

    AnimKitInstStop(inst, 1, nullptr);
    AnimKitInstRelease(inst);
    handle->m_instID = 0;
    handle->m_managerID = 0;
    return true;
}

bool AnimKitManagerStopSilent(CAnimKitManager* manager, AnimKitHandle* handle) {
    CAnimKitInst* inst = AnimKitManagerFindInst(manager, handle);

    if (!inst) {
        return false;
    }

    uint16_t flags = inst->m_flags;

    if (!(flags & 0x80)) {
        if (flags & 2) {
            AnimKitInstClearDeferredCallbacks(inst);
            AnimKitDeferredCommand command;
            command.m_type = 7;
            command.m_function = nullptr;
            command.m_data[0] = 0;
            command.m_data[1] = 0;
            inst->m_deferred.push_back(command);
        } else {
            inst->m_callback.m_function = nullptr;
            inst->m_callback.m_functionRef = nullptr;
            inst->m_callback.m_data[0] = 0;
            inst->m_callback.m_data[1] = 0;
        }
    }

    AnimKitInstStop(inst, 1, nullptr);
    AnimKitInstRelease(inst);
    handle->m_instID = 0;
    handle->m_managerID = 0;
    return true;
}

bool AnimKitManagerSetCallbackRef(CAnimKitManager* manager, AnimKitHandle* handle, void (*function)(CAnimKitInst** inst, void* data), const uint64_t* data) {
    CAnimKitInst* inst = AnimKitManagerFindInst(manager, handle);

    if (!inst) {
        return false;
    }

    AnimKitInstSetCallbackRef(inst, function, data);
    return true;
}

bool AnimKitManagerAddDestroyCallback(CAnimKitManager* manager, AnimKitHandle* handle, void (*function)(CAnimKitInst** inst, void* data), const uint64_t* data) {
    CAnimKitInst* inst = AnimKitManagerFindInst(manager, handle);

    if (!inst) {
        return false;
    }

    CAnimKitInst::DestroyCallbackData callback;
    callback.m_callback = function;
    callback.m_data[0] = data[0];
    callback.m_data[1] = data[1];
    inst->m_destroyCallbacks.push_back(callback);
    return true;
}

bool AnimKitManagerReplaceDestroyCallbackData(CAnimKitManager* manager, AnimKitHandle* handle, void (*function)(CAnimKitInst** inst, void* data), const uint64_t* oldData, const uint64_t* newData) {
    CAnimKitInst* inst = AnimKitManagerFindInst(manager, handle);

    if (!inst) {
        return false;
    }

    for (CAnimKitInst::DestroyCallbackData& callback : inst->m_destroyCallbacks) {
        if (callback.m_callback == function && callback.m_data[0] == oldData[0] && callback.m_data[1] == oldData[1]) {
            callback.m_data[0] = newData[0];
            callback.m_data[1] = newData[1];
        }
    }

    return true;
}

void AnimKitManagerSetSyncTime(CAnimKitManager* manager, int32_t time) {
    uint32_t flags = (manager->m_flags & ~0x80u) | 0x40;

    if (time != -1) {
        flags |= 0x20;
    }

    manager->m_syncTime = time;
    manager->m_flags = flags | 0x100;
    AnimKitManagerSetPending(manager, 4);
}

void AnimKitManagerResume(CAnimKitManager* manager) {
    uint32_t flags = manager->m_flags;

    if (!(flags & 0xC0)) {
        return;
    }

    manager->m_flags = flags & 0xFFFFFF3F;
    CM2Model* model = manager->m_model;

    if (!model) {
        return;
    }

    AnimKitModelSetPaused(model, false);
    int32_t now = AnimKitModelTime(manager->m_model);

    for (CAnimKitInst* inst = manager->m_insts.Head(); inst;) {
        CAnimKitInst* next = manager->m_insts.Next(inst);
        uint32_t count = uint32_t(inst->m_segments.size());

        for (uint32_t i = 0; i < count && i < inst->m_segments.size(); ++i) {
            AnimKitSegmentInst* segment = inst->m_segments[i];

            if (!segment) {
                continue;
            }

            float speed = (SegmentFlags(segment->m_record) & 8) ? 0.0f : AnimKitManagerGetSegmentSpeed(manager, segment);
            int32_t sync = manager->m_syncTime;

            if (sync != -1) {
                int32_t start = sync;

                if (fabsf(speed) > 1e-5f) {
                    uint32_t elapsed = uint32_t(sync - SegmentStartTime(segment->m_record));
                    start = now - int32_t(float(elapsed) / speed);
                }

                segment->m_startTime = start;
            } else if (fabsf(speed) > 1e-5f) {
                segment->m_startTime += now - manager->m_pausedTime;
            }

            AnimKitManagerScheduleSegmentEnd(manager, segment, speed, 1);
        }

        inst = next;
    }

    manager->m_flags |= 0x100;
    AnimKitManagerSetPending(manager, 4);
}

static float AnimKitSanitizeSpeed(float speed) {
    if (AnimKitNotFinite(speed)) {
        speed = 1.0f;
    }

    return speed;
}

void AnimKitManagerSetSpeed(CAnimKitManager* manager, float speed) {
    manager->m_speed[0] = AnimKitSanitizeSpeed(speed);
}

void AnimKitManagerSetAltSpeed(CAnimKitManager* manager, float speed) {
    manager->m_speed[1] = AnimKitSanitizeSpeed(speed);

    for (CAnimKitInst* inst = manager->m_insts.Head(); inst;) {
        CAnimKitInst* next = manager->m_insts.Next(inst);
        uint32_t count = uint32_t(inst->m_segments.size());

        for (uint32_t i = 0; i < count && i < inst->m_segments.size(); ++i) {
            AnimKitSegmentInst* segment = inst->m_segments[i];

            if (segment && (segment->m_segmentFlags & 0x8000000)) {
                AnimKitManagerScheduleSegmentEnd(manager, segment, AnimKitManagerGetSegmentSpeed(manager, segment), 1);
            }
        }

        inst = next;
    }
}

void AnimKitManagerInitialize(CAnimKitManager* manager) {
    if (manager->m_flags & 0x400) {
        return;
    }

    manager->m_flags = 0;
    manager->m_fallbackType = 0;
    manager->m_behaviorTier = 0;

    if (manager->m_model) {
        manager->m_model->Release();
        manager->m_model = nullptr;
    }

    manager->m_insts.Clear();
    manager->m_segments.Clear();
    manager->m_segmentBoneSets.Clear();
    manager->m_boneSets.assign(s_animKitBoneSetCount, AnimKitBoneSetInst());
    manager->m_maxBoneSet = -1;
    manager->m_boneSetMask = 0;
    manager->m_nextInstTime = -1;
    manager->m_nextSegmentTime = -1;
    manager->m_lastUpdateTime = 0;
    manager->m_updateCount = 0;
    manager->m_callback = nullptr;
    manager->m_callbackData[0] = 0;
    manager->m_callbackData[1] = 0;
    manager->m_sequenceCallback = nullptr;
    manager->m_sequenceCallbackData[0] = 0;
    manager->m_sequenceCallbackData[1] = 0;
    manager->m_syncTime = 0;
    manager->m_pausedTime = 0;
    manager->m_speed[0] = 1.0f;
    manager->m_speed[1] = 1.0f;
    manager->m_conditionalFlags = 0;
    manager->m_conditionalMask = 0x2AA;
    manager->m_randomVariant = 0;
    s_animKitIdleManagers.LinkToTail(manager);
    manager->m_flags |= 0x400;
}

void AnimKitManagerRefresh(CAnimKitManager* manager) {
    if (s_animKitInitialized && !s_animKitUpdating) {
        s_animKitUpdateTime = 0;

        if (!AnimKitManagerUpdate(manager)) {
            s_animKitIdleManagers.LinkToTail(manager);
        }
    }
}

uint16_t AnimKitManagerGetSegmentAnim(CAnimKitManager* manager, AnimKitSegmentInst* segment, int32_t boneSet, bool current) {
    if (!manager->m_model) {
        return 0;
    }

    bool noReplacement;

    if (segment && segment->m_inst && segment->m_inst->m_flags && (segment->m_inst->m_flags & 0x200)) {
        noReplacement = true;
    } else {
        noReplacement = false;

        if (!segment) {
            return boneSet == -1 ? AnimKitManagerResolveAnim(manager, 0, 0, 0, nullptr, nullptr, noReplacement) : 0xFFFF;
        }
    }

    int16_t anim;

    if (current) {
        anim = int16_t(segment->m_requestedAnim);

        if (anim >= int16_t(s_animationCount)) {
            anim = int16_t(SegmentAnim(segment->m_record));
        }

        const AnimationDataRec* record = AnimationDataGetRecord(anim);

        if (record && (AnimationDataGetFlags(record, 0) & 0x80000000) && !noReplacement) {
            anim = int16_t(AnimKitManagerReplaceAnim(manager, uint16_t(anim)));
        }
    } else {
        anim = segment->m_anim;
    }

    if (anim < int16_t(s_animationCount)) {
        return uint16_t(anim);
    }

    return boneSet == -1 ? AnimKitManagerResolveAnim(manager, 0, 0, 0, nullptr, nullptr, noReplacement) : 0xFFFF;
}

static uint32_t AnimKitBoneSetSlot(int32_t boneSet) {
    if (uint32_t(boneSet) <= 0x129 && s_animKitBoneSetIndex[boneSet] != -1) {
        return uint32_t(s_animKitBoneSetIndex[boneSet]);
    }

    return 0;
}

uint16_t AnimKitManagerGetBoneSetAnim(CAnimKitManager* manager, int32_t boneSet, bool current) {
    uint32_t index = AnimKitBoneSetSlot(boneSet);
    AnimKitSegmentBoneSetInst* bone = index < manager->m_boneSets.size() ? manager->m_boneSets[index].m_bones[0] : nullptr;
    return AnimKitManagerGetSegmentAnim(manager, bone ? bone->m_segment : nullptr, boneSet, current);
}

CAnimKitInst* AnimKitManagerFindInstByKind(CAnimKitManager* manager, int32_t kind) {
    for (CAnimKitInst* inst = manager->m_insts.Head(); inst; inst = manager->m_insts.Next(inst)) {
        uint32_t mask = s_visualInstanceKindMask;
        uint32_t shift = s_visualInstanceKindShift;

        if (!mask) {
            uint32_t bits = 1;

            for (uint32_t value = 2; value < 24; value = (value << 1) | (value >> 31)) {
                ++bits;
            }

            shift = 32 - bits;
            s_visualInstanceKindShift = shift;
            mask = ((1u << (bits + 1)) - 1) << shift;
            s_visualInstanceKindMask = mask;
            s_visualInstanceCounterMask = ~mask;
        }

        if (int32_t((uint32_t(inst->m_instanceID) & mask) >> shift) == kind) {
            return inst;
        }
    }

    return nullptr;
}

uint16_t AnimKitManagerGetActiveBoneSetAnim(CAnimKitManager* manager, int32_t* boneSet, uint32_t* segmentFlags, uint64_t unused, bool current) {
    (void)unused;
    *segmentFlags = 0;
    *boneSet = -1;
    AnimKitSegmentInst* found = nullptr;

    for (uint32_t i = 0; i < 8; ++i) {
        int32_t set = s_animKitLowerBoneSets[i];
        uint32_t index = AnimKitBoneSetSlot(set);
        AnimKitSegmentBoneSetInst* bone = index < manager->m_boneSets.size() ? manager->m_boneSets[index].m_bones[0] : nullptr;

        if (bone && bone->m_segment) {
            found = bone->m_segment;
            *segmentFlags = found->m_segmentFlags;
            *boneSet = set;
            break;
        }
    }

    for (uint32_t i = 0; i < 2; ++i) {
        int32_t set = s_animKitUpperBoneSets[i];
        uint32_t index = AnimKitBoneSetSlot(set);
        AnimKitSegmentBoneSetInst* bone = index < manager->m_boneSets.size() ? manager->m_boneSets[index].m_bones[0] : nullptr;

        if (bone && bone->m_segment) {
            AnimKitSegmentInst* segment = bone->m_segment;
            uint16_t anim = AnimKitManagerGetSegmentAnim(manager, segment, set, current);

            if (anim == 0xFFFF) {
                break;
            }

            const AnimationDataRec* record = AnimationDataGetRecord(int16_t(segment->m_anim));

            if (!record || !(AnimationDataGetFlags(record, 0) & 0x40000000)) {
                break;
            }

            return anim;
        }
    }

    return AnimKitManagerGetSegmentAnim(manager, found, *boneSet, current);
}

uint32_t AnimKitManagerGetEventFlags(CAnimKitManager* manager, uint32_t anim) {
    uint32_t flags = 0;
    uint32_t index = 0;

    if (anim <= 0x129) {
        int32_t boneSet = s_animKitBoneSetIndex[anim];
        index = boneSet == -1 ? 0 : uint32_t(boneSet);
    }

    for (;;) {
        if (index >= manager->m_boneSets.size() || index >= 32) {
            return flags;
        }

        AnimKitSegmentBoneSetInst* bone = manager->m_boneSets[index].m_bones[0];

        if (bone && bone->m_segment) {
            uint32_t segmentFlags = bone->m_segment->m_segmentFlags;

            if (segmentFlags & 0x200000) {
                return 1;
            }

            if (segmentFlags & 0x400000) {
                flags |= 2;
            }
        }

        int32_t parent = s_animKitBoneSets[index].m_parent;

        if (parent == -1) {
            return flags;
        }

        index = uint32_t(parent);
    }
}

struct AnimKitSyncContext {
    CAnimKitManager* m_manager;
    CAnimKitManager** m_owner;
    CM2Model** m_target;
    uint8_t* m_blendMode;
    uint16_t* m_timeOffset;
};

static void AnimKitSyncBone(AnimKitSyncContext* context, uint32_t bone, uint16_t index) {
    CM2Model* source = context->m_manager->m_model;

    if (!AnimKitModelBoneHasIndex(source, bone) && index) {
        if (AnimKitModelGetIndexAnim(*context->m_target, index) == -1) {
            return;
        }

        AnimKitModelStop(*context->m_target, bone, *context->m_blendMode, 1, 0, 0, *context->m_timeOffset);
        return;
    }

    AnimKitAnimInfo info;
    AnimKitModelGetAnimInfo(context->m_manager->m_model, bone, &info);
    uint16_t anim = uint16_t(info.m_animation);

    if (anim > 0x749) {
        if (AnimKitModelGetIndexAnim(*context->m_target, index) == -1) {
            return;
        }

        AnimKitModelStop(*context->m_target, bone, *context->m_blendMode, 1, 0, 0, info.m_blendTime);
        return;
    }

    int32_t time = int32_t(info.m_time);

    if (time < 0) {
        time = 0;
    }

    info.m_time = uint32_t(time);
    uint16_t offset = 0;

    if (uint32_t(info.m_blendRemaining) > uint32_t(time)) {
        offset = uint16_t(info.m_blendRemaining - time);
    }

    if (*context->m_owner) {
        anim = AnimKitManagerResolveAnim(*context->m_owner, anim, 0, 0, nullptr, nullptr, false);
    }

    int32_t sequence = int16_t(anim);
    uint32_t variations = AnimKitModelVariationCount(*context->m_target, uint32_t(sequence));
    uint32_t variation = info.m_variation;

    if (variation >= variations) {
        variation = variations ? variation % variations : 0;
        info.m_variation = variation;
    }

    AnimKitModelSetSequence(*context->m_target, bone, uint32_t(sequence), variation, info.m_time, info.m_speed, 1, 0, *context->m_blendMode, offset, 0, info.m_blendWeight);
}

static void AnimKitSyncBoneFlags(CM2Model* source, CM2Model* target, uint32_t bone) {
    if (!AnimKitModelHasBone(source, bone) || !AnimKitModelHasBone(target, bone)) {
        return;
    }

    uint32_t flags = AnimKitModelBoneFlags(source, bone);

    if (int8_t(flags) < 0) {
        AnimKitModelSetBoneFlags(target, bone, flags & 0x1000080, 0x1000080);
        C44Matrix matrix;
        AnimKitModelSetTransform(target, bone, AnimKitModelGetTransform(source, &matrix, bone));
    } else {
        AnimKitModelSetBoneFlags(target, bone, 0, 0x1000080);
    }
}

void AnimKitManagerReapplyHeld(CAnimKitManager* manager) {
    bool any = false;

    for (AnimKitBoneSetInst& boneSet : manager->m_boneSets) {
        for (AnimKitSegmentBoneSetInst* bone : boneSet.m_bones) {
            if (bone) {
                bone->m_flags |= 2;
                any = true;
            }
        }
    }

    if (any) {
        AnimKitManagerEvaluate(manager, 0);
    }
}

bool AnimKitManagerSyncModel(CAnimKitManager* manager, CM2Model* target, CAnimKitManager* owner, bool synced) {
    if (!target) {
        return false;
    }

    CM2Model* source = manager->m_model;

    if (!source || !AnimKitModelLoaded(target) || !AnimKitModelLoaded(source)) {
        return false;
    }

    uint8_t blendMode = uint8_t(4 * (synced ^ 1) + 1);
    uint16_t timeOffset = 0;
    AnimKitSyncContext context = { manager, &owner, &target, &blendMode, &timeOffset };
    AnimKitAnimInfo info;
    AnimKitModelGetAnimInfo(source, 0xFFFFFFFF, &info);
    int32_t time = int32_t(info.m_time);

    if (time < 0) {
        time = 0;
    }

    info.m_time = uint32_t(time);

    if (uint16_t(info.m_animation) > 0x749) {
        uint16_t anim = owner ? AnimKitManagerResolveAnim(owner, 0, 0, 0, nullptr, nullptr, false) : 0;
        AnimKitModelSetSequence(target, 0xFFFFFFFF, uint32_t(int32_t(int16_t(anim))), 0xFFFFFFFF, 0, 1.0f, 1, 0, blendMode, 0, 0, 1.0f);
    } else {
        if (uint32_t(info.m_blendRemaining) > uint32_t(time)) {
            timeOffset = uint16_t(info.m_blendRemaining - time);
        }

        AnimKitSyncBone(&context, 0xFFFFFFFF, 0);
    }

    uint16_t boneCount = AnimKitModelBoneCount(target);

    if (boneCount > 0xC1) {
        for (uint32_t bone = 0; bone <= 0x129; ++bone) {
            uint16_t index = AnimKitModelBoneIndexOf(target, bone);

            if (index && index < boneCount) {
                AnimKitSyncBone(&context, bone, index);
            }
        }
    } else {
        for (uint16_t index = 1; index < boneCount; ++index) {
            int32_t bone = AnimKitModelKeyBone(target, index);

            if (bone != -1) {
                AnimKitSyncBone(&context, uint32_t(bone), index);
            }
        }
    }

    for (uint32_t set = 1; set < s_animKitBoneSetCount; ++set) {
        const RetailAnimKitBoneSetRec* record = g_retailAnimKitBoneSetDB.GetRecord(int32_t(set));
        AnimKitBoneGroup group;
        AnimKitBoneGroupInit(&group, AnimKitManagerResolveBoneSet(manager, record));

        for (const uint32_t* it = group.m_begin; it != group.m_end; ++it) {
            uint32_t bone = *it;

            if (AnimKitModelHasBone(manager->m_model, bone) || !AnimKitModelHasBone(target, bone)) {
                continue;
            }

            AnimKitSegmentBoneSetInst* top = set < manager->m_boneSets.size() ? manager->m_boneSets[set].m_bones[0] : nullptr;
            AnimKitSegmentInst* segment = top ? top->m_segment : nullptr;

            if (segment) {
                int16_t anim = segment->m_anim;
                CAnimKitInst* inst = segment->m_inst;
                bool keep = inst && inst->m_flags && (inst->m_flags & 0x200);

                if (owner) {
                    anim = int16_t(AnimKitManagerResolveAnim(owner, uint16_t(anim), 0, 0, nullptr, nullptr, keep));
                }

                float speed = AnimKitManagerGetSegmentSpeed(manager, segment);
                const RetailAnimKitSegmentRec* segmentRecord = segment->m_record;
                int32_t segmentTime = 0;

                if (SegmentFlags(segmentRecord) & 8) {
                    speed = 0.0f;
                    segmentTime = SegmentStartTime(segmentRecord);
                } else if (segment->m_flags & 0x24) {
                    if (speed >= 0.0f) {
                        segmentTime = AnimKitModelDuration(manager->m_model, anim, segment->m_variation) * segment->m_loops - 1;

                        if (segmentTime <= 0) {
                            segmentTime = 0;
                        }
                    }

                    speed = 0.0f;
                } else {
                    segmentTime = AnimKitManagerGetSegmentTime(manager, segment, speed);
                    AnimKitManagerWrapSegmentTime(manager, segment, speed, &segmentTime);
                }

                if (segmentTime < 0) {
                    segmentTime = 0;
                }

                AnimKitModelSetSequence(target, bone, uint32_t(int32_t(anim)), segment->m_variation, uint32_t(segmentTime), speed, 1, segment->m_loops, blendMode, timeOffset, 0, 1.0f);
            } else if (AnimKitModelGetBoneAnim(target, bone) != -1) {
                AnimKitModelStop(target, bone, blendMode, 1, 0, 0, timeOffset);
            }
        }
    }

    AnimKitSyncBoneFlags(manager->m_model, target, 0xFFFFFFFF);
    AnimKitSyncBoneFlags(manager->m_model, target, 4);
    AnimKitSyncBoneFlags(manager->m_model, target, 6);
    AnimKitSyncBoneFlags(manager->m_model, target, 3);
    AnimKitSyncBoneFlags(manager->m_model, target, 2);
    AnimKitModelSetPaused(target, AnimKitModelPaused(manager->m_model));
    return true;
}

bool AnimKitManagerApplyClonePose(CAnimKitManager* manager, const CloneEffectPose* pose, const CloneEffectPose* previous) {
    bool applied = false;

    for (uint32_t i = 0; i < 9; ++i) {
        const CloneEffectBoneState& state = pose->m_boneStates[i];

        if (!state.m_valid) {
            continue;
        }

        uint32_t bone = uint32_t(s_cloneBoneSets[i]);
        bool animChanged = true;
        bool matrixChanged = true;

        if (previous) {
            const CloneEffectBoneState& last = previous->m_boneStates[i];
            animChanged = !(state.m_animation == last.m_animation && last.m_speed == state.m_speed && state.m_variation == last.m_variation);

            if (last.m_looping == state.m_looping && !memcmp(&last.m_matrix, &state.m_matrix, sizeof(C44Matrix))) {
                matrixChanged = false;
            }
        }

        if (animChanged) {
            if (state.m_animation == 0xFFFF) {
                if (previous && previous->m_boneStates[i].m_animation != 0xFFFF) {
                    AnimKitModelStop(manager->m_model, bone, state.m_blendType, 1, 0, 0, state.m_blendTime);
                }
            } else {
                AnimKitModelSetSequence(manager->m_model, bone, state.m_animation, state.m_variation, state.m_time, state.m_speed, 1, state.m_loops, state.m_blendType, state.m_blendTime, 0, 1.0f);
            }

            applied = true;
        }

        if (matrixChanged) {
            CM2Model* model = manager->m_model;

            if (model) {
                if (state.m_looping) {
                    AnimKitModelSetBoneFlags(model, bone, 0x1000080, 0x1000080);
                    AnimKitModelSetTransform(manager->m_model, bone, &state.m_matrix);
                } else {
                    AnimKitModelSetBoneFlags(model, bone, 0, 0x1000080);
                }
            }
        }
    }

    return applied;
}

uint32_t AnimKitBoneSetCount() {
    return s_animKitBoneSetCount;
}

int32_t AnimKitBoneSetIndex(uint32_t bone) {
    return bone <= 0x129 ? s_animKitBoneSetIndex[bone] : -1;
}

const AnimKitBoneSetInfo* AnimKitBoneSetGetInfo(uint32_t boneSet) {
    return boneSet < s_animKitBoneSetCount ? &s_animKitBoneSets[boneSet] : nullptr;
}

int32_t AnimKitResolveBoneSetForBone(uint32_t bone) {
    if (bone <= 0x129) {
        return s_animKitBoneSetIndex[bone];
    }

    auto it = s_boneSetAliases.find(int32_t(bone));
    return it != s_boneSetAliases.end() ? it->second : 0;
}

class AnimKitModule : public Module {
    public:
    const char* Name() const override {
        return "AnimKit";
    }

    void OnClientDBInitialized() override {
        AnimKitInitialize();
    }

    // Runs once per frame. Elapsed is the wall clock delta since the previous tick.
    void OnIdle() override {
        uint32_t now = OsGetAsyncTimeMs();
        uint32_t elapsed = m_lastTime ? now - m_lastTime : 0;
        m_lastTime = now;
        AnimKitDestroyPending();
        AnimKitUpdate(elapsed);
        UnitAnimKitsUpdate();
    }

    private:
    uint32_t m_lastTime = 0;
};

Module* GetModule() {
    static AnimKitModule s_module;
    return &s_module;
}

}
