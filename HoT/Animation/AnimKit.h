#ifndef HOT_ANIMATION_ANIMKIT_H
#define HOT_ANIMATION_ANIMKIT_H

#include <cstdint>
#include <unordered_map>
#include <utility>
#include <vector>
#include "Engine/Source/Tempest/C44Matrix.h"

// Port of the retail (12.x) AnimKit animation engine onto the 3.3.5 CM2Model.
// Names follow retail so code ported from the retail client reads the same.
// Everything lives in HoT::AnimKit because the stock Unit_C.h already declares an unrelated CAnimKitManager.

class AnimationDataRec;
class CM2Model;

namespace HoT {
class Module;
}

namespace HoT::DB {
class RetailAnimKitBoneSetRec;
class RetailAnimKitConfigBoneSetRec;
class RetailAnimKitRec;
class RetailAnimKitSegmentRec;
}

namespace HoT::AnimKit {

class CAnimKitInst;
class CAnimKitManager;
struct AnimKitSegmentInst;
struct AnimKitSegmentBoneSetInst;

// Retail unit animation replacement sets. The 3.3.5 client has none, the API is kept and no set is ever active.
struct AnimReplacementSet;

// Intrusive doubly linked list, the TSList/TSLink pair retail uses. A node is in at most one list, linked while m_next is set.
template <class T>
struct AnimKitLink {
    AnimKitLink* m_prev = nullptr;
    AnimKitLink* m_next = nullptr;
    T* m_owner = nullptr;

    bool IsLinked() const {
        return m_next != nullptr;
    }

    void Unlink() {
        if (m_next) {
            m_prev->m_next = m_next;
            m_next->m_prev = m_prev;
        }

        m_prev = nullptr;
        m_next = nullptr;
    }
};

template <class T>
class AnimKitList {
    public:
    AnimKitLink<T> m_terminator;

    AnimKitList() {
        m_terminator.m_prev = &m_terminator;
        m_terminator.m_next = &m_terminator;
    }

    ~AnimKitList() {
        Clear();
    }

    AnimKitList(const AnimKitList&) = delete;
    AnimKitList& operator=(const AnimKitList&) = delete;

    T* Head() const {
        return m_terminator.m_next->m_owner;
    }

    static T* Next(const T* node) {
        AnimKitLink<T>* next = node->m_link.m_next;
        return next ? next->m_owner : nullptr;
    }

    void LinkToTail(T* node) {
        AnimKitLink<T>* link = &node->m_link;
        link->Unlink();
        link->m_owner = node;
        link->m_prev = m_terminator.m_prev;
        link->m_next = &m_terminator;
        m_terminator.m_prev->m_next = link;
        m_terminator.m_prev = link;
    }

    void LinkBefore(T* node, T* before) {
        AnimKitLink<T>* link = &node->m_link;
        AnimKitLink<T>* at = &before->m_link;
        link->Unlink();
        link->m_owner = node;
        link->m_prev = at->m_prev;
        link->m_next = at;
        at->m_prev->m_next = link;
        at->m_prev = link;
    }

    void Clear() {
        while (m_terminator.m_next != &m_terminator) {
            m_terminator.m_next->Unlink();
        }
    }
};

struct AnimKitHandle {
    uint32_t m_instID = 0;
    uint32_t m_managerID = 0;
};

struct AnimKitModelOptions {
    uint8_t m_hookSequences = 0;
    uint8_t m_keepBlend = 0;
    uint8_t m_force = 0;
};

struct AnimKitBoneSetInfo {
    uint32_t m_children;
    uint32_t m_ancestors;
    int32_t m_parent;
};

// Retail leaves the struct uninitialized, the defaults here are what retail effect code fills in before a play.
struct AnimKitParams {
    int32_t m_boneSet = -1;
    uint32_t m_variation = 0xFF;
    uint16_t m_blendTime = 0;
    float m_blendSeconds = 0.0f;
    uint8_t m_speedMode = 0;
    float m_speedFactor = 0.0f;
    uint8_t m_noDuration = 0;
    uint8_t m_blendOutMode = 0;
    uint16_t m_blendOutTime = 0;
    uint16_t m_blendOutTime2 = 0;
    float m_blendOutWeight = 1.0f;
    uint32_t m_segmentFlags = 0;
    // Retail effect code passes its visual instance id, AnimKitManagerFindInstByKind reads the kind bits back.
    int32_t m_instanceID = 0;
    uint8_t unk_002C = 0;
    float m_speedOffset = 0.0f;
    uint8_t m_hasSpeedOffset = 0;
    uint8_t m_noReplacement = 0;
};

struct AnimKitSegmentBoneSetInst {
    AnimKitLink<AnimKitSegmentBoneSetInst> m_link;
    AnimKitSegmentInst* m_segment = nullptr;
    uint8_t m_flags = 0;
    uint8_t m_boneSet = 0;
    uint8_t m_slot = 0;
    uint8_t m_priority = 0;
};

struct AnimKitBoneSetInst {
    AnimKitSegmentBoneSetInst* m_bones[2] = { nullptr, nullptr };
    uint8_t m_mode[2] = { 0, 0 };
    uint16_t m_blendTime[2] = { 0, 0 };
};

// Retail packs these fields in a union keyed by m_type, they are kept apart here.
struct AnimKitDeferredCommand {
    int32_t m_type = 0;
    int32_t m_arg = 0;
    uint16_t m_anim = 0;
    uint8_t m_variation = 0;
    uint8_t m_loops = 0;
    uint8_t m_blendMode = 0;
    uint16_t m_blendTime = 0;
    int32_t m_index = 0;
    int32_t m_speedMode = 0;
    float m_speedFactor = 0.0f;
    void* m_function = nullptr;
    uint64_t m_data[2] = { 0, 0 };
};

struct AnimKitSegmentInst {
    AnimKitLink<AnimKitSegmentInst> m_link;
    CAnimKitInst* m_inst = nullptr;
    const HoT::DB::RetailAnimKitSegmentRec* m_record = nullptr;
    uint8_t m_index = 0;
    uint8_t m_variationOverride = 0;
    uint8_t m_variation = 0;
    float m_speed = 0.0f;
    uint8_t m_loops = 0;
    uint8_t m_resolveFlags = 0;
    uint8_t m_speedMode = 0;
    uint8_t m_instVariation = 0;
    uint8_t m_loopsOverride = 0;
    uint8_t m_blendMode = 0;
    uint16_t m_blendTime = 0;
    uint16_t m_blendOutTime = 0;
    float m_blendWeight = 0.0f;
    uint32_t m_boneSetMask = 0;
    uint32_t m_pendingBoneSetMask = 0;
    uint16_t m_flags = 0;
    int16_t m_anim = 0;
    uint16_t m_requestedAnim = 0;
    float m_speedFactor = 0.0f;
    uint32_t m_segmentFlags = 0;
    int32_t m_startTime = 0;
    int32_t m_startTimer = -1;
    int32_t m_stopTimer = -1;
    std::vector<AnimKitSegmentBoneSetInst*> m_boneSets;
};

struct AnimKitInstCallback {
    void (*m_function)(CAnimKitInst* inst, void* data) = nullptr;
    void (*m_functionRef)(CAnimKitInst** inst, void* data) = nullptr;
    uint64_t m_data[2] = { 0, 0 };
};

class CAnimKitInst {
    public:
    struct DestroyCallbackData {
        void (*m_callback)(CAnimKitInst** inst, void* data);
        uint64_t m_data[2];
    };

    std::vector<DestroyCallbackData> m_destroyCallbacks;
    uint32_t m_id = 0;
    // Bits 0-5 count created segments, bits 6-11 count stopped ones.
    uint32_t m_segmentState = 0;
    uint16_t m_flags = 0;
    uint32_t m_segmentFlags = 0;
    uint8_t m_boneSet = 0;
    uint8_t m_variation = 0;
    uint16_t m_anim = 0;
    uint16_t m_blendTime = 0;
    uint16_t m_blendOutTime = 0;
    uint16_t m_blendOutTime2 = 0;
    uint8_t m_blendOutMode = 0;
    float m_blendOutWeight = 1.0f;
    uint8_t unk_0068 = 0;
    int32_t m_instanceID = 0;
    float m_speedOffset = 0.0f;
    CAnimKitManager* m_manager = nullptr;
    const HoT::DB::RetailAnimKitRec* m_record = nullptr;
    uint32_t m_animKitID = 0;
    uint32_t m_requestedID = 0;
    std::vector<AnimKitSegmentInst*> m_segments;
    AnimKitInstCallback m_callback;
    std::vector<AnimKitDeferredCommand> m_deferred;
    int32_t m_startTime = 0;
    int32_t m_endTime = -1;
    AnimKitLink<CAnimKitInst> m_link;
};

class CAnimKitManager {
    public:
    uint32_t m_id = 0;
    uint32_t m_lastInstID = 0;
    uint32_t m_flags = 0;
    uint32_t m_options = 0;
    uint16_t m_fallbackType = 0;
    int8_t m_behaviorTier = 0;
    CM2Model* m_model = nullptr;
    AnimKitList<CAnimKitInst> m_insts;
    std::unordered_map<uint32_t, CAnimKitInst*> m_instMap;
    AnimKitList<AnimKitSegmentInst> m_segments;
    AnimKitList<AnimKitSegmentBoneSetInst> m_segmentBoneSets;
    std::vector<AnimKitBoneSetInst> m_boneSets;
    int32_t m_maxBoneSet = -1;
    uint32_t m_boneSetMask = 0;
    int32_t m_nextInstTime = -1;
    int32_t m_nextSegmentTime = -1;
    int32_t m_lastUpdateTime = 0;
    uint32_t m_updateCount = 0;
    void (*m_callback)(CAnimKitManager* manager, void* data) = nullptr;
    uint64_t m_callbackData[2] = { 0, 0 };
    void (*m_sequenceCallback)(CAnimKitManager* manager, void* data) = nullptr;
    uint64_t m_sequenceCallbackData[2] = { 0, 0 };
    int32_t m_syncTime = 0;
    int32_t m_pausedTime = 0;
    float m_speed[2] = { 1.0f, 1.0f };
    std::vector<const AnimReplacementSet*> m_replacementSets;
    uint16_t m_conditionalFlags = 0;
    uint16_t m_conditionalMask = 0;
    uint8_t m_randomVariant = 0;
    uint8_t m_swimFix = 0;
    uint8_t unk_0436 = 0;
    AnimKitLink<CAnimKitManager> m_link;
};

struct AnimKitSegmentKey {
    int32_t m_animKitID;
    uint32_t m_index;
};

struct CloneEffectBoneState {
    uint16_t m_animation;
    uint16_t m_variation;
    uint16_t m_time;
    uint16_t m_blendRemaining;
    uint16_t m_loops;
    uint16_t m_blendTime;
    uint8_t m_blendType;
    uint8_t m_looping;
    uint8_t m_valid;
    float m_speed;
    C44Matrix m_matrix;
};

struct CloneEffectPose {
    C44Matrix m_transform;
    CloneEffectBoneState m_boneStates[9];
};

extern const int32_t s_cloneBoneSets[9];

// Lifecycle, run by the HoT module: initialize once the client DB is loaded, update and free pending objects every frame.
void AnimKitInitialize();
void AnimKitShutdown();
void AnimKitUpdate(uint32_t elapsedMs);
void AnimKitDestroyPending();

// Managers.
CAnimKitManager* AnimKitManagerCreate();
void AnimKitManagerDelete(CAnimKitManager* manager);
void AnimKitManagerInitialize(CAnimKitManager* manager);
void AnimKitManagerDestroy(CAnimKitManager* manager);
void AnimKitManagerSetModel(CAnimKitManager* manager, CM2Model* model, const AnimKitModelOptions* options);
void AnimKitManagerResetModel(CAnimKitManager* manager, bool keepBlend);
void AnimKitManagerSetFallbackType(CAnimKitManager* manager, uint16_t type);
void AnimKitManagerSetReplacementSets(CAnimKitManager* manager, int32_t count, const int32_t* ids);
void AnimKitManagerSetConditional(CAnimKitManager* manager, bool set, uint16_t flags, uint16_t mask);
void AnimKitManagerStopAll(CAnimKitManager* manager);
void AnimKitManagerProcessDeferred(CAnimKitManager* manager);
void AnimKitManagerRefresh(CAnimKitManager* manager);
void AnimKitManagerRefreshAll(CAnimKitManager* manager);
void AnimKitManagerRefreshAnimKits(CAnimKitManager* manager, const std::vector<int32_t>* ids);
void AnimKitManagerSetSyncTime(CAnimKitManager* manager, int32_t time);
void AnimKitManagerResume(CAnimKitManager* manager);
void AnimKitManagerSetSpeed(CAnimKitManager* manager, float speed);
void AnimKitManagerSetAltSpeed(CAnimKitManager* manager, float speed);
void AnimKitManagerSetIdle(CAnimKitManager* manager);
void AnimKitManagerSetPending(CAnimKitManager* manager, uint32_t flags);
int32_t AnimKitManagerGetTime(CAnimKitManager* manager);
bool AnimKitManagerSyncModel(CAnimKitManager* manager, CM2Model* target, CAnimKitManager* owner, bool synced);
// HoT: sets the bone sets held by kits on the model again, for when other code wrote over them.
void AnimKitManagerReapplyHeld(CAnimKitManager* manager);
bool AnimKitManagerApplyClonePose(CAnimKitManager* manager, const CloneEffectPose* pose, const CloneEffectPose* previous);

// Playing and controlling kits through handles.
AnimKitHandle AnimKitManagerPlay(CAnimKitManager* manager, int32_t animKitID, uint16_t anim, const AnimKitParams* params);
CAnimKitInst* AnimKitManagerFindInst(CAnimKitManager* manager, AnimKitHandle* handle);
CAnimKitInst* AnimKitManagerGetInst(CAnimKitManager* manager, const AnimKitHandle* handle);
CAnimKitInst* AnimKitManagerFindInstByKind(CAnimKitManager* manager, int32_t kind);
bool AnimKitManagerGetProgress(CAnimKitManager* manager, AnimKitHandle* handle, uint32_t unused, float* progress);
bool AnimKitManagerIsPlaying(CAnimKitManager* manager, AnimKitHandle* handle);
bool AnimKitManagerRelease(CAnimKitManager* manager, AnimKitHandle* handle);
bool AnimKitManagerSetSegmentAnim(CAnimKitManager* manager, AnimKitHandle* handle, uint32_t index, uint16_t anim, uint8_t blendMode, uint16_t blendTime);
bool AnimKitManagerSetSegmentResolveFlags(CAnimKitManager* manager, AnimKitHandle* handle, uint32_t index, uint8_t flags);
bool AnimKitManagerStop(CAnimKitManager* manager, AnimKitHandle* handle);
bool AnimKitManagerStopSilent(CAnimKitManager* manager, AnimKitHandle* handle);
bool AnimKitManagerSetCallbackRef(CAnimKitManager* manager, AnimKitHandle* handle, void (*function)(CAnimKitInst** inst, void* data), const uint64_t* data);
bool AnimKitManagerAddDestroyCallback(CAnimKitManager* manager, AnimKitHandle* handle, void (*function)(CAnimKitInst** inst, void* data), const uint64_t* data);
bool AnimKitManagerReplaceDestroyCallbackData(CAnimKitManager* manager, AnimKitHandle* handle, void (*function)(CAnimKitInst** inst, void* data), const uint64_t* oldData, const uint64_t* newData);
bool AnimKitManagerHasSequenceEvent(CAnimKitManager* manager, int32_t animKitID, uint32_t unused);

// Queries.
int32_t AnimKitManagerGetAnimTime(CAnimKitManager* manager, uint32_t anim);
uint16_t AnimKitManagerReplaceAnim(CAnimKitManager* manager, uint16_t anim);
uint16_t AnimKitManagerResolveAnim(CAnimKitManager* manager, uint16_t anim, int32_t exact, uint32_t seed, int32_t* changed, uint16_t* flags, bool noReplacement);
uint16_t AnimKitManagerFindFallback(CAnimKitManager* manager, uint16_t anim, uint16_t* flags);
uint16_t AnimKitManagerGetSegmentAnim(CAnimKitManager* manager, AnimKitSegmentInst* segment, int32_t boneSet, bool current);
uint16_t AnimKitManagerGetBoneSetAnim(CAnimKitManager* manager, int32_t boneSet, bool current);
uint16_t AnimKitManagerGetActiveBoneSetAnim(CAnimKitManager* manager, int32_t* boneSet, uint32_t* segmentFlags, uint64_t unused, bool current);
uint32_t AnimKitManagerGetEventFlags(CAnimKitManager* manager, uint32_t anim);
uint32_t AnimKitManagerResolveBoneSet(CAnimKitManager* manager, const HoT::DB::RetailAnimKitBoneSetRec* boneSetRecord);
int32_t AnimKitManagerFindBoneSet(CAnimKitManager* manager, uint32_t boneSet, uint32_t flags);

// Engine internals, public as they are in retail.
uint32_t AnimKitManagerUpdate(CAnimKitManager* manager);
void AnimKitManagerUpdateNextInstTime(CAnimKitManager* manager);
void AnimKitManagerUpdateNextSegmentTime(CAnimKitManager* manager);
void AnimKitManagerScheduleInst(CAnimKitManager* manager, CAnimKitInst* inst, int32_t now, int32_t delay);
uint32_t AnimKitManagerScheduleSegment(CAnimKitManager* manager, AnimKitSegmentInst* segment, int32_t now, int32_t delay, int32_t stop, int32_t notify);
void AnimKitManagerFireInstTimer(CAnimKitManager* manager);
void AnimKitManagerFireSegmentTimer(CAnimKitManager* manager);
void AnimKitManagerEvaluate(CAnimKitManager* manager, uint32_t depth);
CAnimKitInst* AnimKitManagerCreateInst(CAnimKitManager* manager, int32_t animKitID, int32_t replace, uint16_t anim, const AnimKitParams* params, CAnimKitInst* reuse);
uint32_t AnimKitManagerStartInst(CAnimKitManager* manager, CAnimKitInst* inst, uint32_t notify, const AnimKitParams* params);
void AnimKitManagerReleaseInst(CAnimKitManager* manager, CAnimKitInst* inst);
uint32_t AnimKitManagerStartChainedSegments(CAnimKitManager* manager, CAnimKitInst* inst, uint8_t index, int32_t now, int32_t notify);
uint32_t AnimKitManagerStopChainedSegments(CAnimKitManager* manager, CAnimKitInst* inst, uint8_t index, int32_t now, int32_t notify);
AnimKitSegmentInst* AnimKitManagerCreateSegment(CAnimKitManager* manager, CAnimKitInst* inst, uint32_t index, int16_t anim, uint16_t requestedAnim, uint8_t boneSet, uint8_t variation, uint16_t flags, uint8_t blendMode, uint16_t blendTime, uint16_t blendOutTime, float blendWeight, const AnimKitParams* params);
void AnimKitManagerReleaseSegment(CAnimKitManager* manager, AnimKitSegmentInst* segment);
uint32_t AnimKitManagerSetSegmentState(CAnimKitManager* manager, AnimKitSegmentInst* segment, uint32_t state, uint32_t notify, uint32_t restart);
uint32_t AnimKitManagerStartSegment(CAnimKitManager* manager, AnimKitSegmentInst* segment, int32_t notify, int32_t restart);
uint32_t AnimKitManagerStopSegment(CAnimKitManager* manager, AnimKitSegmentInst* segment, uint32_t notify);
float AnimKitManagerGetSegmentSpeed(CAnimKitManager* manager, AnimKitSegmentInst* segment);
int32_t AnimKitManagerGetSegmentTime(CAnimKitManager* manager, AnimKitSegmentInst* segment, float speed);
int32_t AnimKitManagerGetSegmentRemaining(CAnimKitManager* manager, AnimKitSegmentInst* segment, float speed);
bool AnimKitManagerWrapSegmentTime(CAnimKitManager* manager, AnimKitSegmentInst* segment, float speed, int32_t* time);
void AnimKitManagerChooseVariation(CAnimKitManager* manager, AnimKitSegmentInst* segment);
uint32_t AnimKitManagerRefreshSegment(CAnimKitManager* manager, AnimKitSegmentInst* segment);
uint32_t AnimKitManagerCheckSegment(CAnimKitManager* manager, const HoT::DB::RetailAnimKitSegmentRec* segmentRecord, CAnimKitInst* inst, uint16_t* anim, uint16_t* flags);
uint32_t AnimKitManagerScheduleSegmentEnd(CAnimKitManager* manager, AnimKitSegmentInst* segment, float speed, int32_t notify);
AnimKitSegmentBoneSetInst* AnimKitManagerAddSegmentBoneSet(CAnimKitManager* manager, AnimKitSegmentInst* segment, const HoT::DB::RetailAnimKitConfigBoneSetRec* configBoneSet, uint8_t boneSet);
void AnimKitManagerReleaseSegmentBoneSet(CAnimKitManager* manager, AnimKitSegmentBoneSetInst* boneSet, const HoT::DB::RetailAnimKitSegmentRec* segmentRecord);
void AnimKitManagerUpdateSyncFlag(CAnimKitManager* manager, int32_t notify);
void AnimKitManagerSetSequence(CAnimKitManager* manager, uint32_t bone, uint32_t anim, uint32_t variation, uint32_t time, float speed, uint32_t primary, uint32_t loops, uint8_t blendMode, uint16_t blendTime, float weight);
void AnimKitManagerOnSequenceStop(CAnimKitManager* manager, uint32_t bone, uint16_t anim, int32_t looped, int32_t primary);
uint32_t AnimKitManagerOnSequenceStart(CAnimKitManager* manager, uint32_t bone);

// Instances.
uint32_t AnimKitInstStart(CAnimKitInst* inst);
uint32_t AnimKitInstStop(CAnimKitInst* inst, int32_t chain, AnimKitHandle* next);
void AnimKitInstRelease(CAnimKitInst* inst);
uint32_t AnimKitInstSetSegmentAnim(CAnimKitInst* inst, uint32_t index, uint16_t anim, uint8_t variation, uint8_t loops, uint8_t blendMode, uint16_t blendTime);
uint32_t AnimKitInstRestartSegment(CAnimKitInst* inst, AnimKitSegmentInst* segment, float speed);
uint32_t AnimKitInstSetSegmentSpeed(CAnimKitInst* inst, uint32_t index, uint8_t speedMode, float speedFactor);
uint32_t AnimKitInstSetSegmentResolveFlags(CAnimKitInst* inst, uint32_t index, uint8_t flags);
void AnimKitInstClearDeferredCallbacks(CAnimKitInst* inst);
void AnimKitInstSetCallback(CAnimKitInst* inst, void (*function)(CAnimKitInst* inst, void* data), const uint64_t* data);
void AnimKitInstSetCallbackRef(CAnimKitInst* inst, void (*function)(CAnimKitInst** inst, void* data), const uint64_t* data);
void AnimKitInstAddDestroyCallback(CAnimKitInst* inst, void (*callback)(CAnimKitInst** inst, void* data), const uint64_t* data);
void AnimKitInstProcessDeferred(CAnimKitInst* inst);

// Data.
const HoT::DB::RetailAnimKitSegmentRec* AnimKitSegmentGetByIndex(uint32_t animKitID, uint32_t index);
const AnimationDataRec* AnimationDataGetRecord(int16_t anim);
uint32_t AnimKitBoneSetCount();
int32_t AnimKitBoneSetIndex(uint32_t bone);
const AnimKitBoneSetInfo* AnimKitBoneSetGetInfo(uint32_t boneSet);
// Retail VehicleResolveBoneSet: the bone set driving a key bone, through AnimKitBoneSetAlias for bones no set names directly.
int32_t AnimKitResolveBoneSetForBone(uint32_t bone);

Module* GetModule();

}

#endif
