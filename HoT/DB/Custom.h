#ifndef HOT_DB_CUSTOM_H
#define HOT_DB_CUSTOM_H

#include <cstdint>
#include "Engine/Source/Tempest/C3Vector.h"
#include "WoW/Source/DB/WowClientDB.h"

class SFileImpl;

namespace HoT::DB {

// Tables that only exist in HoT patches, every one of them is optional.

class SpellClassMaskExtensionRec {
    public:
    static const int32_t s_numColumns = 13;
    static const int32_t s_rowSize = 52;
    static const bool s_generatedID = false;

    struct Block {
        int32_t m_spellClassSet;
        int32_t m_spellClassMask[3];
    };

    /* 0000 */ int32_t m_id;
    /* 0004 */ Block m_blocks[3];

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

enum SpellCustomAttributes : uint32_t {
    SPELL_ATTR0_CU_REQ_DUAL_WIELD = 0x04000000,
};

class SpellCustomAttrRec {
    public:
    static const int32_t s_numColumns = 3;
    static const int32_t s_rowSize = 12;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ uint32_t m_attributes;
    /* 0008 */ uint32_t m_attributes2;

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

enum HDCharacterManifestKind : uint32_t {
    HD_MANIFEST_MODEL = 1,
    HD_MANIFEST_TEXTURE = 2,
    HD_MANIFEST_SLOT = 3,
    HD_MANIFEST_LAYER = 4,
    HD_MANIFEST_HIDE = 5,
    HD_MANIFEST_SHOW = 6,
    HD_MANIFEST_HELM = 7,
};

enum HDCharacterManifestRect : uint32_t {
    HD_MANIFEST_RECT_WHOLE = 0,
    HD_MANIFEST_RECT_FACE = 1,
    HD_MANIFEST_RECT_BODY = 2,
    HD_MANIFEST_RECT_SECTION = 10,
};

// One line of the HD character dressing rules, rows for the same race and sex make up its manifest.
class HDCharacterManifestRec {
    public:
    static const int32_t s_numColumns = 16;
    static const int32_t s_rowSize = 64;
    static const bool s_generatedID = false;

    struct Cond {
        uint32_t m_option;
        uint32_t m_value;
    };

    /* 0000 */ int32_t m_id;
    /* 0004 */ uint32_t m_race;
    /* 0008 */ uint32_t m_sex;
    /* 000C */ uint32_t m_kind;
    /* 0010 */ uint32_t m_target;
    /* 0014 */ uint32_t m_value;
    /* 0018 */ uint32_t m_layerOrder;
    /* 001C */ uint32_t m_rect;
    /* 0020 */ uint32_t m_blend;
    /* 0024 */ const char* m_path;
    /* 0028 */ Cond m_conds[3];

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

enum HDNpcDisplayFlags : uint32_t {
    HD_NPC_DISPLAY_HD_RACE = 0x00000001,
    HD_NPC_DISPLAY_BAKE = 0x00000002,
    HD_NPC_DISPLAY_NPC_LOOK = 0x00000004,
    HD_NPC_DISPLAY_FACE = 0x00000008,
    HD_NPC_DISPLAY_HAIR = 0x00000010,
};

// Keyed by CreatureDisplayInfoExtra id.
class HDNpcDisplayRec {
    public:
    static const int32_t s_numColumns = 6;
    static const int32_t s_rowSize = 24;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ uint32_t m_flags;
    /* 0008 */ uint32_t m_race;
    /* 000C */ uint32_t m_sex;
    /* 0010 */ uint32_t m_retailExtraID;
    /* 0014 */ const char* m_bakeTexture;

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

enum HDDisplaySwapFlags : uint32_t {
    HD_DISPLAY_SWAP_EVERYONE = 0x00000000,
    HD_DISPLAY_SWAP_PLAYERS_ONLY = 0x00000001,
    HD_DISPLAY_SWAP_NPCS_ONLY = 0x00000002,
};

// Keyed by CreatureDisplayInfo id, rendered as m_hdDisplayID while the HD patch is on.
class HDDisplaySwapRec {
    public:
    static const int32_t s_numColumns = 3;
    static const int32_t s_rowSize = 12;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ uint32_t m_hdDisplayID;
    /* 0008 */ uint32_t m_flags;

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

static const uint32_t HD_HELM_HIDE_EXTRA_SLOTS = 6;

// Keyed by HelmetGeosetVisData id * 100 + race.
class HDHelmHideRec {
    public:
    static const int32_t s_numColumns = 10;
    static const int32_t s_rowSize = 40;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ uint32_t m_visID;
    /* 0008 */ uint32_t m_race;
    /* 000C */ uint32_t m_maskGroups;
    /* 0010 */ uint32_t m_groups[HD_HELM_HIDE_EXTRA_SLOTS];

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

// Transmog preview camera for one equipment slot, race 0 sex 0 rows are the fallback for races without their own.
class TransmogrificationCameraRec {
    public:
    static const int32_t s_numColumns = 17;
    static const int32_t s_rowSize = 68;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ uint32_t m_raceID;
    /* 0008 */ uint32_t m_sex;
    /* 000C */ uint32_t m_slotIndex;
    /* 0010 */ float m_distance;
    /* 0014 */ float m_farClip;
    /* 0018 */ float m_nearClip;
    /* 001C */ float m_fieldOfView;
    /* 0020 */ float m_roll;
    /* 0024 */ float m_pitch;
    /* 0028 */ float m_yaw;
    /* 002C */ C3Vector m_position;
    /* 0038 */ C3Vector m_target;

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

enum HandItemMirrorHand : uint32_t {
    HAND_ITEM_MIRROR_MAIN_HAND = 0,
    HAND_ITEM_MIRROR_OFF_HAND = 1,
    HAND_ITEM_MIRROR_EITHER = 2,
};

// Keyed by weapon model file name, m_hand is the hand the model was built for.
class HandItemMirrorRec {
    public:
    static const int32_t s_numColumns = 4;
    static const int32_t s_rowSize = 16;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ const char* m_modelName;
    /* 0008 */ uint32_t m_hand;
    /* 000C */ const char* m_counterpart;

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

// Retail (12.x) spell visual tables, the layout is in HoT/Spells/RetailSpellVisuals.md.
class RetailSpellXSpellVisualRec {
    public:
    static const int32_t s_numColumns = 6;
    static const int32_t s_rowSize = 24;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ int32_t m_spellID;
    /* 0008 */ int32_t m_spellVisualID;
    /* 000C */ float m_probability;
    /* 0010 */ int32_t m_priority;
    /* 0014 */ int32_t m_difficultyID;

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

class RetailSpellVisualRec {
    public:
    static const int32_t s_numColumns = 19;
    static const int32_t s_rowSize = 76;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ float m_missileCastOffset[3];
    /* 0010 */ float m_missileImpactOffset[3];
    /* 001C */ int32_t m_animEventSoundID;
    /* 0020 */ uint32_t m_flags;
    /* 0024 */ int32_t m_missileAttachment;
    /* 0028 */ int32_t m_missileDestinationAttachment;
    /* 002C */ int32_t m_missileCastPositionerID;
    /* 0030 */ int32_t m_missileImpactPositionerID;
    /* 0034 */ int32_t m_hostileSpellVisualID;
    /* 0038 */ int32_t m_casterSpellVisualID;
    /* 003C */ int32_t m_spellVisualMissileSetID;
    /* 0040 */ int32_t m_damageNumberDelay;
    /* 0044 */ int32_t m_lowViolenceSpellVisualID;
    /* 0048 */ int32_t m_raidSpellVisualMissileSetID;

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

class RetailSpellVisualEventRec {
    public:
    static const int32_t s_numColumns = 12;
    static const int32_t s_rowSize = 48;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ int32_t m_spellVisualID;
    /* 0008 */ int32_t m_startEvent;
    /* 000C */ int32_t m_endEvent;
    /* 0010 */ int32_t m_startMinOffsetMs;
    /* 0014 */ int32_t m_startMaxOffsetMs;
    /* 0018 */ int32_t m_endMinOffsetMs;
    /* 001C */ int32_t m_endMaxOffsetMs;
    /* 0020 */ int32_t m_targetType;
    /* 0024 */ int32_t m_spellVisualKitID;
    /* 0028 */ int32_t m_startEmpowerStage;
    /* 002C */ int32_t m_endEmpowerStage;

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

class RetailSpellVisualKitRec {
    public:
    static const int32_t s_numColumns = 7;
    static const int32_t s_rowSize = 28;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ int32_t m_clutterLevel;
    /* 0008 */ int32_t m_fallbackSpellVisualKitID;
    /* 000C */ int32_t m_delayMin;
    /* 0010 */ int32_t m_delayMax;
    /* 0014 */ uint32_t m_flags0;
    /* 0018 */ uint32_t m_flags1;

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

class RetailSpellVisualKitEffectRec {
    public:
    static const int32_t s_numColumns = 4;
    static const int32_t s_rowSize = 16;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ int32_t m_parentSpellVisualKitID;
    /* 0008 */ int32_t m_effectType;
    /* 000C */ int32_t m_effect;

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

class RetailSpellVisualKitModelAttachRec {
    public:
    static const int32_t s_numColumns = 26;
    static const int32_t s_rowSize = 104;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ int32_t m_parentSpellVisualKitID;
    /* 0008 */ float m_offset[3];
    /* 0014 */ float m_offsetVariation[3];
    /* 0020 */ int32_t m_spellVisualEffectNameID;
    /* 0024 */ int32_t m_attachmentID;
    /* 0028 */ int32_t m_positionerID;
    /* 002C */ float m_yaw;
    /* 0030 */ float m_pitch;
    /* 0034 */ float m_roll;
    /* 0038 */ float m_yawVariation;
    /* 003C */ float m_pitchVariation;
    /* 0040 */ float m_rollVariation;
    /* 0044 */ float m_scale;
    /* 0048 */ float m_scaleVariation;
    /* 004C */ int32_t m_startAnimID;
    /* 0050 */ int32_t m_animID;
    /* 0054 */ int32_t m_endAnimID;
    /* 0058 */ int32_t m_animKitID;
    /* 005C */ uint32_t m_flags;
    /* 0060 */ float m_startDelay;
    /* 0064 */ float m_startDelayVariation;

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

class RetailSpellVisualAnimRec {
    public:
    static const int32_t s_numColumns = 4;
    static const int32_t s_rowSize = 16;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ int32_t m_initialAnimID;
    /* 0008 */ int32_t m_loopAnimID;
    /* 000C */ int32_t m_animKitID;

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

class RetailSpellVisualMissileRec {
    public:
    static const int32_t s_numColumns = 21;
    static const int32_t s_rowSize = 84;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ int32_t m_spellVisualMissileSetID;
    /* 0008 */ float m_castOffset[3];
    /* 0014 */ float m_impactOffset[3];
    /* 0020 */ int32_t m_spellVisualEffectNameID;
    /* 0024 */ int32_t m_soundKitID;
    /* 0028 */ int32_t m_attachment;
    /* 002C */ int32_t m_destinationAttachment;
    /* 0030 */ int32_t m_castPositionerID;
    /* 0034 */ int32_t m_impactPositionerID;
    /* 0038 */ int32_t m_followGroundHeight;
    /* 003C */ int32_t m_followGroundDropSpeed;
    /* 0040 */ int32_t m_followGroundApproach;
    /* 0044 */ uint32_t m_flags;
    /* 0048 */ int32_t m_missileMotionID;
    /* 004C */ int32_t m_animKitID;
    /* 0050 */ int32_t m_decayTimeAfterImpact;

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

// Retail AnimKit tables, field for field with 12.1.7, see HoT/Animation/AnimKit.h.
class RetailAnimKitRec {
    public:
    static const int32_t s_numColumns = 4;
    static const int32_t s_rowSize = 16;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ uint32_t m_oneShotDuration;
    /* 0008 */ int32_t m_oneShotStopAnimKitID;
    /* 000C */ int32_t m_lowDefAnimKitID;

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

class RetailAnimKitSegmentRec {
    public:
    static const int32_t s_numColumns = 20;
    static const int32_t s_rowSize = 80;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ int32_t m_parentAnimKitID;
    /* 0008 */ int32_t m_orderIndex;
    /* 000C */ int32_t m_animID;
    /* 0010 */ uint32_t m_animStartTime;
    /* 0014 */ int32_t m_animKitConfigID;
    /* 0018 */ int32_t m_startCondition;
    /* 001C */ int32_t m_startConditionParam;
    /* 0020 */ uint32_t m_startConditionDelay;
    /* 0024 */ int32_t m_endCondition;
    /* 0028 */ uint32_t m_endConditionParam;
    /* 002C */ uint32_t m_endConditionDelay;
    /* 0030 */ float m_speed;
    /* 0034 */ uint32_t m_segmentFlags;
    /* 0038 */ int32_t m_forcedVariation;
    /* 003C */ uint32_t m_overrideConfigFlags;
    /* 0040 */ int32_t m_loopToSegmentIndex;
    /* 0044 */ int32_t m_blendInTimeMs;
    /* 0048 */ int32_t m_blendOutTimeMs;
    /* 004C */ float m_field18;

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

class RetailAnimKitConfigRec {
    public:
    static const int32_t s_numColumns = 2;
    static const int32_t s_rowSize = 8;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ uint32_t m_configFlags;

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

class RetailAnimKitConfigBoneSetRec {
    public:
    static const int32_t s_numColumns = 4;
    static const int32_t s_rowSize = 16;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ int32_t m_animKitBoneSetID;
    /* 0008 */ int32_t m_animKitPriorityID;
    /* 000C */ int32_t m_parentAnimKitConfigID;

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

class RetailAnimKitBoneSetRec {
    public:
    static const int32_t s_numColumns = 6;
    static const int32_t s_rowSize = 24;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ const char* m_name;
    int32_t m_boneDataID;
    int32_t m_parentAnimKitBoneSetID;
    int32_t m_altAnimKitBoneSetID;
    int32_t m_altBoneDataID;

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

class RetailAnimKitBoneSetAliasRec {
    public:
    static const int32_t s_numColumns = 3;
    static const int32_t s_rowSize = 12;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ int32_t m_boneDataID;
    /* 0008 */ int32_t m_animKitBoneSetID;

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

class RetailAnimKitPriorityRec {
    public:
    static const int32_t s_numColumns = 2;
    static const int32_t s_rowSize = 8;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ int32_t m_priority;

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

// Retail curves, see HoT/DB/ParameterCurve.h.
class RetailGlobalCurveRec {
    public:
    static const int32_t s_numColumns = 4;
    static const int32_t s_rowSize = 16;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ int32_t m_curveID;
    /* 0008 */ int32_t m_type;
    /* 000C */ int32_t m_subtype;

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

class RetailCurveRec {
    public:
    static const int32_t s_numColumns = 3;
    static const int32_t s_rowSize = 12;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ int32_t m_type;
    /* 0008 */ uint32_t m_flags;

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

class RetailCurvePointRec {
    public:
    static const int32_t s_numColumns = 7;
    static const int32_t s_rowSize = 28;
    static const bool s_generatedID = false;

    /* 0000 */ int32_t m_id;
    /* 0004 */ float m_pos[2];
    /* 000C */ float m_posPreSquish[2];
    /* 0014 */ int32_t m_curveID;
    /* 0018 */ int32_t m_orderIndex;

    static const char* GetFilename();
    bool Read(SFileImpl* file, const char* stringBuffer);
};

extern WowClientDB<SpellClassMaskExtensionRec> g_spellClassMaskExtensionDB;
extern WowClientDB<SpellCustomAttrRec> g_spellCustomAttrDB;
extern WowClientDB<HDCharacterManifestRec> g_hdCharacterManifestDB;
extern WowClientDB<HDNpcDisplayRec> g_hdNpcDisplayDB;
extern WowClientDB<HDDisplaySwapRec> g_hdDisplaySwapDB;
extern WowClientDB<HDHelmHideRec> g_hdHelmHideDB;
extern WowClientDB<TransmogrificationCameraRec> g_transmogrificationCameraDB;
extern WowClientDB<HandItemMirrorRec> g_handItemMirrorDB;
extern WowClientDB<RetailSpellXSpellVisualRec> g_retailSpellXSpellVisualDB;
extern WowClientDB<RetailSpellVisualRec> g_retailSpellVisualDB;
extern WowClientDB<RetailSpellVisualEventRec> g_retailSpellVisualEventDB;
extern WowClientDB<RetailSpellVisualKitRec> g_retailSpellVisualKitDB;
extern WowClientDB<RetailSpellVisualKitEffectRec> g_retailSpellVisualKitEffectDB;
extern WowClientDB<RetailSpellVisualKitModelAttachRec> g_retailSpellVisualKitModelAttachDB;
extern WowClientDB<RetailSpellVisualAnimRec> g_retailSpellVisualAnimDB;
extern WowClientDB<RetailSpellVisualMissileRec> g_retailSpellVisualMissileDB;
extern WowClientDB<RetailAnimKitRec> g_retailAnimKitDB;
extern WowClientDB<RetailAnimKitSegmentRec> g_retailAnimKitSegmentDB;
extern WowClientDB<RetailAnimKitConfigRec> g_retailAnimKitConfigDB;
extern WowClientDB<RetailAnimKitConfigBoneSetRec> g_retailAnimKitConfigBoneSetDB;
extern WowClientDB<RetailAnimKitBoneSetRec> g_retailAnimKitBoneSetDB;
extern WowClientDB<RetailAnimKitBoneSetAliasRec> g_retailAnimKitBoneSetAliasDB;
extern WowClientDB<RetailAnimKitPriorityRec> g_retailAnimKitPriorityDB;
extern WowClientDB<RetailGlobalCurveRec> g_retailGlobalCurveDB;
extern WowClientDB<RetailCurveRec> g_retailCurveDB;
extern WowClientDB<RetailCurvePointRec> g_retailCurvePointDB;

void LoadCustomTables();

uint32_t GetSpellCustomAttributes(int32_t spellId);

}

#endif
