#include "HoT/Models/ModernM2.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>
#include "Engine/Source/Base/SIMD.h"
#include "Engine/Source/Model2/M2Data.h"
#include "Engine/Source/Os/OsMemory.h"
#include "HoT/Core/Log.h"
#include "HoT/Core/Modules.h"
#include "HoT/Editor/Resources.h"
#include "HoT/Models/FileDataId.h"

namespace HoT::Models {

static constexpr uint32_t Tag(const char (&s)[5]) {
    return static_cast<uint32_t>(static_cast<uint8_t>(s[0])) | (static_cast<uint32_t>(static_cast<uint8_t>(s[1])) << 8) | (static_cast<uint32_t>(static_cast<uint8_t>(s[2])) << 16) | (static_cast<uint32_t>(static_cast<uint8_t>(s[3])) << 24);
}

static const uint32_t MAGIC_MD20 = 0x3032444D;
static const uint32_t MAGIC_MD21 = 0x3132444D;
static const uint32_t MAGIC_AFM2 = 0x324D4641;
static const uint32_t MAGIC_SKIN = 0x4E494B53;

static const uint32_t CLIENT_VERSION = 264;
static const uint32_t SOURCE_VERSION_MIN = 272;
static const uint32_t SOURCE_VERSION_MAX = 274;

static const uint32_t PARTICLE_STRIDE_SOURCE = 0x1EC;
static const uint32_t CAMERA_STRIDE_SOURCE = 0x74;
static const uint32_t MAX_BATCHES = 0x4000;

static const uint32_t SEQUENCE_KEYS_INLINE = 0x20;
static const uint32_t PARTICLE_FLAG_COMPRESSED_GRAVITY = 0x800000;
static const uint16_t MATERIAL_FLAG_MASK = 0x1F | 0x40 | 0x80;
static const uint16_t MODERN_BLEND_MAX = 7;

// Byte offsets inside the client particle, camera and track records.
static const uint32_t PARTICLE_FLAGS = 0x04;
static const uint32_t PARTICLE_TEXTURE_INDEX = 0x16;
static const uint32_t PARTICLE_LAYER_SCALE = 0x2C;
static const uint32_t PARTICLE_LAYER_SCROLL = 0x1DC;
static const uint32_t EXP2_RECORD_SIZE = 0x1C;
static const uint32_t EDGF_RECORD_SIZE = 0x18;
static const uint16_t BATCH_FLAGS2_EDGE_FADE_PARAMS = 0x08;
static const uint32_t PARTICLE_GRAVITY_TRACK = 0x84;
static const uint32_t PARTICLE_ZSOURCE_TRACK = 0xF0;
static const uint32_t TRACK_LOOP_INDEX = 0x02;
static const uint32_t TRACK_SEQUENCE_KEYS = 0x0C;
static const uint32_t CAMERA_TYPE = 0x00;
static const uint32_t CAMERA_FIELD_OF_VIEW = 0x04;
static const uint32_t CAMERA_FAR_CLIP = 0x08;
static const uint32_t CAMERA_NEAR_CLIP = 0x0C;

enum SkipMask : uint32_t {
    SKIP_LDV1 = 0x02,
    SKIP_SKID = 0x08,
    SKIP_PHYS_BONE = 0x10,
    SKIP_OTHER = 0x80,
};

static_assert(sizeof(M2Particle) == 0x1DC, "particle record");
static_assert(sizeof(M2Camera) == 0x64, "camera record");
static_assert(sizeof(M2SkinSectionFile) == 0x30, "skin section file record");
static_assert(sizeof(M2Batch) == 0x18, "batch record");

struct AnimFile {
    uint16_t m_id;
    uint16_t m_variation;
    uint32_t m_fileDataId;
};

struct EdgeFade {
    float m_params[3];
    uint8_t m_material;
};

class ModernModel {
    public:
    ~ModernModel();
    void* Alloc(const void* anchor, size_t size);

    std::string m_name;
    uint32_t m_version = 0;
    uint32_t m_skipMask = 0;
    bool m_extended = false;
    std::vector<uint32_t> m_textureIds;
    std::vector<uint32_t> m_skinIds;
    std::vector<AnimFile> m_animIds;
    std::vector<uint32_t> m_boneIds;
    uint32_t m_physFileId = 0;
    std::vector<uint8_t> m_physData;
    uint32_t m_skeletonFileId = 0;
    std::vector<uint16_t> m_sourceSequenceIds;
    std::vector<void*> m_allocations;
    std::string m_path;
    std::vector<uint8_t> m_exp2;
    std::vector<uint8_t> m_txac;
    std::vector<uint16_t> m_particleGeosets;
    std::vector<uint32_t> m_geometryParticleIds;
    std::vector<uint32_t> m_recursiveParticleIds;
    std::vector<EdgeFade> m_edgeFades;
    std::vector<ModernParticle> m_particles;
    std::vector<ModernRibbon> m_ribbons;
};

// M2Array offsets are self-relative 32-bit values, so anything a header array points at must sit near the model.
static void* AllocNear(const void* anchor, size_t size) {
    return OsAllocNear(anchor, size);
}

static void FreeNear(void* ptr) {
    OsFreeNear(ptr);
}

ModernModel::~ModernModel() {
    for (void* ptr : this->m_allocations) {
        FreeNear(ptr);
    }
}

void* ModernModel::Alloc(const void* anchor, size_t size) {
    void* ptr = AllocNear(anchor, size ? size : 1);

    if (ptr) {
        this->m_allocations.push_back(ptr);
    } else {
        LOG_WARN << "modern-assets: '" << this->m_name << "' near allocation of " << size << " bytes failed";
    }

    return ptr;
}

static uint32_t Read32(const void* p) {
    uint32_t value;
    memcpy(&value, p, sizeof(value));
    return value;
}

static uint16_t Read16(const void* p) {
    uint16_t value;
    memcpy(&value, p, sizeof(value));
    return value;
}

static void Write32(void* p, uint32_t value) {
    memcpy(p, &value, sizeof(value));
}

static void Write16(void* p, uint16_t value) {
    memcpy(p, &value, sizeof(value));
}

// count records of stride bytes at offset lie inside size bytes, computed so a hostile count cannot wrap.
static bool Fits(uint32_t size, uint32_t offset, uint32_t count, uint32_t stride) {
    if (!count) {
        return true;
    }

    return offset <= size && static_cast<uint64_t>(count) * stride <= static_cast<uint64_t>(size) - offset;
}

static bool StartsWithPath(const char* path, const char* prefix) {
    for (; *prefix; path++, prefix++) {
        char a = *path == '/' ? '\\' : static_cast<char>(tolower(static_cast<unsigned char>(*path)));

        if (a != *prefix) {
            return false;
        }
    }

    return true;
}

// Character and item component skins spell a section's index start as (level << 16) | indexStart, every other source keeps level as a LOD marker.
static bool UsesExtendedIndexStart(const char* name) {
    return StartsWithPath(name, "character\\") || StartsWithPath(name, "characterhd\\") || StartsWithPath(name, "item\\objectcomponents\\");
}

bool IsModernContainer(const void* data, uint32_t size) {
    return data && size >= 8 && Read32(data) == MAGIC_MD21;
}

struct Scan {
    uint32_t m_bodyOffset = 0;
    uint32_t m_bodySize = 0;
};

static bool ScanContainer(const uint8_t* buf, uint32_t size, Scan& scan, ModernModel& model) {
    uint32_t offset = 0;

    while (offset + 8 <= size) {
        uint32_t tag = Read32(buf + offset);
        uint32_t chunkSize = Read32(buf + offset + 4);

        if (chunkSize > size - offset - 8) {
            break;
        }

        const uint8_t* payload = buf + offset + 8;

        switch (tag) {
            case Tag("MD21"):
                scan.m_bodyOffset = offset + 8;
                scan.m_bodySize = chunkSize;
                break;
            case Tag("TXID"):
                for (uint32_t i = 0; i < chunkSize / 4; i++) {
                    model.m_textureIds.push_back(Read32(payload + i * 4));
                }

                break;
            case Tag("SFID"):
                for (uint32_t i = 0; i < chunkSize / 4; i++) {
                    model.m_skinIds.push_back(Read32(payload + i * 4));
                }

                break;
            case Tag("AFID"):
                for (uint32_t i = 0; i < chunkSize / 8; i++) {
                    AnimFile anim;
                    anim.m_id = Read16(payload + i * 8);
                    anim.m_variation = Read16(payload + i * 8 + 2);
                    anim.m_fileDataId = Read32(payload + i * 8 + 4);
                    model.m_animIds.push_back(anim);
                }

                break;
            case Tag("BFID"):
                for (uint32_t i = 0; i < chunkSize / 4; i++) {
                    model.m_boneIds.push_back(Read32(payload + i * 4));
                }

                model.m_skipMask |= SKIP_PHYS_BONE;
                break;
            case Tag("PFID"):
                if (chunkSize >= 4) {
                    model.m_physFileId = Read32(payload);
                }

                model.m_skipMask |= SKIP_PHYS_BONE;
                break;
            case Tag("PFDC"):
                model.m_physData.assign(payload, payload + chunkSize);
                model.m_skipMask |= SKIP_PHYS_BONE;
                break;
            case Tag("SKID"):
                if (chunkSize >= 4) {
                    model.m_skeletonFileId = Read32(payload);
                }

                model.m_skipMask |= SKIP_SKID;
                break;
            case Tag("TXAC"):
                model.m_txac.assign(payload, payload + chunkSize);
                break;
            case Tag("LDV1"):
                model.m_skipMask |= SKIP_LDV1;
                break;
            case Tag("EXP2"):
                model.m_exp2.assign(payload, payload + chunkSize);
                break;
            case Tag("GPID"):
                for (uint32_t i = 0; i < chunkSize / 4; i++) {
                    model.m_geometryParticleIds.push_back(Read32(payload + i * 4));
                }

                break;
            case Tag("RPID"):
                for (uint32_t i = 0; i < chunkSize / 4; i++) {
                    model.m_recursiveParticleIds.push_back(Read32(payload + i * 4));
                }

                break;
            case Tag("EDGF"):
                for (uint32_t i = 0; i < chunkSize / EDGF_RECORD_SIZE; i++) {
                    EdgeFade fade;
                    memcpy(fade.m_params, payload + i * EDGF_RECORD_SIZE, sizeof(fade.m_params));
                    fade.m_material = payload[i * EDGF_RECORD_SIZE + 0x0E];

                    if (std::isfinite(fade.m_params[0]) && std::isfinite(fade.m_params[1]) && std::isfinite(fade.m_params[2])) {
                        model.m_edgeFades.push_back(fade);
                    }
                }

                break;
            case Tag("PGD1"):
                if (chunkSize >= 8) {
                    uint32_t count = Read32(payload);
                    uint32_t arrayOffset = Read32(payload + 4);

                    if (Fits(chunkSize, arrayOffset, count, sizeof(uint16_t))) {
                        model.m_particleGeosets.resize(count);

                        for (uint32_t i = 0; i < count; i++) {
                            model.m_particleGeosets[i] = Read16(payload + arrayOffset + i * 2);
                        }
                    }
                }

                break;
            default:
                model.m_skipMask |= SKIP_OTHER;
                break;
        }

        offset += 8 + chunkSize;
    }

    return scan.m_bodyOffset && scan.m_bodySize >= sizeof(M2Data) && scan.m_bodySize <= size - scan.m_bodyOffset;
}

static int32_t SequenceIndexById(const M2Sequence* sequences, uint32_t count, uint16_t id) {
    for (uint32_t i = 0; i < count; i++) {
        if (sequences[i].m_id == id) {
            return static_cast<int32_t>(i);
        }
    }

    return -1;
}

static void PatchSequenceLookup(uint16_t* lookup, uint32_t lookupCount, uint16_t oldPos, uint16_t newId, uint16_t newPos) {
    if (!lookup) {
        return;
    }

    if (newId < lookupCount && lookup[newId] == oldPos) {
        lookup[newId] = newPos;
        return;
    }

    for (uint32_t i = 0; i < lookupCount; i++) {
        if (lookup[i] == oldPos) {
            lookup[i] = newPos;
            break;
        }
    }
}

// Splits the u16 in and out blend times back to the client's one value and remaps the source ids the client has no slot for.
static void FixSequences(uint8_t* base, uint32_t size, M2Data* header, ModernModel& model) {
    uint32_t count = header->m_sequences.m_count;

    if (!count || !Fits(size, header->m_sequences.m_offset, count, sizeof(M2Sequence))) {
        return;
    }

    M2Sequence* sequences = reinterpret_cast<M2Sequence*>(base + header->m_sequences.m_offset);
    uint16_t* lookup = nullptr;
    uint32_t lookupCount = header->m_sequenceIdxHashById.m_count;

    if (lookupCount && Fits(size, header->m_sequenceIdxHashById.m_offset, lookupCount, sizeof(uint16_t))) {
        lookup = reinterpret_cast<uint16_t*>(base + header->m_sequenceIdxHashById.m_offset);
    }

    model.m_sourceSequenceIds.resize(count);

    for (uint32_t i = 0; i < count; i++) {
        uint16_t id = sequences[i].m_id;
        uint16_t anim = id;
        model.m_sourceSequenceIds[i] = id;

        // HoT: the mount flight ids 548 to 562 keep their own id since the client plays them natively now.
        switch (id) {
            case 564:
                anim = 37;
                break;
            case 572:
                anim = 39;
                break;
            case 574:
                anim = 187;
                break;
            default:
                break;
        }

        if (anim != id) {
            int32_t oldPos = SequenceIndexById(sequences, count, anim);
            PatchSequenceLookup(lookup, lookupCount, static_cast<uint16_t>(oldPos), anim, static_cast<uint16_t>(i));
            sequences[i].m_id = anim;
        }

        sequences[i].m_blendTime &= 0xFFFF;
    }
}

static bool TrackHasKeys(uint8_t* base, uint32_t size, const M2TrackBase& track, uint32_t index) {
    uint32_t count = track.m_sequenceTimes.m_count;
    uint32_t offset = track.m_sequenceTimes.m_offset;

    if (index >= count || !Fits(size, offset, count, sizeof(M2Array<uint32_t>))) {
        return false;
    }

    return Read32(base + offset + index * sizeof(M2Array<uint32_t>)) != 0;
}

static_assert(sizeof(M2CompBone) == 88, "M2CompBone must keep its file layout");

// HoT: the undead male _hd model lists 35 in-file sequences (MountWide, MountMedium, ChannelCastOmniUp and more) with no
// keys on any bone, so playing one drew the bind pose. Renaming them out of the id hash lets the AnimationData fallback
// pick a sequence that is really there. Character models only, a doodad or spell model may be keyless on purpose.
static void DropKeylessSequences(uint8_t* base, uint32_t size, M2Data* header) {
    const uint16_t standId = 0;
    const uint16_t droppedId = 0xFFFE;
    uint32_t count = header->m_sequences.m_count;
    uint32_t bones = header->m_bones.m_count;

    if (!count || !bones || !Fits(size, header->m_sequences.m_offset, count, sizeof(M2Sequence)) || !Fits(size, header->m_bones.m_offset, bones, sizeof(M2CompBone))) {
        return;
    }

    M2Sequence* sequences = reinterpret_cast<M2Sequence*>(base + header->m_sequences.m_offset);
    const M2CompBone* boneList = reinterpret_cast<const M2CompBone*>(base + header->m_bones.m_offset);

    for (uint32_t i = 1; i < count; i++) {
        M2Sequence& sequence = sequences[i];

        if (sequence.m_id == standId || (sequence.m_flags & M2Sequence::ALIAS) || !(sequence.m_flags & M2Sequence::LOADED)) {
            continue;
        }

        bool keyed = false;

        for (uint32_t b = 0; b < bones && !keyed; b++) {
            const M2CompBone& bone = boneList[b];
            keyed = TrackHasKeys(base, size, bone.m_rotationTrack, i) || TrackHasKeys(base, size, bone.m_translationTrack, i) || TrackHasKeys(base, size, bone.m_scaleTrack, i);
        }

        if (!keyed) {
            sequence.m_id = droppedId;
        }
    }
}

// HoT: blend mode 7 is kept for the new Gx blend state and the shadow flags 0x40 and 0x80 survive the mask.
static void FixMaterials(uint8_t* base, uint32_t size, M2Data* header) {
    uint32_t count = header->m_materials.m_count;

    if (!count || !Fits(size, header->m_materials.m_offset, count, sizeof(M2Material))) {
        return;
    }

    M2Material* materials = reinterpret_cast<M2Material*>(base + header->m_materials.m_offset);

    for (uint32_t i = 0; i < count; i++) {
        if (materials[i].m_blendMode > MODERN_BLEND_MAX) {
            materials[i].m_blendMode = M2BLEND_ADD;
            materials[i].m_flags |= 5;
        }

        materials[i].m_flags &= MATERIAL_FLAG_MASK;
    }
}

// Packed gravity keys {int8 x, int8 y, int16 magnitude} become the plain downward scalar the client reads.
static bool ExpandGravityKeys(uint8_t* base, uint32_t size, const M2Data* header, uint8_t* record, uint32_t flags) {
    uint8_t* track = record + PARTICLE_GRAVITY_TRACK;
    int16_t loop = static_cast<int16_t>(Read16(track + TRACK_LOOP_INDEX));
    uint32_t slots = Read32(track + TRACK_SEQUENCE_KEYS);
    uint32_t offset = Read32(track + TRACK_SEQUENCE_KEYS + 4);

    if (slots && offset) {
        if (!Fits(size, offset, slots, sizeof(M2Array<float>))) {
            return false;
        }

        const M2Sequence* sequences = nullptr;

        if (loop == -1 && header->m_sequences.m_count && Fits(size, header->m_sequences.m_offset, header->m_sequences.m_count, sizeof(M2Sequence))) {
            sequences = reinterpret_cast<const M2Sequence*>(base + header->m_sequences.m_offset);
        }

        for (uint32_t s = 0; s < slots; s++) {
            if (sequences && s < header->m_sequences.m_count && !(sequences[s].m_flags & SEQUENCE_KEYS_INLINE)) {
                continue;
            }

            const uint8_t* slot = base + offset + s * sizeof(M2Array<float>);
            uint32_t keyCount = Read32(slot);
            uint32_t keyOffset = Read32(slot + 4);

            if (!keyCount || !keyOffset) {
                continue;
            }

            if (!Fits(size, keyOffset, keyCount, 4)) {
                return false;
            }

            for (uint32_t k = 0; k < keyCount; k++) {
                uint8_t* key = base + keyOffset + k * 4;
                float dx = static_cast<int8_t>(key[0]) * (1.0f / 128.0f);
                float dy = static_cast<int8_t>(key[1]) * (1.0f / 128.0f);
                int16_t packed = static_cast<int16_t>(Read16(key + 2));
                float planar = dx * dx + dy * dy;
                float z = sqrtf(planar < 1.0f ? 1.0f - planar : 0.0f);
                float magnitude = packed * 0.04238648f;

                if (magnitude < 0.0f) {
                    z = -z;
                    magnitude = -magnitude;
                }

                float scalar = -(z * magnitude);
                memcpy(key, &scalar, sizeof(scalar));
            }
        }
    }

    Write32(record + PARTICLE_FLAGS, flags & ~PARTICLE_FLAG_COMPRESSED_GRAVITY);
    return true;
}

// HoT: version 274 emitters (the compressed gravity ones) store 255 as "no z source", the client reads it as a point 255 yards up and fires every particle down local -Z.
static bool ClearZsourceSentinel(uint8_t* base, uint32_t size, uint8_t* record) {
    uint8_t* track = record + PARTICLE_ZSOURCE_TRACK;
    uint32_t slots = Read32(track + TRACK_SEQUENCE_KEYS);
    uint32_t offset = Read32(track + TRACK_SEQUENCE_KEYS + 4);

    if (!slots || !offset) {
        return true;
    }

    if (!Fits(size, offset, slots, sizeof(M2Array<float>))) {
        return false;
    }

    for (uint32_t s = 0; s < slots; s++) {
        const uint8_t* slot = base + offset + s * sizeof(M2Array<float>);
        uint32_t keyCount = Read32(slot);
        uint32_t keyOffset = Read32(slot + 4);

        if (!keyCount || !keyOffset || !Fits(size, keyOffset, keyCount, sizeof(float))) {
            continue;
        }

        for (uint32_t k = 0; k < keyCount; k++) {
            uint8_t* key = base + keyOffset + k * sizeof(float);
            float value;
            memcpy(&value, key, sizeof(value));

            if (value == 255.0f) {
                value = 0.0f;
                memcpy(key, &value, sizeof(value));
            }
        }
    }

    return true;
}

// The source emitter is the client emitter with the multi-texture scroll fields appended.
static bool NormalizeParticle(uint8_t* base, uint32_t size, const M2Data* header, const uint8_t* src, uint8_t* dst) {
    memmove(dst, src, sizeof(M2Particle));

    uint32_t flags = Read32(dst + PARTICLE_FLAGS);
    uint16_t texture = Read16(dst + PARTICLE_TEXTURE_INDEX);

    // Only the first of the three packed layer ids has a home in a single texture emitter.
    if (flags & MODERN_PARTICLE_MULTI_TEXTURE) {
        texture &= 0x1F;
    }

    if (header->m_textures.m_count && texture >= header->m_textures.m_count) {
        texture = 0;
    }

    Write16(dst + PARTICLE_TEXTURE_INDEX, texture);

    if ((flags & PARTICLE_FLAG_COMPRESSED_GRAVITY) && !ClearZsourceSentinel(base, size, dst)) {
        return false;
    }

    if ((flags & PARTICLE_FLAG_COMPRESSED_GRAVITY) && !ExpandGravityKeys(base, size, header, dst, flags)) {
        return false;
    }

    return true;
}

// Fixed point with a sign bit, 6 integer bits and 9 fraction bits.
static float DecodeFixed69(uint16_t value) {
    float magnitude = static_cast<float>(value & 0x7FFF) / 512.0f;
    return (value & 0x8000) ? -magnitude : magnitude;
}

// Unsigned fixed point with 3 integer bits and 5 fraction bits.
static float DecodeFixed35(uint8_t value) {
    return static_cast<float>(value) / 32.0f;
}

// EXP2 offsets count from the start of the chunk payload.
static void ReadExp2Track(const std::vector<uint8_t>& exp2, const uint8_t* track, ModernParticle& particle) {
    uint32_t timeCount = Read32(track);
    uint32_t timeOffset = Read32(track + 4);
    uint32_t valueCount = Read32(track + 8);
    uint32_t valueOffset = Read32(track + 12);
    uint32_t size = static_cast<uint32_t>(exp2.size());

    if (!timeCount || timeCount != valueCount || !Fits(size, timeOffset, timeCount, 2) || !Fits(size, valueOffset, valueCount, 2)) {
        return;
    }

    for (uint32_t i = 0; i < timeCount; i++) {
        particle.m_cutoffTimes.push_back(static_cast<int16_t>(Read16(exp2.data() + timeOffset + i * 2)) / 32767.0f);
        particle.m_cutoffValues.push_back(static_cast<int16_t>(Read16(exp2.data() + valueOffset + i * 2)) / 32767.0f);
    }
}

// Runs on the source records before NormalizeParticle drops the layer ids and the scroll fields.
static void CaptureParticles(const uint8_t* buf, uint32_t size, const M2Data* header, ModernModel& model) {
    uint32_t count = header->m_particles.m_count;

    if (!count || !Fits(size, header->m_particles.m_offset, count, PARTICLE_STRIDE_SOURCE)) {
        return;
    }

    uint32_t exp2Count = 0;
    uint32_t exp2Offset = 0;

    if (model.m_exp2.size() >= 8) {
        exp2Count = Read32(model.m_exp2.data());
        exp2Offset = Read32(model.m_exp2.data() + 4);

        if (!Fits(static_cast<uint32_t>(model.m_exp2.size()), exp2Offset, exp2Count, EXP2_RECORD_SIZE)) {
            exp2Count = 0;
        }
    }

    uint32_t textureCount = header->m_textures.m_count;
    model.m_particles.resize(count);

    // TXAC holds two bytes per material and then two per particle, retail drops the chunk when the size is off.
    const uint8_t* txac = nullptr;

    if (model.m_txac.size() == 2ull * (header->m_materials.m_count + count)) {
        txac = model.m_txac.data() + 2ull * header->m_materials.m_count;
    }

    for (uint32_t i = 0; i < count; i++) {
        const uint8_t* record = buf + header->m_particles.m_offset + i * PARTICLE_STRIDE_SOURCE;
        ModernParticle& particle = model.m_particles[i];
        particle.m_flags = Read32(record + PARTICLE_FLAGS);

        // Refraction emitters read their one texture through the same three scrolled layer coordinates.
        if (particle.m_flags & (MODERN_PARTICLE_MULTI_TEXTURE | MODERN_PARTICLE_REFRACTION)) {
            uint16_t packed = Read16(record + PARTICLE_TEXTURE_INDEX);
            bool multi = (particle.m_flags & MODERN_PARTICLE_MULTI_TEXTURE) != 0;

            for (uint32_t layer = 0; layer < 2; layer++) {
                uint16_t texture = multi ? (packed >> (5 * (layer + 1))) & 0x1F : 0;
                particle.m_layerTextures[layer] = texture < textureCount ? texture : 0;
                particle.m_layerScale[layer] = DecodeFixed35(record[PARTICLE_LAYER_SCALE + layer]);
                particle.m_scrollMid[layer][0] = DecodeFixed69(Read16(record + PARTICLE_LAYER_SCROLL + layer * 4));
                particle.m_scrollMid[layer][1] = DecodeFixed69(Read16(record + PARTICLE_LAYER_SCROLL + layer * 4 + 2));
                particle.m_scrollRange[layer][0] = DecodeFixed69(Read16(record + PARTICLE_LAYER_SCROLL + 8 + layer * 4));
                particle.m_scrollRange[layer][1] = DecodeFixed69(Read16(record + PARTICLE_LAYER_SCROLL + 8 + layer * 4 + 2));
            }

            if (txac && (txac[i * 2] || txac[i * 2 + 1])) {
                particle.m_layerModes[0] = txac[i * 2];
                particle.m_layerModes[1] = txac[i * 2 + 1];
            }
        }

        if (i < exp2Count) {
            const uint8_t* exp2 = model.m_exp2.data() + exp2Offset + i * EXP2_RECORD_SIZE;
            memcpy(&particle.m_colorMult, exp2 + 4, sizeof(float));
            memcpy(&particle.m_alphaMult, exp2 + 8, sizeof(float));

            if (!std::isfinite(particle.m_colorMult) || !std::isfinite(particle.m_alphaMult)) {
                particle.m_colorMult = 1.0f;
                particle.m_alphaMult = 1.0f;
            }

            ReadExp2Track(model.m_exp2, exp2 + 12, particle);
        }
    }

    model.m_exp2.clear();
    model.m_exp2.shrink_to_fit();
    model.m_txac.clear();
    model.m_txac.shrink_to_fit();
}

// The source camera has no field of view float and an animated field of view track after the body.
static float FirstFovKey(const uint8_t* base, uint32_t size, const M2Data* header, const uint8_t* track) {
    const float defaultFov = 0.7853982f;
    int16_t loop = static_cast<int16_t>(Read16(track + 2));
    uint32_t slots = Read32(track + 0x0C);
    uint32_t offset = Read32(track + 0x10);

    if (!slots || !offset || !Fits(size, offset, slots, sizeof(M2Array<float>))) {
        return defaultFov;
    }

    if (loop == -1) {
        if (!header->m_sequences.m_count || !Fits(size, header->m_sequences.m_offset, 1, sizeof(M2Sequence))) {
            return defaultFov;
        }

        const M2Sequence* sequences = reinterpret_cast<const M2Sequence*>(base + header->m_sequences.m_offset);

        if (!(sequences[0].m_flags & SEQUENCE_KEYS_INLINE)) {
            return defaultFov;
        }
    }

    const uint8_t* slot = base + offset;
    uint32_t keyCount = Read32(slot);
    uint32_t keyOffset = Read32(slot + 4);

    if (!keyCount || !keyOffset || !Fits(size, keyOffset, keyCount, 0x0C)) {
        return defaultFov;
    }

    float fov;
    memcpy(&fov, base + keyOffset, sizeof(fov));
    return fov;
}

static bool NormalizeCamera(uint8_t* base, uint32_t size, const M2Data* header, const uint8_t* src, uint8_t* dst) {
    uint32_t type = Read32(src);
    uint32_t farClip = Read32(src + 0x04);
    uint32_t nearClip = Read32(src + 0x08);
    float fov = FirstFovKey(base, size, header, src + 0x60);

    memmove(dst + 0x10, src + 0x0C, 0x54);
    Write32(dst + CAMERA_TYPE, type);
    memcpy(dst + CAMERA_FIELD_OF_VIEW, &fov, sizeof(fov));
    Write32(dst + CAMERA_FAR_CLIP, farClip);
    Write32(dst + CAMERA_NEAR_CLIP, nearClip);
    return true;
}

// Every widened record shrinks, so the rewrite runs front to back in place.
template <class T>
static bool NormalizeArray(uint8_t* base, uint32_t size, const M2Data* header, M2Array<T>& array, uint32_t sourceStride, bool (*rewrite)(uint8_t*, uint32_t, const M2Data*, const uint8_t*, uint8_t*)) {
    if (!array.m_count) {
        return true;
    }

    if (!Fits(size, array.m_offset, array.m_count, sourceStride)) {
        return false;
    }

    const uint8_t* src = base + array.m_offset;
    uint8_t* dst = base + array.m_offset;

    for (uint32_t i = 0; i < array.m_count; i++) {
        if (!rewrite(base, size, header, src, dst)) {
            return false;
        }

        src += sourceStride;
        dst += sizeof(T);
    }

    return true;
}

ModernModel* PrepareModel(M2Data* data, uint32_t& size, const char* fileName) {
    uint8_t* buf = reinterpret_cast<uint8_t*>(data);
    ModernModel* model = new ModernModel();
    model->m_name = fileName ? fileName : "";
    // An editor preview reads its skins the way the model it was made from does.
    std::string source = HoT::Editor::Resources::PreviewSource(fileName);
    model->m_extended = UsesExtendedIndexStart(source.empty() ? model->m_name.c_str() : source.c_str());

    Scan scan;
    const char* fail = nullptr;

    if (!ScanContainer(buf, size, scan, *model)) {
        fail = "no MD20 body in container";
    } else {
        M2Data* body = reinterpret_cast<M2Data*>(buf + scan.m_bodyOffset);
        model->m_version = body->m_version;

        if (body->m_magic != MAGIC_MD20) {
            fail = "body magic";
        } else if (body->m_version < SOURCE_VERSION_MIN || body->m_version > SOURCE_VERSION_MAX) {
            fail = "inner version outside the supported source window";
        } else if ((model->m_skipMask & SKIP_SKID) || (!body->m_bones.m_count && !body->m_sequences.m_count)) {
            // A split skeleton (.skel) model would stand unboned, refusing it reads like an absent file.
            fail = "split skeleton (.skel) model";
        }
    }

    if (!fail) {
        memmove(buf, buf + scan.m_bodyOffset, scan.m_bodySize);
        size = scan.m_bodySize;

        M2Data* header = data;
        header->m_flags &= ~0x60u;
        FixSequences(buf, size, header, *model);

        if (StartsWithPath(model->m_name.c_str(), "character\\") || StartsWithPath(model->m_name.c_str(), "characterhd\\")) {
            DropKeylessSequences(buf, size, header);
        }

        FixMaterials(buf, size, header);

        // The skin chooser indexes a 4 entry threshold table with 4 - numSkinProfiles, profile 0 is full detail.
        if (header->m_numSkinProfiles > 4) {
            model->m_skipMask |= SKIP_LDV1;
            header->m_numSkinProfiles = 1;
        }

        CaptureParticles(buf, size, header, *model);

        if (!NormalizeArray(buf, size, header, header->m_particles, PARTICLE_STRIDE_SOURCE, NormalizeParticle) || !NormalizeArray(buf, size, header, header->m_cameras, CAMERA_STRIDE_SOURCE, NormalizeCamera)) {
            fail = "record normalization rejected a record";
        } else {
            header->m_version = CLIENT_VERSION;
        }
    }

    if (fail) {
        LOG_WARN << "m2native: '" << model->m_name << "' native fill failed: " << fail << " (v=" << model->m_version << " skips=0x" << std::hex << model->m_skipMask << ")";
        delete model;
        return nullptr;
    }

    return model;
}

// Billboarded cards are authored flat and turn to face the camera, so the thin authored box culled them while they were still on screen.
static void GrowBillboardBounds(M2Bounds& bounds) {
    CAaBox& box = bounds.m_extent;

    if (box.IsInverted() || bounds.m_radius <= 0.0f) {
        return;
    }

    C3Vector center((box.b.x + box.t.x) * 0.5f, (box.b.y + box.t.y) * 0.5f, (box.b.z + box.t.z) * 0.5f);
    box.b.x = std::min(box.b.x, center.x - bounds.m_radius);
    box.b.y = std::min(box.b.y, center.y - bounds.m_radius);
    box.b.z = std::min(box.b.z, center.z - bounds.m_radius);
    box.t.x = std::max(box.t.x, center.x + bounds.m_radius);
    box.t.y = std::max(box.t.y, center.y + bounds.m_radius);
    box.t.z = std::max(box.t.z, center.z + bounds.m_radius);
}

void FinishModel(ModernModel* model, M2Data* data) {
    uint32_t resolved = 0;
    uint32_t unresolved = 0;

    for (uint32_t i = 0; i < data->m_textures.m_count; i++) {
        M2Texture* texture = &data->m_textures[i];

        if (texture->m_type != 0 || (texture->m_filename.m_count >= 2 && texture->m_filename.m_offset)) {
            continue;
        }

        uint32_t fileDataId = i < model->m_textureIds.size() ? model->m_textureIds[i] : 0;

        if (!fileDataId) {
            continue;
        }

        const char* path = Fdid::ResolveTexture(fileDataId);

        if (!path) {
            unresolved++;
            LOG_WARN << "m2native: TXID " << fileDataId << " unresolved (texture " << i << "), solid white fallback";
            continue;
        }

        size_t length = strlen(path) + 1;
        char* name = static_cast<char*>(model->Alloc(texture, length));

        if (!name) {
            continue;
        }

        memcpy(name, path, length);
        texture->m_filename.Set(name);
        texture->m_filename.m_count = static_cast<uint32_t>(length);
        resolved++;
    }

    // HoT: an emitter with nothing to bind to or draw with would index past the bone, texture or material tables.
    if (!data->m_bones.m_count || !data->m_textures.m_count || !data->m_materials.m_count) {
        data->m_ribbons.m_count = 0;
    }

    if (!data->m_bones.m_count || !data->m_textures.m_count) {
        data->m_particles.m_count = 0;
    }

    for (uint32_t i = 0; i < data->m_particles.m_count; i++) {
        if (data->m_particles[i].m_boneIndex >= data->m_bones.m_count) {
            data->m_particles[i].m_boneIndex = 0;
        }
    }

    for (uint32_t i = 0; i < data->m_ribbons.m_count; i++) {
        M2Ribbon* ribbon = &data->m_ribbons[i];

        if (ribbon->m_boneIndex >= data->m_bones.m_count) {
            ribbon->m_boneIndex = 0;
        }

        M2Array<uint16_t>* lists[2] = { &ribbon->m_textureIndices, &ribbon->m_materialIndices };

        for (M2Array<uint16_t>* list : lists) {
            if (list->m_count) {
                continue;
            }

            uint16_t* first = static_cast<uint16_t*>(model->Alloc(list, sizeof(uint16_t)));

            if (!first) {
                data->m_ribbons.m_count = 0;
                break;
            }

            *first = 0;
            list->Set(first);
            list->m_count = 1;
        }

        if (data->m_textures.m_count) {
            for (uint32_t n = 0; n < ribbon->m_textureIndices.m_count; n++) {
                if (ribbon->m_textureIndices[n] >= data->m_textures.m_count) {
                    ribbon->m_textureIndices[n] = static_cast<uint16_t>(data->m_textures.m_count - 1);
                }
            }
        }

        if (data->m_materials.m_count) {
            for (uint32_t n = 0; n < ribbon->m_materialIndices.m_count; n++) {
                if (ribbon->m_materialIndices[n] >= data->m_materials.m_count) {
                    ribbon->m_materialIndices[n] = static_cast<uint16_t>(data->m_materials.m_count - 1);
                }
            }
        }
    }

    model->m_ribbons.assign(data->m_ribbons.m_count, ModernRibbon());

    if (data->m_flags & M2Data::RIBBON_TEXTURE_TRANSFORMS) {
        for (uint32_t i = 0; i < data->m_ribbons.m_count; i++) {
            int32_t lookup = data->m_ribbons[i].m_textureTransformLookup;

            for (uint32_t layer = 0; lookup >= 0 && layer < 3; layer++) {
                uint32_t slot = static_cast<uint32_t>(lookup) + layer;

                if (slot < data->m_textureTransformCombos.m_count && data->m_textureTransformCombos[slot] < data->m_textureTransforms.m_count) {
                    model->m_ribbons[i].m_layerTransforms[layer] = data->m_textureTransformCombos[slot];
                }
            }
        }
    }

    for (uint32_t i = 0; i < data->m_cameraIndicesById.m_count; i++) {
        uint16_t& camera = data->m_cameraIndicesById[i];

        if (camera != 0xFFFF && camera >= data->m_cameras.m_count) {
            camera = 0xFFFF;
        }
    }

    bool billboarded = false;

    for (uint32_t i = 0; i < data->m_bones.m_count && !billboarded; i++) {
        billboarded = (data->m_bones[i].m_flags & M2CompBone::BILLBOARD_MASK) != 0;
    }

    if (billboarded) {
        GrowBillboardBounds(data->m_bounds);

        for (uint32_t i = 0; i < data->m_sequences.m_count; i++) {
            GrowBillboardBounds(data->m_sequences[i].m_bounds);
        }
    }

    LOG_INFO << "m2native: '" << model->m_name << "' read natively (v=" << model->m_version << " tex=" << resolved << "/" << (resolved + unresolved) << " skips=0x" << std::hex << model->m_skipMask << ")";
}

void Destroy(ModernModel* model) {
    delete model;
}

const ModernParticle* GetParticle(const ModernModel* model, uint32_t index) {
    if (!model || index >= model->m_particles.size()) {
        return nullptr;
    }

    return &model->m_particles[index];
}

const ModernRibbon* GetRibbon(const ModernModel* model, uint32_t index) {
    if (!model || index >= model->m_ribbons.size()) {
        return nullptr;
    }

    return &model->m_ribbons[index];
}

static const char* ParticleModelPath(const std::vector<uint32_t>& ids, uint32_t index) {
    return index < ids.size() && ids[index] ? Fdid::ResolveModel(ids[index]) : nullptr;
}

const char* GeometryParticlePath(const ModernModel* model, uint32_t index) {
    return model ? ParticleModelPath(model->m_geometryParticleIds, index) : nullptr;
}

const char* RecursiveParticlePath(const ModernModel* model, uint32_t index) {
    return model ? ParticleModelPath(model->m_recursiveParticleIds, index) : nullptr;
}

uint16_t ParticleGeoset(const ModernModel* model, uint32_t index) {
    return model && index < model->m_particleGeosets.size() ? model->m_particleGeosets[index] : 0;
}

void EdgeFadeParams(const ModernModel* model, const M2Batch* batch, float params[3]) {
    params[0] = 0.72f;
    params[1] = 0.385f;
    params[2] = 1.22f;

    if (!model || !batch || !(batch->m_geosetIndex & BATCH_FLAGS2_EDGE_FADE_PARAMS)) {
        return;
    }

    for (const EdgeFade& fade : model->m_edgeFades) {
        if (fade.m_material == batch->m_materialIndex) {
            memcpy(params, fade.m_params, sizeof(fade.m_params));
            return;
        }
    }
}

uint32_t PhysFileId(const ModernModel* model) {
    return model ? model->m_physFileId : 0;
}

const std::vector<uint8_t>* PhysData(const ModernModel* model) {
    return model && !model->m_physData.empty() ? &model->m_physData : nullptr;
}

const char* SkinFilePath(const ModernModel* model, uint32_t profile) {
    if (!model || profile >= model->m_skinIds.size()) {
        return nullptr;
    }

    return Fdid::ResolveModel(model->m_skinIds[profile]);
}

const char* AnimFilePath(ModernModel* model, const char* modelFileName, uint32_t sequenceIndex, uint32_t id, uint32_t variation) {
    if (!model || sequenceIndex >= model->m_sourceSequenceIds.size()) {
        return nullptr;
    }

    uint16_t sourceId = model->m_sourceSequenceIds[sequenceIndex];

    for (const AnimFile& anim : model->m_animIds) {
        if (anim.m_id == sourceId && anim.m_variation == variation && anim.m_fileDataId) {
            const char* path = Fdid::ResolveModel(anim.m_fileDataId);

            if (path) {
                return path;
            }
        }
    }

    if (sourceId == id) {
        return nullptr;
    }

    std::string name = modelFileName;
    size_t dot = name.find_last_of('.');

    if (dot != std::string::npos) {
        name.resize(dot);
    }

    char suffix[32];
    snprintf(suffix, sizeof(suffix), "%04d-%02d.anim", sourceId, variation);
    model->m_path = name + suffix;
    return model->m_path.c_str();
}

uint32_t UnwrapAnim(void* buffer, uint32_t size) {
    uint8_t* bytes = static_cast<uint8_t*>(buffer);

    if (!bytes || size < 8 || Read32(bytes) != MAGIC_AFM2) {
        return size;
    }

    uint32_t payload = Read32(bytes + 4);

    if (payload > size - 8) {
        return size;
    }

    memmove(bytes, bytes + 8, payload);
    return payload;
}

struct SplitRun {
    uint32_t m_first;
    uint32_t m_count;
};

struct SkinBuild {
    std::vector<uint32_t> m_lookup;
    std::vector<uint32_t> m_bones;
    std::vector<uint16_t> m_indices;
    std::vector<M2SkinSection> m_sections;
    std::vector<uint8_t> m_bad;
    std::vector<SplitRun> m_splitMap;
    std::vector<uint16_t> m_boneCombos;
    bool m_split = false;
};

static uint16_t LookupSingle(std::vector<uint16_t>& lookup, uint16_t value) {
    for (size_t n = 0; n < lookup.size(); n++) {
        if (lookup[n] == value) {
            return static_cast<uint16_t>(n);
        }
    }

    lookup.push_back(value);
    return static_cast<uint16_t>(lookup.size() - 1);
}

static uint16_t LookupPair(std::vector<uint16_t>& lookup, uint16_t a, uint16_t b) {
    for (size_t n = 0; n + 1 < lookup.size(); n++) {
        if (lookup[n] == a && lookup[n + 1] == b) {
            return static_cast<uint16_t>(n);
        }
    }

    size_t count = lookup.size();

    if (count > 1 && lookup[count - 1] == a) {
        lookup.push_back(b);
        return static_cast<uint16_t>(count - 1);
    }

    lookup.push_back(a);
    lookup.push_back(b);
    return static_cast<uint16_t>(count);
}

static uint16_t NextLookup(uint16_t base, uint32_t count) {
    uint32_t next = static_cast<uint32_t>(base) + 1;
    return next < count ? static_cast<uint16_t>(next) : base;
}

// Splits every drawn section whose bone palette exceeds maxBones with a greedy triangle bin packer.
static bool SplitSections(SkinBuild& build, const M2Data* data, uint32_t maxBones, const char* name) {
    bool needed = false;

    for (const M2SkinSection& section : build.m_sections) {
        if (section.m_indexCount && section.m_boneCount > maxBones) {
            needed = true;
            break;
        }
    }

    if (!needed) {
        return true;
    }

    const uint16_t* boneCombos = data->m_boneCombos.m_count ? data->m_boneCombos.Data() : nullptr;
    uint32_t boneComboCount = data->m_boneCombos.m_count;

    if (!boneCombos || boneComboCount > 0x10000) {
        LOG_WARN << "modern-assets: '" << name << "' boneCombos count " << boneComboCount << " out of range, skipping bone split";
        return true;
    }

    uint32_t slotCount = static_cast<uint32_t>(build.m_lookup.size());
    bool wide = slotCount > 0xFFFF;
    std::vector<uint32_t> lookup;
    std::vector<uint32_t> bones;
    std::vector<uint16_t> indices;
    std::vector<M2SkinSection> sections;
    std::vector<uint32_t> origin;
    std::vector<uint16_t> combos(boneCombos, boneCombos + boneComboCount);
    std::vector<uint16_t> openPalette;
    uint32_t openCombo = 0xFFFFFFFF;
    lookup.reserve(slotCount);
    bones.reserve(slotCount);
    indices.reserve(build.m_indices.size());

    auto slotOf = [&](const M2SkinSection& section, uint32_t index) -> uint32_t {
        uint16_t value = build.m_indices[index];

        if (!wide) {
            return value;
        }

        return section.m_vertexStart + static_cast<uint16_t>(value - static_cast<uint16_t>(section.m_vertexStart));
    };

    auto boneOf = [&](uint32_t comboBase, const uint8_t* influences, uint32_t j) -> uint16_t {
        uint32_t comboIndex = comboBase + influences[j];
        return comboIndex < boneComboCount ? boneCombos[comboIndex] : 0;
    };

    for (uint32_t si = 0; si < build.m_sections.size(); si++) {
        const M2SkinSection& s = build.m_sections[si];

        if (!s.m_indexCount) {
            M2SkinSection placeholder = s;
            placeholder.m_vertexStart = 0;
            placeholder.m_vertexCount = 0;
            placeholder.m_indexStart = 0;
            placeholder.m_indexCount = 0;
            placeholder.m_boneCount = 1;
            sections.push_back(placeholder);
            origin.push_back(si);
            continue;
        }

        uint32_t triCount = s.m_indexCount / 3;
        uint32_t emitted = 0;
        uint32_t curTriStart = 0;
        std::vector<uint16_t> curGlobals;

        auto emit = [&](uint32_t triFrom, uint32_t triTo, std::vector<uint16_t>& globals) -> bool {
            if (triFrom >= triTo) {
                return true;
            }

            std::sort(globals.begin(), globals.end());
            uint32_t added = 0;

            for (uint16_t bone : globals) {
                if (std::find(openPalette.begin(), openPalette.end(), bone) == openPalette.end()) {
                    added++;
                }
            }

            // Pieces share one palette while it fits, so the merge can join them and the bones upload once.
            if (openCombo == 0xFFFFFFFF || openPalette.size() + added > maxBones) {
                if (combos.size() > 0xFFFF) {
                    return false;
                }

                openCombo = static_cast<uint32_t>(combos.size());
                openPalette.clear();
            }

            for (uint16_t bone : globals) {
                if (std::find(openPalette.begin(), openPalette.end(), bone) == openPalette.end()) {
                    openPalette.push_back(bone);
                    combos.push_back(bone);
                }
            }

            uint32_t comboIndex = openCombo;

            uint32_t vertexStart = static_cast<uint32_t>(lookup.size());
            uint32_t indexStart = static_cast<uint32_t>(indices.size());
            std::unordered_map<uint32_t, uint32_t> remap;

            for (uint32_t t = triFrom; t < triTo; t++) {
                for (uint32_t k = 0; k < 3; k++) {
                    uint32_t slot = slotOf(s, s.m_indexStart + t * 3 + k);

                    if (slot >= slotCount) {
                        return false;
                    }

                    auto it = remap.find(slot);
                    uint32_t newSlot;

                    if (it == remap.end()) {
                        newSlot = static_cast<uint32_t>(lookup.size());
                        remap.emplace(slot, newSlot);
                        lookup.push_back(build.m_lookup[slot]);

                        const uint8_t* influences = reinterpret_cast<const uint8_t*>(&build.m_bones[slot]);
                        uint8_t local[4];

                        for (uint32_t j = 0; j < 4; j++) {
                            uint32_t comboSlot = s.m_boneComboIndex + influences[j];
                            uint16_t bone = comboSlot < boneComboCount ? boneCombos[comboSlot] : globals[0];
                            auto found = std::find(openPalette.begin(), openPalette.end(), bone);
                            local[j] = found != openPalette.end() ? static_cast<uint8_t>(found - openPalette.begin()) : 0;
                        }

                        uint32_t packed;
                        memcpy(&packed, local, sizeof(packed));
                        bones.push_back(packed);
                    } else {
                        newSlot = it->second;
                    }

                    indices.push_back(static_cast<uint16_t>(newSlot));
                }
            }

            uint32_t vertexCount = static_cast<uint32_t>(lookup.size()) - vertexStart;

            if (vertexCount > 0xFFFF) {
                return false;
            }

            M2SkinSection section = s;
            section.m_vertexStart = vertexStart;
            section.m_vertexCount = vertexCount;
            section.m_indexStart = indexStart;
            section.m_indexCount = static_cast<uint32_t>(indices.size()) - indexStart;
            section.m_boneCount = static_cast<uint16_t>(openPalette.size());
            section.m_boneComboIndex = static_cast<uint16_t>(comboIndex);
            sections.push_back(section);
            origin.push_back(si);
            emitted++;

            return true;
        };

        for (uint32_t t = 0; t < triCount; t++) {
            uint16_t g[12];
            uint32_t gn = 0;

            for (uint32_t k = 0; k < 3; k++) {
                uint32_t slot = slotOf(s, s.m_indexStart + t * 3 + k);

                if (slot >= slotCount) {
                    LOG_WARN << "modern-assets: '" << name << "' section " << si << " names a vertex past the skin, skipping bone split";
                    return true;
                }

                const uint8_t* influences = reinterpret_cast<const uint8_t*>(&build.m_bones[slot]);

                for (uint32_t j = 0; j < 4; j++) {
                    uint16_t bone = boneOf(s.m_boneComboIndex, influences, j);

                    if (std::find(g, g + gn, bone) == g + gn && gn < 12) {
                        g[gn++] = bone;
                    }
                }
            }

            size_t unionSize = curGlobals.size();

            for (uint32_t e = 0; e < gn; e++) {
                if (std::find(curGlobals.begin(), curGlobals.end(), g[e]) == curGlobals.end()) {
                    unionSize++;
                }
            }

            if (unionSize > maxBones && t > curTriStart) {
                if (!emit(curTriStart, t, curGlobals)) {
                    LOG_WARN << "modern-assets: '" << name << "' bone split overflowed, keeping the clamp";
                    return true;
                }

                curGlobals.clear();
                curTriStart = t;
            }

            for (uint32_t e = 0; e < gn; e++) {
                if (std::find(curGlobals.begin(), curGlobals.end(), g[e]) == curGlobals.end()) {
                    curGlobals.push_back(g[e]);
                }
            }
        }

        if (!emit(curTriStart, triCount, curGlobals)) {
            LOG_WARN << "modern-assets: '" << name << "' bone split overflowed, keeping the clamp";
            return true;
        }

        if (!emitted) {
            M2SkinSection section = s;
            section.m_vertexCount = 0;
            section.m_indexCount = 0;
            section.m_boneCount = 1;
            sections.push_back(section);
            origin.push_back(si);
        }
    }

    if (sections.size() > MAX_BATCHES) {
        return true;
    }

    // The draw skips the bone upload when the combo matches the last draw, so every piece on a palette reports its full size.
    std::unordered_map<uint32_t, uint16_t> paletteSizes;

    for (const M2SkinSection& section : sections) {
        if (section.m_indexCount && section.m_boneComboIndex >= boneComboCount) {
            uint16_t& size = paletteSizes[section.m_boneComboIndex];
            size = section.m_boneCount > size ? section.m_boneCount : size;
        }
    }

    for (M2SkinSection& section : sections) {
        if (section.m_indexCount && section.m_boneComboIndex >= boneComboCount) {
            section.m_boneCount = paletteSizes[section.m_boneComboIndex];
        }
    }

    build.m_splitMap.assign(build.m_sections.size(), SplitRun { 0, 0 });

    for (uint32_t i = 0; i < sections.size(); i++) {
        SplitRun& run = build.m_splitMap[origin[i]];

        if (!run.m_count) {
            run.m_first = i;
        }

        run.m_count++;
    }

    std::vector<uint8_t> bad(sections.size(), 0);

    for (uint32_t i = 0; i < sections.size(); i++) {
        bad[i] = !sections[i].m_indexCount || build.m_bad[origin[i]];
    }

    build.m_lookup.swap(lookup);
    build.m_bones.swap(bones);
    build.m_indices.swap(indices);
    build.m_sections.swap(sections);
    build.m_bad.swap(bad);
    build.m_boneCombos.swap(combos);
    build.m_split = true;

    return true;
}

// The final packed shader the stock SubstituteSimpleShaders would compute, given the blend pair and the coordinate lookup.
static uint16_t FinalShader(const M2Batch& batch, const uint16_t* pair, const std::vector<uint16_t>& coords, uint16_t blendMode) {
    if (batch.m_shader & 0x8000) {
        return batch.m_shader;
    }

    uint32_t coordIndex = batch.m_textureCoordComboIndex;

    if (!pair) {
        uint16_t coord = coordIndex < coords.size() ? coords[coordIndex] : 0;
        uint16_t op = blendMode != 0;

        if (coord > 2) {
            op |= 8;
        }

        uint16_t shader = static_cast<uint16_t>(op << 4);

        if (coord == 1) {
            shader |= 0x4000;
        }

        return shader;
    }

    uint32_t ops[2] = { 0, 0 };
    uint16_t shader = 0;

    for (uint32_t j = 0; j < batch.m_textureCount && j < 2; j++) {
        uint32_t op = pair[j];

        if (j == 0 && !blendMode) {
            op = 0;
        }

        uint16_t coord = coordIndex + j < coords.size() ? coords[coordIndex + j] : 0;
        ops[j] = coord > 2 ? op | 8 : op;

        if (coord == 1 && j + 1 == batch.m_textureCount) {
            shader |= 0x4000;
        }
    }

    return static_cast<uint16_t>(shader | ops[1] | (ops[0] << 4));
}

struct BatchPiece {
    M2Batch m_batch;
    uint16_t m_pair[2];
    bool m_hasPair;
    bool m_addLayer = false;
};

static uint16_t MaterialBlend(const M2Data* data, uint16_t materialIndex) {
    return materialIndex < data->m_materials.m_count ? data->m_materials[materialIndex].m_blendMode : 0;
}

// HoT: the client reads a layered batch's base material one index below its own, so an Add layer needs a copy of the base material right before it.
static bool AddLayerMaterials(ModernModel* model, M2Data* data, uint16_t baseIndex, uint16_t& outIndex) {
    uint32_t count = data->m_materials.m_count;

    if (baseIndex >= count || count + 2 > 0xFFFF) {
        return false;
    }

    M2Material base = data->m_materials[baseIndex];
    M2Material layer = base;
    layer.m_flags = static_cast<uint16_t>(base.m_flags | M2Material::UNLIT);
    layer.m_blendMode = M2BLEND_ADD;

    for (uint32_t i = 0; i + 1 < count; i++) {
        const M2Material& a = data->m_materials[i];
        const M2Material& b = data->m_materials[i + 1];

        if (a.m_flags == base.m_flags && a.m_blendMode == base.m_blendMode && b.m_flags == layer.m_flags && b.m_blendMode == layer.m_blendMode) {
            outIndex = static_cast<uint16_t>(i);
            return true;
        }
    }

    M2Material* materials = static_cast<M2Material*>(model->Alloc(&data->m_materials, sizeof(M2Material) * (count + 2)));

    if (!materials) {
        return false;
    }

    for (uint32_t i = 0; i < count; i++) {
        materials[i] = data->m_materials[i];
    }

    materials[count] = base;
    materials[count + 1] = layer;
    data->m_materials.Set(materials);
    data->m_materials.m_count = count + 2;
    outIndex = static_cast<uint16_t>(count);
    return true;
}

// Splits one source env batch into a primary plus a follower second pass over the same geometry.
static bool EnvSplit(uint16_t low, uint16_t shaderId, M2Batch primary, uint32_t weightCount, uint32_t transformCount, std::vector<BatchPiece>& out, std::vector<uint16_t>& coords) {
    M2Batch follower = primary;
    follower.m_materialIndex = static_cast<uint16_t>(primary.m_materialIndex + 1);
    follower.m_materialLayer = 1;
    follower.m_textureCount = 1;

    switch (low) {
        case 0:
        case 3:
        case 9:
        case 17:
        case 24: {
            primary.m_textureCount = 2;
            uint16_t coord = LookupPair(coords, 0, 0xFFFF);
            primary.m_textureCoordComboIndex = coord;
            follower.m_textureCoordComboIndex = coord;
            out.push_back({ primary, { 1, 4 }, true });
            out.push_back({ follower, { 1, 4 }, false });
            return true;
        }
        case 1:
        case 15: {
            primary.m_textureCount = 1;
            follower.m_textureComboIndex = static_cast<uint16_t>(primary.m_textureComboIndex + 1);

            if (static_cast<uint32_t>(primary.m_textureWeightComboIndex) + 1 < weightCount) {
                follower.m_textureWeightComboIndex = static_cast<uint16_t>(primary.m_textureWeightComboIndex + 1);
            }

            follower.m_textureTransformComboIndex = NextLookup(primary.m_textureTransformComboIndex, transformCount);
            uint16_t coord = LookupPair(coords, 0, shaderId == 0x8001 ? 0xFFFF : 1);
            primary.m_textureCoordComboIndex = coord;
            follower.m_textureCoordComboIndex = static_cast<uint16_t>(coord + 1);
            primary.m_shader = 0;
            follower.m_shader = 0;
            out.push_back({ primary, { 0, 0 }, false });
            out.push_back({ follower, { 0, 0 }, false });
            return true;
        }
        case 2: {
            uint16_t coord = LookupPair(coords, 0, 0xFFFF);
            primary.m_textureCoordComboIndex = coord;
            follower.m_textureCoordComboIndex = coord;
            out.push_back({ primary, { 1, 3 }, primary.m_textureCount > 1 });
            out.push_back({ follower, { 1, 3 }, false });
            return true;
        }
        default:
            return false;
    }
}

// Decodes one modern batch shader id into the batch fields and coordinate lookup the client draws with.
static void DecodeBatch(M2Batch b, uint32_t version, uint32_t weightCount, uint32_t transformCount, std::vector<BatchPiece>& out, std::vector<uint16_t>& coords) {
    uint16_t shaderId = b.m_shader;
    uint16_t textureCount = b.m_textureCount;
    // Past version 273 the word the client reads as the geoset index holds more batch flags, 0x2 marks a projected decal.
    bool projected = (b.m_flags & M2Batch::PROJECTED_TEXTURE) || (version > 273 && (b.m_geosetIndex & 0x2));
    b.m_flags &= M2Batch::DOODAD_BATCHABLE;

    // The client projects a decal batch from its first texture, retail masks three texture decals with the base UV third one.
    if (projected) {
        b.m_flags |= M2Batch::PROJECTED_TEXTURE;

        if (textureCount >= 3) {
            b.m_textureComboIndex = static_cast<uint16_t>(b.m_textureComboIndex + 2);
        }

        b.m_shader = 0;
        b.m_textureCount = 1;
        b.m_textureCoordComboIndex = LookupSingle(coords, 0);
        out.push_back({ b, { 0, 0 }, false });
        return;
    }

    if (shaderId >= 0x8000) {
        uint16_t sourceIndex = shaderId & 0x7FFF;

        // Source effects 0 to 2 are the Diffuse_T1_Env effects GetEffect knows as 1 to 3.
        if (sourceIndex <= 2) {
            b.m_shader = static_cast<uint16_t>(0x8000 | (sourceIndex + 1));
            b.m_textureCount = 2;
            b.m_textureCoordComboIndex = LookupPair(coords, 0, 0xFFFF);
            out.push_back({ b, { 0, 0 }, false });
            return;
        }

        // HoT: source effect 3 is effect 0 plus its third texture added on the first UV after lighting, an unlit Add layer.
        if (sourceIndex == 3 && textureCount >= 3) {
            M2Batch glow = b;
            b.m_shader = 0x8001;
            b.m_textureCount = 2;
            b.m_textureCoordComboIndex = LookupPair(coords, 0, 0xFFFF);

            glow.m_shader = 0;
            glow.m_textureCount = 1;
            glow.m_materialLayer = 1;
            glow.m_textureComboIndex = static_cast<uint16_t>(b.m_textureComboIndex + 2);
            glow.m_textureCoordComboIndex = LookupSingle(coords, 0);

            if (static_cast<uint32_t>(b.m_textureWeightComboIndex) + 2 < weightCount) {
                glow.m_textureWeightComboIndex = static_cast<uint16_t>(b.m_textureWeightComboIndex + 2);
            }

            if (b.m_textureTransformComboIndex != 0xFFFF && static_cast<uint32_t>(b.m_textureTransformComboIndex) + 2 < transformCount) {
                glow.m_textureTransformComboIndex = static_cast<uint16_t>(b.m_textureTransformComboIndex + 2);
            }

            out.push_back({ b, { 0, 0 }, false });
            out.push_back({ glow, { 0, 0 }, false, true });
            return;
        }

        uint16_t low = shaderId & 0xFF;

        if (EnvSplit(low, shaderId, b, weightCount, transformCount, out, coords)) {
            return;
        }

        switch (low) {
            case 5:
            case 8:
            case 10:
            case 12:
            case 16:
            case 23:
                shaderId = 0;
                textureCount = 1;
                break;
            case 19:
            case 34:
                shaderId = 0x0010;
                textureCount = 1;
                b.m_flags |= M2Batch::EDGE_FADE;
                break;
            case 25:
                shaderId = 0x0090;
                textureCount = 1;
                b.m_flags |= M2Batch::EDGE_FADE;
                break;
            case 21:
            case 35:
                shaderId = 0x4011;
                textureCount = 2;
                b.m_flags |= M2Batch::EDGE_FADE;
                break;
            case 33:
                shaderId = 0x4014;
                textureCount = 2;
                b.m_flags |= M2Batch::EDGE_FADE;
                break;
            default:
                shaderId = 0x0010;
                textureCount = 1;
                break;
        }
    }

    uint16_t blend1 = (shaderId >> 4) & 7;
    uint16_t blend2 = shaderId & 7;
    bool twoTex = textureCount > 1 && (shaderId & 0x4000) && blend1 && blend2;

    if (!twoTex) {
        textureCount = 1;
    }

    b.m_shader = 0;

    if (textureCount == 1) {
        b.m_textureCoordComboIndex = LookupSingle(coords, (shaderId & 0x80) ? 0xFFFF : 0);
    } else {
        uint16_t t0;
        uint16_t t1;

        if (shaderId & 0x80) {
            t0 = 0xFFFF;
            t1 = (shaderId & 0x8) ? 0xFFFF : 0;
        } else {
            t0 = 0;
            t1 = (shaderId & 0x8) ? 0xFFFF : ((shaderId & 0x4000) ? 1 : 0);
        }

        b.m_textureCoordComboIndex = LookupPair(coords, t0, t1);
    }

    b.m_textureCount = textureCount;
    out.push_back({ b, { blend1, blend2 }, twoTex });
}

template <class T>
static uint8_t* PlaceArray(uint8_t* cursor, M2Array<T>& array, const T* source, uint32_t count) {
    array.m_count = count;
    array.Set(count ? reinterpret_cast<T*>(cursor) : nullptr);

    if (count) {
        memcpy(cursor, source, sizeof(T) * count);
    }

    return cursor + ((sizeof(T) * count + 15) & ~static_cast<size_t>(15));
}

M2SkinProfile* BuildSkin(ModernModel* model, M2Data* data, const M2SkinProfile* raw, uint32_t size, uint32_t maxBones) {
    const uint8_t* base = reinterpret_cast<const uint8_t*>(raw);
    const char* name = model->m_name.c_str();

    if (size < sizeof(M2SkinProfile) || raw->m_magic != MAGIC_SKIN) {
        LOG_WARN << "modern-assets: '" << name << "' skin magic";
        return nullptr;
    }

    if (!Fits(size, raw->m_vertices.m_offset, raw->m_vertices.m_count, sizeof(uint16_t)) || !Fits(size, raw->m_indices.m_offset, raw->m_indices.m_count, sizeof(uint16_t)) || !Fits(size, raw->m_bones.m_offset, raw->m_bones.m_count, sizeof(ubyte4)) || !Fits(size, raw->m_skinSections.m_offset, raw->m_skinSections.m_count, sizeof(M2SkinSectionFile)) || !Fits(size, raw->m_batches.m_offset, raw->m_batches.m_count, sizeof(M2Batch))) {
        LOG_WARN << "modern-assets: '" << name << "' skin array outside the file";
        return nullptr;
    }

    uint32_t slotCount = raw->m_vertices.m_count;
    uint32_t indexCount = raw->m_indices.m_count;
    bool wide = slotCount > 0xFFFF;

    if (raw->m_bones.m_count < slotCount) {
        LOG_WARN << "modern-assets: '" << name << "' skin has fewer bone entries than vertices";
        return nullptr;
    }

    SkinBuild build;
    build.m_lookup.resize(slotCount);
    build.m_bones.resize(slotCount);
    build.m_indices.resize(indexCount);

    const uint16_t* rawLookup = reinterpret_cast<const uint16_t*>(base + raw->m_vertices.m_offset);

    for (uint32_t i = 0; i < slotCount; i++) {
        // Past 65535 slots the 16-bit lookup cannot name a vertex, such models keep their vertices in slot order.
        build.m_lookup[i] = wide ? i : rawLookup[i];
    }

    if (slotCount) {
        memcpy(build.m_bones.data(), base + raw->m_bones.m_offset, sizeof(uint32_t) * slotCount);
    }

    if (indexCount) {
        memcpy(build.m_indices.data(), base + raw->m_indices.m_offset, sizeof(uint16_t) * indexCount);
    }

    const M2SkinSectionFile* files = reinterpret_cast<const M2SkinSectionFile*>(base + raw->m_skinSections.m_offset);
    uint32_t sectionCount = raw->m_skinSections.m_count;
    build.m_sections.resize(sectionCount);
    build.m_bad.assign(sectionCount, 0);

    uint32_t running = 0;
    bool runningValid = true;

    for (uint32_t i = 0; i < sectionCount; i++) {
        const M2SkinSectionFile& file = files[i];
        M2SkinSection& s = build.m_sections[i];
        s.m_skinSectionId = model->m_extended ? file.m_skinSectionId : (file.m_skinSectionId | (static_cast<uint32_t>(file.m_level) << 16));
        s.m_vertexStart = file.m_vertexStart;
        s.m_vertexCount = file.m_vertexCount;
        s.m_indexStart = file.m_indexStart;
        s.m_indexCount = file.m_indexCount;
        s.m_boneCount = file.m_boneCount;
        s.m_boneComboIndex = file.m_boneComboIndex;
        // The vertex transform table has entries for 0 to 4 influences.
        s.m_boneInfluences = (std::min)(static_cast<uint16_t>(file.m_boneInfluences & 0xFF), static_cast<uint16_t>(4));
        s.m_centerBoneIndex = file.m_centerBoneIndex;
        s.m_centerPosition = file.m_centerPosition;
        s.m_sortCenterPosition = file.m_sortCenterPosition;
        s.m_sortRadius = file.m_sortRadius;

        // Past 65535 slots the first vertex is a running total, valid while it agrees with the 16-bit field.
        if (wide) {
            if (runningValid && running <= 0xFFFF && static_cast<uint16_t>(running) != file.m_vertexStart) {
                runningValid = false;
            }

            if (runningValid) {
                s.m_vertexStart = running;
            }

            running += file.m_vertexCount;

            if (running > slotCount) {
                runningValid = false;
            }
        }

        bool park = file.m_level > 0 && !model->m_extended;

        if (!park && file.m_indexCount) {
            uint32_t start = model->m_extended ? ((static_cast<uint32_t>(file.m_level) << 16) | file.m_indexStart) : file.m_indexStart;

            if (start > indexCount || file.m_indexCount > indexCount - start) {
                LOG_WARN << "modern-assets: submesh " << i << " index window past skin indexCount, parking";
                park = true;
            } else {
                s.m_indexStart = start;
            }
        }

        if (park) {
            s.m_vertexStart = 0;
            s.m_vertexCount = 0;
            s.m_indexStart = 0;
            s.m_indexCount = 0;
            s.m_boneComboIndex = 0;
            s.m_centerBoneIndex = 0;
        }

        if (!s.m_indexCount) {
            build.m_bad[i] = 1;
        }
    }

    if (!SplitSections(build, data, maxBones, name)) {
        return nullptr;
    }

    uint32_t comboCount = build.m_split ? static_cast<uint32_t>(build.m_boneCombos.size()) : data->m_boneCombos.m_count;

    for (M2SkinSection& s : build.m_sections) {
        if (!s.m_indexCount) {
            if (s.m_boneCount < 1) {
                s.m_boneCount = 1;
            }

            continue;
        }

        uint32_t cap = maxBones;
        uint32_t byCombo = comboCount > s.m_boneComboIndex ? comboCount - s.m_boneComboIndex : 1;
        cap = (std::max)((std::min)(cap, byCombo), 1u);

        if (s.m_boneCount > cap) {
            s.m_boneCount = static_cast<uint16_t>(cap);
        }

        if (s.m_boneCount < 1) {
            s.m_boneCount = 1;
        }

        if (!s.m_boneInfluences) {
            s.m_boneInfluences = 1;
        }
    }

    // Texture transform lookup the source omits when it has transforms.
    uint32_t batchCount = (std::min)(raw->m_batches.m_count, MAX_BATCHES);
    const M2Batch* sourceBatches = reinterpret_cast<const M2Batch*>(base + raw->m_batches.m_offset);

    if (raw->m_batches.m_count > MAX_BATCHES) {
        LOG_WARN << "modern-m2: '" << name << "' skin batchCount " << raw->m_batches.m_count << " exceeds cap, clamping";
    }

    if (data->m_textureTransforms.m_count && !data->m_textureTransformCombos.m_count) {
        uint32_t needed = data->m_textureTransforms.m_count;

        for (uint32_t i = 0; i < batchCount; i++) {
            uint32_t first = sourceBatches[i].m_textureTransformComboIndex;
            uint32_t count = sourceBatches[i].m_textureCount ? sourceBatches[i].m_textureCount : 1;

            if (first != 0xFFFF && first <= 0xFFFF - count && needed < first + count) {
                needed = first + count;
            }
        }

        uint16_t* transforms = static_cast<uint16_t*>(model->Alloc(&data->m_textureTransformCombos, sizeof(uint16_t) * needed));

        if (transforms) {
            for (uint32_t i = 0; i < needed; i++) {
                transforms[i] = i < data->m_textureTransforms.m_count ? static_cast<uint16_t>(i) : 0xFFFF;
            }

            data->m_textureTransformCombos.Set(transforms);
            data->m_textureTransformCombos.m_count = needed;
        }
    }

    uint32_t weightCount = data->m_textureWeightCombos.m_count;
    uint32_t transformCount = data->m_textureTransformCombos.m_count;
    std::vector<uint16_t> coords;
    std::vector<M2Batch> batches;
    batches.reserve(batchCount);

    for (uint32_t i = 0; i < batchCount; i++) {
        M2Batch source = sourceBatches[i];
        SplitRun run { source.m_skinSectionIndex, 1 };

        if (build.m_split && source.m_skinSectionIndex < build.m_splitMap.size()) {
            run = build.m_splitMap[source.m_skinSectionIndex];
        }

        std::vector<BatchPiece> pieces;
        DecodeBatch(source, model->m_version, weightCount, transformCount, pieces, coords);

        for (size_t p = 1; p < pieces.size(); p++) {
            if (!pieces[p].m_addLayer) {
                continue;
            }

            uint16_t baseIndex;

            if (AddLayerMaterials(model, data, pieces[p - 1].m_batch.m_materialIndex, baseIndex)) {
                pieces[p - 1].m_batch.m_materialIndex = baseIndex;
                pieces[p].m_batch.m_materialIndex = static_cast<uint16_t>(baseIndex + 1);
            } else {
                pieces.erase(pieces.begin() + static_cast<ptrdiff_t>(p));
                p--;
            }
        }

        for (BatchPiece& piece : pieces) {
            piece.m_batch.m_shader = FinalShader(piece.m_batch, piece.m_hasPair ? piece.m_pair : nullptr, coords, MaterialBlend(data, piece.m_batch.m_materialIndex));
        }

        for (uint32_t s = 0; s < run.m_count; s++) {
            uint32_t sectionIndex = run.m_first + s;

            // A batch naming a section the skin does not have cannot be drawn or culled.
            if (sectionIndex >= build.m_sections.size()) {
                continue;
            }

            bool bad = build.m_bad[sectionIndex] != 0;

            for (const BatchPiece& piece : pieces) {
                M2Batch batch = piece.m_batch;
                batch.m_skinSectionIndex = static_cast<uint16_t>(sectionIndex);

                if (batch.m_materialIndex >= data->m_materials.m_count) {
                    batch.m_materialIndex = 0;
                    bad = true;
                }

                if (bad || !data->m_materials.m_count) {
                    batch.m_shader = 0x8000;
                }

                batches.push_back(batch);
            }
        }
    }

    if (batches.size() > MAX_BATCHES) {
        batches.resize(MAX_BATCHES);
    }

    for (uint32_t i = 0; i < batches.size(); i++) {
        if (batches[i].m_materialLayer > i) {
            batches[i].m_materialLayer = 0;
        }
    }

    if (!coords.empty()) {
        uint16_t* lookup = static_cast<uint16_t*>(model->Alloc(&data->m_textureCoordCombos, sizeof(uint16_t) * coords.size()));

        if (!lookup) {
            return nullptr;
        }

        memcpy(lookup, coords.data(), sizeof(uint16_t) * coords.size());
        data->m_textureCoordCombos.Set(lookup);
        data->m_textureCoordCombos.m_count = static_cast<uint32_t>(coords.size());
    }

    if (build.m_split) {
        uint16_t* combos = static_cast<uint16_t*>(model->Alloc(&data->m_boneCombos, sizeof(uint16_t) * build.m_boneCombos.size()));

        if (!combos) {
            return nullptr;
        }

        memcpy(combos, build.m_boneCombos.data(), sizeof(uint16_t) * build.m_boneCombos.size());
        data->m_boneCombos.Set(combos);
        data->m_boneCombos.m_count = static_cast<uint32_t>(build.m_boneCombos.size());
    }

    // The lookup must name every vertex with VertexAt, otherwise the model vertices are laid out in slot order.
    uint32_t newSlots = static_cast<uint32_t>(build.m_lookup.size());
    bool newWide = newSlots > 0xFFFF;
    bool materialize = false;

    for (uint32_t i = 0; i < newSlots && !materialize; i++) {
        uint32_t source = build.m_lookup[i];
        materialize = newWide ? source != i : source > 0xFFFF;
    }

    if (materialize) {
        uint32_t modelVertices = data->m_vertices.m_count;
        M2Vertex* vertices = static_cast<M2Vertex*>(model->Alloc(&data->m_vertices, sizeof(M2Vertex) * newSlots));

        if (!vertices) {
            return nullptr;
        }

        for (uint32_t i = 0; i < newSlots; i++) {
            uint32_t source = build.m_lookup[i];

            if (source >= modelVertices) {
                LOG_WARN << "modern-assets: '" << name << "' skin names vertex " << source << " past the model";
                return nullptr;
            }

            vertices[i] = data->m_vertices[source];
            build.m_lookup[i] = i;
        }

        data->m_vertices.Set(vertices);
        data->m_vertices.m_count = newSlots;
    } else if (newWide && data->m_vertices.m_count < newSlots) {
        LOG_WARN << "modern-assets: '" << name << "' wide skin is larger than the model vertex array";
        return nullptr;
    }

    std::vector<uint16_t> lookup16(newSlots);

    for (uint32_t i = 0; i < newSlots; i++) {
        lookup16[i] = static_cast<uint16_t>(build.m_lookup[i]);
    }

    size_t total = (sizeof(M2SkinProfile) + 15) & ~static_cast<size_t>(15);
    total += (sizeof(uint16_t) * newSlots + 15) & ~static_cast<size_t>(15);
    total += (sizeof(uint16_t) * build.m_indices.size() + 15) & ~static_cast<size_t>(15);
    total += (sizeof(uint32_t) * build.m_bones.size() + 15) & ~static_cast<size_t>(15);
    total += (sizeof(M2SkinSection) * build.m_sections.size() + 15) & ~static_cast<size_t>(15);
    total += (sizeof(M2Batch) * batches.size() + 15) & ~static_cast<size_t>(15);

    if (total > 0x7FFFFFFF) {
        return nullptr;
    }

    uint8_t* memory = static_cast<uint8_t*>(SIMD::AllocA16(static_cast<uint32_t>(total), __FILE__, __LINE__));

    if (!memory) {
        return nullptr;
    }

    M2SkinProfile* skin = reinterpret_cast<M2SkinProfile*>(memory);
    memset(skin, 0, sizeof(M2SkinProfile));
    skin->m_magic = MAGIC_SKIN;
    skin->m_boneCountMax = maxBones;

    uint8_t* cursor = memory + ((sizeof(M2SkinProfile) + 15) & ~static_cast<size_t>(15));
    cursor = PlaceArray(cursor, skin->m_vertices, lookup16.data(), newSlots);
    cursor = PlaceArray(cursor, skin->m_indices, build.m_indices.data(), static_cast<uint32_t>(build.m_indices.size()));
    cursor = PlaceArray(cursor, skin->m_bones, reinterpret_cast<const ubyte4*>(build.m_bones.data()), static_cast<uint32_t>(build.m_bones.size()));
    cursor = PlaceArray(cursor, skin->m_skinSections, build.m_sections.data(), static_cast<uint32_t>(build.m_sections.size()));
    PlaceArray(cursor, skin->m_batches, batches.data(), static_cast<uint32_t>(batches.size()));

    if (build.m_split) {
        LOG_INFO << "modern-assets: '" << name << "' split sections over " << maxBones << " bones into " << build.m_sections.size() << " sections";
    }

    return skin;
}

class ModernM2Module : public Module {
    public:
    const char* Name() const override {
        return "ModernM2";
    }

    void OnInitializeGlobal() override {
        Fdid::BeginWarm();
    }
};

Module* GetModule() {
    static ModernM2Module module;
    return &module;
}

}
