#include <cctype>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include "HoT/Character/HandItemDisplay.h"
#include "Engine/Source/BlizzardCore/SFile2-Core.h"
#include "Engine/Source/Storm/H/storm.h"
#include "HoT/DB/Custom.h"
#include "Engine/Source/Model2/M2Data.h"
#include "Engine/Source/Model2/M2Model.h"
#include "Engine/Source/Model2/M2Shared.h"
#include "WoW/Common/ComponentCore/Types.h"
#include "WoW/Source/DB/Rec/ItemDisplayInfoRec.h"
#include "WoW/Source/Object/ObjectClient/Unit_C.h"

namespace HoT::HandItemDisplay {

static const uint8_t FOUND_WEAPON = 1;
static const uint8_t FOUND_SHIELD = 2;
static const float DEFAULT_SHIELD_OFFSET[3] = { -0.015f, -0.104f, 0.132f };

static const char* const WEAPON_FOLDER = "Item\\ObjectComponents\\Weapon\\";
static const char* const SHIELD_FOLDER = "Item\\ObjectComponents\\Shield\\";

static std::string ModelFileName(const char* modelName) {
    std::string name(modelName);

    for (char& c : name) {
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    }

    size_t dot = name.rfind('.');

    if (dot != std::string::npos) {
        std::string extension = name.substr(dot);

        if (extension == ".mdx" || extension == ".mdl") {
            name.replace(dot, std::string::npos, ".m2");
        }
    }

    return name;
}

static uint8_t ProbeFolders(const std::string& fileName) {
    static std::unordered_map<std::string, uint8_t> s_found;

    auto it = s_found.find(fileName);

    if (it != s_found.end()) {
        return it->second;
    }

    uint8_t found = 0;

    if (SFile::FileExistsEx((std::string(WEAPON_FOLDER) + fileName).c_str(), 0)) {
        found |= FOUND_WEAPON;
    }

    if (SFile::FileExistsEx((std::string(SHIELD_FOLDER) + fileName).c_str(), 0)) {
        found |= FOUND_SHIELD;
    }

    // Misses are not cached so a patch that adds the file later is picked up.
    if (found) {
        s_found.emplace(fileName, found);
    }

    return found;
}

bool UsesShieldFolder(const ItemDisplayInfoRec* rec, bool preferShield) {
    if (!rec || !rec->m_modelName[0] || !*rec->m_modelName[0]) {
        return preferShield;
    }

    uint8_t found = ProbeFolders(ModelFileName(rec->m_modelName[0]));

    if (found == FOUND_WEAPON) {
        return false;
    }

    if (found == FOUND_SHIELD) {
        return true;
    }

    return preferShield;
}

bool IsShieldModel(const CGUnit_C* unit, uint32_t hand, const CGUnitVirtualItem* item) {
    if (hand == 2 || !item) {
        return false;
    }

    ItemDisplayInfoRec rec;
    const ItemDisplayInfoRec* found = unit->GetVirtualItemDisplayRec(static_cast<VIRTUAL_MONSTER_SLOT>(hand), rec) ? &rec : nullptr;

    return UsesShieldFolder(found, item->m_inventoryType == INVTYPE_SHIELD);
}

static bool AttachmentBindPosition(CM2Model* model, uint32_t attachment, C3Vector& out) {
    if (!model || !(model->m_fFlags & 1) || !model->m_shared || !model->m_shared->m_data) {
        return false;
    }

    const M2Data* data = model->m_shared->m_data;

    if (attachment >= data->m_attachmentIndicesById.m_count) {
        return false;
    }

    uint16_t index = data->m_attachmentIndicesById[attachment];

    if (index == 0xFFFF || index >= data->m_attachments.m_count) {
        return false;
    }

    out = data->m_attachments[index].m_position;

    return true;
}

static void MainHandShieldOffset(CM2Model* parent, float out[3]) {
    C3Vector shield;
    C3Vector hand;

    if (AttachmentBindPosition(parent, ATTACH_SHIELD, shield) && AttachmentBindPosition(parent, ATTACH_HANDL, hand)) {
        out[0] = shield.x - hand.x;
        out[1] = hand.y - shield.y;
        out[2] = shield.z - hand.z;
        return;
    }

    out[0] = DEFAULT_SHIELD_OFFSET[0];
    out[1] = DEFAULT_SHIELD_OFFSET[1];
    out[2] = DEFAULT_SHIELD_OFFSET[2];
}

void SetMainHandShieldTransform(CM2Model* child, CM2Model* parent, bool applied) {
    float mirror = applied ? -1.0f : 1.0f;
    C44Matrix& matrix = child->m_worldTransform;
    matrix = C44Matrix(1.0f, 0.0f, 0.0f, 0.0f, 0.0f, mirror, 0.0f, 0.0f, 0.0f, 0.0f, mirror, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f);

    if (!applied) {
        return;
    }

    float offset[3];
    MainHandShieldOffset(parent, offset);
    matrix.d0 = offset[0];
    matrix.d1 = offset[1];
    matrix.d2 = offset[2];
}

void MirrorMainHandShield(CM2Model* parent) {
    for (CM2Model* child = parent->m_attachList; child; child = child->m_attachNext) {
        if (child->m_attachmentId == static_cast<uint32_t>(ATTACH_HANDR)) {
            SetMainHandShieldTransform(child, parent, true);
            return;
        }
    }
}

static const char* const FIST_PREFIX = "hand_";
static const char* const LEFT_HAND_PREFIX = "hand_lh_";
static const char* const RIGHT_HAND_PREFIX = "hand_rh_";

static bool StartsWith(const std::string& text, const char* prefix) {
    return text.compare(0, strlen(prefix), prefix) == 0;
}

static std::string ModelStem(const char* modelName) {
    std::string name(modelName);
    size_t slash = name.find_last_of("\\/");

    if (slash != std::string::npos) {
        name.erase(0, slash + 1);
    }

    size_t dot = name.rfind('.');

    if (dot != std::string::npos) {
        name.erase(dot);
    }

    for (char& c : name) {
        c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
    }

    return name;
}

static const DB::HandItemMirrorRec* FindMirrorRec(const std::string& stem) {
    static std::unordered_map<std::string, const DB::HandItemMirrorRec*> s_rows;
    static const DB::HandItemMirrorRec* s_records = nullptr;
    static int32_t s_numRecords = -1;

    const WowClientDB<DB::HandItemMirrorRec>& db = DB::g_handItemMirrorDB;

    if (!db.m_loaded || !db.m_records) {
        return nullptr;
    }

    if (db.m_records != s_records || db.m_numRecords != s_numRecords) {
        s_rows.clear();

        for (int32_t i = 0; i < db.m_numRecords; i++) {
            const DB::HandItemMirrorRec& rec = db.m_records[i];

            if (rec.m_modelName && *rec.m_modelName) {
                s_rows.emplace(ModelStem(rec.m_modelName), &rec);
            }
        }

        s_records = db.m_records;
        s_numRecords = db.m_numRecords;
    }

    auto it = s_rows.find(stem);
    return it != s_rows.end() ? it->second : nullptr;
}

static bool WeaponModelExists(const std::string& stem) {
    static std::unordered_set<std::string> s_found;

    if (s_found.count(stem)) {
        return true;
    }

    if (!SFile::FileExistsEx((std::string(WEAPON_FOLDER) + stem + ".m2").c_str(), 0)) {
        return false;
    }

    s_found.insert(stem);
    return true;
}

static std::string TrimUnderscore(const std::string& text) {
    return !text.empty() && text.back() == '_' ? text.substr(0, text.size() - 1) : text;
}

// Finds the last "left" or "right" that ends the name or is followed by a "_" variant, such as left_a.
static bool FindHandWord(const std::string& stem, size_t& pos, size_t& length, bool& left) {
    bool found = false;

    for (const char* word : { "left", "right" }) {
        size_t wordLength = strlen(word);

        for (size_t at = stem.find(word); at != std::string::npos; at = stem.find(word, at + 1)) {
            size_t end = at + wordLength;

            if ((end == stem.size() || stem[end] == '_') && (!found || at > pos)) {
                found = true;
                pos = at;
                length = wordLength;
                left = word[0] == 'l';
            }
        }
    }

    return found;
}

static bool AnyWeaponModelExists(const std::string& a, const std::string& b) {
    return WeaponModelExists(a) || WeaponModelExists(b);
}

// A base name whose only partner is a right file is the left hand model, like Hand_1H_Naxxramas_D_01.
static bool BuiltForOffHandByName(const std::string& stem) {
    size_t pos;
    size_t length;
    bool left;

    if (FindHandWord(stem, pos, length, left)) {
        return left;
    }

    if (StartsWith(stem, LEFT_HAND_PREFIX) || StartsWith(stem, RIGHT_HAND_PREFIX)) {
        return StartsWith(stem, LEFT_HAND_PREFIX);
    }

    return !AnyWeaponModelExists(stem + "left", stem + "_left") && AnyWeaponModelExists(stem + "right", stem + "_right");
}

static uint32_t CounterpartStems(const std::string& stem, bool builtForOffHand, std::string out[2]) {
    size_t pos;
    size_t length;
    bool left;

    if (FindHandWord(stem, pos, length, left)) {
        out[0] = stem.substr(0, pos) + (left ? "right" : "left") + stem.substr(pos + length);

        if (left && pos + length == stem.size()) {
            out[1] = TrimUnderscore(stem.substr(0, pos));
            return 2;
        }

        return 1;
    }

    if (StartsWith(stem, LEFT_HAND_PREFIX)) {
        out[0] = RIGHT_HAND_PREFIX + stem.substr(strlen(LEFT_HAND_PREFIX));
        return 1;
    }

    if (StartsWith(stem, RIGHT_HAND_PREFIX)) {
        out[0] = LEFT_HAND_PREFIX + stem.substr(strlen(RIGHT_HAND_PREFIX));
        return 1;
    }

    const char* other = builtForOffHand ? "right" : "left";
    out[0] = stem + other;
    out[1] = stem + "_" + other;
    return 2;
}

const char* HandedModelName(const ItemDisplayInfoRec* rec, bool offHand, char* buffer, size_t size, bool& mirrored) {
    mirrored = false;
    const char* modelName = rec->m_modelName[0];

    if (!modelName || !*modelName) {
        return modelName;
    }

    std::string stem = ModelStem(modelName);
    const DB::HandItemMirrorRec* row = FindMirrorRec(stem);
    bool builtForOffHand;

    if (row) {
        if (row->m_hand >= DB::HAND_ITEM_MIRROR_EITHER) {
            return modelName;
        }

        builtForOffHand = row->m_hand == DB::HAND_ITEM_MIRROR_OFF_HAND;
    } else if (StartsWith(stem, FIST_PREFIX)) {
        builtForOffHand = BuiltForOffHandByName(stem);
    } else {
        return modelName;
    }

    if (builtForOffHand == offHand) {
        return modelName;
    }

    if (row && row->m_counterpart && *row->m_counterpart) {
        const char* counterpart = row->m_counterpart;

        for (const char* c = row->m_counterpart; *c; c++) {
            if (*c == '\\' || *c == '/') {
                counterpart = c + 1;
            }
        }

        SStrCopy(buffer, counterpart, size);
        return buffer;
    }

    std::string counterparts[2];
    uint32_t count = CounterpartStems(stem, builtForOffHand, counterparts);

    for (uint32_t i = 0; i < count; i++) {
        if (WeaponModelExists(counterparts[i])) {
            SStrCopy(buffer, (counterparts[i] + ".m2").c_str(), size);
            return buffer;
        }
    }

    mirrored = true;
    return modelName;
}

void MirrorHandItem(CM2Model* parent, uint32_t link) {
    for (CM2Model* child = parent->m_attachList; child; child = child->m_attachNext) {
        if (child->m_attachmentId == link) {
            child->m_worldTransform = C44Matrix(1.0f, 0.0f, 0.0f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f);
            return;
        }
    }
}

void CopyMirroredAttachment(CM2Model* copy, const CM2Model* source) {
    if (copy && source && source->m_attachParent && source->m_worldTransform.Determinant() < 0.0f) {
        copy->m_worldTransform = source->m_worldTransform;
    }
}

}
