#include "HoT/DB/Custom.h"
#include "Engine/Source/BlizzardCore/SFile2-Core.h"
#include "HoT/Core/Log.h"
#include "HoT/DB/ClientDB.h"

namespace HoT::DB {

WowClientDB<SpellClassMaskExtensionRec> g_spellClassMaskExtensionDB;
WowClientDB<SpellCustomAttrRec> g_spellCustomAttrDB;
WowClientDB<HDCharacterManifestRec> g_hdCharacterManifestDB;
WowClientDB<HDNpcDisplayRec> g_hdNpcDisplayDB;
WowClientDB<HDDisplaySwapRec> g_hdDisplaySwapDB;
WowClientDB<HDHelmHideRec> g_hdHelmHideDB;
WowClientDB<TransmogrificationCameraRec> g_transmogrificationCameraDB;
WowClientDB<HandItemMirrorRec> g_handItemMirrorDB;
WowClientDB<RetailSpellXSpellVisualRec> g_retailSpellXSpellVisualDB;
WowClientDB<RetailSpellVisualRec> g_retailSpellVisualDB;
WowClientDB<RetailSpellVisualEventRec> g_retailSpellVisualEventDB;
WowClientDB<RetailSpellVisualKitRec> g_retailSpellVisualKitDB;
WowClientDB<RetailSpellVisualKitEffectRec> g_retailSpellVisualKitEffectDB;
WowClientDB<RetailSpellVisualKitModelAttachRec> g_retailSpellVisualKitModelAttachDB;
WowClientDB<RetailSpellVisualAnimRec> g_retailSpellVisualAnimDB;
WowClientDB<RetailAnimKitRec> g_retailAnimKitDB;
WowClientDB<RetailAnimKitSegmentRec> g_retailAnimKitSegmentDB;
WowClientDB<RetailAnimKitConfigRec> g_retailAnimKitConfigDB;
WowClientDB<RetailAnimKitConfigBoneSetRec> g_retailAnimKitConfigBoneSetDB;
WowClientDB<RetailAnimKitBoneSetRec> g_retailAnimKitBoneSetDB;
WowClientDB<RetailAnimKitBoneSetAliasRec> g_retailAnimKitBoneSetAliasDB;
WowClientDB<RetailAnimKitPriorityRec> g_retailAnimKitPriorityDB;
WowClientDB<RetailGlobalCurveRec> g_retailGlobalCurveDB;
WowClientDB<RetailCurveRec> g_retailCurveDB;
WowClientDB<RetailCurvePointRec> g_retailCurvePointDB;
WowClientDB<RetailSpellVisualMissileRec> g_retailSpellVisualMissileDB;

template <class T>
static bool ReadRow(SFileImpl* file, T* row) {
    return SFileReadFile(file, row, T::s_rowSize, nullptr, nullptr, 0) != 0;
}

const char* SpellClassMaskExtensionRec::GetFilename() {
    return "DBFilesClient\\SpellClassMaskExtension.dbc";
}

bool SpellClassMaskExtensionRec::Read(SFileImpl* file, const char* stringBuffer) {
    return ReadRow(file, this);
}

const char* SpellCustomAttrRec::GetFilename() {
    return "DBFilesClient\\SpellCustomAttr.dbc";
}

bool SpellCustomAttrRec::Read(SFileImpl* file, const char* stringBuffer) {
    return ReadRow(file, this);
}

template <class V>
static bool ReadValue(SFileImpl* file, V& value) {
    return SFileReadFile(file, &value, sizeof(value), nullptr, nullptr, 0) != 0;
}

static const char* StringAt(const char* stringBuffer, uint32_t offset) {
    return stringBuffer ? &stringBuffer[offset] : "";
}

const char* HDCharacterManifestRec::GetFilename() {
    return "DBFilesClient\\HDCharacterManifest.dbc";
}

bool HDCharacterManifestRec::Read(SFileImpl* file, const char* stringBuffer) {
    uint32_t pathOffset;

    bool ok = ReadValue(file, this->m_id)
        && ReadValue(file, this->m_race)
        && ReadValue(file, this->m_sex)
        && ReadValue(file, this->m_kind)
        && ReadValue(file, this->m_target)
        && ReadValue(file, this->m_value)
        && ReadValue(file, this->m_layerOrder)
        && ReadValue(file, this->m_rect)
        && ReadValue(file, this->m_blend)
        && ReadValue(file, pathOffset)
        && ReadValue(file, this->m_conds);

    if (!ok) {
        return false;
    }

    this->m_path = StringAt(stringBuffer, pathOffset);
    return true;
}

const char* HDNpcDisplayRec::GetFilename() {
    return "DBFilesClient\\HDNpcDisplay.dbc";
}

bool HDNpcDisplayRec::Read(SFileImpl* file, const char* stringBuffer) {
    uint32_t bakeOffset;

    bool ok = ReadValue(file, this->m_id)
        && ReadValue(file, this->m_flags)
        && ReadValue(file, this->m_race)
        && ReadValue(file, this->m_sex)
        && ReadValue(file, this->m_retailExtraID)
        && ReadValue(file, bakeOffset);

    if (!ok) {
        return false;
    }

    this->m_bakeTexture = StringAt(stringBuffer, bakeOffset);
    return true;
}

const char* HDDisplaySwapRec::GetFilename() {
    return "DBFilesClient\\HDDisplaySwap.dbc";
}

bool HDDisplaySwapRec::Read(SFileImpl* file, const char* stringBuffer) {
    return ReadRow(file, this);
}

const char* HDHelmHideRec::GetFilename() {
    return "DBFilesClient\\HDHelmHide.dbc";
}

bool HDHelmHideRec::Read(SFileImpl* file, const char* stringBuffer) {
    return ReadRow(file, this);
}

const char* TransmogrificationCameraRec::GetFilename() {
    return "DBFilesClient\\TransmogrificationCamera.dbc";
}

bool TransmogrificationCameraRec::Read(SFileImpl* file, const char* stringBuffer) {
    return ReadRow(file, this);
}

const char* HandItemMirrorRec::GetFilename() {
    return "DBFilesClient\\HandItemMirror.dbc";
}

bool HandItemMirrorRec::Read(SFileImpl* file, const char* stringBuffer) {
    uint32_t modelOffset;
    uint32_t counterpartOffset;

    bool ok = ReadValue(file, this->m_id)
        && ReadValue(file, modelOffset)
        && ReadValue(file, this->m_hand)
        && ReadValue(file, counterpartOffset);

    if (!ok) {
        return false;
    }

    this->m_modelName = StringAt(stringBuffer, modelOffset);
    this->m_counterpart = StringAt(stringBuffer, counterpartOffset);
    return true;
}

const char* RetailSpellXSpellVisualRec::GetFilename() {
    return "DBFilesClient\\RetailSpellXSpellVisual.dbc";
}

bool RetailSpellXSpellVisualRec::Read(SFileImpl* file, const char* stringBuffer) {
    return ReadRow(file, this);
}

const char* RetailSpellVisualRec::GetFilename() {
    return "DBFilesClient\\RetailSpellVisual.dbc";
}

bool RetailSpellVisualRec::Read(SFileImpl* file, const char* stringBuffer) {
    return ReadRow(file, this);
}

const char* RetailSpellVisualEventRec::GetFilename() {
    return "DBFilesClient\\RetailSpellVisualEvent.dbc";
}

bool RetailSpellVisualEventRec::Read(SFileImpl* file, const char* stringBuffer) {
    return ReadRow(file, this);
}

const char* RetailSpellVisualKitRec::GetFilename() {
    return "DBFilesClient\\RetailSpellVisualKit.dbc";
}

bool RetailSpellVisualKitRec::Read(SFileImpl* file, const char* stringBuffer) {
    return ReadRow(file, this);
}

const char* RetailSpellVisualKitEffectRec::GetFilename() {
    return "DBFilesClient\\RetailSpellVisualKitEffect.dbc";
}

bool RetailSpellVisualKitEffectRec::Read(SFileImpl* file, const char* stringBuffer) {
    return ReadRow(file, this);
}

const char* RetailSpellVisualKitModelAttachRec::GetFilename() {
    return "DBFilesClient\\RetailSpellVisualKitModelAttach.dbc";
}

bool RetailSpellVisualKitModelAttachRec::Read(SFileImpl* file, const char* stringBuffer) {
    return ReadRow(file, this);
}

const char* RetailSpellVisualAnimRec::GetFilename() {
    return "DBFilesClient\\RetailSpellVisualAnim.dbc";
}

bool RetailSpellVisualAnimRec::Read(SFileImpl* file, const char* stringBuffer) {
    return ReadRow(file, this);
}

const char* RetailSpellVisualMissileRec::GetFilename() {
    return "DBFilesClient\\RetailSpellVisualMissile.dbc";
}

bool RetailSpellVisualMissileRec::Read(SFileImpl* file, const char* stringBuffer) {
    return ReadRow(file, this);
}

const char* RetailAnimKitRec::GetFilename() {
    return "DBFilesClient\\RetailAnimKit.dbc";
}

bool RetailAnimKitRec::Read(SFileImpl* file, const char* stringBuffer) {
    return ReadRow(file, this);
}

const char* RetailAnimKitSegmentRec::GetFilename() {
    return "DBFilesClient\\RetailAnimKitSegment.dbc";
}

bool RetailAnimKitSegmentRec::Read(SFileImpl* file, const char* stringBuffer) {
    return ReadRow(file, this);
}

const char* RetailAnimKitConfigRec::GetFilename() {
    return "DBFilesClient\\RetailAnimKitConfig.dbc";
}

bool RetailAnimKitConfigRec::Read(SFileImpl* file, const char* stringBuffer) {
    return ReadRow(file, this);
}

const char* RetailAnimKitConfigBoneSetRec::GetFilename() {
    return "DBFilesClient\\RetailAnimKitConfigBoneSet.dbc";
}

bool RetailAnimKitConfigBoneSetRec::Read(SFileImpl* file, const char* stringBuffer) {
    return ReadRow(file, this);
}

const char* RetailAnimKitBoneSetRec::GetFilename() {
    return "DBFilesClient\\RetailAnimKitBoneSet.dbc";
}

bool RetailAnimKitBoneSetRec::Read(SFileImpl* file, const char* stringBuffer) {
    uint32_t nameOffset;

    bool ok = ReadValue(file, this->m_id)
        && ReadValue(file, nameOffset)
        && ReadValue(file, this->m_boneDataID)
        && ReadValue(file, this->m_parentAnimKitBoneSetID)
        && ReadValue(file, this->m_altAnimKitBoneSetID)
        && ReadValue(file, this->m_altBoneDataID);

    if (!ok) {
        return false;
    }

    this->m_name = StringAt(stringBuffer, nameOffset);
    return true;
}

const char* RetailAnimKitBoneSetAliasRec::GetFilename() {
    return "DBFilesClient\\RetailAnimKitBoneSetAlias.dbc";
}

bool RetailAnimKitBoneSetAliasRec::Read(SFileImpl* file, const char* stringBuffer) {
    return ReadRow(file, this);
}

const char* RetailAnimKitPriorityRec::GetFilename() {
    return "DBFilesClient\\RetailAnimKitPriority.dbc";
}

bool RetailAnimKitPriorityRec::Read(SFileImpl* file, const char* stringBuffer) {
    return ReadRow(file, this);
}

const char* RetailGlobalCurveRec::GetFilename() {
    return "DBFilesClient\\RetailGlobalCurve.dbc";
}

bool RetailGlobalCurveRec::Read(SFileImpl* file, const char* stringBuffer) {
    return ReadRow(file, this);
}

const char* RetailCurveRec::GetFilename() {
    return "DBFilesClient\\RetailCurve.dbc";
}

bool RetailCurveRec::Read(SFileImpl* file, const char* stringBuffer) {
    return ReadRow(file, this);
}

const char* RetailCurvePointRec::GetFilename() {
    return "DBFilesClient\\RetailCurvePoint.dbc";
}

bool RetailCurvePointRec::Read(SFileImpl* file, const char* stringBuffer) {
    return ReadRow(file, this);
}

static_assert(sizeof(SpellClassMaskExtensionRec) == SpellClassMaskExtensionRec::s_rowSize);
static_assert(sizeof(SpellCustomAttrRec) == SpellCustomAttrRec::s_rowSize);
static_assert(sizeof(HDDisplaySwapRec) == HDDisplaySwapRec::s_rowSize);
static_assert(sizeof(HDHelmHideRec) == HDHelmHideRec::s_rowSize);
static_assert(sizeof(TransmogrificationCameraRec) == TransmogrificationCameraRec::s_rowSize);
static_assert(sizeof(RetailSpellXSpellVisualRec) == RetailSpellXSpellVisualRec::s_rowSize);
static_assert(sizeof(RetailSpellVisualRec) == RetailSpellVisualRec::s_rowSize);
static_assert(sizeof(RetailSpellVisualEventRec) == RetailSpellVisualEventRec::s_rowSize);
static_assert(sizeof(RetailSpellVisualKitRec) == RetailSpellVisualKitRec::s_rowSize);
static_assert(sizeof(RetailSpellVisualKitEffectRec) == RetailSpellVisualKitEffectRec::s_rowSize);
static_assert(sizeof(RetailSpellVisualKitModelAttachRec) == RetailSpellVisualKitModelAttachRec::s_rowSize);
static_assert(sizeof(RetailSpellVisualAnimRec) == RetailSpellVisualAnimRec::s_rowSize);
static_assert(sizeof(RetailSpellVisualMissileRec) == RetailSpellVisualMissileRec::s_rowSize);
static_assert(sizeof(RetailAnimKitRec) == RetailAnimKitRec::s_rowSize);
static_assert(sizeof(RetailAnimKitSegmentRec) == RetailAnimKitSegmentRec::s_rowSize);
static_assert(sizeof(RetailAnimKitConfigRec) == RetailAnimKitConfigRec::s_rowSize);
static_assert(sizeof(RetailAnimKitConfigBoneSetRec) == RetailAnimKitConfigBoneSetRec::s_rowSize);
static_assert(sizeof(RetailAnimKitBoneSetAliasRec) == RetailAnimKitBoneSetAliasRec::s_rowSize);
static_assert(sizeof(RetailAnimKitPriorityRec) == RetailAnimKitPriorityRec::s_rowSize);
static_assert(sizeof(RetailGlobalCurveRec) == RetailGlobalCurveRec::s_rowSize);
static_assert(sizeof(RetailCurveRec) == RetailCurveRec::s_rowSize);
static_assert(sizeof(RetailCurvePointRec) == RetailCurvePointRec::s_rowSize);

template <class T>
static void LoadOptional(WowClientDB<T>& db) {
    if (TryLoad(db, __FILE__, __LINE__)) {
        LOG_INFO << T::GetFilename() << ": " << db.m_numRecords << " rows";
    }
}

void LoadCustomTables() {
    LoadOptional(g_spellClassMaskExtensionDB);
    LoadOptional(g_spellCustomAttrDB);
    LoadOptional(g_hdCharacterManifestDB);
    LoadOptional(g_hdNpcDisplayDB);
    LoadOptional(g_hdDisplaySwapDB);
    LoadOptional(g_hdHelmHideDB);
    LoadOptional(g_transmogrificationCameraDB);
    LoadOptional(g_handItemMirrorDB);
    LoadOptional(g_retailSpellXSpellVisualDB);
    LoadOptional(g_retailSpellVisualDB);
    LoadOptional(g_retailSpellVisualEventDB);
    LoadOptional(g_retailSpellVisualKitDB);
    LoadOptional(g_retailSpellVisualKitEffectDB);
    LoadOptional(g_retailSpellVisualKitModelAttachDB);
    LoadOptional(g_retailSpellVisualAnimDB);
    LoadOptional(g_retailSpellVisualMissileDB);
    LoadOptional(g_retailAnimKitDB);
    LoadOptional(g_retailAnimKitSegmentDB);
    LoadOptional(g_retailAnimKitConfigDB);
    LoadOptional(g_retailAnimKitConfigBoneSetDB);
    LoadOptional(g_retailAnimKitBoneSetDB);
    LoadOptional(g_retailAnimKitBoneSetAliasDB);
    LoadOptional(g_retailAnimKitPriorityDB);
    LoadOptional(g_retailGlobalCurveDB);
    LoadOptional(g_retailCurveDB);
    LoadOptional(g_retailCurvePointDB);
}

uint32_t GetSpellCustomAttributes(int32_t spellId) {
    SpellCustomAttrRec* rec = g_spellCustomAttrDB.m_loaded ? g_spellCustomAttrDB.GetRecord(spellId) : nullptr;
    return rec ? rec->m_attributes : 0;
}

}
