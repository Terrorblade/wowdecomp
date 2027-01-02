#include "HoT/Models/PhysicsBones.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>
#include "Engine/Source/BlizzardCore/SFile2-Core.h"
#include "Engine/Source/Model2/M2Data.h"
#include "Engine/Source/Tempest/C44Matrix.h"
#include "HoT/Core/Log.h"
#include "HoT/Models/FileDataId.h"
#include "HoT/Models/ModernM2.h"

namespace HoT::Models {

// Chunk ids are multichar constants, so the bytes on disk read reversed ("SYHP").
static constexpr uint32_t PhysTag(const char (&s)[5]) {
    return (static_cast<uint32_t>(static_cast<uint8_t>(s[0])) << 24) | (static_cast<uint32_t>(static_cast<uint8_t>(s[1])) << 16) | (static_cast<uint32_t>(static_cast<uint8_t>(s[2])) << 8) | static_cast<uint32_t>(static_cast<uint8_t>(s[3]));
}

static const uint16_t PHYS_VERSION_MAX = 6;
static const uint32_t MAX_BODIES = 256;
static const uint32_t MAX_SHAPES = 4096;
static const uint32_t MAX_JOINTS = 1024;
static const uint16_t NO_BONE = 0xFFFF;

static const float GRAVITY = -10.0f;
static const float FREEZE_DISTANCE_SQ = 133.0f * 133.0f;
static const float PI = 3.14159265f;
static const float EPSILON = 1.0e-7f;

// Solver constants of the retail physics core.
static const float MAX_DRIVE_RATE = 45.0f;
static const uint32_t VELOCITY_ITERATIONS = 8;
static const uint32_t POSITION_ITERATIONS = 2;
static const uint32_t LIST_POSITION_ITERATIONS = 12;

enum PhysBodyType : uint8_t {
    BODY_DYNAMIC = 0,
    BODY_KINEMATIC = 1,
    BODY_STATIC = 2,
};

enum PhysShapeKind : uint8_t {
    SHAPE_NONE = 0,
    SHAPE_CAPSULE = 1,
    SHAPE_BOX = 2,
};

enum PhysJointKind : uint8_t {
    JOINT_SPHERICAL = 0,
    JOINT_SHOULDER = 1,
    JOINT_WELD = 2,
    JOINT_REVOLUTE = 3,
    JOINT_PRISMATIC = 4,
    JOINT_DISTANCE = 5,
};

struct Vec3 {
    float x;
    float y;
    float z;
};

struct Quat {
    float x;
    float y;
    float z;
    float w;
};

struct Mat33 {
    float m[3][3];
};

static inline Vec3 MakeVec(float x, float y, float z) {
    Vec3 v;
    v.x = x;
    v.y = y;
    v.z = z;
    return v;
}

static inline Vec3 operator+(const Vec3& a, const Vec3& b) {
    return MakeVec(a.x + b.x, a.y + b.y, a.z + b.z);
}

static inline Vec3 operator-(const Vec3& a, const Vec3& b) {
    return MakeVec(a.x - b.x, a.y - b.y, a.z - b.z);
}

static inline Vec3 operator-(const Vec3& a) {
    return MakeVec(-a.x, -a.y, -a.z);
}

static inline Vec3 operator*(const Vec3& a, float s) {
    return MakeVec(a.x * s, a.y * s, a.z * s);
}

static inline float Dot(const Vec3& a, const Vec3& b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

static inline Vec3 Cross(const Vec3& a, const Vec3& b) {
    return MakeVec(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}

static inline float Length(const Vec3& a) {
    return sqrtf(Dot(a, a));
}

static inline bool Finite(const Vec3& a) {
    return std::isfinite(a.x) && std::isfinite(a.y) && std::isfinite(a.z);
}

static inline Quat MakeQuat(float x, float y, float z, float w) {
    Quat q;
    q.x = x;
    q.y = y;
    q.z = z;
    q.w = w;
    return q;
}

static inline Quat Identity() {
    return MakeQuat(0.0f, 0.0f, 0.0f, 1.0f);
}

static inline Quat Mul(const Quat& a, const Quat& b) {
    return MakeQuat(a.w * b.x + b.w * a.x + a.y * b.z - a.z * b.y, a.w * b.y + b.w * a.y + a.z * b.x - a.x * b.z, a.w * b.z + b.w * a.z + a.x * b.y - a.y * b.x, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z);
}

static inline Quat Conj(const Quat& q) {
    return MakeQuat(-q.x, -q.y, -q.z, q.w);
}

static inline Quat Normalize(const Quat& q) {
    float lengthSq = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;

    if (!(lengthSq > EPSILON) || !std::isfinite(lengthSq)) {
        return Identity();
    }

    float inv = 1.0f / sqrtf(lengthSq);
    return MakeQuat(q.x * inv, q.y * inv, q.z * inv, q.w * inv);
}

static inline Vec3 Rotate(const Quat& q, const Vec3& v) {
    Vec3 u = MakeVec(q.x, q.y, q.z);
    Vec3 t = Cross(u, v) * 2.0f;
    return v + t * q.w + Cross(u, t);
}

// Rows of the 3.3.5 row vector matrix a quaternion stands for, so Rotate(q, X) is the a row.
static inline Vec3 RowX(const Quat& q) {
    return Rotate(q, MakeVec(1.0f, 0.0f, 0.0f));
}

static inline Vec3 RowY(const Quat& q) {
    return Rotate(q, MakeVec(0.0f, 1.0f, 0.0f));
}

static inline Vec3 RowZ(const Quat& q) {
    return Rotate(q, MakeVec(0.0f, 0.0f, 1.0f));
}

static Quat QuatFromRows(const Vec3& a, const Vec3& b, const Vec3& c) {
    float m00 = a.x;
    float m01 = b.x;
    float m02 = c.x;
    float m10 = a.y;
    float m11 = b.y;
    float m12 = c.y;
    float m20 = a.z;
    float m21 = b.z;
    float m22 = c.z;
    float trace = m00 + m11 + m22;
    Quat q;

    if (trace > 0.0f) {
        float s = sqrtf(trace + 1.0f) * 2.0f;
        q = MakeQuat((m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, 0.25f * s);
    } else if (m00 > m11 && m00 > m22) {
        float s = sqrtf(1.0f + m00 - m11 - m22) * 2.0f;
        q = MakeQuat(0.25f * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s);
    } else if (m11 > m22) {
        float s = sqrtf(1.0f + m11 - m00 - m22) * 2.0f;
        q = MakeQuat((m01 + m10) / s, 0.25f * s, (m12 + m21) / s, (m02 - m20) / s);
    } else {
        float s = sqrtf(1.0f + m22 - m00 - m11) * 2.0f;
        q = MakeQuat((m02 + m20) / s, (m12 + m21) / s, 0.25f * s, (m10 - m01) / s);
    }

    return Normalize(q);
}

static inline Vec3 MulMat(const Mat33& m, const Vec3& v) {
    return MakeVec(m.m[0][0] * v.x + m.m[0][1] * v.y + m.m[0][2] * v.z, m.m[1][0] * v.x + m.m[1][1] * v.y + m.m[1][2] * v.z, m.m[2][0] * v.x + m.m[2][1] * v.y + m.m[2][2] * v.z);
}

static Mat33 ZeroMat() {
    Mat33 m;
    memset(&m, 0, sizeof(m));
    return m;
}

static bool InvertMat(const Mat33& m, Mat33& out) {
    const float (*a)[3] = m.m;
    float c00 = a[1][1] * a[2][2] - a[1][2] * a[2][1];
    float c01 = a[1][2] * a[2][0] - a[1][0] * a[2][2];
    float c02 = a[1][0] * a[2][1] - a[1][1] * a[2][0];
    float det = a[0][0] * c00 + a[0][1] * c01 + a[0][2] * c02;

    if (!(fabsf(det) > 1.0e-30f) || !std::isfinite(det)) {
        return false;
    }

    float inv = 1.0f / det;
    out.m[0][0] = c00 * inv;
    out.m[0][1] = (a[0][2] * a[2][1] - a[0][1] * a[2][2]) * inv;
    out.m[0][2] = (a[0][1] * a[1][2] - a[0][2] * a[1][1]) * inv;
    out.m[1][0] = c01 * inv;
    out.m[1][1] = (a[0][0] * a[2][2] - a[0][2] * a[2][0]) * inv;
    out.m[1][2] = (a[0][2] * a[1][0] - a[0][0] * a[1][2]) * inv;
    out.m[2][0] = c02 * inv;
    out.m[2][1] = (a[0][1] * a[2][0] - a[0][0] * a[2][1]) * inv;
    out.m[2][2] = (a[0][0] * a[1][1] - a[0][1] * a[1][0]) * inv;

    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            if (!std::isfinite(out.m[i][j])) {
                return false;
            }
        }
    }

    return true;
}

static inline Vec3 RowA(const C44Matrix& m) {
    return MakeVec(m.a0, m.a1, m.a2);
}

static inline Vec3 RowB(const C44Matrix& m) {
    return MakeVec(m.b0, m.b1, m.b2);
}

static inline Vec3 RowC(const C44Matrix& m) {
    return MakeVec(m.c0, m.c1, m.c2);
}

static inline Vec3 RowD(const C44Matrix& m) {
    return MakeVec(m.d0, m.d1, m.d2);
}

// Inverse of a row vector affine matrix whose 3x3 part may carry scale.
static C44Matrix AffineInverseScaled(const C44Matrix& m) {
    Mat33 a;
    a.m[0][0] = m.a0;
    a.m[0][1] = m.a1;
    a.m[0][2] = m.a2;
    a.m[1][0] = m.b0;
    a.m[1][1] = m.b1;
    a.m[1][2] = m.b2;
    a.m[2][0] = m.c0;
    a.m[2][1] = m.c1;
    a.m[2][2] = m.c2;
    Mat33 inv;
    C44Matrix result;
    result.a3 = 0.0f;
    result.b3 = 0.0f;
    result.c3 = 0.0f;
    result.d3 = 1.0f;

    if (!InvertMat(a, inv)) {
        result.a0 = 1.0f;
        result.a1 = 0.0f;
        result.a2 = 0.0f;
        result.b0 = 0.0f;
        result.b1 = 1.0f;
        result.b2 = 0.0f;
        result.c0 = 0.0f;
        result.c1 = 0.0f;
        result.c2 = 1.0f;
        result.d0 = 0.0f;
        result.d1 = 0.0f;
        result.d2 = 0.0f;
        return result;
    }

    result.a0 = inv.m[0][0];
    result.a1 = inv.m[0][1];
    result.a2 = inv.m[0][2];
    result.b0 = inv.m[1][0];
    result.b1 = inv.m[1][1];
    result.b2 = inv.m[1][2];
    result.c0 = inv.m[2][0];
    result.c1 = inv.m[2][1];
    result.c2 = inv.m[2][2];
    result.d0 = -(m.d0 * inv.m[0][0] + m.d1 * inv.m[1][0] + m.d2 * inv.m[2][0]);
    result.d1 = -(m.d0 * inv.m[0][1] + m.d1 * inv.m[1][1] + m.d2 * inv.m[2][1]);
    result.d2 = -(m.d0 * inv.m[0][2] + m.d1 * inv.m[1][2] + m.d2 * inv.m[2][2]);
    return result;
}

static inline Vec3 TransformPoint(const Vec3& p, const C44Matrix& m) {
    return RowA(m) * p.x + RowB(m) * p.y + RowC(m) * p.z + RowD(m);
}

static float ReadFloat(const uint8_t* p, uint32_t offset, float fallback) {
    float value;
    memcpy(&value, p + offset, sizeof(value));
    return std::isfinite(value) ? value : fallback;
}

static uint32_t ReadU32(const uint8_t* p, uint32_t offset) {
    uint32_t value;
    memcpy(&value, p + offset, sizeof(value));
    return value;
}

static uint16_t ReadU16(const uint8_t* p, uint32_t offset) {
    uint16_t value;
    memcpy(&value, p + offset, sizeof(value));
    return value;
}

static Vec3 ReadVec(const uint8_t* p, uint32_t offset) {
    return MakeVec(ReadFloat(p, offset, 0.0f), ReadFloat(p, offset + 4, 0.0f), ReadFloat(p, offset + 8, 0.0f));
}

// A joint frame is three axis rows then the origin, all in the body's frame.
static void ReadFrame(const uint8_t* p, uint32_t offset, Quat& rotation, Vec3& position) {
    rotation = QuatFromRows(ReadVec(p, offset), ReadVec(p, offset + 12), ReadVec(p, offset + 24));
    position = ReadVec(p, offset + 36);
}

struct ChunkView {
    const uint8_t* m_data = nullptr;
    uint32_t m_count = 0;
    uint32_t m_stride = 0;

    const uint8_t* Record(uint32_t index) const {
        return this->m_data + static_cast<size_t>(index) * this->m_stride;
    }
};

struct PhysPolytope {
    Vec3 m_center;
    float m_volume;
};

struct PhysFile {
    uint16_t m_version = 0;
    uint32_t m_phyt = 0;
    ChunkView m_boxes;
    ChunkView m_capsules;
    ChunkView m_spheres;
    ChunkView m_shapes;
    ChunkView m_bodies;
    ChunkView m_sphericals;
    ChunkView m_shoulders;
    ChunkView m_welds;
    ChunkView m_revolutes;
    ChunkView m_prismatics;
    ChunkView m_distances;
    ChunkView m_joints;
    std::vector<PhysPolytope> m_polytopes;
};

struct PhysShape {
    uint8_t m_kind = SHAPE_NONE;
    bool m_sphere = false;
    Vec3 m_p0;
    Vec3 m_p1;
    float m_radius = 0.0f;
    Vec3 m_axes[3];
    Vec3 m_extents;
    float m_friction = 0.0f;
    float m_restitution = 0.0f;
    float m_density = 0.0f;
    float m_volume = 0.0f;
};

struct PhysBody {
    uint8_t m_type = BODY_KINEMATIC;
    bool m_listed = false;
    bool m_writes = false;
    bool m_hasDescendants = false;
    uint16_t m_bone = NO_BONE;
    uint16_t m_parent = 0;
    Vec3 m_position;
    Vec3 m_pivot;
    float m_gravityScale = 1.0f;
    float m_inertiaScale = 1.0f;
    float m_linearDamping = 0.0f;
    float m_angularDamping = 0.0f;
    float m_blend = 0.9f;
    float m_mass = 0.0f;
    float m_invMass = 0.0f;
    uint32_t m_shapeFirst = 0;
    uint32_t m_shapeCount = 0;
};

struct PhysJoint {
    uint8_t m_kind = JOINT_SPHERICAL;
    uint8_t m_mode = 0;
    bool m_limit = false;
    uint16_t m_bodyA = 0;
    uint16_t m_bodyB = 0;
    Vec3 m_anchorA;
    Vec3 m_anchorB;
    Quat m_frameA;
    Quat m_frameB;
    float m_lower = 0.0f;
    float m_upper = 0.0f;
    float m_cone = 0.0f;
    float m_hertz = 0.0f;
    float m_damping = 0.0f;
    float m_linearHertz = 0.0f;
    float m_linearDamping = 0.0f;
    float m_length = 0.0f;
    float m_maxTorque = 0.0f;
    float m_motorSpeed = 0.0f;
};

class PhysicsDef {
    public:
    std::vector<PhysBody> m_bodies;
    std::vector<PhysShape> m_shapes;
    std::vector<PhysJoint> m_joints;
    std::vector<uint32_t> m_jointSlots;
    std::vector<uint8_t> m_jointed;
    std::vector<uint16_t> m_shapeBody;
    std::vector<std::vector<int32_t>> m_bodyJoints;
    std::vector<uint16_t> m_order;
    std::vector<uint32_t> m_descendants;
    uint32_t m_jointCounts[6] = {};
    int32_t m_root = -1;
    uint32_t m_phyt = 0;
    uint32_t m_positionIterations = POSITION_ITERATIONS;
    bool m_jointList = false;
};

enum LimitState : uint8_t {
    LIMIT_OFF = 0,
    LIMIT_FREE = 1,
    LIMIT_LOWER = 2,
    LIMIT_UPPER = 3,
    LIMIT_LOCKED = 4,
};

struct SimBody {
    Vec3 m_x;
    Vec3 m_v;
    Vec3 m_w;
    Quat m_q;
    Vec3 m_origin;
    Vec3 m_com;
    float m_mass;
    float m_invMass;
    float m_inertiaTrace;
    Mat33 m_inertia;
    Mat33 m_invInertia;
    C44Matrix m_override;
    C44Matrix m_anim;
    C44Matrix m_delta;
    bool m_hasOverride;
};

static std::mutex s_logMutex;
static std::unordered_set<std::string> s_logged;

// True the first time a model and reason pair is seen, so a reloading model does not spam the log.
static bool FirstReport(const char* modelName, const char* reason) {
    std::string key = std::string(modelName ? modelName : "") + "|" + reason;
    std::lock_guard<std::mutex> lock(s_logMutex);
    return s_logged.insert(key).second;
}

static bool ReadWholeFile(const char* path, std::vector<uint8_t>& out) {
    SFileImpl* file = nullptr;

    if (!SFile::OpenEx(nullptr, path, 0, &file) || !file) {
        return false;
    }

    uint32_t size = SFileGetFileSize(file, nullptr);
    bool ok = false;

    if (size != 0 && size != 0xFFFFFFFFu) {
        out.resize(size);
        uint32_t read = 0;
        ok = SFileReadFile(file, out.data(), size, &read, nullptr, 0) != 0 && read == size;
    }

    SFileCloseFile(file);
    return ok;
}

static void SetChunk(ChunkView& view, const uint8_t* payload, uint32_t size, uint32_t stride) {
    view.m_data = payload;
    view.m_stride = stride;
    view.m_count = size / stride;
}

static bool ParsePolytopes(const uint8_t* payload, uint32_t size, PhysFile& file) {
    if (size < 4) {
        return false;
    }

    uint32_t count = ReadU32(payload, 0);
    uint64_t cursor = 4 + static_cast<uint64_t>(count) * 80;

    if (count > MAX_SHAPES || cursor > size) {
        return false;
    }

    file.m_polytopes.resize(count);

    for (uint32_t i = 0; i < count; i++) {
        const uint8_t* record = payload + 4 + static_cast<size_t>(i) * 80;
        uint64_t vertices = ReadU32(record, 0x00);
        uint64_t faces = ReadU32(record, 0x10);
        uint64_t edges = ReadU32(record, 0x28);
        cursor += vertices * 12 + faces * 16 + faces + edges * 4;

        if (cursor > size) {
            return false;
        }

        file.m_polytopes[i].m_center = ReadVec(record, 0x38);
        file.m_polytopes[i].m_volume = ReadFloat(record, 0x44, 0.0f);
    }

    return true;
}

static bool ParsePhysFile(const uint8_t* data, uint32_t size, PhysFile& file, std::string& error) {
    if (!data || size < 10 || ReadU32(data, 0) != PhysTag("PHYS")) {
        error = "not a PHYS file";
        return false;
    }

    uint32_t headerSize = ReadU32(data, 4);

    if (headerSize < 2 || headerSize > size - 8) {
        error = "bad PHYS header";
        return false;
    }

    file.m_version = ReadU16(data, 8);

    if (file.m_version > PHYS_VERSION_MAX) {
        error = "unsupported PHYS version " + std::to_string(file.m_version);
        return false;
    }

    uint32_t offset = 8 + headerSize;

    while (offset <= size && size - offset >= 8) {
        uint32_t tag = ReadU32(data, offset);
        uint32_t chunkSize = ReadU32(data, offset + 4);

        if (chunkSize > size - offset - 8) {
            error = "chunk runs past the end of the file";
            return false;
        }

        const uint8_t* payload = data + offset + 8;

        switch (tag) {
            case PhysTag("BOXS"):
                SetChunk(file.m_boxes, payload, chunkSize, 60);
                break;
            case PhysTag("CAPS"):
                SetChunk(file.m_capsules, payload, chunkSize, 28);
                break;
            case PhysTag("SPHS"):
                SetChunk(file.m_spheres, payload, chunkSize, 16);
                break;
            case PhysTag("PLYT"):
                if (!ParsePolytopes(payload, chunkSize, file)) {
                    error = "bad PLYT chunk";
                    return false;
                }

                break;
            case PhysTag("SHAP"):
                SetChunk(file.m_shapes, payload, chunkSize, 20);
                break;
            case PhysTag("SHP2"):
                SetChunk(file.m_shapes, payload, chunkSize, 32);
                break;
            case PhysTag("BODY"):
                SetChunk(file.m_bodies, payload, chunkSize, 28);
                break;
            case PhysTag("BDY2"):
                SetChunk(file.m_bodies, payload, chunkSize, 32);
                break;
            case PhysTag("BDY3"):
                SetChunk(file.m_bodies, payload, chunkSize, 44);
                break;
            case PhysTag("BDY4"):
                SetChunk(file.m_bodies, payload, chunkSize, 48);
                break;
            case PhysTag("SPHJ"):
                SetChunk(file.m_sphericals, payload, chunkSize, 28);
                break;
            case PhysTag("SHOJ"):
                SetChunk(file.m_shoulders, payload, chunkSize, 116);
                break;
            case PhysTag("SHJ2"):
                SetChunk(file.m_shoulders, payload, chunkSize, 124);
                break;
            case PhysTag("WELJ"):
                SetChunk(file.m_welds, payload, chunkSize, 104);
                break;
            case PhysTag("WLJ2"):
                SetChunk(file.m_welds, payload, chunkSize, 112);
                break;
            case PhysTag("WLJ3"):
                SetChunk(file.m_welds, payload, chunkSize, 116);
                break;
            case PhysTag("REVJ"):
                SetChunk(file.m_revolutes, payload, chunkSize, 112);
                break;
            case PhysTag("REV2"):
                SetChunk(file.m_revolutes, payload, chunkSize, 120);
                break;
            case PhysTag("PRSJ"):
                SetChunk(file.m_prismatics, payload, chunkSize, 120);
                break;
            case PhysTag("PRS2"):
                SetChunk(file.m_prismatics, payload, chunkSize, 128);
                break;
            case PhysTag("DSTJ"):
                SetChunk(file.m_distances, payload, chunkSize, 28);
                break;
            case PhysTag("JOIN"):
                SetChunk(file.m_joints, payload, chunkSize, 16);
                break;
            case PhysTag("PHYT"):
                if (chunkSize >= 4) {
                    file.m_phyt = ReadU32(payload, 0);
                }

                break;
            default:
                break;
        }

        offset += 8 + chunkSize;
    }

    if (!file.m_bodies.m_count) {
        error = "no bodies";
        return false;
    }

    if (file.m_bodies.m_count > MAX_BODIES || file.m_shapes.m_count > MAX_SHAPES || file.m_joints.m_count > MAX_JOINTS) {
        error = "too many bodies, shapes or joints";
        return false;
    }

    return true;
}

struct RawBody {
    uint16_t m_type = 0;
    uint16_t m_bone = NO_BONE;
    Vec3 m_position;
    uint32_t m_shapeIndex = 0;
    uint32_t m_shapeCount = 0;
    float m_gravityScale = 1.0f;
    float m_inertiaScale = 1.0f;
    float m_linearDamping = 0.0f;
    float m_angularDamping = 0.0f;
    float m_blend = 0.9f;
    uint16_t m_parent = 0;
};

// Upgrades BODY, BDY2 and BDY3 to the BDY4 fields the same way the retail client does.
static RawBody ReadBody(const ChunkView& view, uint32_t index) {
    const uint8_t* record = view.Record(index);
    RawBody body;
    body.m_type = ReadU16(record, 0);
    body.m_position = ReadVec(record, 4);

    if (view.m_stride >= 44) {
        body.m_bone = ReadU16(record, 2);
        body.m_shapeIndex = ReadU32(record, 16);
        body.m_shapeCount = ReadU32(record, 20);
        body.m_gravityScale = ReadFloat(record, 24, 1.0f);
        body.m_inertiaScale = ReadFloat(record, 28, 1.0f);
        body.m_linearDamping = ReadFloat(record, 32, 0.0f);
        body.m_angularDamping = ReadFloat(record, 36, 0.0f);

        if (view.m_stride >= 48) {
            body.m_blend = ReadFloat(record, 40, 0.9f);
            body.m_parent = ReadU16(record, 44);
        } else {
            body.m_parent = ReadU16(record, 40);
        }
    } else {
        body.m_bone = ReadU16(record, 16);
        body.m_shapeIndex = ReadU32(record, 20);
        body.m_shapeCount = ReadU32(record, 24);

        if (view.m_stride >= 32) {
            body.m_gravityScale = ReadFloat(record, 28, 1.0f);
        }
    }

    return body;
}

static bool ReadShape(const PhysFile& file, uint32_t index, PhysShape& shape) {
    const uint8_t* record = file.m_shapes.Record(index);
    uint16_t type = ReadU16(record, 0);
    uint16_t source = ReadU16(record, 2);
    shape = PhysShape();
    shape.m_friction = ReadFloat(record, 8, 0.0f);
    shape.m_restitution = ReadFloat(record, 12, 0.0f);
    shape.m_density = ReadFloat(record, 16, 0.0f);

    switch (type) {
        case 0: {
            if (source >= file.m_boxes.m_count) {
                return false;
            }

            const uint8_t* box = file.m_boxes.Record(source);
            shape.m_kind = SHAPE_BOX;
            Quat rotation = QuatFromRows(ReadVec(box, 0), ReadVec(box, 12), ReadVec(box, 24));
            shape.m_axes[0] = RowX(rotation);
            shape.m_axes[1] = RowY(rotation);
            shape.m_axes[2] = RowZ(rotation);
            shape.m_p0 = ReadVec(box, 36);
            shape.m_p1 = shape.m_p0;
            Vec3 extents = ReadVec(box, 48);
            shape.m_extents = MakeVec(fabsf(extents.x), fabsf(extents.y), fabsf(extents.z));
            shape.m_radius = Length(shape.m_extents);
            return true;
        }
        case 1: {
            if (source >= file.m_capsules.m_count) {
                return false;
            }

            const uint8_t* capsule = file.m_capsules.Record(source);
            shape.m_kind = SHAPE_CAPSULE;
            shape.m_p0 = ReadVec(capsule, 0);
            shape.m_p1 = ReadVec(capsule, 12);
            shape.m_radius = ReadFloat(capsule, 24, 0.0f);

            // Old exporters dropped pi from the capsule end caps, retail rescales the density to match.
            if (file.m_version <= 4) {
                float r = shape.m_radius;
                float cylinder = Length(shape.m_p1 - shape.m_p0) * PI * r * r;
                float sphere = r * r * r;
                float denominator = sphere * (4.0f / 3.0f) * PI + cylinder;

                if (denominator > EPSILON) {
                    shape.m_density = (sphere * (4.0f / 3.0f) + cylinder) * shape.m_density / denominator;
                }
            }

            return true;
        }
        case 2: {
            if (source >= file.m_spheres.m_count) {
                return false;
            }

            const uint8_t* sphere = file.m_spheres.Record(source);
            shape.m_kind = SHAPE_CAPSULE;
            shape.m_sphere = true;
            shape.m_p0 = ReadVec(sphere, 0);
            shape.m_p1 = shape.m_p0;
            shape.m_radius = ReadFloat(sphere, 12, 0.0f);
            return true;
        }
        case 3: {
            if (source >= file.m_polytopes.size()) {
                return false;
            }

            // Polytopes only add mass here, they do not collide.
            shape.m_kind = SHAPE_NONE;
            shape.m_volume = file.m_polytopes[source].m_volume;
            shape.m_p0 = file.m_polytopes[source].m_center;
            shape.m_p1 = shape.m_p0;
            return true;
        }
        default:
            return false;
    }
}

// M2PhysicsCreate body records (M2Physics.cpp 1105) and the PhysicsBodyReset body def (PhysicsInt.cpp 388).
static void BuildBody(const PhysFile& file, const RawBody& raw, const M2Data* data, PhysicsDef& def, PhysBody& body) {
    uint32_t boneCount = data->m_bones.m_count;
    body.m_bone = raw.m_bone < boneCount ? raw.m_bone : NO_BONE;
    body.m_position = raw.m_position;
    body.m_pivot = body.m_bone != NO_BONE ? MakeVec(data->m_bones[body.m_bone].m_pivot.x, data->m_bones[body.m_bone].m_pivot.y, data->m_bones[body.m_bone].m_pivot.z) : MakeVec(0.0f, 0.0f, 0.0f);
    body.m_gravityScale = raw.m_gravityScale;
    body.m_inertiaScale = raw.m_inertiaScale;
    body.m_linearDamping = raw.m_linearDamping;
    body.m_angularDamping = raw.m_angularDamping;
    body.m_blend = raw.m_blend;
    body.m_parent = raw.m_parent;
    body.m_type = raw.m_type == 0 ? BODY_KINEMATIC : (raw.m_type == 1 ? BODY_DYNAMIC : BODY_STATIC);
    body.m_shapeFirst = static_cast<uint32_t>(def.m_shapes.size());
    uint64_t first = raw.m_shapeIndex;
    uint64_t count = raw.m_shapeCount;

    if (first + count > file.m_shapes.m_count) {
        count = 0;
    }

    for (uint64_t i = 0; i < count; i++) {
        PhysShape shape;

        if (ReadShape(file, static_cast<uint32_t>(first + i), shape)) {
            def.m_shapes.push_back(shape);
        }
    }

    body.m_shapeCount = static_cast<uint32_t>(def.m_shapes.size()) - body.m_shapeFirst;

    // Retail turns a body with no shapes into a kinematic one.
    if (body.m_type != BODY_KINEMATIC && !body.m_shapeCount) {
        body.m_type = BODY_KINEMATIC;
    }
}

static bool BuildJoint(const PhysFile& file, uint32_t index, const PhysicsDef& def, PhysJoint& joint) {
    const uint8_t* record = file.m_joints.Record(index);
    uint32_t bodyA = ReadU32(record, 0);
    uint32_t bodyB = ReadU32(record, 4);
    uint16_t type = ReadU16(record, 12);
    uint16_t source = ReadU16(record, 14);
    uint32_t bodyCount = static_cast<uint32_t>(def.m_bodies.size());

    if (bodyA >= bodyCount || bodyB >= bodyCount || bodyA == bodyB) {
        return false;
    }

    if (def.m_bodies[bodyA].m_type != BODY_DYNAMIC && def.m_bodies[bodyB].m_type != BODY_DYNAMIC) {
        return false;
    }

    joint.m_bodyA = static_cast<uint16_t>(bodyA);
    joint.m_bodyB = static_cast<uint16_t>(bodyB);
    joint.m_frameA = Identity();
    joint.m_frameB = Identity();

    switch (type) {
        case JOINT_SPHERICAL:
        case JOINT_DISTANCE: {
            const ChunkView& view = type == JOINT_SPHERICAL ? file.m_sphericals : file.m_distances;

            if (source >= view.m_count) {
                return false;
            }

            const uint8_t* data = view.Record(source);
            joint.m_kind = static_cast<uint8_t>(type);
            joint.m_anchorA = ReadVec(data, 0);
            joint.m_anchorB = ReadVec(data, 12);

            if (type == JOINT_SPHERICAL) {
                joint.m_maxTorque = ReadFloat(data, 24, 0.0f);
            } else {
                joint.m_length = ReadFloat(data, 24, 0.0f);
            }

            return true;
        }
        case JOINT_SHOULDER: {
            if (source >= file.m_shoulders.m_count) {
                return false;
            }

            const uint8_t* data = file.m_shoulders.Record(source);
            joint.m_kind = JOINT_SHOULDER;
            ReadFrame(data, 0, joint.m_frameA, joint.m_anchorA);
            ReadFrame(data, 48, joint.m_frameB, joint.m_anchorB);
            float lowerDegrees = ReadFloat(data, 96, 0.0f);
            float upperDegrees = ReadFloat(data, 100, 0.0f);
            joint.m_lower = lowerDegrees * 0.017453292f;
            joint.m_upper = upperDegrees * 0.017453292f;
            joint.m_cone = ReadFloat(data, 104, 0.0f) * 0.017453292f;
            joint.m_maxTorque = ReadFloat(data, 108, 0.0f);
            joint.m_mode = data[112];
            joint.m_limit = upperDegrees > lowerDegrees;
            joint.m_hertz = file.m_shoulders.m_stride >= 124 ? ReadFloat(data, 116, 1.0f) : 1.0f;
            joint.m_damping = file.m_shoulders.m_stride >= 124 ? ReadFloat(data, 120, 0.7f) : 0.7f;
            return true;
        }
        case JOINT_WELD: {
            if (source >= file.m_welds.m_count) {
                return false;
            }

            const uint8_t* data = file.m_welds.Record(source);
            joint.m_kind = JOINT_WELD;
            ReadFrame(data, 0, joint.m_frameA, joint.m_anchorA);
            ReadFrame(data, 48, joint.m_frameB, joint.m_anchorB);
            joint.m_hertz = ReadFloat(data, 96, 0.0f);
            joint.m_damping = ReadFloat(data, 100, 0.0f);
            joint.m_linearHertz = file.m_welds.m_stride >= 112 ? ReadFloat(data, 104, 0.0f) : 0.0f;
            joint.m_linearDamping = file.m_welds.m_stride >= 112 ? ReadFloat(data, 108, 0.0f) : 0.0f;
            return true;
        }
        case JOINT_REVOLUTE: {
            if (source >= file.m_revolutes.m_count) {
                return false;
            }

            const uint8_t* data = file.m_revolutes.Record(source);
            joint.m_kind = JOINT_REVOLUTE;
            ReadFrame(data, 0, joint.m_frameA, joint.m_anchorA);
            ReadFrame(data, 48, joint.m_frameB, joint.m_anchorB);
            float lowerDegrees = ReadFloat(data, 96, 0.0f);
            float upperDegrees = ReadFloat(data, 100, 0.0f);
            float lower = lowerDegrees * 0.017453292f;
            float upper = upperDegrees * 0.017453292f;
            joint.m_lower = lower < -6.2831855f ? -6.2831855f : (lower > 6.2831855f ? 6.2831855f : lower);
            joint.m_upper = upper < joint.m_lower ? joint.m_lower : (upper > 6.2831855f ? 6.2831855f : upper);
            joint.m_maxTorque = ReadFloat(data, 104, 0.0f);
            joint.m_mode = data[108];
            joint.m_limit = upperDegrees > lowerDegrees;
            joint.m_motorSpeed = 0.0f;
            joint.m_hertz = file.m_revolutes.m_stride >= 120 ? ReadFloat(data, 112, 1.0f) : 1.0f;
            joint.m_damping = file.m_revolutes.m_stride >= 120 ? ReadFloat(data, 116, 0.7f) : 0.7f;
            return true;
        }
        case JOINT_PRISMATIC: {
            if (source >= file.m_prismatics.m_count) {
                return false;
            }

            const uint8_t* data = file.m_prismatics.Record(source);
            joint.m_kind = JOINT_PRISMATIC;
            ReadFrame(data, 0, joint.m_frameA, joint.m_anchorA);
            ReadFrame(data, 48, joint.m_frameB, joint.m_anchorB);
            joint.m_lower = ReadFloat(data, 96, 0.0f);
            joint.m_upper = ReadFloat(data, 100, 0.0f);
            joint.m_length = ReadFloat(data, 104, 0.0f);
            joint.m_maxTorque = ReadFloat(data, 108, 0.0f);
            joint.m_motorSpeed = ReadFloat(data, 112, 0.0f);
            joint.m_mode = data[116];
            joint.m_limit = joint.m_upper > joint.m_lower;
            joint.m_hertz = file.m_prismatics.m_stride >= 128 ? ReadFloat(data, 120, 0.0f) : 0.0f;
            joint.m_damping = file.m_prismatics.m_stride >= 128 ? ReadFloat(data, 124, 0.0f) : 0.0f;
            return true;
        }
        default:
            return false;
    }
}

static bool BuildDef(const PhysFile& file, const M2Data* data, PhysicsDef& def) {
    uint32_t bodyCount = file.m_bodies.m_count;
    def.m_bodies.resize(bodyCount);
    bool anyDynamic = false;

    for (uint32_t i = 0; i < bodyCount; i++) {
        BuildBody(file, ReadBody(file.m_bodies, i), data, def, def.m_bodies[i]);
        anyDynamic = anyDynamic || def.m_bodies[i].m_type == BODY_DYNAMIC;
    }

    if (!anyDynamic) {
        return false;
    }

    // PhysicsBodyReset (PhysicsInt.cpp 444): without a kinematic root the first kinematic body becomes the parent of all the others.
    uint32_t roots = 0;

    for (uint32_t i = 0; i < bodyCount; i++) {
        if (def.m_bodies[i].m_type == BODY_KINEMATIC && static_cast<int16_t>(def.m_bodies[i].m_parent) < 0) {
            roots++;
        }
    }

    if (!roots) {
        bool found = false;
        uint16_t root = 0;

        for (uint32_t i = 0; i < bodyCount; i++) {
            if (def.m_bodies[i].m_type == BODY_KINEMATIC && !found) {
                root = static_cast<uint16_t>(i);
                found = true;
                def.m_bodies[i].m_parent = 0x8000;
            } else {
                def.m_bodies[i].m_parent = root;
            }
        }
    }

    // Retail keeps each kinematic body followed by the dynamic bodies that name it as parent, the rest are simulated but never drawn.
    for (uint32_t i = 0; i < bodyCount; i++) {
        if (def.m_bodies[i].m_type != BODY_KINEMATIC) {
            continue;
        }

        if (def.m_bodies[i].m_parent & 0x4000) {
            def.m_root = static_cast<int32_t>(def.m_order.size());
        }

        def.m_order.push_back(static_cast<uint16_t>(i));

        if (static_cast<int16_t>(def.m_bodies[i].m_parent) >= 0) {
            continue;
        }

        for (uint32_t j = 0; j < bodyCount; j++) {
            if (def.m_bodies[j].m_type == BODY_DYNAMIC && def.m_bodies[j].m_parent == i) {
                def.m_order.push_back(static_cast<uint16_t>(j));
            }
        }
    }

    for (uint16_t index : def.m_order) {
        def.m_bodies[index].m_listed = true;
    }

    std::vector<uint8_t> jointed(static_cast<size_t>(bodyCount) * bodyCount, 0);

    for (uint32_t i = 0; i < file.m_joints.m_count; i++) {
        PhysJoint joint;

        if (!BuildJoint(file, i, def, joint)) {
            continue;
        }

        // Retail builds PHYT 4 models as an articulated list whose joint friction and motor force come out zero.
        if (file.m_phyt == 4) {
            joint.m_maxTorque = 0.0f;
        }

        jointed[static_cast<size_t>(joint.m_bodyA) * bodyCount + joint.m_bodyB] = 1;
        jointed[static_cast<size_t>(joint.m_bodyB) * bodyCount + joint.m_bodyA] = 1;
        def.m_jointSlots.push_back(def.m_jointCounts[joint.m_kind]++);
        def.m_joints.push_back(joint);
    }

    // PhysicsCoreWorldAddPair (PhysicsCore.cpp 2963) keeps shapes of one body and bodies across a joint apart, the rest is decided when contacts are made.
    def.m_jointed = jointed;
    def.m_shapeBody.assign(def.m_shapes.size(), 0);

    for (uint32_t i = 0; i < bodyCount; i++) {
        for (uint32_t s = 0; s < def.m_bodies[i].m_shapeCount; s++) {
            def.m_shapeBody[def.m_bodies[i].m_shapeFirst + s] = static_cast<uint16_t>(i);
        }
    }

    // PhysicsCoreCreateJoint puts each new joint at the head of both bodies' lists, so the lists run newest first.
    def.m_bodyJoints.resize(bodyCount);

    for (size_t j = def.m_joints.size(); j-- > 0;) {
        const PhysJoint& joint = def.m_joints[j];
        def.m_bodyJoints[joint.m_bodyB].push_back(static_cast<int32_t>(2 * j + 1));
        def.m_bodyJoints[joint.m_bodyA].push_back(static_cast<int32_t>(2 * j));
    }

    // Each drawn dynamic body overrides its bone, a later one on the same bone wins, and bones below it follow its motion.
    uint32_t boneCount = data->m_bones.m_count;
    std::vector<int32_t> owner(boneCount, -1);

    for (uint16_t index : def.m_order) {
        const PhysBody& body = def.m_bodies[index];

        if (body.m_type == BODY_DYNAMIC && body.m_bone != NO_BONE) {
            if (owner[body.m_bone] >= 0) {
                def.m_bodies[owner[body.m_bone]].m_writes = false;
            }

            owner[body.m_bone] = index;
            def.m_bodies[index].m_writes = true;
        }
    }

    for (uint32_t bone = 0; bone < boneCount; bone++) {
        if (owner[bone] >= 0) {
            continue;
        }

        uint32_t parent = data->m_bones[bone].m_parentIndex;

        for (uint32_t depth = 0; parent < boneCount && depth < boneCount; depth++) {
            if (owner[parent] >= 0) {
                def.m_descendants.push_back((bone << 16) | static_cast<uint32_t>(owner[parent]));
                def.m_bodies[owner[parent]].m_hasDescendants = true;
                break;
            }

            parent = data->m_bones[parent].m_parentIndex;
        }
    }

    return true;
}

PhysicsDef* CreatePhysicsDef(const ModernModel* model, const M2Data* data, const char* modelName) {
    if (!model || !data || !data->m_bones.m_count || data->m_bones.m_count > 0xFFFF) {
        return nullptr;
    }

    const std::vector<uint8_t>* embedded = PhysData(model);
    std::vector<uint8_t> loaded;
    const uint8_t* bytes = nullptr;
    uint32_t size = 0;

    if (embedded) {
        bytes = embedded->data();
        size = embedded->size() > 0xFFFFFFFFu ? 0xFFFFFFFFu : static_cast<uint32_t>(embedded->size());
    } else {
        uint32_t fileDataId = PhysFileId(model);

        if (!fileDataId) {
            return nullptr;
        }

        const char* path = Fdid::ResolveModel(fileDataId);

        if (!path) {
            if (FirstReport(modelName, "phys-id")) {
                LOG_INFO << "modern-assets: '" << modelName << "' physics FileDataID " << fileDataId << " is not in the listfile";
            }

            return nullptr;
        }

        if (!ReadWholeFile(path, loaded)) {
            if (FirstReport(modelName, "phys-file")) {
                LOG_INFO << "modern-assets: '" << modelName << "' physics file '" << path << "' is missing";
            }

            return nullptr;
        }

        bytes = loaded.data();
        size = static_cast<uint32_t>(loaded.size());
    }

    PhysFile file;
    std::string error;

    if (!ParsePhysFile(bytes, size, file, error)) {
        if (FirstReport(modelName, "phys-parse")) {
            LOG_WARN << "modern-assets: '" << modelName << "' physics rejected, " << error;
        }

        return nullptr;
    }

    // PHYT 2 is a phantom volume with no rigid bodies, and retail builds nothing for types above 4.
    if (file.m_phyt == 2 || file.m_phyt > 4) {
        return nullptr;
    }

    PhysicsDef* def = new PhysicsDef();
    def->m_positionIterations = file.m_phyt == 4 ? LIST_POSITION_ITERATIONS : POSITION_ITERATIONS;
    def->m_phyt = file.m_phyt;
    def->m_jointList = file.m_phyt == 4;

    if (!BuildDef(file, data, *def)) {
        delete def;
        return nullptr;
    }

    return def;
}

void DestroyPhysicsDef(PhysicsDef* def) {
    delete def;
}

static inline Vec3 ApplyInvInertia(const SimBody& body, const Vec3& v) {
    if (!body.m_invMass) {
        return MakeVec(0.0f, 0.0f, 0.0f);
    }

    return Rotate(body.m_q, MulMat(body.m_invInertia, Rotate(Conj(body.m_q), v)));
}

static inline float Component(const Vec3& v, int i) {
    return i == 0 ? v.x : (i == 1 ? v.y : v.z);
}

static inline Vec3 Hadamard(const Vec3& a, const Vec3& b) {
    return MakeVec(a.x * b.x, a.y * b.y, a.z * b.z);
}

static inline void SetColumn(Mat33& m, int c, const Vec3& v) {
    m.m[0][c] = v.x;
    m.m[1][c] = v.y;
    m.m[2][c] = v.z;
}

// Step values every retail solver routine reads from its solver data.
struct StepContext {
    float m_dt;
    float m_invDt;
    float m_ratio;
    bool m_warmStart;
};

// PhysicsCoreSafeInverse, 1/x unless |x| is under 0x1.f4p-117.
static inline float CoreSafeInverse(float value) {
    return fabsf(value) > 0x1.f4p-117f ? 1.0f / value : 0.0f;
}

// PhysicsCoreAtan2, the retail polynomial approximation.
static float CoreAtan2(float y, float x) {
    if (x == 0.0f) {
        if (y > 0.0f) {
            return 1.5707964f;
        }

        if (y == 0.0f) {
            return 0.0f;
        }

        return -1.5707964f;
    }

    float ratio = y / x;
    float result;

    if (fabsf(ratio) < 1.0f) {
        result = ratio / (ratio * 0.28f * ratio + 1.0f);

        if (x < 0.0f) {
            if (y < 0.0f) {
                return result - 3.1415927f;
            }

            return result + 3.1415927f;
        }
    } else {
        result = 1.5707964f - ratio / (ratio * ratio + 0.28f);

        if (y < 0.0f) {
            return result - 3.1415927f;
        }
    }

    return result;
}

// PhysicsCoreWrapAngle, used by the revolute joint.
static inline float CoreWrapAngle(float angle) {
    if (angle >= -6.2831855f) {
        if (angle > 6.2831855f) {
            angle = angle + -12.566371f;
        }
    } else {
        angle = angle + 12.566371f;
    }

    return angle;
}

// PhysicsCoreInverse33, all zero when the determinant is too small for CoreSafeInverse.
static Mat33 CoreInverse33(const Mat33& m) {
    const float (*a)[3] = m.m;
    float c00 = a[1][1] * a[2][2] - a[1][2] * a[2][1];
    float c01 = a[1][2] * a[2][0] - a[1][0] * a[2][2];
    float c02 = a[1][0] * a[2][1] - a[1][1] * a[2][0];
    float inv = CoreSafeInverse(a[0][0] * c00 + a[0][1] * c01 + a[0][2] * c02);
    Mat33 out;
    out.m[0][0] = c00 * inv;
    out.m[0][1] = (a[0][2] * a[2][1] - a[0][1] * a[2][2]) * inv;
    out.m[0][2] = (a[0][1] * a[1][2] - a[0][2] * a[1][1]) * inv;
    out.m[1][0] = c01 * inv;
    out.m[1][1] = (a[0][0] * a[2][2] - a[0][2] * a[2][0]) * inv;
    out.m[1][2] = (a[0][2] * a[1][0] - a[0][0] * a[1][2]) * inv;
    out.m[2][0] = c02 * inv;
    out.m[2][1] = (a[0][1] * a[2][0] - a[0][0] * a[2][1]) * inv;
    out.m[2][2] = (a[0][0] * a[1][1] - a[0][1] * a[1][0]) * inv;
    return out;
}

// PhysicsCoreRotationMatrix, the columns of R in the retail rounding order.
static void CoreRotationColumns(const Quat& q, Vec3 columns[3]) {
    float dx = q.x + q.x;
    float dy = q.y + q.y;
    float dz = q.z + q.z;
    float sx = dx * q.x;
    float sy = dy * q.y;
    float sz = dz * q.z;
    float d0 = (1.0f - sy) - sz;
    float d1 = (1.0f - sx) - sz;
    float d2 = (1.0f - sx) - sy;
    float cross0 = dz * q.x;
    float cross1 = dy * q.x;
    float cross2 = dz * q.y;
    float scaled0 = dy * q.w;
    float scaled1 = dz * q.w;
    float scaled2 = dx * q.w;
    columns[0] = MakeVec(d0, scaled1 + cross1, cross0 - scaled0);
    columns[1] = MakeVec(cross1 - scaled1, d1, scaled2 + cross2);
    columns[2] = MakeVec(scaled0 + cross0, cross2 - scaled2, d2);
}

// PhysicsCoreWorldInertia (PhysicsCore.cpp 5824), R * local * R^T for the body's current rotation.
static Mat33 WorldInvInertia(const SimBody& body) {
    Vec3 rows[3];
    CoreRotationColumns(body.m_q, rows);
    const Mat33& local = body.m_invInertia;
    const float r[3][3] = { { rows[0].x, rows[0].y, rows[0].z }, { rows[1].x, rows[1].y, rows[1].z }, { rows[2].x, rows[2].y, rows[2].z } };
    float m[3][3];

    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            m[i][j] = (r[2][i] * local.m[2][j] + r[1][i] * local.m[1][j]) + r[0][i] * local.m[0][j];
        }
    }

    Mat33 out;
    out.m[0][0] = (m[0][2] * r[2][0] + m[0][1] * r[1][0]) + m[0][0] * r[0][0];
    out.m[0][1] = (m[0][2] * r[2][1] + m[0][1] * r[1][1]) + m[0][0] * r[0][1];
    out.m[0][2] = (m[0][2] * r[2][2] + m[0][1] * r[1][2]) + m[0][0] * r[0][2];
    out.m[1][1] = (m[1][2] * r[2][1] + m[1][1] * r[1][1]) + m[1][0] * r[0][1];
    out.m[1][2] = (m[1][2] * r[2][2] + m[1][1] * r[1][2]) + m[1][0] * r[0][2];
    out.m[2][2] = (m[2][2] * r[2][2] + m[2][1] * r[1][2]) + m[2][0] * r[0][2];
    out.m[1][0] = out.m[0][1];
    out.m[2][0] = out.m[0][2];
    out.m[2][1] = out.m[1][2];
    return out;
}

// PhysicsCoreQuatDerivative (PhysicsCore.cpp 11873), the product (w, 0) * q without the half.
static inline Quat CoreQuatDerivative(const Quat& q, const Vec3& w) {
    return MakeQuat((q.w * w.x + q.z * w.y) + -q.y * w.z, (-q.z * w.x + q.w * w.y) + q.x * w.z, (q.y * w.x + -q.x * w.y) + q.w * w.z, (-q.x * w.x + -q.y * w.y) + -q.z * w.z);
}

// PhysicsCoreClampLength.
static inline Vec3 CoreClampLength(const Vec3& v, float maximum) {
    float lengthSq = Dot(v, v);
    return maximum * maximum < lengthSq && lengthSq > 0x1.f4p-117f ? v * (maximum / sqrtf(lengthSq)) : v;
}

// PhysicsCoreSlot7B8 (PhysicsCore.h 464), scalar.
struct ShoulderSolver {
    Vec3 m_anchorA;
    Quat m_frameA;
    Vec3 m_anchorB;
    Quat m_frameB;
    Vec3 m_localCenterA;
    Vec3 m_localCenterB;
    Vec3 m_linearImpulse;
    Vec3 m_angularImpulse;
    float m_twistImpulse;
    float m_swingImpulse;
    Vec3 m_skewA[3];
    Vec3 m_skewB[3];
    Vec3 m_armInertiaA[3];
    Vec3 m_armInertiaB[3];
    Vec3 m_twistAxis;
    Vec3 m_twistAngularA;
    Vec3 m_twistAngularB;
    Vec3 m_swingAxis;
    Vec3 m_swingAngularA;
    Vec3 m_swingAngularB;
    Mat33 m_pointMass;
    Mat33 m_angularMass;
    float m_twistMass;
    float m_swingMass;
    float m_maxTorque;
    Vec3 m_motorVelocity;
    Quat m_target;
    Vec3 m_angularBias;
    Vec3 m_gamma;
    float m_hertz;
    float m_damping;
    float m_lowerTwist;
    float m_upperTwist;
    float m_cone;
    uint8_t m_mode;
    uint8_t m_twistState;
    uint8_t m_swingState;
    float m_maxImpulse;
    Mat33 m_inertiaA;
    Mat33 m_inertiaB;
    bool m_initialized;
};

static inline Vec3 ShoulderRow(const Mat33& m, int r) {
    return MakeVec(m.m[r][0], m.m[r][1], m.m[r][2]);
}

// PhysicsCoreTransformRow, v.x * m0 + v.y * m1 + v.z * m2 in retail's summation order.
static inline Vec3 ShoulderTransformRow(const Vec3& v, const Vec3& m0, const Vec3& m1, const Vec3& m2) {
    return (m1 * v.y + m0 * v.x) + m2 * v.z;
}

static inline Vec3 ShoulderTransformMat(const Vec3& v, const Mat33& m) {
    return ShoulderTransformRow(v, ShoulderRow(m, 0), ShoulderRow(m, 1), ShoulderRow(m, 2));
}

// PhysicsCoreSkew, rows of the cross product matrix of p.
static inline void ShoulderSkew(const Vec3& p, Vec3* rows) {
    rows[0] = MakeVec(0.0f, -p.z, p.y);
    rows[1] = MakeVec(p.z, 0.0f, -p.x);
    rows[2] = MakeVec(-p.y, p.x, 0.0f);
}

// PhysicsCoreSkewRows, the negated cross product matrix of p.
static inline void ShoulderSkewRows(const Vec3& p, Vec3* rows) {
    rows[0] = MakeVec(0.0f, p.z, -p.y);
    rows[1] = MakeVec(-p.z, 0.0f, p.x);
    rows[2] = MakeVec(p.y, -p.x, 0.0f);
}

// PhysicsCoreRotationMatrix, the columns of the rotation matrix of q.
static inline void ShoulderRotationColumns(const Quat& q, Vec3* columns) {
    float x2 = q.x + q.x;
    float y2 = q.y + q.y;
    float z2 = q.z + q.z;
    columns[0] = MakeVec((1.0f - y2 * q.y) - z2 * q.z, z2 * q.w + y2 * q.x, z2 * q.x - y2 * q.w);
    columns[1] = MakeVec(y2 * q.x - z2 * q.w, (1.0f - x2 * q.x) - z2 * q.z, x2 * q.w + z2 * q.y);
    columns[2] = MakeVec(y2 * q.w + z2 * q.x, z2 * q.y - x2 * q.w, (1.0f - x2 * q.x) - y2 * q.y);
}

// Retail's inline normalize, no identity fallback.
static inline Quat ShoulderNormalize(const Quat& q) {
    float inv = 1.0f / sqrtf((q.z * q.z + q.w * q.w) + (q.x * q.x + q.y * q.y));
    return MakeQuat(inv * q.x, inv * q.y, inv * q.z, inv * q.w);
}

// The (w, 0) * q product of the twist and swing position steps, in retail's lane order.
static inline Quat ShoulderSpinWorld(const Quat& q, const Vec3& w) {
    return MakeQuat((w.y * q.z + w.x * q.w) + w.z * -q.y, (w.y * q.w + w.x * -q.z) + w.z * q.x, (w.y * -q.x + w.x * q.y) + w.z * q.w, (w.y * -q.y + w.x * -q.x) + w.z * -q.z);
}

// The q * (d, 0) product of the point position step, in retail's lane order.
static inline Quat ShoulderSpinLocal(const Quat& q, const Vec3& d) {
    return MakeQuat((d.x * q.w + d.y * -q.z) + d.z * q.y, (d.x * q.z + d.y * q.w) + d.z * -q.x, (d.x * -q.y + d.y * q.x) + d.z * q.w, (d.x * -q.x + d.y * -q.y) + d.z * -q.z);
}

static inline Quat ShoulderStepA(const Quat& q, const Quat& p) {
    return MakeQuat(q.x - p.x * 0.5f, q.y - p.y * 0.5f, q.z - p.z * 0.5f, q.w - p.w * 0.5f);
}

static inline Quat ShoulderStepB(const Quat& q, const Quat& p) {
    return MakeQuat(p.x * 0.5f + q.x, p.y * 0.5f + q.y, p.z * 0.5f + q.z, p.w * 0.5f + q.w);
}

// Twist angle of the relative frame about its z axis, wrapped to [-pi, pi].
static inline float ShoulderTwistAngle(const Quat& relative) {
    float twist = CoreAtan2(relative.z, relative.w);
    twist = twist + twist;

    if (twist >= -3.1415927f) {
        if (twist > 3.1415927f) {
            twist = twist + -6.2831855f;
        }
    } else {
        twist = twist + 6.2831855f;
    }

    return twist;
}

// World twist axis, the derivative of the twist angle, scaled by 1 / (z^2 + w^2).
static inline Vec3 ShoulderTwistAxis(const Quat& relative, const Quat& frameA) {
    float lengthSq = relative.z * relative.z + relative.w * relative.w;
    Vec3 localAxis = MakeVec(relative.y * relative.w + relative.z * relative.x, -relative.x * relative.w + relative.z * relative.y, relative.w * relative.w + relative.z * relative.z);
    return Rotate(frameA, localAxis) * CoreSafeInverse(lengthSq);
}

// Local inverse inertia as PhysicsCoreJointPrepare copies it to the base, zero for non dynamic bodies like ApplyInvInertia.
static inline Mat33 ShoulderLocalInertia(const SimBody& body) {
    return body.m_invMass ? body.m_invInertia : ZeroMat();
}

// Local inertia applied in world space, Rotate(q, I * InvRotate(q, v)).
static inline Vec3 ShoulderWorldInertia(const Quat& q, const Mat33& inertia, const Vec3& v) {
    return Rotate(q, ShoulderTransformMat(Rotate(Conj(q), v), inertia));
}

// One body's half of the point K matrix, G^T I G with G rows = arm.
static void ShoulderPointK(const Vec3* arm, const Mat33& inertia, Vec3* k) {
    Vec3 i0 = ShoulderRow(inertia, 0);
    Vec3 i1 = ShoulderRow(inertia, 1);
    Vec3 i2 = ShoulderRow(inertia, 2);
    Vec3 p0 = (i2 * arm[2].x + i1 * arm[1].x) + i0 * arm[0].x;
    Vec3 p1 = (i2 * arm[2].y + i1 * arm[1].y) + i0 * arm[0].y;
    Vec3 p2 = (i2 * arm[2].z + i1 * arm[1].z) + i0 * arm[0].z;
    k[0] = (arm[2] * p0.z + arm[1] * p0.y) + arm[0] * p0.x;
    float k11 = (arm[2].y * p1.z + arm[1].y * p1.y) + arm[0].y * p1.x;
    float k12 = (arm[2].z * p1.z + arm[1].z * p1.y) + arm[0].z * p1.x;
    float k22 = (arm[2].z * p2.z + arm[1].z * p2.y) + arm[0].z * p2.x;
    k[1] = MakeVec(k[0].y, k11, k12);
    k[2] = MakeVec(k[0].z, k12, k22);
}

// PhysicsCoreJointInit case 7 (PhysicsCore.cpp 1459), run once on the zeroed solver.
static void ShoulderInit(const PhysJoint& joint, ShoulderSolver& s) {
    s.m_frameA = joint.m_frameA;
    s.m_frameB = joint.m_frameB;
    s.m_twistImpulse = 0.0f;
    s.m_swingImpulse = 0.0f;
    s.m_linearImpulse = MakeVec(0.0f, 0.0f, 0.0f);
    s.m_angularImpulse = MakeVec(0.0f, 0.0f, 0.0f);
    s.m_target = MakeQuat(0.0f, 0.0f, 0.0f, 1.0f);
    s.m_maxTorque = joint.m_maxTorque;
    s.m_motorVelocity = MakeVec(0.0f, 0.0f, 0.0f);
    s.m_lowerTwist = joint.m_lower;
    s.m_upperTwist = joint.m_upper;
    float angle = joint.m_cone;
    float limit = 0.17453292f;

    if (angle >= 0.17453292f) {
        limit = angle <= 2.9670599f ? angle : 2.9670599f;
    }

    s.m_cone = limit;
    s.m_mode = joint.m_mode;
    s.m_twistState = joint.m_limit ? 1 : 0;
    s.m_swingState = 1;
    s.m_twistMass = 0.0f;
    s.m_swingMass = 0.0f;
    s.m_hertz = joint.m_hertz;
    s.m_damping = joint.m_damping;
    s.m_initialized = true;
}

// PhysicsCoreJoint7B8Prepare (PhysicsCore.cpp 10848).
static void ShoulderPrepare(const PhysJoint& joint, SimBody& a, SimBody& b, ShoulderSolver& s, const StepContext& ctx, float scale) {
    if (!s.m_initialized) {
        ShoulderInit(joint, s);
    }

    // PhysicsCoreJointScaleAnchor multiplies the point frames by the model scale.
    s.m_anchorA = joint.m_anchorA * scale;
    s.m_anchorB = joint.m_anchorB * scale;
    s.m_localCenterA = a.m_com;
    s.m_localCenterB = b.m_com;
    Vec3 axisZ = MakeVec(0.0f, 0.0f, 1.0f);
    Vec3 zero = MakeVec(0.0f, 0.0f, 0.0f);
    float invMassA = a.m_invMass;
    float invMassB = b.m_invMass;
    s.m_inertiaA = WorldInvInertia(a);
    s.m_inertiaB = WorldInvInertia(b);
    const Mat33& inertiaA = s.m_inertiaA;
    const Mat33& inertiaB = s.m_inertiaB;
    Vec3 inertiaA0 = ShoulderRow(inertiaA, 0);
    Vec3 inertiaA1 = ShoulderRow(inertiaA, 1);
    Vec3 inertiaA2 = ShoulderRow(inertiaA, 2);
    Vec3 inertiaB0 = ShoulderRow(inertiaB, 0);
    Vec3 inertiaB1 = ShoulderRow(inertiaB, 1);
    Vec3 inertiaB2 = ShoulderRow(inertiaB, 2);
    Quat rotationA = a.m_q;
    Quat rotationB = b.m_q;
    uint8_t mode = s.m_mode;
    float dt = ctx.m_dt;

    if (!mode) {
        s.m_angularMass = ZeroMat();
        s.m_angularBias = zero;
        s.m_angularImpulse = zero;
        s.m_maxImpulse = 0.0f;
        s.m_gamma = zero;
    } else {
        Mat33 sum;

        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) {
                sum.m[r][c] = inertiaA.m[r][c] + inertiaB.m[r][c];
            }
        }

        s.m_angularMass = CoreInverse33(sum);

        if (mode != 1) {
            s.m_maxImpulse = s.m_maxTorque;
            s.m_angularBias = -Rotate(rotationA, s.m_motorVelocity);
            s.m_gamma = zero;
        } else {
            Quat relative = Mul(Conj(rotationA), rotationB);
            Quat target = s.m_target;
            float dot = (relative.w * target.w + relative.z * target.z) + (relative.y * target.y + relative.x * target.x);

            if (dot < 0.0f) {
                relative = MakeQuat(-relative.x, -relative.y, -relative.z, -relative.w);
            }

            Quat difference = MakeQuat(target.x - relative.x, target.y - relative.y, target.z - relative.z, target.w - relative.w);
            Quat inverseRelative = Conj(relative);
            float omega = (3.1415927f * 2.0f) * s.m_hertz;
            Quat product = Mul(difference, inverseRelative);
            Vec3 error = MakeVec(product.x * 2.0f, product.y * 2.0f, product.z * 2.0f);
            Vec3 diagonal = MakeVec(s.m_angularMass.m[0][0], s.m_angularMass.m[1][1], s.m_angularMass.m[2][2]);
            Vec3 stiffness = diagonal * (omega * omega);
            Vec3 damping = diagonal * ((s.m_damping * 2.0f) * omega);
            Vec3 gamma = MakeVec(CoreSafeInverse((damping.x + stiffness.x * dt) * dt), CoreSafeInverse((damping.y + stiffness.y * dt) * dt), CoreSafeInverse((damping.z + stiffness.z * dt) * dt));
            s.m_gamma = gamma;
            Vec3 beta = Hadamard(gamma * dt, stiffness);
            Mat33 soft = sum;
            soft.m[0][0] = gamma.x + sum.m[0][0];
            soft.m[1][1] = gamma.y + sum.m[1][1];
            soft.m[2][2] = gamma.z + sum.m[2][2];
            s.m_angularBias = Hadamard(-Rotate(rotationA, error), beta);
            s.m_angularMass = CoreInverse33(soft);
            s.m_maxImpulse = 0x1.fffffep+127f;
        }
    }

    Quat frameA = Mul(rotationA, s.m_frameA);
    Quat frameB = Mul(rotationB, s.m_frameB);
    Vec3 twistA = Rotate(frameA, axisZ);
    Vec3 twistB = Rotate(frameB, axisZ);
    Vec3 swingAxis = Cross(twistA, twistB);
    float cosine = Dot(twistB, twistA);
    float sine = Dot(swingAxis, swingAxis);

    if (sine > 1.1754944e-35f) {
        sine = sqrtf(sine);
        swingAxis = swingAxis * (1.0f / sine);
    }

    float swing = CoreAtan2(sine, cosine);
    uint8_t twistState = s.m_twistState;

    if (twistState) {
        Quat relative = Mul(Conj(frameA), frameB);
        float twist = ShoulderTwistAngle(relative);
        float lower = s.m_lowerTwist;
        bool active = true;

        if (fabsf(s.m_upperTwist - lower) < 0.069813170f) {
            s.m_twistState = 4;
        } else if (twist <= lower) {
            if (twistState != 2) {
                s.m_twistState = 2;
                s.m_twistImpulse = 0.0f;
            }
        } else if (twist < s.m_upperTwist) {
            s.m_twistState = 1;
            s.m_twistImpulse = 0.0f;
            active = false;
        } else if (twistState != 3) {
            s.m_twistState = 3;
            s.m_twistImpulse = 0.0f;
        }

        // Past 170 degrees of swing the twist axis is undefined and the previous one is kept.
        if (active && swing < 2.9670599f) {
            Vec3 axis = ShoulderTwistAxis(relative, frameA);
            s.m_twistAxis = axis;
            Vec3 angularA = ShoulderTransformRow(axis, inertiaA0, inertiaA1, inertiaA2);
            Vec3 angularB = ShoulderTransformRow(axis, inertiaB0, inertiaB1, inertiaB2);
            s.m_twistAngularA = angularA;
            s.m_twistAngularB = angularB;
            s.m_twistMass = CoreSafeInverse(Dot(angularB + angularA, axis));
        }
    } else {
        s.m_twistImpulse = 0.0f;
    }

    if (swing < s.m_cone) {
        s.m_swingState = 1;
        s.m_swingImpulse = 0.0f;
    } else {
        if (s.m_swingState != 3) {
            s.m_swingState = 3;
            s.m_swingImpulse = 0.0f;
        }

        s.m_swingAxis = swingAxis;
        Vec3 angularB = ShoulderTransformRow(swingAxis, inertiaB0, inertiaB1, inertiaB2);
        Vec3 angularA = ShoulderTransformRow(swingAxis, inertiaA0, inertiaA1, inertiaA2);
        s.m_swingAngularB = angularB;
        s.m_swingAngularA = angularA;
        s.m_swingMass = CoreSafeInverse(Dot(angularB + angularA, swingAxis));
    }

    Vec3 anchorA = Rotate(rotationA, s.m_anchorA - s.m_localCenterA);
    Vec3 anchorB = Rotate(rotationB, s.m_anchorB - s.m_localCenterB);
    ShoulderSkew(anchorA, s.m_skewA);
    ShoulderSkew(anchorB, s.m_skewB);

    for (int i = 0; i < 3; i++) {
        s.m_armInertiaA[i] = ShoulderTransformRow(s.m_skewA[i], inertiaA0, inertiaA1, inertiaA2) * -1.0f;
    }

    for (int i = 0; i < 3; i++) {
        s.m_armInertiaB[i] = ShoulderTransformRow(s.m_skewB[i], inertiaB0, inertiaB1, inertiaB2) * -1.0f;
    }

    float massSum = invMassB + invMassA;
    Vec3 k[3];

    for (int i = 0; i < 3; i++) {
        k[i] = ShoulderTransformRow(s.m_armInertiaB[i], s.m_skewB[0], s.m_skewB[1], s.m_skewB[2]) + ShoulderTransformRow(s.m_armInertiaA[i], s.m_skewA[0], s.m_skewA[1], s.m_skewA[2]);
    }

    k[0].x = massSum + k[0].x;
    k[1].y = massSum + k[1].y;
    k[2].z = massSum + k[2].z;
    Mat33 pointK;

    for (int r = 0; r < 3; r++) {
        pointK.m[r][0] = k[r].x;
        pointK.m[r][1] = k[r].y;
        pointK.m[r][2] = k[r].z;
    }

    s.m_pointMass = CoreInverse33(pointK);

    if (ctx.m_warmStart) {
        float ratio = ctx.m_ratio;
        s.m_linearImpulse = s.m_linearImpulse * ratio;
        s.m_angularImpulse = s.m_angularImpulse * ratio;
        s.m_twistImpulse = ratio * s.m_twistImpulse;
        s.m_swingImpulse = ratio * s.m_swingImpulse;
        a.m_v = a.m_v - s.m_linearImpulse * invMassA;
        Vec3 linear = s.m_linearImpulse;
        Vec3 angular = s.m_angularImpulse;
        a.m_w = a.m_w - (ShoulderTransformRow(angular, inertiaA0, inertiaA1, inertiaA2) + ShoulderTransformRow(linear, s.m_armInertiaA[0], s.m_armInertiaA[1], s.m_armInertiaA[2]));
        a.m_w = a.m_w - (s.m_twistAngularA * s.m_twistImpulse + s.m_swingAngularA * s.m_swingImpulse);
        b.m_v = s.m_linearImpulse * invMassB + b.m_v;
        b.m_w = (ShoulderTransformRow(angular, inertiaB0, inertiaB1, inertiaB2) + ShoulderTransformRow(linear, s.m_armInertiaB[0], s.m_armInertiaB[1], s.m_armInertiaB[2])) + b.m_w;
        b.m_w = (s.m_twistAngularB * s.m_twistImpulse + s.m_swingAngularB * s.m_swingImpulse) + b.m_w;
    } else {
        s.m_linearImpulse = zero;
        s.m_angularImpulse = zero;
        s.m_twistImpulse = 0.0f;
        s.m_swingImpulse = 0.0f;
    }
}

// PhysicsCoreJoint7B8SolveVelocity (PhysicsCore.cpp 10693).
static void ShoulderSolveVelocity(const PhysJoint& joint, SimBody& a, SimBody& b, ShoulderSolver& s, const StepContext& ctx) {
    (void)joint;
    Vec3 previous = s.m_angularImpulse;
    float maxImpulse = s.m_maxImpulse * ctx.m_dt;
    Vec3 angularB = b.m_w;
    Vec3 angularA = a.m_w;
    Vec3 linearA = a.m_v;
    Vec3 linearB = b.m_v;
    float invMassA = a.m_invMass;
    float invMassB = b.m_invMass;
    Vec3 bias = ((angularB - angularA) + s.m_angularBias) + Hadamard(previous, s.m_gamma);
    Vec3 impulse = -ShoulderTransformMat(bias, s.m_angularMass) + previous;
    float lengthSq = Dot(impulse, impulse);

    // Retail scales by a Newton refined rsqrt estimate, the exact inverse square root is used here.
    if (maxImpulse * maxImpulse < lengthSq) {
        impulse = impulse * (1.0f / sqrtf(lengthSq)) * maxImpulse;
    }

    uint8_t limitState = s.m_twistState;
    s.m_angularImpulse = impulse;
    Vec3 delta = impulse - previous;
    Vec3 omegaA = angularA - ShoulderTransformMat(delta, s.m_inertiaA);
    Vec3 omegaB = angularB + ShoulderTransformMat(delta, s.m_inertiaB);

    if (limitState >= 2) {
        float relative = Dot(omegaB - omegaA, s.m_twistAxis);
        float lambda = -s.m_twistMass * relative;

        if (limitState == 4) {
            s.m_twistImpulse = lambda + s.m_twistImpulse;
        } else if (limitState == 2 || limitState == 3) {
            float accumulated = s.m_twistImpulse;
            float total = accumulated + lambda;
            float clamped = limitState == 2 ? (total > 0.0f ? total : 0.0f) : (total < 0.0f ? total : 0.0f);
            s.m_twistImpulse = clamped;
            lambda = clamped - accumulated;
        }

        omegaB = omegaB + s.m_twistAngularB * lambda;
        omegaA = omegaA - s.m_twistAngularA * lambda;
    }

    if (s.m_swingState == 3) {
        float relative = Dot(omegaB - omegaA, s.m_swingAxis);
        float accumulated = s.m_swingImpulse;
        float total = -s.m_swingMass * relative + accumulated;
        float clamped = total < 0.0f ? total : 0.0f;
        s.m_swingImpulse = clamped;
        float lambda = clamped - accumulated;
        omegaB = omegaB + s.m_swingAngularB * lambda;
        omegaA = omegaA - s.m_swingAngularA * lambda;
    }

    Vec3 error = -((ShoulderTransformRow(omegaB, s.m_skewB[0], s.m_skewB[1], s.m_skewB[2]) + (linearB - linearA)) - ShoulderTransformRow(omegaA, s.m_skewA[0], s.m_skewA[1], s.m_skewA[2]));
    Vec3 linear = ShoulderTransformMat(error, s.m_pointMass);
    s.m_linearImpulse = linear + s.m_linearImpulse;
    Vec3 angularOutB = ShoulderTransformRow(linear, s.m_armInertiaB[0], s.m_armInertiaB[1], s.m_armInertiaB[2]);
    Vec3 angularOutA = omegaA - ShoulderTransformRow(linear, s.m_armInertiaA[0], s.m_armInertiaA[1], s.m_armInertiaA[2]);
    a.m_v = linearA - linear * invMassA;
    a.m_w = angularOutA;
    b.m_v = linear * invMassB + linearB;
    b.m_w = angularOutB + omegaB;
}

// PhysicsCoreJoint7B8SolvePosition (PhysicsCore.cpp 11342).
static bool ShoulderSolvePosition(const PhysJoint& joint, SimBody& a, SimBody& b, ShoulderSolver& s, const StepContext& ctx, float scale) {
    (void)joint;
    (void)ctx;
    (void)scale;
    Quat rotationA = a.m_q;
    Vec3 centerA = a.m_x;
    Quat rotationB = b.m_q;
    Vec3 centerB = b.m_x;
    float invMassA = a.m_invMass;
    float invMassB = b.m_invMass;
    Mat33 inertiaA = ShoulderLocalInertia(a);
    Mat33 inertiaB = ShoulderLocalInertia(b);
    Vec3 axisZ = MakeVec(0.0f, 0.0f, 1.0f);
    Quat frameA = Mul(rotationA, s.m_frameA);
    Quat frameB = Mul(rotationB, s.m_frameB);
    Vec3 twistA = Rotate(frameA, axisZ);
    Vec3 twistB = Rotate(frameB, axisZ);
    Vec3 swingCross = Cross(twistA, twistB);
    float sine = sqrtf(Dot(swingCross, swingCross));
    float cosine = Dot(twistB, twistA);
    uint8_t twistState = s.m_twistState;

    if (twistState && CoreAtan2(sine, cosine) < 2.9670599f) {
        Quat relative = Mul(Conj(frameA), frameB);
        float twist = ShoulderTwistAngle(relative);
        Vec3 axis = ShoulderTwistAxis(relative, frameA);
        Vec3 worldA = ShoulderWorldInertia(rotationA, inertiaA, axis);
        Vec3 worldB = ShoulderWorldInertia(rotationB, inertiaB, axis);
        float mass = CoreSafeInverse(Dot(worldB + worldA, axis));
        float impulse = 0.0f;

        // The live twist picks the side, only the locked state comes from prepare.
        if (twistState == 4) {
            float correction = -0.52359879f;

            if (twist >= -0.52359879f) {
                correction = 0.52359879f;

                if (twist <= 0.52359879f) {
                    correction = twist;
                }
            }

            impulse = -mass * (correction * 0.2f);
        } else if (twist <= s.m_lowerTwist) {
            float error = twist - s.m_lowerTwist + 0.034906585f;
            float correction = -0.52359879f;

            if (error >= -0.52359879f) {
                correction = fminf(error, 0.0f);
            }

            impulse = -mass * (correction * 0.2f);
        } else if (twist >= s.m_upperTwist) {
            float error = twist - s.m_upperTwist - 0.034906585f;
            float correction = error >= 0.0f ? fminf(error, 0.52359879f) : 0.0f;
            impulse = -mass * (correction * 0.2f);
        }

        Vec3 angularB = worldB * impulse;
        Vec3 angularA = worldA * impulse;
        rotationA = ShoulderNormalize(ShoulderStepA(rotationA, ShoulderSpinWorld(rotationA, angularA)));
        rotationB = ShoulderNormalize(ShoulderStepB(rotationB, ShoulderSpinWorld(rotationB, angularB)));
    }

    Quat swingFrameA = Mul(rotationA, s.m_frameA);
    Quat swingFrameB = Mul(rotationB, s.m_frameB);
    Vec3 swingTwistA = Rotate(swingFrameA, axisZ);
    Vec3 swingTwistB = Rotate(swingFrameB, axisZ);
    Vec3 swingAxis = Cross(swingTwistA, swingTwistB);
    float swingCosine = Dot(swingTwistB, swingTwistA);
    float swingSine = 0.0f;
    float swingLengthSq = Dot(swingAxis, swingAxis);

    if (swingLengthSq > 1.1754944e-35f) {
        swingSine = sqrtf(swingLengthSq);
        swingAxis = swingAxis * (1.0f / swingSine);
    }

    float swing = CoreAtan2(swingSine, swingCosine);
    float swingLimit = s.m_cone;

    if (swing >= swingLimit) {
        Vec3 worldA = ShoulderWorldInertia(rotationA, inertiaA, swingAxis);
        Vec3 worldB = ShoulderWorldInertia(rotationB, inertiaB, swingAxis);
        float error = swing - swingLimit - 0.034906585f;
        float mass = CoreSafeInverse(Dot(worldB + worldA, swingAxis));
        float correction = 0.0f;

        if (error >= 0.0f) {
            correction = fminf(error, 0.52359879f);
        }

        float impulse = -mass * (correction * 0.2f);
        Vec3 angularB = worldB * impulse;
        Vec3 angularA = worldA * impulse;
        rotationA = ShoulderNormalize(ShoulderStepA(rotationA, ShoulderSpinWorld(rotationA, angularA)));
        rotationB = ShoulderNormalize(ShoulderStepB(rotationB, ShoulderSpinWorld(rotationB, angularB)));
    }

    Vec3 matrixA[3];
    Vec3 matrixB[3];
    ShoulderRotationColumns(rotationA, matrixA);
    ShoulderRotationColumns(rotationB, matrixB);
    Vec3 localAnchorA = s.m_anchorA - s.m_localCenterA;
    Vec3 localAnchorB = s.m_anchorB - s.m_localCenterB;
    Vec3 skewA[3];
    Vec3 skewB[3];
    ShoulderSkewRows(localAnchorA, skewA);
    ShoulderSkewRows(localAnchorB, skewB);
    Vec3 armA[3];
    Vec3 armB[3];

    for (int i = 0; i < 3; i++) {
        armA[i] = ShoulderTransformRow(skewA[i], matrixA[0], matrixA[1], matrixA[2]);
        armB[i] = ShoulderTransformRow(skewB[i], matrixB[0], matrixB[1], matrixB[2]);
    }

    float massSum = invMassB + invMassA;
    Vec3 kA[3];
    Vec3 kB[3];
    ShoulderPointK(armA, inertiaA, kA);
    ShoulderPointK(armB, inertiaB, kB);
    Vec3 k0 = kA[0] + kB[0];
    Vec3 k1 = kA[1] + kB[1];
    Vec3 k2 = kA[2] + kB[2];
    k0.x = k0.x + massSum;
    k1.y = k1.y + massSum;
    k2.z = k2.z + massSum;
    Vec3 anchorB = ShoulderTransformRow(localAnchorB, matrixB[0], matrixB[1], matrixB[2]);
    Vec3 cross12 = Cross(k1, k2);
    Vec3 error = -((anchorB + (centerB - centerA)) - ShoulderTransformRow(localAnchorA, matrixA[0], matrixA[1], matrixA[2]));
    float det = Dot(cross12, k0);
    // Cramer's rule on the rows of K.
    Vec3 solved = MakeVec(Dot(cross12, error), Dot(Cross(error, k2), k0), Dot(Cross(k1, error), k0)) * CoreSafeInverse(det);
    Vec3 angularA = MakeVec(Dot(armA[0], solved), Dot(armA[1], solved), Dot(armA[2], solved));
    Vec3 deltaA = -ShoulderTransformMat(angularA, inertiaA);
    Quat updatedA = ShoulderStepA(rotationA, ShoulderSpinLocal(rotationA, deltaA));
    Vec3 angularB = MakeVec(Dot(armB[0], solved), Dot(armB[1], solved), Dot(armB[2], solved));
    Vec3 deltaB = -ShoulderTransformMat(angularB, inertiaB);
    Quat updatedB = ShoulderStepB(rotationB, ShoulderSpinLocal(rotationB, deltaB));
    a.m_x = centerA - solved * invMassA;
    a.m_q = ShoulderNormalize(updatedA);
    b.m_x = solved * invMassB + centerB;
    b.m_q = ShoulderNormalize(updatedB);
    return true;
}

struct RevoluteSolver {
    bool m_initialized;
    uint8_t m_limitState;
    Vec3 m_localCenterA;
    Vec3 m_localCenterB;
    Mat33 m_pointMass;
    Vec3 m_axis;
    Vec3 m_axisAngularA;
    Vec3 m_axisAngularB;
    Mat33 m_skewA;
    Mat33 m_skewB;
    Mat33 m_pointAngularA;
    Mat33 m_pointAngularB;
    Mat33 m_perpJacobian;
    Mat33 m_perpMass;
    float m_springMass;
    Vec3 m_perpImpulse;
    Vec3 m_pointImpulse;
    float m_springImpulse;
    float m_limitImpulse;
    float m_bias;
    float m_gamma;
    float m_axialMass;
    float m_appliedMaxTorque;
    Mat33 m_inertiaA;
    Mat33 m_inertiaB;
};

struct SphericalSolver {
    Vec3 m_localCenterA;
    Vec3 m_localCenterB;
    Mat33 m_pointMass;
    Vec3 m_pointImpulse;
    Mat33 m_skewA;
    Mat33 m_skewB;
    Mat33 m_angularMass;
    Vec3 m_angularImpulse;
    Mat33 m_inertiaA;
    Mat33 m_inertiaB;
};

static inline Vec3 RevoluteRow(const Mat33& m, int r) {
    return MakeVec(m.m[r][0], m.m[r][1], m.m[r][2]);
}

static inline void RevoluteSetRow(Mat33& m, int r, const Vec3& v) {
    m.m[r][0] = v.x;
    m.m[r][1] = v.y;
    m.m[r][2] = v.z;
}

// PhysicsCoreTransformRow (PhysicsCore.h 1281), v.x * row0 + v.y * row1 + v.z * row2.
static inline Vec3 RevoluteTransformRow(const Vec3& v, const Mat33& m) {
    return MakeVec((v.y * m.m[1][0] + v.x * m.m[0][0]) + v.z * m.m[2][0], (v.y * m.m[1][1] + v.x * m.m[0][1]) + v.z * m.m[2][1], (v.y * m.m[1][2] + v.x * m.m[0][2]) + v.z * m.m[2][2]);
}

// PhysicsCoreSkewRows (PhysicsCore.h 1220).
static inline Mat33 RevoluteSkewRows(const Vec3& p) {
    Mat33 m;
    RevoluteSetRow(m, 0, MakeVec(0.0f, p.z, -p.y));
    RevoluteSetRow(m, 1, MakeVec(-p.z, -0.0f, p.x));
    RevoluteSetRow(m, 2, MakeVec(p.y, -p.x, -0.0f));
    return m;
}

// PhysicsCoreRotationMatrix (PhysicsCore.h 1190), row r of the result is column r of the rotation.
static Mat33 RevoluteRotationColumns(const Quat& q) {
    float dx = q.x + q.x;
    float dy = q.y + q.y;
    float dz = q.z + q.z;
    float d0 = (1.0f - dy * q.y) - dz * q.z;
    float d1 = (1.0f - dx * q.x) - dz * q.z;
    float d2 = (1.0f - dx * q.x) - dy * q.y;
    float cross0 = dz * q.x;
    float cross1 = dy * q.x;
    float cross2 = dz * q.y;
    float scaled0 = dy * q.w;
    float scaled1 = dz * q.w;
    float scaled2 = dx * q.w;
    Mat33 m;
    RevoluteSetRow(m, 0, MakeVec(d0, scaled1 + cross1, cross0 - scaled0));
    RevoluteSetRow(m, 1, MakeVec(cross1 - scaled1, d1, scaled2 + cross2));
    RevoluteSetRow(m, 2, MakeVec(scaled0 + cross0, cross2 - scaled2, d2));
    return m;
}

// PhysicsCoreWorldInertia (PhysicsCore.cpp 12153), rows^T * local * rows built from the upper triangle.
static Mat33 RevoluteWorldInertia(const Mat33& r, const Mat33& local) {
    float m[3][3];

    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            m[i][j] = (r.m[2][i] * local.m[2][j] + r.m[1][i] * local.m[1][j]) + r.m[0][i] * local.m[0][j];
        }
    }

    float e00 = (m[0][2] * r.m[2][0] + m[0][1] * r.m[1][0]) + m[0][0] * r.m[0][0];
    float e01 = (m[0][2] * r.m[2][1] + m[0][1] * r.m[1][1]) + m[0][0] * r.m[0][1];
    float e02 = (m[0][2] * r.m[2][2] + m[0][1] * r.m[1][2]) + m[0][0] * r.m[0][2];
    float e11 = (m[1][2] * r.m[2][1] + m[1][1] * r.m[1][1]) + m[1][0] * r.m[0][1];
    float e12 = (m[1][2] * r.m[2][2] + m[1][1] * r.m[1][2]) + m[1][0] * r.m[0][2];
    float e22 = (m[2][2] * r.m[2][2] + m[2][1] * r.m[1][2]) + m[2][0] * r.m[0][2];
    Mat33 out;
    RevoluteSetRow(out, 0, MakeVec(e00, e01, e02));
    RevoluteSetRow(out, 1, MakeVec(e01, e11, e12));
    RevoluteSetRow(out, 2, MakeVec(e02, e12, e22));
    return out;
}

static inline Mat33 RevoluteAddRows(const Mat33& a, const Mat33& b) {
    Mat33 out;

    for (int r = 0; r < 3; r++) {
        RevoluteSetRow(out, r, RevoluteRow(a, r) + RevoluteRow(b, r));
    }

    return out;
}

// PhysicsCoreHingeRow (PhysicsCore.cpp 12519).
static inline Vec3 RevoluteHingeRow(const Quat& frame, const Quat& relative, const Vec3& axis) {
    Vec3 r = MakeVec(relative.x, relative.y, relative.z);
    return Rotate(frame, Cross(r, axis) + axis * relative.w) * 0.5f;
}

// PhysicsCoreNormalizeQuaternion (PhysicsCore.cpp 5366), no zero length guard.
static inline Quat RevoluteNormalizeQuat(const Quat& q) {
    float scale = 1.0f / sqrtf((q.z * q.z + q.w * q.w) + (q.x * q.x + q.y * q.y));
    return MakeQuat(scale * q.x, scale * q.y, scale * q.z, scale * q.w);
}

// The inlined q * (d, 0) product the point position solves use for a body frame correction.
static inline Quat RevoluteLocalDerivative(const Quat& q, const Vec3& d) {
    return MakeQuat((q.w * d.x - q.z * d.y) + q.y * d.z, (q.w * d.y + q.z * d.x) - q.x * d.z, (q.x * d.y - q.y * d.x) + q.w * d.z, ((-q.y * d.y) - q.x * d.x) - q.z * d.z);
}

static inline Quat RevoluteQuatSubHalf(const Quat& q, const Quat& d) {
    return MakeQuat(q.x - d.x * 0.5f, q.y - d.y * 0.5f, q.z - d.z * 0.5f, q.w - d.w * 0.5f);
}

static inline Quat RevoluteQuatAddHalf(const Quat& q, const Quat& d) {
    return MakeQuat(d.x * 0.5f + q.x, d.y * 0.5f + q.y, d.z * 0.5f + q.z, d.w * 0.5f + q.w);
}

// K = massSum * I + arm^T L arm for both bodies, with the local inverse inertia.
static Mat33 RevolutePointK(const Mat33& armA, const Mat33& armB, const SimBody& a, const SimBody& b) {
    Mat33 kB = RevoluteWorldInertia(armB, b.m_invInertia);
    Mat33 kA = RevoluteWorldInertia(armA, a.m_invInertia);
    float massSum = b.m_invMass + a.m_invMass;
    Mat33 k;

    for (int r = 0; r < 3; r++) {
        Vec3 row = RevoluteRow(kA, r) + RevoluteRow(kB, r);
        RevoluteSetRow(k, r, MakeVec(massSum * (r == 0 ? 1.0f : 0.0f) + row.x, massSum * (r == 1 ? 1.0f : 0.0f) + row.y, massSum * (r == 2 ? 1.0f : 0.0f) + row.z));
    }

    return k;
}

// Point part of PhysicsCoreJoint7A0SolvePosition (PhysicsCore.cpp 12859) and PhysicsCoreJoint7D0SolvePosition (PhysicsCore.cpp 13046).
static void RevolutePointPosition(const Vec3& anchorA, const Vec3& anchorB, const Vec3& localCenterA, const Vec3& localCenterB, SimBody& a, SimBody& b, Quat& rotationA, Quat& rotationB, Mat33& kOut) {
    Vec3 centerA = a.m_x;
    Vec3 centerB = b.m_x;
    Vec3 localAnchorA = anchorA - localCenterA;
    Vec3 localAnchorB = anchorB - localCenterB;
    Mat33 matrixA = RevoluteRotationColumns(rotationA);
    Mat33 matrixB = RevoluteRotationColumns(rotationB);
    Mat33 skewA = RevoluteSkewRows(localAnchorA);
    Mat33 skewB = RevoluteSkewRows(localAnchorB);
    Mat33 armA;
    Mat33 armB;

    for (int r = 0; r < 3; r++) {
        RevoluteSetRow(armA, r, RevoluteTransformRow(RevoluteRow(skewA, r), matrixA));
        RevoluteSetRow(armB, r, RevoluteTransformRow(RevoluteRow(skewB, r), matrixB));
    }

    Mat33 k = RevolutePointK(armA, armB, a, b);
    kOut = k;
    Vec3 k0 = RevoluteRow(k, 0);
    Vec3 k1 = RevoluteRow(k, 1);
    Vec3 k2 = RevoluteRow(k, 2);
    Vec3 cross12 = MakeVec(k1.y * k2.z - k1.z * k2.y, k1.z * k2.x - k1.x * k2.z, k1.x * k2.y - k1.y * k2.x);
    Vec3 detProduct = Hadamard(cross12, k0);
    float det = (detProduct.y + detProduct.x) + detProduct.z;
    Vec3 error = -((RevoluteTransformRow(localAnchorB, matrixB) + (centerB - centerA)) - RevoluteTransformRow(localAnchorA, matrixA));
    Vec3 product0 = Hadamard(cross12, error);
    Vec3 product1 = Hadamard(MakeVec(error.y * k2.z - error.z * k2.y, error.z * k2.x - error.x * k2.z, error.x * k2.y - error.y * k2.x), k0);
    Vec3 product2 = Hadamard(MakeVec(error.z * k1.y - error.y * k1.z, error.x * k1.z - error.z * k1.x, error.y * k1.x - error.x * k1.y), k0);
    float inverse = CoreSafeInverse(det);
    Vec3 solved = MakeVec(((product0.y + product0.x) + product0.z) * inverse, ((product1.y + product1.x) + product1.z) * inverse, ((product2.y + product2.x) + product2.z) * inverse);
    Vec3 angularA = MakeVec(Dot(solved, RevoluteRow(armA, 0)), Dot(solved, RevoluteRow(armA, 1)), Dot(solved, RevoluteRow(armA, 2)));
    Vec3 deltaA = -RevoluteTransformRow(angularA, a.m_invInertia);
    Quat updatedA = RevoluteQuatSubHalf(rotationA, RevoluteLocalDerivative(rotationA, deltaA));
    Vec3 angularB = MakeVec(Dot(solved, RevoluteRow(armB, 0)), Dot(solved, RevoluteRow(armB, 1)), Dot(solved, RevoluteRow(armB, 2)));
    Vec3 deltaB = -RevoluteTransformRow(angularB, b.m_invInertia);
    Quat updatedB = RevoluteQuatAddHalf(rotationB, RevoluteLocalDerivative(rotationB, deltaB));
    a.m_x = centerA - solved * a.m_invMass;
    rotationA = RevoluteNormalizeQuat(updatedA);
    b.m_x = solved * b.m_invMass + centerB;
    rotationB = RevoluteNormalizeQuat(updatedB);
}

// PhysicsCoreJoint7A0Prepare (PhysicsCore.cpp 12537).
static void RevolutePrepare(const PhysJoint& joint, SimBody& a, SimBody& b, RevoluteSolver& s, const StepContext& ctx, float scale) {
    // PhysicsCoreJointInit case 6 sets the limit state once, the solver starts zeroed.
    if (!s.m_initialized) {
        s.m_limitState = joint.m_limit ? 1 : 0;
        s.m_initialized = true;
    }

    float halfRange = (joint.m_upper - joint.m_lower) * 0.5f;
    float midAngle = (joint.m_upper + joint.m_lower) * 0.5f;
    float invMassA = a.m_invMass;
    float invMassB = b.m_invMass;
    Mat33 inertiaA = WorldInvInertia(a);
    Mat33 inertiaB = WorldInvInertia(b);
    s.m_localCenterA = a.m_com;
    s.m_localCenterB = b.m_com;
    Quat frameA = Mul(a.m_q, joint.m_frameA);
    Quat frameB = Mul(b.m_q, joint.m_frameB);
    Quat relative = Mul(Conj(frameA), frameB);
    float dt = ctx.m_dt;
    Vec3 axis = Rotate(frameA, MakeVec(0.0f, 0.0f, 1.0f));
    s.m_axis = axis;
    s.m_axisAngularA = RevoluteTransformRow(axis, inertiaA);
    s.m_axisAngularB = RevoluteTransformRow(axis, inertiaB);
    float k = Dot(s.m_axisAngularB + s.m_axisAngularA, axis);
    s.m_axialMass = CoreSafeInverse(k);
    Vec3 row0 = RevoluteHingeRow(frameA, relative, MakeVec(1.0f, 0.0f, 0.0f));
    Vec3 row1 = RevoluteHingeRow(frameA, relative, MakeVec(0.0f, 1.0f, 0.0f));
    RevoluteSetRow(s.m_perpJacobian, 0, MakeVec(row0.x, row1.x, 0.0f));
    RevoluteSetRow(s.m_perpJacobian, 1, MakeVec(row0.y, row1.y, 0.0f));
    RevoluteSetRow(s.m_perpJacobian, 2, MakeVec(row0.z, row1.z, 0.0f));
    Mat33 effective = RevoluteWorldInertia(s.m_perpJacobian, RevoluteAddRows(inertiaB, inertiaA));
    float inverse = CoreSafeInverse(effective.m[1][1] * effective.m[0][0] - effective.m[1][0] * effective.m[0][1]);
    RevoluteSetRow(s.m_perpMass, 0, MakeVec(effective.m[1][1] * inverse, (0.0f - effective.m[0][1]) * inverse, 0.0f));
    RevoluteSetRow(s.m_perpMass, 1, MakeVec((0.0f - effective.m[1][0]) * inverse, effective.m[0][0] * inverse, 0.0f));
    RevoluteSetRow(s.m_perpMass, 2, MakeVec(0.0f, 0.0f, 1.0f));
    Vec3 rA = -Rotate(a.m_q, joint.m_anchorA * scale - a.m_com);
    s.m_skewA = RevoluteSkewRows(rA);
    Vec3 rB = -Rotate(b.m_q, joint.m_anchorB * scale - b.m_com);
    s.m_skewB = RevoluteSkewRows(rB);
    float massSum = invMassB + invMassA;

    for (int i = 0; i < 3; i++) {
        RevoluteSetRow(s.m_pointAngularA, i, RevoluteTransformRow(RevoluteRow(s.m_skewA, i), inertiaA) * -1.0f);
        RevoluteSetRow(s.m_pointAngularB, i, RevoluteTransformRow(RevoluteRow(s.m_skewB, i), inertiaB) * -1.0f);
    }

    Mat33 pointMass;

    for (int i = 0; i < 3; i++) {
        Vec3 row = RevoluteTransformRow(RevoluteRow(s.m_pointAngularA, i), s.m_skewA) + RevoluteTransformRow(RevoluteRow(s.m_pointAngularB, i), s.m_skewB);
        RevoluteSetRow(pointMass, i, MakeVec(massSum * (i == 0 ? 1.0f : 0.0f) + row.x, massSum * (i == 1 ? 1.0f : 0.0f) + row.y, massSum * (i == 2 ? 1.0f : 0.0f) + row.z));
    }

    s.m_pointMass = CoreInverse33(pointMass);
    float angle = CoreWrapAngle(CoreAtan2(relative.z, relative.w) * 2.0f - midAngle);
    uint8_t limitState = s.m_limitState;

    if (limitState) {
        if (halfRange < 0.034906585f) {
            s.m_limitState = LIMIT_LOCKED;
        } else if (angle > -halfRange) {
            if (angle < halfRange) {
                s.m_limitState = LIMIT_FREE;
                s.m_limitImpulse = 0.0f;
            } else if (limitState != LIMIT_UPPER) {
                s.m_limitState = LIMIT_UPPER;
                s.m_limitImpulse = 0.0f;
            }
        } else if (limitState != LIMIT_LOWER) {
            s.m_limitState = LIMIT_LOWER;
            s.m_limitImpulse = 0.0f;
        }
    } else {
        s.m_limitImpulse = 0.0f;
    }

    float maxTorque;
    float bias;
    float gamma;

    if (!joint.m_mode) {
        s.m_springMass = 0.0f;
        maxTorque = 0.0f;
        s.m_springImpulse = 0.0f;
        bias = 0.0f;
        gamma = 0.0f;
    } else if (joint.m_mode == 1) {
        float error = angle - 0.0f;
        float omega = (2.0f * 3.1415927f) * joint.m_hertz;
        float axialMass = s.m_axialMass;
        float stiffness = (omega * omega) * axialMass;
        float softness = CoreSafeInverse((((joint.m_damping * 2.0f) * omega) * axialMass + stiffness * dt) * dt);
        maxTorque = 3.4028235e38f;
        s.m_springMass = CoreSafeInverse(softness + k);
        bias = softness * dt * stiffness * error;
        gamma = softness;
    } else {
        maxTorque = joint.m_maxTorque;
        s.m_springMass = s.m_axialMass;
        bias = -joint.m_motorSpeed;
        gamma = 0.0f;
    }

    s.m_gamma = gamma;
    s.m_bias = bias;
    s.m_appliedMaxTorque = maxTorque;

    if (ctx.m_warmStart) {
        float ratio = ctx.m_ratio;
        s.m_pointImpulse = s.m_pointImpulse * ratio;
        s.m_perpImpulse = s.m_perpImpulse * ratio;
        s.m_limitImpulse = ratio * s.m_limitImpulse;
        s.m_springImpulse = ratio * s.m_springImpulse;
        Vec3 angular = MakeVec(Dot(RevoluteRow(s.m_perpJacobian, 0), s.m_perpImpulse), Dot(RevoluteRow(s.m_perpJacobian, 1), s.m_perpImpulse), Dot(RevoluteRow(s.m_perpJacobian, 2), s.m_perpImpulse));
        float axial = s.m_limitImpulse + s.m_springImpulse;
        a.m_v = a.m_v - s.m_pointImpulse * invMassA;
        a.m_w = a.m_w - RevoluteTransformRow(s.m_pointImpulse, s.m_pointAngularA);
        a.m_w = a.m_w - RevoluteTransformRow(angular, inertiaA);
        a.m_w = a.m_w - s.m_axisAngularA * axial;
        b.m_v = s.m_pointImpulse * invMassB + b.m_v;
        b.m_w = RevoluteTransformRow(s.m_pointImpulse, s.m_pointAngularB) + b.m_w;
        b.m_w = RevoluteTransformRow(angular, inertiaB) + b.m_w;
        b.m_w = s.m_axisAngularB * axial + b.m_w;
    } else {
        s.m_pointImpulse = MakeVec(0.0f, 0.0f, 0.0f);
        s.m_perpImpulse = MakeVec(0.0f, 0.0f, 0.0f);
        s.m_springImpulse = 0.0f;
        s.m_limitImpulse = 0.0f;
    }

    s.m_inertiaA = inertiaA;
    s.m_inertiaB = inertiaB;
}

// PhysicsCoreJoint7A0SolveVelocity (PhysicsCore.cpp 12707).
static void RevoluteSolveVelocity(const PhysJoint&, SimBody& a, SimBody& b, RevoluteSolver& s, const StepContext& ctx) {
    float previous = s.m_springImpulse;
    float maxImpulse = ctx.m_dt * s.m_appliedMaxTorque;
    float invMassA = a.m_invMass;
    Vec3 angularA = a.m_w;
    Vec3 linearA = a.m_v;
    Vec3 linearB = b.m_v;
    Vec3 angularB = b.m_w;
    float invMassB = b.m_invMass;
    Vec3 relative = Hadamard(angularB - angularA, s.m_axis);
    float cdot = ((((relative.y + relative.x) + relative.z) + s.m_bias) + previous * s.m_gamma) * s.m_springMass;
    float accumulated = -maxImpulse;

    if (previous - cdot >= accumulated) {
        accumulated = fminf(maxImpulse, previous - cdot);
    }

    uint8_t limitState = s.m_limitState;
    s.m_springImpulse = accumulated;
    float impulse = accumulated - previous;
    angularA = angularA - s.m_axisAngularA * impulse;
    angularB = angularB + s.m_axisAngularB * impulse;

    if (limitState >= LIMIT_LOWER) {
        Vec3 limitRelative = Hadamard(angularB - angularA, s.m_axis);
        float lambda = -(((limitRelative.y + limitRelative.x) + limitRelative.z) * s.m_axialMass);

        if (limitState == LIMIT_LOCKED) {
            s.m_limitImpulse = lambda + s.m_limitImpulse;
        } else if (limitState == LIMIT_LOWER) {
            float old = s.m_limitImpulse;
            float clamped = fmaxf(old + lambda, 0.0f);
            s.m_limitImpulse = clamped;
            lambda = clamped - old;
        } else if (limitState == LIMIT_UPPER) {
            float old = s.m_limitImpulse;
            float clamped = fminf(old + lambda, 0.0f);
            s.m_limitImpulse = clamped;
            lambda = clamped - old;
        }

        angularB = angularB + s.m_axisAngularB * lambda;
        angularA = angularA - s.m_axisAngularA * lambda;
    }

    Vec3 perpCdot = -RevoluteTransformRow(angularB - angularA, s.m_perpJacobian);
    Vec3 perpImpulse = RevoluteTransformRow(perpCdot, s.m_perpMass);
    s.m_perpImpulse = perpImpulse + s.m_perpImpulse;
    Vec3 angular = MakeVec(Dot(perpImpulse, RevoluteRow(s.m_perpJacobian, 0)), Dot(perpImpulse, RevoluteRow(s.m_perpJacobian, 1)), Dot(perpImpulse, RevoluteRow(s.m_perpJacobian, 2)));
    angularA = angularA - RevoluteTransformRow(angular, s.m_inertiaA);
    angularB = RevoluteTransformRow(angular, s.m_inertiaB) + angularB;
    Vec3 pointCdot = -((RevoluteTransformRow(angularB, s.m_skewB) + (linearB - linearA)) - RevoluteTransformRow(angularA, s.m_skewA));
    Vec3 pointImpulse = RevoluteTransformRow(pointCdot, s.m_pointMass);
    s.m_pointImpulse = pointImpulse + s.m_pointImpulse;
    a.m_v = linearA - pointImpulse * invMassA;
    a.m_w = angularA - RevoluteTransformRow(pointImpulse, s.m_pointAngularA);
    b.m_v = pointImpulse * invMassB + linearB;
    b.m_w = angularB + RevoluteTransformRow(pointImpulse, s.m_pointAngularB);
}

// PhysicsCoreJoint7A0SolvePosition (PhysicsCore.cpp 12768).
static bool RevoluteSolvePosition(const PhysJoint& joint, SimBody& a, SimBody& b, RevoluteSolver& s, const StepContext&, float scale) {
    Quat rotationA = a.m_q;
    Quat rotationB = b.m_q;
    uint8_t limitState = s.m_limitState;

    if (limitState) {
        float halfRange = (joint.m_upper - joint.m_lower) * 0.5f;
        float midAngle = (joint.m_upper + joint.m_lower) * 0.5f;
        Quat frameA = Mul(rotationA, joint.m_frameA);
        Quat frameB = Mul(rotationB, joint.m_frameB);
        Quat relative = Mul(Conj(frameA), frameB);
        float twice = CoreAtan2(relative.z, relative.w);
        twice = twice + twice;
        float angle = CoreWrapAngle(twice - midAngle);
        Vec3 axis = Rotate(frameA, MakeVec(0.0f, 0.0f, 1.0f));
        Vec3 worldA = Rotate(rotationA, RevoluteTransformRow(Rotate(Conj(rotationA), axis), a.m_invInertia));
        Vec3 worldB = Rotate(rotationB, RevoluteTransformRow(Rotate(Conj(rotationB), axis), b.m_invInertia));
        float mass = CoreSafeInverse(Dot(worldB + worldA, axis));
        float impulse = 0.0f;
        bool apply = true;
        float correction;

        // The locked case corrects the raw angle, not the angle about the middle of the range.
        if (limitState == LIMIT_LOCKED) {
            correction = -0.52359879f;

            if (twice >= -0.52359879f) {
                correction = twice < 0.52359879f ? twice : 0.52359879f;
            }

            correction = correction * 0.2f;
        } else if (angle <= -halfRange) {
            float error = halfRange + angle + 0.034906585f;
            correction = -0.52359879f;

            if (error >= -0.52359879f) {
                correction = fminf(error, 0.0f);
            }

            correction = correction * 0.2f;
        } else if (angle < halfRange) {
            apply = false;
            correction = 0.0f;
        } else {
            float error = angle - halfRange - 0.034906585f;
            correction = 0.0f;

            if (error >= 0.0f) {
                correction = fminf(error, 0.52359879f);
            }

            correction = correction * 0.2f;
        }

        if (apply) {
            impulse = -mass * correction;
        }

        rotationA = RevoluteNormalizeQuat(RevoluteQuatSubHalf(rotationA, CoreQuatDerivative(rotationA, worldA * impulse)));
        rotationB = RevoluteNormalizeQuat(RevoluteQuatAddHalf(rotationB, CoreQuatDerivative(rotationB, worldB * impulse)));
    }

    Mat33 matrixA = RevoluteRotationColumns(rotationA);
    Mat33 matrixB = RevoluteRotationColumns(rotationB);
    Quat frameA = Mul(rotationA, joint.m_frameA);
    Quat frameB = Mul(rotationB, joint.m_frameB);
    Quat relative = Mul(Conj(frameA), frameB);
    Vec3 row0 = RevoluteHingeRow(frameA, relative, MakeVec(1.0f, 0.0f, 0.0f));
    Vec3 row1 = RevoluteHingeRow(frameA, relative, MakeVec(0.0f, 1.0f, 0.0f));
    Mat33 jacobian;
    RevoluteSetRow(jacobian, 0, MakeVec(row0.x, row1.x, 0.0f));
    RevoluteSetRow(jacobian, 1, MakeVec(row0.y, row1.y, 0.0f));
    RevoluteSetRow(jacobian, 2, MakeVec(row0.z, row1.z, 0.0f));
    Mat33 inertiaA = RevoluteWorldInertia(matrixA, a.m_invInertia);
    Mat33 inertiaB = RevoluteWorldInertia(matrixB, b.m_invInertia);
    Mat33 effective = RevoluteWorldInertia(jacobian, RevoluteAddRows(inertiaB, inertiaA));
    float errorX = -relative.x;
    float errorY = -relative.y;
    float cramerX = effective.m[1][1] * errorX - effective.m[1][0] * errorY;
    float cramerY = errorY * effective.m[0][0] - errorX * effective.m[0][1];
    float cramerZ = effective.m[1][1] * effective.m[0][0] - effective.m[1][0] * effective.m[0][1];
    float inverse = CoreSafeInverse(cramerZ);
    Vec3 solved = MakeVec(inverse * cramerX, inverse * cramerY, 0.0f);
    // Retail takes the angular impulse through the Jacobian stored at prepare, not the one just built.
    Vec3 angular = MakeVec(Dot(solved, RevoluteRow(s.m_perpJacobian, 0)), Dot(solved, RevoluteRow(s.m_perpJacobian, 1)), Dot(solved, RevoluteRow(s.m_perpJacobian, 2)));
    rotationA = RevoluteNormalizeQuat(RevoluteQuatSubHalf(rotationA, CoreQuatDerivative(rotationA, RevoluteTransformRow(angular, inertiaA))));
    rotationB = RevoluteNormalizeQuat(RevoluteQuatAddHalf(rotationB, CoreQuatDerivative(rotationB, RevoluteTransformRow(angular, inertiaB))));
    Mat33 k;
    RevolutePointPosition(joint.m_anchorA * scale, joint.m_anchorB * scale, s.m_localCenterA, s.m_localCenterB, a, b, rotationA, rotationB, k);
    a.m_q = rotationA;
    b.m_q = rotationB;
    return true;
}

// PhysicsCoreJoint7D0Prepare (PhysicsCore.cpp 12942).
static void SphericalPrepare(const PhysJoint& joint, SimBody& a, SimBody& b, SphericalSolver& s, const StepContext& ctx, float scale) {
    float invMassA = a.m_invMass;
    float invMassB = b.m_invMass;
    s.m_localCenterA = a.m_com;
    s.m_localCenterB = b.m_com;
    Mat33 inertiaA = WorldInvInertia(a);
    Mat33 inertiaB = WorldInvInertia(b);
    float massSum = invMassB + invMassA;
    s.m_skewA = RevoluteSkewRows(-Rotate(a.m_q, joint.m_anchorA * scale - a.m_com));
    s.m_skewB = RevoluteSkewRows(-Rotate(b.m_q, joint.m_anchorB * scale - b.m_com));
    Mat33 kB = RevoluteWorldInertia(s.m_skewB, inertiaB);
    Mat33 kA = RevoluteWorldInertia(s.m_skewA, inertiaA);
    Mat33 pointMass;

    for (int i = 0; i < 3; i++) {
        Vec3 row = RevoluteRow(kA, i) + RevoluteRow(kB, i);
        RevoluteSetRow(pointMass, i, MakeVec(massSum * (i == 0 ? 1.0f : 0.0f) + row.x, massSum * (i == 1 ? 1.0f : 0.0f) + row.y, massSum * (i == 2 ? 1.0f : 0.0f) + row.z));
    }

    s.m_pointMass = CoreInverse33(pointMass);

    if (joint.m_maxTorque <= 0.0f) {
        s.m_angularImpulse = MakeVec(0.0f, 0.0f, 0.0f);
    } else {
        s.m_angularMass = CoreInverse33(RevoluteAddRows(inertiaA, inertiaB));
    }

    if (ctx.m_warmStart) {
        float ratio = ctx.m_ratio;
        s.m_pointImpulse = s.m_pointImpulse * ratio;
        s.m_angularImpulse = s.m_angularImpulse * ratio;
        Vec3 impulse = s.m_pointImpulse;
        a.m_v = a.m_v - impulse * invMassA;
        Vec3 angularA = MakeVec(Dot(impulse, RevoluteRow(s.m_skewA, 0)), Dot(impulse, RevoluteRow(s.m_skewA, 1)), Dot(impulse, RevoluteRow(s.m_skewA, 2))) + s.m_angularImpulse;
        a.m_w = a.m_w - RevoluteTransformRow(angularA, inertiaA);
        b.m_v = impulse * invMassB + b.m_v;
        Vec3 angularB = MakeVec(Dot(impulse, RevoluteRow(s.m_skewB, 0)), Dot(impulse, RevoluteRow(s.m_skewB, 1)), Dot(impulse, RevoluteRow(s.m_skewB, 2))) + s.m_angularImpulse;
        b.m_w = RevoluteTransformRow(angularB, inertiaB) + b.m_w;
    } else {
        s.m_pointImpulse = MakeVec(0.0f, 0.0f, 0.0f);
        s.m_angularImpulse = MakeVec(0.0f, 0.0f, 0.0f);
    }

    s.m_inertiaA = inertiaA;
    s.m_inertiaB = inertiaB;
}

// PhysicsCoreJoint7D0SolveVelocity (PhysicsCore.cpp 13005).
static void SphericalSolveVelocity(const PhysJoint& joint, SimBody& a, SimBody& b, SphericalSolver& s, const StepContext& ctx) {
    Vec3 angularA = a.m_w;
    Vec3 angularB = b.m_w;
    Vec3 linearA = a.m_v;
    Vec3 linearB = b.m_v;
    Vec3 cdot = -(((RevoluteTransformRow(angularB, s.m_skewB) + linearB) - linearA) - RevoluteTransformRow(angularA, s.m_skewA));
    Vec3 impulse = RevoluteTransformRow(cdot, s.m_pointMass);
    Vec3 linearOutA = linearA - impulse * a.m_invMass;
    Vec3 armA = MakeVec(Dot(impulse, RevoluteRow(s.m_skewA, 0)), Dot(impulse, RevoluteRow(s.m_skewA, 1)), Dot(impulse, RevoluteRow(s.m_skewA, 2)));
    angularA = angularA - RevoluteTransformRow(armA, s.m_inertiaA);
    Vec3 linearOutB = impulse * b.m_invMass + linearB;
    Vec3 armB = MakeVec(Dot(impulse, RevoluteRow(s.m_skewB, 0)), Dot(impulse, RevoluteRow(s.m_skewB, 1)), Dot(impulse, RevoluteRow(s.m_skewB, 2)));
    s.m_pointImpulse = impulse + s.m_pointImpulse;
    float maxTorque = joint.m_maxTorque;
    angularB = RevoluteTransformRow(armB, s.m_inertiaB) + angularB;

    if (maxTorque > 0.0f) {
        Vec3 previous = s.m_angularImpulse;
        float maxImpulse = maxTorque * ctx.m_dt;
        Vec3 relative = -(angularB - angularA);
        Vec3 accumulated = RevoluteTransformRow(relative, s.m_angularMass) + previous;
        float lengthSq = Dot(accumulated, accumulated);

        if (maxImpulse * maxImpulse < lengthSq && lengthSq > 1.1754944e-35f) {
            accumulated = (accumulated * (1.0f / sqrtf(lengthSq))) * maxImpulse;
        }

        Vec3 delta = accumulated - previous;
        s.m_angularImpulse = accumulated;
        angularA = angularA - RevoluteTransformRow(delta, s.m_inertiaA);
        angularB = angularB + RevoluteTransformRow(delta, s.m_inertiaB);
    }

    a.m_v = linearOutA;
    a.m_w = angularA;
    b.m_v = linearOutB;
    b.m_w = angularB;
}

// PhysicsCoreJoint7D0SolvePosition (PhysicsCore.cpp 13046).
static bool SphericalSolvePosition(const PhysJoint& joint, SimBody& a, SimBody& b, SphericalSolver& s, const StepContext&, float scale) {
    Quat rotationA = a.m_q;
    Quat rotationB = b.m_q;
    // Retail leaves the uninverted K in m_pointMass, prepare rebuilds it next step.
    RevolutePointPosition(joint.m_anchorA * scale, joint.m_anchorB * scale, s.m_localCenterA, s.m_localCenterB, a, b, rotationA, rotationB, s.m_pointMass);
    a.m_q = rotationA;
    b.m_q = rotationB;
    return true;
}

static inline Vec3 WeldTransformRow(const Vec3& v, const Vec3& r0, const Vec3& r1, const Vec3& r2) {
    return MakeVec((v.y * r1.x + v.x * r0.x) + v.z * r2.x, (v.y * r1.y + v.x * r0.y) + v.z * r2.y, (v.y * r1.z + v.x * r0.z) + v.z * r2.z);
}

static inline Vec3 WeldRow(const Mat33& m, int r) {
    return MakeVec(m.m[r][0], m.m[r][1], m.m[r][2]);
}

static inline Vec3 WeldTransformRow(const Vec3& v, const Mat33& m) {
    return WeldTransformRow(v, WeldRow(m, 0), WeldRow(m, 1), WeldRow(m, 2));
}

// PhysicsCoreRotate.
static inline Vec3 WeldRotate(const Quat& q, const Vec3& p) {
    Vec3 u = MakeVec(q.x, q.y, q.z);
    Vec3 t = Cross(u, p) + p * q.w;
    Vec3 c = Cross(u, t);
    return (c + c) + p;
}

// PhysicsCoreInverseRotate.
static inline Vec3 WeldInverseRotate(const Quat& q, const Vec3& p) {
    Vec3 u = MakeVec(q.x, q.y, q.z);
    Vec3 t = Cross(p, u) + p * q.w;
    Vec3 c = Cross(t, u);
    return (c + c) + p;
}

// PhysicsCoreQuatMul.
static inline Quat WeldQuatMul(const Quat& a, const Quat& b) {
    return MakeQuat(((a.w * b.x + a.x * b.w) + -a.z * b.y) + a.y * b.z, ((a.z * b.x + a.y * b.w) + a.w * b.y) + -a.x * b.z, ((-a.y * b.x + a.z * b.w) + a.x * b.y) + a.w * b.z, ((-a.x * b.x + a.w * b.w) + -a.y * b.y) + -a.z * b.z);
}

// PhysicsCoreQuatDerivative (PhysicsCore.cpp 11873), (w, 0) * q without the half.
static inline Quat WeldQuatDerivative(const Quat& q, const Vec3& a) {
    return MakeQuat((q.w * a.x + q.z * a.y) + -q.y * a.z, (-q.z * a.x + q.w * a.y) + q.x * a.z, (q.y * a.x + -q.x * a.y) + q.w * a.z, (-q.x * a.x + -q.y * a.y) + -q.z * a.z);
}

// PhysicsCoreNormalizeQuaternion (PhysicsCore.cpp 5366), no guard.
static inline Quat WeldNormalize(const Quat& q) {
    float scale = 1.0f / sqrtf((q.w * q.w + q.z * q.z) + (q.y * q.y + q.x * q.x));
    return MakeQuat(scale * q.x, scale * q.y, scale * q.z, scale * q.w);
}

// q + QuatDerivative(q, w) * 0.5 or q - QuatDerivative(q, w) * 0.5, then normalized.
static inline Quat WeldIntegrate(const Quat& q, const Vec3& w, bool subtract) {
    Quat d = WeldQuatDerivative(q, w);

    if (subtract) {
        return WeldNormalize(MakeQuat(q.x - d.x * 0.5f, q.y - d.y * 0.5f, q.z - d.z * 0.5f, q.w - d.w * 0.5f));
    }

    return WeldNormalize(MakeQuat(d.x * 0.5f + q.x, d.y * 0.5f + q.y, d.z * 0.5f + q.z, d.w * 0.5f + q.w));
}

// PhysicsCoreRotationMatrix, the columns of R so WeldTransformRow(v, columns) == R v.
static void WeldRotationMatrix(const Quat& q, Vec3 columns[3]) {
    float dx = q.x + q.x;
    float dy = q.y + q.y;
    float dz = q.z + q.z;
    float sx = dx * q.x;
    float sy = dy * q.y;
    float sz = dz * q.z;
    float d0 = (1.0f - sy) - sz;
    float d1 = (1.0f - sx) - sz;
    float d2 = (1.0f - sx) - sy;
    float cross0 = dz * q.x;
    float cross1 = dy * q.x;
    float cross2 = dz * q.y;
    float scaled0 = dy * q.w;
    float scaled1 = dz * q.w;
    float scaled2 = dx * q.w;
    columns[0] = MakeVec(d0, scaled1 + cross1, cross0 - scaled0);
    columns[1] = MakeVec(cross1 - scaled1, d1, scaled2 + cross2);
    columns[2] = MakeVec(scaled0 + cross0, cross2 - scaled2, d2);
}

// PhysicsCoreWorldInertia (PhysicsCore.cpp 12153), rows^T * local * rows, symmetric by construction.
static Mat33 WeldWorldInertia(const Vec3 rows[3], const Mat33& local) {
    const float r[3][3] = { { rows[0].x, rows[0].y, rows[0].z }, { rows[1].x, rows[1].y, rows[1].z }, { rows[2].x, rows[2].y, rows[2].z } };
    float m[3][3];

    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            m[i][j] = (r[2][i] * local.m[2][j] + r[1][i] * local.m[1][j]) + r[0][i] * local.m[0][j];
        }
    }

    Mat33 out;
    out.m[0][0] = (m[0][2] * r[2][0] + m[0][1] * r[1][0]) + m[0][0] * r[0][0];
    out.m[0][1] = (m[0][2] * r[2][1] + m[0][1] * r[1][1]) + m[0][0] * r[0][1];
    out.m[0][2] = (m[0][2] * r[2][2] + m[0][1] * r[1][2]) + m[0][0] * r[0][2];
    out.m[1][1] = (m[1][2] * r[2][1] + m[1][1] * r[1][1]) + m[1][0] * r[0][1];
    out.m[1][2] = (m[1][2] * r[2][2] + m[1][1] * r[1][2]) + m[1][0] * r[0][2];
    out.m[2][2] = (m[2][2] * r[2][2] + m[2][1] * r[1][2]) + m[2][0] * r[0][2];
    out.m[1][0] = out.m[0][1];
    out.m[2][0] = out.m[0][2];
    out.m[2][1] = out.m[1][2];
    return out;
}

// PhysicsCoreSkewRows, the rows of -[p]x.
static Mat33 WeldSkewRows(const Vec3& p) {
    Mat33 m;
    m.m[0][0] = 0.0f;
    m.m[0][1] = p.z;
    m.m[0][2] = -p.y;
    m.m[1][0] = -p.z;
    m.m[1][1] = -0.0f;
    m.m[1][2] = p.x;
    m.m[2][0] = p.y;
    m.m[2][1] = -p.x;
    m.m[2][2] = -0.0f;
    return m;
}

// The inline Cramer solve of the retail position passes, rows k0 k1 k2 against e.
static Vec3 WeldSolve33(const Vec3& k0, const Vec3& k1, const Vec3& k2, const Vec3& e) {
    Vec3 cross12 = Cross(k1, k2);
    float inv = CoreSafeInverse(Dot(cross12, k0));
    return MakeVec(Dot(cross12, e) * inv, Dot(Cross(e, k2), k0) * inv, Dot(Cross(k1, e), k0) * inv);
}

// The shared relative frame error, Rotate(frameA, 2 * (1 - rel) * conj(rel)) with rel sign fixed to w >= 0.
static Vec3 WeldFrameError(const Quat& frameA, const Quat& frameB) {
    Quat relative = WeldQuatMul(Conj(frameA), frameB);

    if (relative.w < 0.0f) {
        relative = MakeQuat(-relative.x, -relative.y, -relative.z, -relative.w);
    }

    Quat difference = WeldQuatMul(MakeQuat(0.0f - relative.x, 0.0f - relative.y, 0.0f - relative.z, 1.0f - relative.w), Conj(relative));
    return WeldRotate(frameA, MakeVec(difference.x * 2.0f, difference.y * 2.0f, difference.z * 2.0f));
}

static inline Mat33 WeldAdd(const Mat33& a, const Mat33& b) {
    Mat33 m;

    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            m.m[r][c] = a.m[r][c] + b.m[r][c];
        }
    }

    return m;
}

static inline Mat33 WeldAddDiagonal(const Mat33& a, const Vec3& d) {
    Mat33 m = a;
    m.m[0][0] = d.x + a.m[0][0];
    m.m[1][1] = d.y + a.m[1][1];
    m.m[2][2] = d.z + a.m[2][2];
    return m;
}

static inline Vec3 WeldDiagonal(const Mat33& m) {
    return MakeVec(m.m[0][0], m.m[1][1], m.m[2][2]);
}

static inline Vec3 WeldSafeInverse(const Vec3& v) {
    return MakeVec(CoreSafeInverse(v.x), CoreSafeInverse(v.y), CoreSafeInverse(v.z));
}

// _mm_max_ps and _mm_min_ps lane semantics, the second operand wins on NaN.
static inline float WeldMax(float a, float b) {
    return a > b ? a : b;
}

static inline float WeldMin(float a, float b) {
    return a < b ? a : b;
}

// PhysicsCoreSlot7E8.
struct WeldSolver {
    Vec3 m_localCenterA;
    Vec3 m_localCenterB;
    Mat33 m_angularMass;
    Vec3 m_angularImpulse;
    float m_maxAngular;
    float m_maxAngularSq;
    Mat33 m_linearMass;
    Vec3 m_linearImpulse;
    Mat33 m_skewA;
    Mat33 m_skewB;
    Vec3 m_angularGamma;
    Vec3 m_angularBias;
    Vec3 m_linearGamma;
    Vec3 m_linearBias;
    Mat33 m_inertiaA;
    Mat33 m_inertiaB;
};

// PhysicsCoreJoint7E8Prepare (PhysicsCore.cpp 13183).
static void WeldPrepare(const PhysJoint& joint, SimBody& a, SimBody& b, WeldSolver& s, const StepContext& ctx, float scale) {
    const float maxValue = 3.4028235e38f;
    float dt = ctx.m_dt;
    s.m_localCenterA = a.m_com;
    s.m_localCenterB = b.m_com;
    s.m_inertiaA = WorldInvInertia(a);
    s.m_inertiaB = WorldInvInertia(b);
    const Mat33& inertiaA = s.m_inertiaA;
    const Mat33& inertiaB = s.m_inertiaB;
    Mat33 sum = WeldAdd(inertiaA, inertiaB);
    s.m_angularMass = CoreInverse33(sum);

    if (joint.m_hertz > 0.0f) {
        Quat frameA = WeldQuatMul(a.m_q, joint.m_frameA);
        Quat frameB = WeldQuatMul(b.m_q, joint.m_frameB);
        float omega = joint.m_hertz * 6.2831855f;
        Vec3 diagonal = WeldDiagonal(s.m_angularMass);
        Vec3 stiffness = diagonal * (omega * omega);
        Vec3 angularError = -WeldFrameError(frameA, frameB);
        float dampOmega = (joint.m_damping + joint.m_damping) * omega;
        Vec3 gamma = WeldSafeInverse(MakeVec((dampOmega * diagonal.x + stiffness.x * dt) * dt, (dampOmega * diagonal.y + stiffness.y * dt) * dt, (dampOmega * diagonal.z + stiffness.z * dt) * dt));
        s.m_angularGamma = gamma;
        s.m_angularBias = MakeVec(angularError.x * ((gamma.x * dt) * stiffness.x), angularError.y * ((gamma.y * dt) * stiffness.y), angularError.z * ((gamma.z * dt) * stiffness.z));
        s.m_angularMass = CoreInverse33(WeldAddDiagonal(sum, gamma));
        bool dynamicA = a.m_invMass > 0.0f;
        bool dynamicB = b.m_invMass > 0.0f;
        bool limited = true;
        float trace = 0.0f;

        // Retail reads the trace of the local inertia of the dynamic body, the smaller one when both are.
        if (!dynamicA) {
            if (!dynamicB) {
                limited = false;
            } else {
                trace = b.m_inertiaTrace;
            }
        } else if (!dynamicB) {
            trace = a.m_inertiaTrace;
        } else {
            trace = WeldMin(a.m_inertiaTrace, b.m_inertiaTrace);
        }

        if (limited) {
            float maxAngular = (ctx.m_invDt * trace) * 0.78539819f;
            s.m_maxAngular = maxAngular;
            s.m_maxAngularSq = maxAngular * maxAngular;

            if (s.m_maxAngularSq <= 1.1754944e-35f) {
                limited = false;
            }
        }

        if (!limited) {
            s.m_maxAngularSq = maxValue;
            s.m_maxAngular = maxValue;
        }
    } else {
        s.m_angularGamma = MakeVec(0.0f, 0.0f, 0.0f);
        s.m_angularBias = MakeVec(0.0f, 0.0f, 0.0f);
        s.m_maxAngular = maxValue;
        s.m_maxAngularSq = maxValue;
    }

    Vec3 rA = WeldRotate(a.m_q, joint.m_anchorA * scale - s.m_localCenterA);
    Vec3 rB = WeldRotate(b.m_q, joint.m_anchorB * scale - s.m_localCenterB);
    s.m_skewA = WeldSkewRows(-rA);
    s.m_skewB = WeldSkewRows(-rB);
    float massSum = a.m_invMass + b.m_invMass;
    Mat33 k;

    for (int i = 0; i < 3; i++) {
        Vec3 armA = WeldTransformRow(WeldRow(s.m_skewA, i), inertiaA);
        Vec3 armB = WeldTransformRow(WeldRow(s.m_skewB, i), inertiaB);
        Vec3 kA = WeldTransformRow(armA, s.m_skewA);
        Vec3 kB = WeldTransformRow(armB, s.m_skewB);
        k.m[i][0] = (kA.x + kB.x) * -1.0f + massSum * (i == 0 ? 1.0f : 0.0f);
        k.m[i][1] = (kA.y + kB.y) * -1.0f + massSum * (i == 1 ? 1.0f : 0.0f);
        k.m[i][2] = (kA.z + kB.z) * -1.0f + massSum * (i == 2 ? 1.0f : 0.0f);
    }

    s.m_linearMass = CoreInverse33(k);

    if (joint.m_linearHertz <= 0.0f) {
        s.m_linearGamma = MakeVec(0.0f, 0.0f, 0.0f);
        s.m_linearBias = MakeVec(0.0f, 0.0f, 0.0f);
    } else {
        float omega = joint.m_linearHertz * 6.2831855f;
        Vec3 error = (b.m_x - a.m_x) + (rB - rA);
        Vec3 diagonal = WeldDiagonal(s.m_linearMass);
        Vec3 stiffness = diagonal * (omega * omega);
        float dampOmega = (joint.m_linearDamping + joint.m_linearDamping) * omega;
        Vec3 gamma = WeldSafeInverse(MakeVec((dampOmega * diagonal.x + stiffness.x * dt) * dt, (dampOmega * diagonal.y + stiffness.y * dt) * dt, (dampOmega * diagonal.z + stiffness.z * dt) * dt));
        s.m_linearGamma = gamma;
        s.m_linearBias = MakeVec(((gamma.x * dt) * stiffness.x) * error.x, ((gamma.y * dt) * stiffness.y) * error.y, ((gamma.z * dt) * stiffness.z) * error.z);
        s.m_linearMass = CoreInverse33(WeldAddDiagonal(k, gamma));
    }

    if (ctx.m_warmStart) {
        s.m_linearImpulse = s.m_linearImpulse * ctx.m_ratio;
        s.m_angularImpulse = s.m_angularImpulse * ctx.m_ratio;
        a.m_v = a.m_v - s.m_linearImpulse * a.m_invMass;
        a.m_w = a.m_w - WeldTransformRow(s.m_angularImpulse - WeldTransformRow(s.m_linearImpulse, s.m_skewA), inertiaA);
        b.m_v = s.m_linearImpulse * b.m_invMass + b.m_v;
        b.m_w = WeldTransformRow(s.m_angularImpulse - WeldTransformRow(s.m_linearImpulse, s.m_skewB), inertiaB) + b.m_w;
    } else {
        s.m_linearImpulse = MakeVec(0.0f, 0.0f, 0.0f);
        s.m_angularImpulse = MakeVec(0.0f, 0.0f, 0.0f);
    }
}

// PhysicsCoreJoint7E8SolveVelocity (PhysicsCore.cpp 13330).
static void WeldSolveVelocity(const PhysJoint& joint, SimBody& a, SimBody& b, WeldSolver& s, const StepContext& ctx) {
    (void)joint;
    (void)ctx;
    Vec3 previous = s.m_angularImpulse;
    Vec3 linearA = a.m_v;
    Vec3 angularA = a.m_w;
    Vec3 linearB = b.m_v;
    Vec3 angularB = b.m_w;
    Vec3 cdot = ((angularB - angularA) + s.m_angularBias) + Hadamard(previous, s.m_angularGamma);
    Vec3 impulse = -WeldTransformRow(cdot, s.m_angularMass) + previous;
    float lengthSq = (impulse.x * impulse.x + impulse.y * impulse.y) + impulse.z * impulse.z;

    // PhysicsCoreRsqrtNewton, one Newton step on the reciprocal square root.
    if (s.m_maxAngularSq < lengthSq) {
        float estimate = 1.0f / sqrtf(lengthSq);
        float rsqrt = (0.5f - (estimate * estimate) * (lengthSq * 0.5f)) * estimate + estimate;
        impulse = (impulse * rsqrt) * s.m_maxAngular;
    }

    Vec3 delta = impulse - previous;
    s.m_angularImpulse = impulse;
    angularA = angularA - WeldTransformRow(delta, s.m_inertiaA);
    angularB = WeldTransformRow(delta, s.m_inertiaB) + angularB;
    Vec3 linearCdot = ((((WeldTransformRow(angularB, s.m_skewB) + linearB) - linearA) - WeldTransformRow(angularA, s.m_skewA)) + s.m_linearBias) + Hadamard(s.m_linearImpulse, s.m_linearGamma);
    Vec3 linearImpulse = -WeldTransformRow(linearCdot, s.m_linearMass);
    Vec3 armA = WeldTransformRow(linearImpulse, s.m_skewA);
    Vec3 armB = WeldTransformRow(linearImpulse, s.m_skewB);
    s.m_linearImpulse = linearImpulse + s.m_linearImpulse;
    a.m_v = linearA - linearImpulse * a.m_invMass;
    a.m_w = angularA - -WeldTransformRow(armA, s.m_inertiaA);
    b.m_v = linearImpulse * b.m_invMass + linearB;
    b.m_w = -WeldTransformRow(armB, s.m_inertiaB) + angularB;
}

// PhysicsCoreJoint7E8SolvePosition (PhysicsCore.cpp 13362).
static bool WeldSolvePosition(const PhysJoint& joint, SimBody& a, SimBody& b, WeldSolver& s, const StepContext& ctx, float scale) {
    (void)ctx;
    float invMassA = a.m_invMass;
    float invMassB = b.m_invMass;
    Vec3 centerA = a.m_x;
    Quat rotationA = a.m_q;
    Vec3 centerB = b.m_x;
    Quat rotationB = b.m_q;

    if (joint.m_hertz == 0.0f) {
        Vec3 matrixA[3];
        Vec3 matrixB[3];
        WeldRotationMatrix(rotationA, matrixA);
        WeldRotationMatrix(rotationB, matrixB);
        Quat frameA = WeldQuatMul(rotationA, joint.m_frameA);
        Quat frameB = WeldQuatMul(rotationB, joint.m_frameB);
        Vec3 angularError = WeldFrameError(frameA, frameB);
        Mat33 inertiaA = WeldWorldInertia(matrixA, a.m_invInertia);
        Mat33 inertiaB = WeldWorldInertia(matrixB, b.m_invInertia);
        Vec3 solved = WeldSolve33(WeldRow(inertiaB, 0) + WeldRow(inertiaA, 0), WeldRow(inertiaB, 1) + WeldRow(inertiaA, 1), WeldRow(inertiaB, 2) + WeldRow(inertiaA, 2), angularError);
        rotationA = WeldIntegrate(rotationA, WeldTransformRow(solved, inertiaA), true);
        rotationB = WeldIntegrate(rotationB, WeldTransformRow(solved, inertiaB), false);
    }

    if (joint.m_linearHertz == 0.0f) {
        Vec3 localAnchorA = joint.m_anchorA * scale - s.m_localCenterA;
        Vec3 localAnchorB = joint.m_anchorB * scale - s.m_localCenterB;
        Vec3 pointMatrixA[3];
        Vec3 pointMatrixB[3];
        WeldRotationMatrix(rotationA, pointMatrixA);
        WeldRotationMatrix(rotationB, pointMatrixB);
        Mat33 skewA = WeldSkewRows(localAnchorA);
        Mat33 skewB = WeldSkewRows(localAnchorB);
        Vec3 armA[3];
        Vec3 armB[3];

        for (int i = 0; i < 3; i++) {
            armA[i] = WeldTransformRow(WeldRow(skewA, i), pointMatrixA[0], pointMatrixA[1], pointMatrixA[2]);
            armB[i] = WeldTransformRow(WeldRow(skewB, i), pointMatrixB[0], pointMatrixB[1], pointMatrixB[2]);
        }

        Mat33 kB = WeldWorldInertia(armB, b.m_invInertia);
        Mat33 kA = WeldWorldInertia(armA, a.m_invInertia);
        float massSum = invMassB + invMassA;
        Vec3 k0 = MakeVec(massSum * 1.0f + (kA.m[0][0] + kB.m[0][0]), massSum * 0.0f + (kA.m[0][1] + kB.m[0][1]), massSum * 0.0f + (kA.m[0][2] + kB.m[0][2]));
        Vec3 k1 = MakeVec((kA.m[1][0] + kB.m[1][0]) + massSum * 0.0f, (kA.m[1][1] + kB.m[1][1]) + massSum * 1.0f, (kA.m[1][2] + kB.m[1][2]) + massSum * 0.0f);
        Vec3 k2 = MakeVec((kA.m[2][0] + kB.m[2][0]) + massSum * 0.0f, (kA.m[2][1] + kB.m[2][1]) + massSum * 0.0f, (kA.m[2][2] + kB.m[2][2]) + massSum * 1.0f);
        Vec3 worldAnchorA = WeldTransformRow(localAnchorA, pointMatrixA[0], pointMatrixA[1], pointMatrixA[2]);
        Vec3 worldAnchorB = WeldTransformRow(localAnchorB, pointMatrixB[0], pointMatrixB[1], pointMatrixB[2]);
        Vec3 pointError = -((worldAnchorB + (centerB - centerA)) - worldAnchorA);
        Vec3 pointSolved = WeldSolve33(k0, k1, k2, pointError);
        Vec3 angularA = MakeVec(Dot(pointSolved, armA[0]), Dot(pointSolved, armA[1]), Dot(pointSolved, armA[2]));
        Vec3 angularB = MakeVec(Dot(pointSolved, armB[0]), Dot(pointSolved, armB[1]), Dot(pointSolved, armB[2]));

        // The point pass turns each body in its local frame, q -/+ 0.5 * q * (delta, 0) with delta = -(local * angular).
        Vec3 deltaA = -MakeVec((angularA.x * a.m_invInertia.m[0][0] + angularA.y * a.m_invInertia.m[1][0]) + angularA.z * a.m_invInertia.m[2][0], (angularA.x * a.m_invInertia.m[0][1] + angularA.y * a.m_invInertia.m[1][1]) + angularA.z * a.m_invInertia.m[2][1], (angularA.x * a.m_invInertia.m[0][2] + angularA.y * a.m_invInertia.m[1][2]) + angularA.z * a.m_invInertia.m[2][2]);
        Vec3 deltaB = -MakeVec((angularB.x * b.m_invInertia.m[0][0] + angularB.y * b.m_invInertia.m[1][0]) + angularB.z * b.m_invInertia.m[2][0], (angularB.x * b.m_invInertia.m[0][1] + angularB.y * b.m_invInertia.m[1][1]) + angularB.z * b.m_invInertia.m[2][1], (angularB.x * b.m_invInertia.m[0][2] + angularB.y * b.m_invInertia.m[1][2]) + angularB.z * b.m_invInertia.m[2][2]);
        const Quat& qa = rotationA;
        Quat stepA = MakeQuat((-qa.z * deltaA.y + deltaA.x * qa.w) + qa.y * deltaA.z, (qa.w * deltaA.y + deltaA.x * qa.z) + -qa.x * deltaA.z, (qa.x * deltaA.y + deltaA.x * -qa.y) + qa.w * deltaA.z, (-qa.y * deltaA.y + deltaA.x * -qa.x) + -qa.z * deltaA.z);
        Quat updatedA = MakeQuat(qa.x - stepA.x * 0.5f, qa.y - stepA.y * 0.5f, qa.z - stepA.z * 0.5f, qa.w - stepA.w * 0.5f);
        const Quat& qb = rotationB;
        Quat stepB = MakeQuat((deltaB.x * qb.w + -qb.z * deltaB.y) + qb.y * deltaB.z, (deltaB.x * qb.z + qb.w * deltaB.y) + -qb.x * deltaB.z, (deltaB.x * -qb.y + qb.x * deltaB.y) + qb.w * deltaB.z, (deltaB.x * -qb.x + -qb.y * deltaB.y) + -qb.z * deltaB.z);
        Quat updatedB = MakeQuat(stepB.x * 0.5f + qb.x, stepB.y * 0.5f + qb.y, stepB.z * 0.5f + qb.z, stepB.w * 0.5f + qb.w);
        centerA = centerA - pointSolved * invMassA;
        rotationA = WeldNormalize(updatedA);
        centerB = pointSolved * invMassB + centerB;
        rotationB = WeldNormalize(updatedB);
    }

    a.m_x = centerA;
    a.m_q = rotationA;
    b.m_x = centerB;
    b.m_q = rotationB;
    return true;
}

// PhysicsCoreSlot740.
struct DistanceSolver {
    Vec3 m_localCenterA;
    Vec3 m_localCenterB;
    Vec3 m_axis;
    Vec3 m_crossA;
    Vec3 m_crossB;
    Vec3 m_angularA;
    Vec3 m_angularB;
    float m_lowerImpulse;
    float m_upperImpulse;
    float m_mass;
    float m_gamma;
    float m_lowerBias;
    float m_upperBias;
    float m_minLength;
    float m_maxLength;
    float m_hertz;
    float m_dampingRatio;
};

// PhysicsCoreJoint740Prepare (PhysicsCore.cpp 11881).
static void DistancePrepare(const PhysJoint& joint, SimBody& a, SimBody& b, DistanceSolver& s, const StepContext& ctx, float scale) {
    // M2PhysicsDistanceJoint::Create and PhysicsCoreJointInit case 2: min = max = scale * length, hertz 0, damping 0.7.
    s.m_minLength = scale * joint.m_length;
    s.m_maxLength = scale * joint.m_length;
    s.m_hertz = 0.0f;
    s.m_dampingRatio = 0.7f;
    Vec3 localA = joint.m_anchorA * scale - a.m_com;
    s.m_localCenterA = a.m_com;
    s.m_localCenterB = b.m_com;
    float invMassA = a.m_invMass;
    float invMassB = b.m_invMass;
    Mat33 inertiaA = WorldInvInertia(a);
    Mat33 inertiaB = WorldInvInertia(b);
    Vec3 rA = WeldRotate(a.m_q, localA);
    Vec3 rB = WeldRotate(b.m_q, joint.m_anchorB * scale - b.m_com);
    Vec3 zero = MakeVec(0.0f, 0.0f, 0.0f);
    Vec3 d = (b.m_x - a.m_x) + (rB - rA);
    float lengthSq = Dot(d, d);
    float k;
    float mass;

    if (0.005f * 0.005f < lengthSq) {
        Vec3 axis = d * (1.0f / sqrtf(lengthSq));
        s.m_axis = axis;
        s.m_crossA = Cross(rA, axis);
        s.m_crossB = Cross(rB, axis);
        s.m_angularA = WeldTransformRow(s.m_crossA, inertiaA);
        s.m_angularB = WeldTransformRow(s.m_crossB, inertiaB);
        k = (Dot(s.m_angularA, s.m_crossA) + (invMassB + invMassA)) + Dot(s.m_angularB, s.m_crossB);
        mass = CoreSafeInverse(k);
        s.m_mass = mass;
    } else {
        s.m_axis = zero;
        k = 0.0f;
        s.m_crossA = zero;
        mass = 0.0f;
        s.m_crossB = zero;
        s.m_angularA = zero;
        s.m_angularB = zero;
        s.m_lowerImpulse = 0.0f;
        s.m_upperImpulse = 0.0f;
        s.m_mass = 0.0f;
    }

    float length = sqrtf(lengthSq);
    float lower = length - s.m_minLength;
    float upper = s.m_maxLength - length;
    float biasScale;

    if (s.m_hertz <= 0.0f) {
        s.m_gamma = 0.0f;
        biasScale = WeldMax(0.0f, upper);
        s.m_lowerBias = WeldMax(0.0f, lower) * ctx.m_invDt;
        upper = ctx.m_invDt;
    } else {
        float dt = ctx.m_dt;
        float omega = s.m_hertz * 6.2831855f;
        float stiffness = (omega * omega) * mass;
        float gamma = CoreSafeInverse(((((s.m_dampingRatio + s.m_dampingRatio) * omega) * mass) + stiffness * dt) * dt);
        s.m_gamma = gamma;
        biasScale = (gamma * dt) * stiffness;
        s.m_mass = 1.0f / (gamma + k);
        s.m_lowerBias = biasScale * lower;
    }

    s.m_upperBias = upper * biasScale;

    if (ctx.m_warmStart) {
        s.m_lowerImpulse = s.m_lowerImpulse * ctx.m_ratio;
        s.m_upperImpulse = ctx.m_ratio * s.m_upperImpulse;
        float impulse = s.m_lowerImpulse - s.m_upperImpulse;
        Vec3 linear = s.m_axis * impulse;
        a.m_v = a.m_v - linear * invMassA;
        a.m_w = a.m_w - s.m_angularA * impulse;
        b.m_v = linear * invMassB + b.m_v;
        b.m_w = s.m_angularB * impulse + b.m_w;
    } else {
        s.m_lowerImpulse = 0.0f;
        s.m_upperImpulse = 0.0f;
    }
}

// PhysicsCoreJoint740SolveVelocity (PhysicsCore.cpp 11963).
static void DistanceSolveVelocity(const PhysJoint& joint, SimBody& a, SimBody& b, DistanceSolver& s, const StepContext& ctx) {
    (void)joint;
    (void)ctx;
    float minLength = s.m_minLength;
    float maxLength = s.m_maxLength;
    Vec3 linearA = a.m_v;
    Vec3 angularA = a.m_w;
    Vec3 linearB = b.m_v;
    Vec3 angularB = b.m_w;
    float invMassA = a.m_invMass;
    float invMassB = b.m_invMass;

    if (minLength > 0.0f) {
        float dotA = Dot(angularA, s.m_crossA);

        if (minLength == maxLength) {
            Vec3 axis = s.m_axis;
            float cdot = (Dot(angularB, s.m_crossB) + Dot(linearB - linearA, axis)) - dotA;
            float impulse = ((cdot + s.m_lowerBias) + s.m_lowerImpulse * s.m_gamma) * -s.m_mass;
            Vec3 linear = axis * impulse;
            s.m_lowerImpulse = impulse + s.m_lowerImpulse;
            a.m_v = linearA - linear * invMassA;
            b.m_v = linearB + linear * invMassB;
            a.m_w = angularA - s.m_angularA * impulse;
            b.m_w = angularB + s.m_angularB * impulse;
            return;
        }

        float previous = s.m_lowerImpulse;
        Vec3 axis = s.m_axis;
        float cdot = (Dot(linearB - linearA, axis) + Dot(angularB, s.m_crossB)) - dotA;
        float accumulated = WeldMax(0.0f, ((cdot + s.m_lowerBias) + previous * s.m_gamma) * -s.m_mass + previous);
        s.m_lowerImpulse = accumulated;
        float impulse = accumulated - previous;
        Vec3 linear = axis * impulse;
        linearB = linearB + linear * invMassB;
        linearA = linearA - linear * invMassA;
        angularA = angularA - s.m_angularA * impulse;
        angularB = angularB + s.m_angularB * impulse;
    }

    if (maxLength > 0.0f) {
        float dotA = Dot(angularA, s.m_crossA);
        float dotB = Dot(angularB, s.m_crossB);
        Vec3 axis = -s.m_axis;
        float dotLinear = Dot(linearB - linearA, axis);
        float previous = s.m_upperImpulse;
        float accumulated = WeldMax(0.0f, ((((dotLinear - dotB) + dotA) + s.m_upperBias) + previous * s.m_gamma) * -s.m_mass + previous);
        s.m_upperImpulse = accumulated;
        float impulse = accumulated - previous;
        Vec3 linear = axis * impulse;
        linearB = linearB + linear * invMassB;
        linearA = linearA - linear * invMassA;
        angularA = angularA + s.m_angularA * impulse;
        angularB = angularB - s.m_angularB * impulse;
    }

    a.m_v = linearA;
    a.m_w = angularA;
    b.m_v = linearB;
    b.m_w = angularB;
}

// PhysicsCoreJoint740SolvePosition (PhysicsCore.cpp 12028).
static bool DistanceSolvePosition(const PhysJoint& joint, SimBody& a, SimBody& b, DistanceSolver& s, const StepContext& ctx, float scale) {
    (void)ctx;

    if (s.m_hertz > 0.0f) {
        return true;
    }

    Quat rotationA = a.m_q;
    Quat rotationB = b.m_q;
    float invMassA = a.m_invMass;
    float invMassB = b.m_invMass;
    Vec3 centerA = a.m_x;
    Vec3 centerB = b.m_x;
    Vec3 rA = WeldRotate(rotationA, joint.m_anchorA * scale - s.m_localCenterA);
    Vec3 rB = WeldRotate(rotationB, joint.m_anchorB * scale - s.m_localCenterB);
    Vec3 d = (rB - rA) + (centerB - centerA);
    float length = sqrtf(Dot(d, d));

    if (!(length >= 0.0f)) {
        return true;
    }

    Vec3 axis = d * (1.0f / length);
    Vec3 crossA = Cross(rA, axis);
    Vec3 crossB = Cross(rB, axis);
    Vec3 worldA = WeldRotate(rotationA, WeldTransformRow(WeldInverseRotate(rotationA, crossA), a.m_invInertia));
    Vec3 worldB = WeldRotate(rotationB, WeldTransformRow(WeldInverseRotate(rotationB, crossB), b.m_invInertia));
    float mass = CoreSafeInverse((Dot(worldA, crossA) + (invMassB + invMassA)) + Dot(worldB, crossB));
    float maxLength = s.m_maxLength;
    float minLength = s.m_minLength;
    float error;

    if (minLength > 0.0f && minLength == maxLength) {
        error = length - maxLength;
    } else if (minLength > 0.0f && length < minLength) {
        error = length - minLength;
    } else if (maxLength > 0.0f && maxLength < length) {
        error = length - maxLength;
    } else {
        return true;
    }

    float impulse = -mass * error;
    Vec3 angularA = worldA * impulse;
    Vec3 linear = axis * impulse;
    Vec3 angularB = worldB * impulse;
    a.m_x = centerA - linear * invMassA;
    a.m_q = WeldIntegrate(rotationA, angularA, true);
    b.m_x = linear * invMassB + centerB;
    b.m_q = WeldIntegrate(rotationB, angularB, false);
    return true;
}

// PhysicsCoreSlot788.
struct PrismaticSolver {
    bool m_created;
    Vec3 m_localCenterA;
    Vec3 m_localCenterB;
    Vec3 m_axes[3];
    Vec3 m_perpCross[4];
    Vec3 m_perpMass;
    Vec3 m_perpImpulse;
    Mat33 m_angularMass;
    Vec3 m_angularImpulse;
    float m_springMass;
    float m_bias;
    float m_gamma;
    float m_appliedMaxForce;
    Vec3 m_axialCrossA;
    Vec3 m_axialCrossB;
    float m_springImpulse;
    float m_axialMass;
    uint8_t m_limitState;
    float m_limitImpulse;
    Mat33 m_inertiaA;
    Mat33 m_inertiaB;
};

// PhysicsCoreJoint788Prepare (PhysicsCore.cpp 12170).
static void PrismaticPrepare(const PhysJoint& joint, SimBody& a, SimBody& b, PrismaticSolver& s, const StepContext& ctx, float scale) {
    // PhysicsCoreJointInit case 5 (PhysicsCore.cpp 1398), the limit state starts at 1 when upper > lower.
    if (!s.m_created) {
        s.m_created = true;
        s.m_limitState = joint.m_limit ? LIMIT_FREE : LIMIT_OFF;
    }

    float invMassA = a.m_invMass;
    float invMassB = b.m_invMass;
    s.m_inertiaA = WorldInvInertia(a);
    s.m_inertiaB = WorldInvInertia(b);
    const Mat33& inertiaA = s.m_inertiaA;
    const Mat33& inertiaB = s.m_inertiaB;
    s.m_localCenterA = a.m_com;
    s.m_localCenterB = b.m_com;
    float dt = ctx.m_dt;
    Vec3 zero = MakeVec(0.0f, 0.0f, 0.0f);
    WeldRotationMatrix(WeldQuatMul(a.m_q, joint.m_frameA), s.m_axes);
    Vec3 axis = s.m_axes[2];
    Vec3 rA = WeldRotate(a.m_q, joint.m_anchorA * scale - a.m_com);
    Vec3 rB = WeldRotate(b.m_q, joint.m_anchorB * scale - b.m_com);
    Vec3 d = (b.m_x - a.m_x) + (rB - rA);
    Vec3 armA = d + rA;
    float translation = Dot(d, axis);
    s.m_axialCrossA = -Cross(armA, axis);
    s.m_axialCrossB = Cross(rB, axis);
    Vec3 axialAngularA = WeldTransformRow(s.m_axialCrossA, inertiaA);
    Vec3 axialAngularB = WeldTransformRow(s.m_axialCrossB, inertiaB);
    float massSum = invMassB + invMassA;
    float k = (Dot(axialAngularA, s.m_axialCrossA) + massSum) + Dot(axialAngularB, s.m_axialCrossB);
    float axialMass = CoreSafeInverse(k);
    s.m_axialMass = axialMass;
    float maxForce;
    float bias;
    float gamma;

    if (!joint.m_mode) {
        s.m_springMass = 0.0f;
        maxForce = 0.0f;
        s.m_springImpulse = 0.0f;
        bias = 0.0f;
        gamma = 0.0f;
    } else if (joint.m_mode == 1) {
        float omega = joint.m_hertz * 6.2831855f;
        float stiffness = (omega * omega) * axialMass;
        float softness = CoreSafeInverse(((((joint.m_damping * 2.0f) * omega) * axialMass) + stiffness * dt) * dt);
        maxForce = 3.4028235e38f;
        s.m_springMass = CoreSafeInverse(softness + k);
        bias = softness * dt * stiffness * (translation - joint.m_length);
        gamma = softness;
    } else {
        maxForce = joint.m_maxTorque;
        s.m_springMass = axialMass;
        bias = -joint.m_motorSpeed;
        gamma = 0.0f;
    }

    s.m_gamma = gamma;
    s.m_bias = bias;
    s.m_appliedMaxForce = maxForce;
    uint8_t limitState = s.m_limitState;

    if (limitState) {
        float lower = joint.m_lower;
        float value = translation;

        if (fabsf(joint.m_upper - lower) < 0.01f) {
            s.m_limitState = LIMIT_LOCKED;
        } else if (value > lower) {
            if (value < joint.m_upper) {
                s.m_limitState = LIMIT_FREE;
                s.m_limitImpulse = 0.0f;
            } else if (limitState != LIMIT_UPPER) {
                s.m_limitState = LIMIT_UPPER;
                s.m_limitImpulse = 0.0f;
            }
        } else if (limitState != LIMIT_LOWER) {
            s.m_limitState = LIMIT_LOWER;
            s.m_limitImpulse = 0.0f;
        }
    } else {
        s.m_limitImpulse = 0.0f;
    }

    s.m_angularMass = CoreInverse33(WeldAdd(inertiaB, inertiaA));
    Vec3 perp1 = s.m_axes[0];
    Vec3 perp2 = s.m_axes[1];
    Vec3 crossA1 = -Cross(armA, perp1);
    Vec3 crossB1 = Cross(rB, perp1);
    Vec3 crossA2 = -Cross(armA, perp2);
    Vec3 crossB2 = Cross(rB, perp2);
    s.m_perpCross[0] = crossA1;
    s.m_perpCross[1] = crossB1;
    s.m_perpCross[2] = crossA2;
    s.m_perpCross[3] = crossB2;
    Vec3 angularA1 = WeldTransformRow(crossA1, inertiaA);
    Vec3 angularA2 = WeldTransformRow(crossA2, inertiaA);
    Vec3 angularB1 = WeldTransformRow(crossB1, inertiaB);
    Vec3 angularB2 = WeldTransformRow(crossB2, inertiaB);
    float k11 = (Dot(angularA1, crossA1) + massSum) + Dot(angularB1, crossB1);
    float k12 = Dot(angularA2, crossA1) + Dot(angularB2, crossB1);
    float k22 = (Dot(angularA2, crossA2) + massSum) + Dot(angularB2, crossB2);
    float inverse = CoreSafeInverse(k22 * k11 - k12 * k12);
    s.m_perpMass = MakeVec(inverse * k22, -inverse * k12, inverse * k11);

    if (ctx.m_warmStart) {
        float ratio = ctx.m_ratio;
        s.m_perpImpulse = s.m_perpImpulse * ratio;
        s.m_angularImpulse = s.m_angularImpulse * ratio;
        float limitImpulse = ratio * s.m_limitImpulse;
        float springImpulse = ratio * s.m_springImpulse;
        s.m_limitImpulse = limitImpulse;
        s.m_springImpulse = springImpulse;
        float axialImpulse = springImpulse + limitImpulse;
        Vec3 axialLinear = axis * axialImpulse;
        a.m_v = a.m_v - axialLinear * invMassA;
        b.m_v = axialLinear * invMassB + b.m_v;
        a.m_w = axialAngularA * axialImpulse + a.m_w;
        b.m_w = axialAngularB * axialImpulse + b.m_w;
        a.m_w = a.m_w - WeldTransformRow(s.m_angularImpulse, inertiaA);
        b.m_w = WeldTransformRow(s.m_angularImpulse, inertiaB) + b.m_w;
        float impulseX = s.m_perpImpulse.x;
        float impulseY = s.m_perpImpulse.y;
        Vec3 perpLinear = perp2 * impulseY + perp1 * impulseX;
        a.m_v = a.m_v - perpLinear * invMassA;
        b.m_v = perpLinear * invMassB + b.m_v;
        a.m_w = (angularA2 * impulseY + angularA1 * impulseX) + a.m_w;
        b.m_w = (angularB2 * impulseY + angularB1 * impulseX) + b.m_w;
    } else {
        s.m_perpImpulse = zero;
        s.m_angularImpulse = zero;
        s.m_springImpulse = 0.0f;
        s.m_limitImpulse = 0.0f;
    }
}

// PhysicsCoreJoint788SolveVelocity (PhysicsCore.cpp 12313).
static void PrismaticSolveVelocity(const PhysJoint& joint, SimBody& a, SimBody& b, PrismaticSolver& s, const StepContext& ctx) {
    (void)joint;
    const Mat33& inertiaA = s.m_inertiaA;
    const Mat33& inertiaB = s.m_inertiaB;
    float invMassA = a.m_invMass;
    float invMassB = b.m_invMass;
    Vec3 axis = s.m_axes[2];
    Vec3 angularB = b.m_w;
    Vec3 angularA = a.m_w;
    Vec3 linearA = a.m_v;
    Vec3 linearB = b.m_v;
    Vec3 axialAngularA = WeldTransformRow(s.m_axialCrossA, inertiaA);
    Vec3 axialAngularB = WeldTransformRow(s.m_axialCrossB, inertiaB);
    uint8_t limitState = s.m_limitState;
    float maxImpulse = s.m_appliedMaxForce * ctx.m_dt;
    float previous = s.m_springImpulse;
    float cdot = ((Dot(linearB - linearA, axis) + Dot(s.m_axialCrossA, angularA)) + Dot(s.m_axialCrossB, angularB)) + (s.m_springImpulse * s.m_gamma + s.m_bias);
    float accumulated = WeldMax(-maxImpulse, WeldMin(cdot * -s.m_springMass + previous, maxImpulse));
    s.m_springImpulse = accumulated;
    float impulse = accumulated - previous;
    Vec3 linear = axis * impulse;
    angularA = axialAngularA * impulse + angularA;
    angularB = axialAngularB * impulse + angularB;
    linearB = linear * invMassB + linearB;
    linearA = linearA - linear * invMassA;

    if (limitState >= LIMIT_LOWER) {
        Vec3 limitAxis = s.m_axes[2];
        float limitCdot = (Dot(linearB - linearA, limitAxis) + Dot(s.m_axialCrossA, angularA)) + Dot(s.m_axialCrossB, angularB);
        float lambda = limitCdot * -s.m_axialMass;
        float limitImpulse = s.m_limitImpulse;

        if (limitState == LIMIT_LOCKED) {
            limitImpulse = limitImpulse + lambda;
        } else if (limitState == LIMIT_LOWER || limitState == LIMIT_UPPER) {
            float clamped = limitState == LIMIT_LOWER ? WeldMax(limitImpulse + lambda, 0.0f) : WeldMin(limitImpulse + lambda, 0.0f);
            lambda = clamped - limitImpulse;
            limitImpulse = clamped;
        }

        s.m_limitImpulse = limitImpulse;
        Vec3 limitLinear = limitAxis * lambda;
        linearB = linearB + limitLinear * invMassB;
        linearA = linearA - limitLinear * invMassA;
        angularA = angularA + axialAngularA * lambda;
        angularB = angularB + axialAngularB * lambda;
    }

    Vec3 angularImpulse = WeldTransformRow(angularA - angularB, s.m_angularMass);
    s.m_angularImpulse = angularImpulse + s.m_angularImpulse;
    angularB = WeldTransformRow(angularImpulse, inertiaB) + angularB;
    angularA = angularA - WeldTransformRow(angularImpulse, inertiaA);
    Vec3 relative = linearB - linearA;
    float cdot1 = (Dot(s.m_axes[0], relative) + Dot(s.m_perpCross[0], angularA)) + Dot(s.m_perpCross[1], angularB);
    float cdot2 = (Dot(s.m_axes[1], relative) + Dot(s.m_perpCross[2], angularA)) + Dot(s.m_perpCross[3], angularB);
    float offDiagonal = s.m_perpMass.y;
    float impulse1 = -(s.m_perpMass.x * cdot1 + cdot2 * offDiagonal);
    float impulse2 = -(s.m_perpMass.z * cdot2 + cdot1 * offDiagonal);
    Vec3 perpLinear = s.m_axes[1] * impulse2 + s.m_axes[0] * impulse1;
    s.m_perpImpulse = MakeVec((impulse2 * 0.0f + impulse1 * 1.0f) + s.m_perpImpulse.x, (impulse2 * 1.0f + impulse1 * 0.0f) + s.m_perpImpulse.y, (impulse2 * 0.0f + impulse1 * 0.0f) + s.m_perpImpulse.z);
    a.m_v = linearA - perpLinear * invMassA;
    a.m_w = (WeldTransformRow(s.m_perpCross[2], inertiaA) * impulse2 + WeldTransformRow(s.m_perpCross[0], inertiaA) * impulse1) + angularA;
    b.m_v = perpLinear * invMassB + linearB;
    b.m_w = (WeldTransformRow(s.m_perpCross[3], inertiaB) * impulse2 + WeldTransformRow(s.m_perpCross[1], inertiaB) * impulse1) + angularB;
}

// PhysicsCoreJoint788SolvePosition (PhysicsCore.cpp 12387).
static bool PrismaticSolvePosition(const PhysJoint& joint, SimBody& a, SimBody& b, PrismaticSolver& s, const StepContext& ctx, float scale) {
    (void)ctx;
    float invMassA = a.m_invMass;
    float invMassB = b.m_invMass;
    uint8_t limitState = s.m_limitState;
    Quat rotationA = a.m_q;
    Quat rotationB = b.m_q;
    Vec3 centerA = a.m_x;
    Vec3 centerB = b.m_x;
    Vec3 localAnchorA = joint.m_anchorA * scale - s.m_localCenterA;
    Vec3 localAnchorB = joint.m_anchorB * scale - s.m_localCenterB;
    Vec3 localAxes[3];
    WeldRotationMatrix(joint.m_frameA, localAxes);

    if (limitState) {
        Vec3 matrixA[3];
        Vec3 matrixB[3];
        WeldRotationMatrix(rotationA, matrixA);
        WeldRotationMatrix(rotationB, matrixB);
        Vec3 rA = WeldTransformRow(localAnchorA, matrixA[0], matrixA[1], matrixA[2]);
        Vec3 rB = WeldTransformRow(localAnchorB, matrixB[0], matrixB[1], matrixB[2]);
        Vec3 d = (rB - rA) + (centerB - centerA);
        Mat33 inertiaA = WeldWorldInertia(matrixA, a.m_invInertia);
        Mat33 inertiaB = WeldWorldInertia(matrixB, b.m_invInertia);
        Vec3 axis = WeldTransformRow(localAxes[2], matrixA[0], matrixA[1], matrixA[2]);
        Vec3 crossA = Cross(d + rA, axis);
        Vec3 crossB = Cross(rB, axis);
        Vec3 angularA = WeldTransformRow(crossA, inertiaA);
        Vec3 angularB = WeldTransformRow(crossB, inertiaB);
        float mass = CoreSafeInverse((Dot(angularA, crossA) + (invMassB + invMassA)) + Dot(angularB, crossB));
        float translation = Dot(d, axis);
        float lower = joint.m_lower;
        float upper = joint.m_upper;
        float error;

        if (limitState == LIMIT_LOCKED) {
            error = WeldMax(-0.25f, WeldMin(translation, 0.25f));
        } else if (translation <= lower) {
            error = WeldMax(-0.25f, WeldMin((translation - lower) + 0.005f, 0.0f));
        } else if (upper <= translation) {
            error = WeldMax(0.0f, WeldMin((translation - upper) - 0.005f, 0.25f));
        } else {
            error = 0.0f;
        }

        float impulse = (-mass * error) * 0.2f;
        Vec3 linear = axis * impulse;
        centerA = centerA - linear * invMassA;
        centerB = centerB + linear * invMassB;
        rotationA = WeldIntegrate(rotationA, angularA * impulse, true);
        rotationB = WeldIntegrate(rotationB, angularB * impulse, false);
    }

    Vec3 matrixA[3];
    Vec3 matrixB[3];
    WeldRotationMatrix(rotationA, matrixA);
    WeldRotationMatrix(rotationB, matrixB);
    Quat frameA = WeldQuatMul(rotationA, joint.m_frameA);
    Quat frameB = WeldQuatMul(rotationB, joint.m_frameB);
    Vec3 angularError = WeldFrameError(frameA, frameB);
    Mat33 inertiaA = WeldWorldInertia(matrixA, a.m_invInertia);
    Mat33 inertiaB = WeldWorldInertia(matrixB, b.m_invInertia);
    Vec3 solved = WeldSolve33(WeldRow(inertiaB, 0) + WeldRow(inertiaA, 0), WeldRow(inertiaB, 1) + WeldRow(inertiaA, 1), WeldRow(inertiaB, 2) + WeldRow(inertiaA, 2), angularError);
    rotationA = WeldIntegrate(rotationA, WeldTransformRow(solved, inertiaA), true);
    rotationB = WeldIntegrate(rotationB, WeldTransformRow(solved, inertiaB), false);
    WeldRotationMatrix(rotationA, matrixA);
    WeldRotationMatrix(rotationB, matrixB);
    Vec3 rA = WeldTransformRow(localAnchorA, matrixA[0], matrixA[1], matrixA[2]);
    Vec3 rB = WeldTransformRow(localAnchorB, matrixB[0], matrixB[1], matrixB[2]);
    inertiaA = WeldWorldInertia(matrixA, a.m_invInertia);
    inertiaB = WeldWorldInertia(matrixB, b.m_invInertia);
    Vec3 perp1 = WeldTransformRow(localAxes[0], matrixA[0], matrixA[1], matrixA[2]);
    Vec3 d = (rB - rA) + (centerB - centerA);
    Vec3 perp2 = WeldTransformRow(localAxes[1], matrixA[0], matrixA[1], matrixA[2]);
    Vec3 armA = rA + d;
    float error1 = Dot(perp1, d);
    float error2 = Dot(perp2, d);
    Vec3 crossA1 = -Cross(armA, perp1);
    Vec3 crossB1 = Cross(rB, perp1);
    Vec3 crossA2 = -Cross(armA, perp2);
    Vec3 crossB2 = Cross(rB, perp2);
    Vec3 angularA1 = WeldTransformRow(crossA1, inertiaA);
    Vec3 angularA2 = WeldTransformRow(crossA2, inertiaA);
    Vec3 angularB1 = WeldTransformRow(crossB1, inertiaB);
    Vec3 angularB2 = WeldTransformRow(crossB2, inertiaB);
    float massSum = invMassB + invMassA;
    float k11 = (Dot(crossA1, angularA1) + massSum) + Dot(crossB1, angularB1);
    float k12 = Dot(crossA1, angularA2) + Dot(crossB1, angularB2);
    float k22 = (Dot(crossA2, angularA2) + massSum) + Dot(crossB2, angularB2);
    float inverse = CoreSafeInverse(k22 * k11 - k12 * k12);
    float offDiagonal = -inverse * k12;
    float impulse1 = -((inverse * k22) * error1 + error2 * offDiagonal);
    float impulse2 = -((inverse * k11) * error2 + error1 * offDiagonal);
    Vec3 linear = perp2 * impulse2 + perp1 * impulse1;
    Vec3 angularA = angularA2 * impulse2 + angularA1 * impulse1;
    Vec3 angularB = angularB2 * impulse2 + angularB1 * impulse1;
    a.m_x = centerA - linear * invMassA;
    a.m_q = WeldIntegrate(rotationA, angularA, false);
    b.m_x = linear * invMassB + centerB;
    b.m_q = WeldIntegrate(rotationB, angularB, false);
    return true;
}

struct TreeNode {
    Vec3 m_lower;
    Vec3 m_upper;
    int64_t m_userId;
    int32_t m_parent;
    int32_t m_child1;
    int32_t m_child2;
    int32_t m_height;
};

class TreeBroadPhase {
    public:
    std::vector<TreeNode> m_nodes;
    int32_t m_root = -1;
    int32_t m_freeList = -1;
    int32_t m_nodeCount = 0;
    int32_t m_proxyCount = 0;
    int32_t m_rebalanceIndex = 0;
};

static inline int32_t TreeCapacity(const TreeBroadPhase& tree) {
    return int32_t(tree.m_nodes.size());
}

// _mm_min_ps per lane.
static inline Vec3 TreeMin(const Vec3& a, const Vec3& b) {
    return MakeVec(a.x < b.x ? a.x : b.x, a.y < b.y ? a.y : b.y, a.z < b.z ? a.z : b.z);
}

// _mm_max_ps per lane.
static inline Vec3 TreeMax(const Vec3& a, const Vec3& b) {
    return MakeVec(a.x > b.x ? a.x : b.x, a.y > b.y ? a.y : b.y, a.z > b.z ? a.z : b.z);
}

// (x AND 0x7F800000) == 0x7F800000 per lane, true for infinities and NaNs.
static inline bool TreeExponentAllOnes(float value) {
    return !std::isfinite(value);
}

// PhysicsDynamicTreeArea (PhysicsDynamicTree.cpp 17).
static inline float TreeArea(const Vec3& lower, const Vec3& upper) {
    float x = upper.x - lower.x;
    float y = upper.y - lower.y;
    float z = upper.z - lower.z;
    float zy = z + y;
    float a = x * zy;
    float b = z * y;
    return a + b;
}

// PhysicsDynamicTreeLengthSquared (PhysicsDynamicTree.cpp 26).
static inline float TreeLengthSquared(const Vec3& value) {
    float x = value.x * value.x;
    float y = value.y * value.y;
    float z = value.z * value.z;
    return x + y + z;
}

// PhysicsDynamicTreeContains (PhysicsDynamicTree.cpp 35).
static inline bool TreeContains(const Vec3& lower, const Vec3& upper, const Vec3& innerLower, const Vec3& innerUpper) {
    return (innerUpper.x <= upper.x && lower.x <= innerLower.x)
        && (innerUpper.y <= upper.y && lower.y <= innerLower.y)
        && (innerUpper.z <= upper.z && lower.z <= innerLower.z);
}

// PhysicsAabbCost (PhysicsDynamicTree.cpp 565).
static inline float TreeAabbCost(const Vec3& lower, const Vec3& upper) {
    float x = upper.x - lower.x;
    float y = upper.y - lower.y;
    float z = upper.z - lower.z;
    float zy = z + y;
    float a = x * zy;
    float b = z * y;
    return a + b;
}

// (a + b) * 0.5f per lane.
static inline Vec3 TreeHalfSum(const Vec3& a, const Vec3& b, float half) {
    float x = a.x + b.x;
    float y = a.y + b.y;
    float z = a.z + b.z;
    float hx = x * half;
    float hy = y * half;
    float hz = z * half;
    return MakeVec(hx, hy, hz);
}

static inline Vec3 TreeSub(const Vec3& a, const Vec3& b) {
    return MakeVec(a.x - b.x, a.y - b.y, a.z - b.z);
}

// PhysicsDynamicTree::AllocateNode (PhysicsDynamicTree.cpp 40).
static int32_t TreeAllocateNode(TreeBroadPhase& tree) {
    int32_t node = tree.m_freeList;
    if (node == -1) {
        int32_t oldCapacity = TreeCapacity(tree);
        int32_t capacity = oldCapacity / 2 + oldCapacity;
        int32_t grown = 8;
        if (capacity > 8) {
            grown = capacity;
        }
        std::vector<TreeNode> nodes(size_t(grown), TreeNode{});
        for (int32_t i = 0; i < tree.m_nodeCount; ++i) {
            nodes[i] = tree.m_nodes[i];
        }
        for (int32_t i = tree.m_nodeCount; i < grown; ++i) {
            nodes[i].m_parent = i + 1;
            nodes[i].m_child1 = 111111111;
            nodes[i].m_child2 = 111111111;
            nodes[i].m_height = -1;
            nodes[i].m_userId = 0;
        }
        nodes[grown - 1].m_parent = -1;
        tree.m_nodes.swap(nodes);
        node = tree.m_nodeCount;
        tree.m_freeList = node;
    }
    tree.m_freeList = tree.m_nodes[node].m_parent;
    tree.m_nodes[node].m_parent = -1;
    tree.m_nodes[node].m_child1 = -1;
    tree.m_nodes[node].m_child2 = -1;
    tree.m_nodes[node].m_height = 0;
    tree.m_nodes[node].m_userId = 0;
    ++tree.m_nodeCount;
    return node;
}

// PhysicsDynamicTree::FreeNode (PhysicsDynamicTree.cpp 87).
static void TreeFreeNode(TreeBroadPhase& tree, int32_t node) {
    if (node < 0 || TreeCapacity(tree) <= node || !tree.m_nodeCount) {
        return;
    }
    tree.m_nodes[node].m_parent = tree.m_freeList;
    tree.m_nodes[node].m_child1 = 111111111;
    tree.m_nodes[node].m_child2 = 111111111;
    tree.m_nodes[node].m_height = -1;
    tree.m_nodes[node].m_userId = 0;
    --tree.m_nodeCount;
    tree.m_freeList = node;
}

// PhysicsDynamicTree::RotateNodes (PhysicsDynamicTree.cpp 264).
static void TreeRotateNodes(TreeBroadPhase& tree, int32_t a) {
    TreeNode* nodes = tree.m_nodes.data();
    TreeNode* nodeA = &nodes[a];
    if (nodeA->m_height < 2) {
        return;
    }
    int32_t c = nodeA->m_child2;
    int32_t b = nodeA->m_child1;
    TreeNode* nodeC = &nodes[c];
    TreeNode* nodeB = &nodes[b];
    if (!nodeB->m_height) {
        int32_t f = nodeC->m_child1;
        int32_t g = nodeC->m_child2;
        TreeNode* nodeF = &nodes[f];
        TreeNode* nodeG = &nodes[g];
        float costBase = TreeArea(nodeC->m_lower, nodeC->m_upper);
        Vec3 bgUpper = TreeMax(nodeB->m_upper, nodeG->m_upper);
        Vec3 bgLower = TreeMin(nodeB->m_lower, nodeG->m_lower);
        Vec3 fbUpper = TreeMax(nodeF->m_upper, nodeB->m_upper);
        Vec3 fbLower = TreeMin(nodeF->m_lower, nodeB->m_lower);
        float bgArea = TreeArea(bgLower, bgUpper);
        float costBG = bgArea + bgArea;
        float fbArea = TreeArea(fbLower, fbUpper);
        float costBF = fbArea + fbArea;
        if (costBase + costBase < std::fmin(costBF, costBG)) {
            return;
        }
        if (costBG >= costBF) {
            nodeA->m_child1 = g;
            nodeC->m_child2 = b;
            nodeB->m_parent = c;
            nodeG->m_parent = a;
            nodeC->m_lower = fbLower;
            nodeC->m_upper = fbUpper;
            int32_t height = nodeB->m_height;
            if (nodeF->m_height > height) {
                height = nodeF->m_height;
            }
            height = height + 1;
            nodeC->m_height = height;
            if (nodeG->m_height > height) {
                height = nodeG->m_height;
            }
            nodeA->m_height = height + 1;
        } else {
            nodeA->m_child1 = f;
            nodeC->m_child1 = b;
            nodeB->m_parent = c;
            nodeF->m_parent = a;
            nodeC->m_lower = bgLower;
            nodeC->m_upper = bgUpper;
            int32_t height = nodeG->m_height;
            if (nodeB->m_height > height) {
                height = nodeB->m_height;
            }
            height = height + 1;
            nodeC->m_height = height;
            if (nodeF->m_height > height) {
                height = nodeF->m_height;
            }
            nodeA->m_height = height + 1;
        }
        return;
    }
    int32_t e = nodeB->m_child2;
    int32_t d = nodeB->m_child1;
    TreeNode* nodeE = &nodes[e];
    TreeNode* nodeD = &nodes[d];
    if (!nodeC->m_height) {
        float costBase = TreeArea(nodeB->m_lower, nodeB->m_upper);
        Vec3 ceUpper = TreeMax(nodeC->m_upper, nodeE->m_upper);
        Vec3 ceLower = TreeMin(nodeC->m_lower, nodeE->m_lower);
        Vec3 cdUpper = TreeMax(nodeC->m_upper, nodeD->m_upper);
        Vec3 cdLower = TreeMin(nodeC->m_lower, nodeD->m_lower);
        float ceArea = TreeArea(ceLower, ceUpper);
        float costCE = ceArea + ceArea;
        float cdArea = TreeArea(cdLower, cdUpper);
        float costCD = cdArea + cdArea;
        if (costBase + costBase < std::fmin(costCD, costCE)) {
            return;
        }
        if (costCE >= costCD) {
            nodeA->m_child2 = e;
            nodeB->m_child2 = c;
            nodeC->m_parent = b;
            nodeE->m_parent = a;
            nodeB->m_lower = cdLower;
            nodeB->m_upper = cdUpper;
            int32_t height = nodeC->m_height;
            if (nodeD->m_height > height) {
                height = nodeD->m_height;
            }
            height = height + 1;
            nodeB->m_height = height;
            int32_t heightE = nodeE->m_height;
            if (height > heightE) {
                heightE = height;
            }
            nodeA->m_height = heightE + 1;
        } else {
            nodeA->m_child2 = d;
            nodeB->m_child1 = c;
            nodeC->m_parent = b;
            nodeD->m_parent = a;
            nodeB->m_lower = ceLower;
            nodeB->m_upper = ceUpper;
            int32_t height = nodeE->m_height;
            if (nodeC->m_height > height) {
                height = nodeC->m_height;
            }
            height = height + 1;
            nodeB->m_height = height;
            int32_t heightD = nodeD->m_height;
            if (height > heightD) {
                heightD = height;
            }
            nodeA->m_height = heightD + 1;
        }
        return;
    }
    Vec3 bLower = nodeB->m_lower;
    Vec3 bUpper = nodeB->m_upper;
    float areaB = TreeArea(bLower, bUpper);
    Vec3 cUpper = nodeC->m_upper;
    float areaC = TreeArea(nodeC->m_lower, cUpper);
    int32_t f = nodeC->m_child1;
    int32_t g = nodeC->m_child2;
    int32_t heightG = nodes[g].m_height;
    Vec3 bfUpper = TreeMax(bUpper, nodes[f].m_upper);
    Vec3 bfLower = TreeMin(bLower, nodes[f].m_lower);
    Vec3 bgUpper = TreeMax(bUpper, nodes[g].m_upper);
    Vec3 bgLower = TreeMin(bLower, nodes[g].m_lower);
    float costB = areaB + areaB;
    float costC = areaC + areaC;
    float bgArea = TreeArea(bgLower, bgUpper);
    float bfArea = TreeArea(bfLower, bfUpper);
    Vec3 cdLower = TreeMin(nodeC->m_lower, nodeD->m_lower);
    Vec3 ceLower = TreeMin(nodeC->m_lower, nodeE->m_lower);
    float costBG = bgArea + bgArea + costB;
    Vec3 cdUpper = TreeMax(cUpper, nodeD->m_upper);
    Vec3 ceUpper = TreeMax(cUpper, nodeE->m_upper);
    float costBF = bfArea + bfArea + costB;
    float cdArea = TreeArea(cdLower, cdUpper);
    float costCD = cdArea + cdArea + costC;
    float ceArea = TreeArea(ceLower, ceUpper);
    float costCE = ceArea + ceArea + costC;
    float best = costC + costB;
    int32_t rotation = 0;
    if (costBG < best && nodeB->m_height < nodes[f].m_height + 3) {
        best = costBG;
        rotation = 1;
    }
    if (costBF < best && nodeB->m_height < heightG + 3) {
        best = costBF;
        rotation = 2;
    }
    if (costCE < best && nodeC->m_height < nodeD->m_height + 3) {
        best = costCE;
        rotation = 3;
    }
    if (costCD < best && nodeC->m_height < nodeE->m_height + 3) {
        rotation = 4;
    }
    switch (rotation) {
    case 1: {
        nodeA->m_child1 = f;
        nodeC->m_child1 = b;
        nodeB->m_parent = c;
        nodes[f].m_parent = a;
        nodeC->m_lower = bgLower;
        nodeC->m_upper = bgUpper;
        int32_t height = nodes[g].m_height;
        if (nodeB->m_height > height) {
            height = nodeB->m_height;
        }
        height = height + 1;
        nodeC->m_height = height;
        if (nodes[f].m_height > height) {
            height = nodes[f].m_height;
        }
        nodeA->m_height = height + 1;
        break;
    }
    case 2: {
        nodeA->m_child1 = g;
        nodeC->m_child2 = b;
        nodeB->m_parent = c;
        nodes[g].m_parent = a;
        nodeC->m_lower = bfLower;
        nodeC->m_upper = bfUpper;
        int32_t height = nodeB->m_height;
        if (nodes[f].m_height > height) {
            height = nodes[f].m_height;
        }
        height = height + 1;
        nodeC->m_height = height;
        if (nodes[g].m_height > height) {
            height = nodes[g].m_height;
        }
        nodeA->m_height = height + 1;
        break;
    }
    case 3: {
        nodeA->m_child2 = d;
        nodeB->m_child1 = c;
        nodeC->m_parent = b;
        nodeD->m_parent = a;
        nodeB->m_lower = ceLower;
        nodeB->m_upper = ceUpper;
        int32_t height = nodeE->m_height;
        if (nodeC->m_height > height) {
            height = nodeC->m_height;
        }
        height = height + 1;
        nodeB->m_height = height;
        int32_t heightD = nodeD->m_height;
        if (height > heightD) {
            heightD = height;
        }
        nodeA->m_height = heightD + 1;
        break;
    }
    case 4: {
        nodeA->m_child2 = e;
        nodeB->m_child2 = c;
        nodeC->m_parent = b;
        nodeE->m_parent = a;
        nodeB->m_lower = cdLower;
        nodeB->m_upper = cdUpper;
        int32_t height = nodeC->m_height;
        if (nodeD->m_height > height) {
            height = nodeD->m_height;
        }
        height = height + 1;
        nodeB->m_height = height;
        int32_t heightE = nodeE->m_height;
        if (height > heightE) {
            heightE = height;
        }
        nodeA->m_height = heightE + 1;
        break;
    }
    default:
        break;
    }
}

// PhysicsDynamicTree::InsertLeaf (PhysicsDynamicTree.cpp 101).
static void TreeInsertLeaf(TreeBroadPhase& tree, int32_t leaf) {
    if (leaf < 0 || TreeCapacity(tree) <= leaf || tree.m_nodes[leaf].m_height) {
        return;
    }
    int32_t index = tree.m_root;
    if (index == -1) {
        tree.m_root = leaf;
        tree.m_nodes[leaf].m_parent = -1;
        return;
    }
    Vec3 lower = tree.m_nodes[leaf].m_lower;
    Vec3 upper = tree.m_nodes[leaf].m_upper;
    if (tree.m_nodes[index].m_height > 0) {
        float half = 0.5f;
        do {
            TreeNode* node = &tree.m_nodes[index];
            Vec3 nodeUpper = node->m_upper;
            int32_t child1 = node->m_child1;
            int32_t child2 = node->m_child2;
            Vec3 combinedLower = TreeMin(node->m_lower, lower);
            Vec3 child1Lower = tree.m_nodes[child1].m_lower;
            Vec3 child1Upper = tree.m_nodes[child1].m_upper;
            float combined = TreeArea(combinedLower, TreeMax(nodeUpper, upper));
            float area = TreeArea(node->m_lower, nodeUpper);
            float combinedArea = combined + combined;
            float inheritance = combinedArea - (area + area);
            bool contained1 = false;
            float cost1;
            if (tree.m_nodes[child1].m_height) {
                if (TreeContains(child1Lower, child1Upper, lower, upper)) {
                    contained1 = true;
                    cost1 = 0.0f;
                } else {
                    float childArea = TreeArea(child1Lower, child1Upper);
                    float unionArea = TreeArea(TreeMin(child1Lower, lower), TreeMax(child1Upper, upper));
                    float leafArea = TreeArea(lower, upper);
                    cost1 = unionArea + unionArea - (childArea + childArea) + inheritance + (leafArea + leafArea);
                }
            } else {
                float unionArea = TreeArea(TreeMin(child1Lower, lower), TreeMax(child1Upper, upper));
                cost1 = unionArea + unionArea + inheritance;
            }
            bool contained2 = false;
            Vec3 child2Lower = tree.m_nodes[child2].m_lower;
            Vec3 child2Upper = tree.m_nodes[child2].m_upper;
            float cost2;
            if (tree.m_nodes[child2].m_height) {
                if ((child2Lower.x <= lower.x && upper.x <= child2Upper.x)
                    && (child2Lower.y <= lower.y && upper.y <= child2Upper.y)
                    && (child2Lower.z <= lower.z && upper.z <= child2Upper.z)) {
                    contained2 = true;
                    cost2 = 0.0f;
                } else {
                    float childArea = TreeArea(child2Lower, child2Upper);
                    float unionArea = TreeArea(TreeMin(child2Lower, lower), TreeMax(child2Upper, upper));
                    float leafArea = TreeArea(lower, upper);
                    cost2 = unionArea + unionArea - (childArea + childArea) + inheritance + (leafArea + leafArea);
                }
            } else {
                float unionArea = TreeArea(TreeMin(child2Lower, lower), TreeMax(child2Upper, upper));
                cost2 = unionArea + unionArea + inheritance;
            }
            if (contained1 && contained2) {
                Vec3 center = TreeHalfSum(upper, lower, half);
                Vec3 offset1 = TreeSub(TreeHalfSum(child1Upper, child1Lower, half), center);
                Vec3 offset2 = TreeSub(TreeHalfSum(child2Lower, child2Upper, half), center);
                index = child2;
                if (TreeLengthSquared(offset1) < TreeLengthSquared(offset2)) {
                    index = child1;
                }
            } else {
                if (combinedArea < std::fmin(cost2, cost1)) {
                    break;
                }
                index = child2;
                if (cost2 > cost1) {
                    index = child1;
                }
            }
        } while (tree.m_nodes[index].m_height > 0);
    }
    int32_t sibling = index;
    int32_t oldParent = tree.m_nodes[sibling].m_parent;
    int32_t newParent = TreeAllocateNode(tree);
    TreeNode* parent = &tree.m_nodes[newParent];
    parent->m_parent = oldParent;
    parent->m_userId = 0;
    Vec3 parentUpper = TreeMax(upper, tree.m_nodes[sibling].m_upper);
    parent->m_lower = TreeMin(lower, tree.m_nodes[sibling].m_lower);
    parent->m_upper = parentUpper;
    parent->m_height = tree.m_nodes[sibling].m_height + 1;
    parent->m_child1 = sibling;
    parent->m_child2 = leaf;
    if (oldParent == -1) {
        tree.m_nodes[sibling].m_parent = newParent;
        tree.m_nodes[leaf].m_parent = newParent;
        tree.m_root = newParent;
    } else {
        if (tree.m_nodes[oldParent].m_child1 == sibling) {
            tree.m_nodes[oldParent].m_child1 = newParent;
        } else {
            tree.m_nodes[oldParent].m_child2 = newParent;
        }
        tree.m_nodes[sibling].m_parent = newParent;
        tree.m_nodes[leaf].m_parent = newParent;
    }
    for (int32_t walk = newParent; walk != -1; walk = tree.m_nodes[walk].m_parent) {
        TreeNode* node = &tree.m_nodes[walk];
        int32_t child1 = node->m_child1;
        int32_t child2 = node->m_child2;
        Vec3 walkUpper = TreeMax(tree.m_nodes[child1].m_upper, tree.m_nodes[child2].m_upper);
        node->m_lower = TreeMin(tree.m_nodes[child1].m_lower, tree.m_nodes[child2].m_lower);
        node->m_upper = walkUpper;
        int32_t height = tree.m_nodes[child2].m_height;
        if (tree.m_nodes[child1].m_height > height) {
            height = tree.m_nodes[child1].m_height;
        }
        node->m_height = height + 1;
        TreeRotateNodes(tree, walk);
    }
}

// PhysicsDynamicTree::RemoveLeaf (PhysicsDynamicTree.cpp 222).
static void TreeRemoveLeaf(TreeBroadPhase& tree, int32_t leaf) {
    if (leaf < 0 || TreeCapacity(tree) <= leaf || tree.m_nodes[leaf].m_height) {
        return;
    }
    if (leaf == tree.m_root) {
        tree.m_root = -1;
        return;
    }
    int32_t parent = tree.m_nodes[leaf].m_parent;
    int32_t grandParent = tree.m_nodes[parent].m_parent;
    int32_t sibling = tree.m_nodes[parent].m_child1 == leaf ? tree.m_nodes[parent].m_child2 : tree.m_nodes[parent].m_child1;
    if (grandParent == -1) {
        tree.m_root = sibling;
        tree.m_nodes[sibling].m_parent = -1;
        TreeFreeNode(tree, parent);
        return;
    }
    if (tree.m_nodes[grandParent].m_child1 == parent) {
        tree.m_nodes[grandParent].m_child1 = sibling;
    } else {
        tree.m_nodes[grandParent].m_child2 = sibling;
    }
    tree.m_nodes[sibling].m_parent = grandParent;
    TreeFreeNode(tree, parent);
    int32_t walk = grandParent;
    do {
        TreeNode* node = &tree.m_nodes[walk];
        int32_t child1 = node->m_child1;
        int32_t child2 = node->m_child2;
        Vec3 walkUpper = TreeMax(tree.m_nodes[child1].m_upper, tree.m_nodes[child2].m_upper);
        node->m_lower = TreeMin(tree.m_nodes[child1].m_lower, tree.m_nodes[child2].m_lower);
        node->m_upper = walkUpper;
        int32_t height = tree.m_nodes[child2].m_height;
        if (tree.m_nodes[child1].m_height > height) {
            height = tree.m_nodes[child1].m_height;
        }
        node->m_height = height + 1;
        walk = node->m_parent;
    } while (walk != -1);
}

// PhysicsDynamicTree::RotateChildren (PhysicsDynamicTree.cpp 574).
static void TreeRotateChildren(TreeBroadPhase& tree, int32_t a) {
    TreeNode* nodes = tree.m_nodes.data();
    if (nodes[a].m_height < 2) {
        return;
    }
    int32_t b = nodes[a].m_child1;
    int32_t c = nodes[a].m_child2;
    TreeNode* nodeB = &nodes[b];
    TreeNode* nodeC = &nodes[c];
    if (!nodeB->m_height || !nodeC->m_height) {
        return;
    }
    int32_t d = nodeB->m_child1;
    int32_t e = nodeB->m_child2;
    int32_t f = nodeC->m_child1;
    int32_t g = nodeC->m_child2;
    TreeNode* nodeD = &nodes[d];
    TreeNode* nodeE = &nodes[e];
    TreeNode* nodeF = &nodes[f];
    TreeNode* nodeG = &nodes[g];
    float costB = TreeAabbCost(nodeB->m_lower, nodeB->m_upper);
    float costC = TreeAabbCost(nodeC->m_lower, nodeC->m_upper);
    float current = (costC + costC) + (costB + costB);
    Vec3 efLower = TreeMin(nodeE->m_lower, nodeF->m_lower);
    Vec3 efUpper = TreeMax(nodeE->m_upper, nodeF->m_upper);
    Vec3 dgLower = TreeMin(nodeD->m_lower, nodeG->m_lower);
    Vec3 dgUpper = TreeMax(nodeD->m_upper, nodeG->m_upper);
    Vec3 egLower = TreeMin(nodeE->m_lower, nodeG->m_lower);
    Vec3 egUpper = TreeMax(nodeE->m_upper, nodeG->m_upper);
    Vec3 dfLower = TreeMin(nodeD->m_lower, nodeF->m_lower);
    Vec3 dfUpper = TreeMax(nodeD->m_upper, nodeF->m_upper);
    float costEF = TreeAabbCost(efLower, efUpper);
    float costDG = TreeAabbCost(dgLower, dgUpper);
    float costEG = TreeAabbCost(egLower, egUpper);
    float costDF = TreeAabbCost(dfLower, dfUpper);
    float swapF = (costDG + costDG) + (costEF + costEF);
    float swapG = (costDF + costDF) + (costEG + costEG);
    float best = current;
    if (swapF < current) {
        best = swapF;
    }
    if (swapG < best) {
        nodeB->m_child1 = g;
        nodeC->m_child2 = d;
        nodeD->m_parent = c;
        nodeG->m_parent = b;
        nodeB->m_lower = egLower;
        nodeB->m_upper = egUpper;
        nodeC->m_lower = dfLower;
        nodeC->m_upper = dfUpper;
        int32_t height = nodeG->m_height;
        if (nodeE->m_height > height) {
            height = nodeE->m_height;
        }
        nodeB->m_height = height + 1;
        height = nodeF->m_height;
        if (nodeD->m_height > height) {
            height = nodeD->m_height;
        }
        nodeC->m_height = height + 1;
    } else if (current > swapF) {
        nodeB->m_child1 = f;
        nodeC->m_child1 = d;
        nodeD->m_parent = c;
        nodeF->m_parent = b;
        nodeB->m_lower = efLower;
        nodeB->m_upper = efUpper;
        nodeC->m_lower = dgLower;
        nodeC->m_upper = dgUpper;
        int32_t height = nodeF->m_height;
        if (nodeE->m_height > height) {
            height = nodeE->m_height;
        }
        nodeB->m_height = height + 1;
        height = nodeG->m_height;
        if (nodeD->m_height > height) {
            height = nodeD->m_height;
        }
        nodeC->m_height = height + 1;
    }
}

// PhysicsDynamicTree::Rebalance (PhysicsDynamicTree.cpp 657).
static void TreeRebalance(TreeBroadPhase& tree, int32_t iterations) {
    if (tree.m_root == -1 || iterations <= 0) {
        return;
    }
    int32_t capacity = TreeCapacity(tree);
    for (int32_t i = 0; i < iterations; ++i) {
        int32_t node = tree.m_rebalanceIndex;
        while (tree.m_nodes[node].m_height == -1) {
            node = (node + 1) % capacity;
            tree.m_rebalanceIndex = node;
        }
        TreeRotateNodes(tree, node);
        TreeRotateChildren(tree, tree.m_rebalanceIndex);
        for (int32_t parent = tree.m_nodes[tree.m_rebalanceIndex].m_parent; parent != -1;) {
            TreeNode* entry = &tree.m_nodes[parent];
            int32_t height = tree.m_nodes[entry->m_child2].m_height;
            if (tree.m_nodes[entry->m_child1].m_height > height) {
                height = tree.m_nodes[entry->m_child1].m_height;
            }
            entry->m_height = height + 1;
            parent = entry->m_parent;
        }
        capacity = TreeCapacity(tree);
        tree.m_rebalanceIndex = (tree.m_rebalanceIndex + 1) % capacity;
    }
}

// PhysicsDynamicTree::MoveProxy (PhysicsDynamicTree.cpp 685).
static bool TreeMoveProxy(TreeBroadPhase& tree, int32_t proxy, const Vec3& lower, const Vec3& upper, float margin) {
    if (!(lower.x <= upper.x && lower.y <= upper.y && lower.z <= upper.z)) {
        return false;
    }
    if (TreeExponentAllOnes(lower.x) || TreeExponentAllOnes(lower.y) || TreeExponentAllOnes(lower.z)) {
        return false;
    }
    if (TreeExponentAllOnes(upper.x) || TreeExponentAllOnes(upper.y) || TreeExponentAllOnes(upper.z)) {
        return false;
    }
    if (proxy < 0 || TreeCapacity(tree) <= proxy) {
        return false;
    }
    TreeNode* node = &tree.m_nodes[proxy];
    if (node->m_height) {
        return false;
    }
    if ((upper.x <= node->m_upper.x && node->m_lower.x <= lower.x)
        && (upper.y <= node->m_upper.y && node->m_lower.y <= lower.y)
        && (upper.z <= node->m_upper.z && node->m_lower.z <= lower.z)) {
        float large = margin * 4.0f;
        Vec3 grownUpper = MakeVec(large + upper.x, large + upper.y, large + upper.z);
        Vec3 grownLower = MakeVec(lower.x - large, lower.y - large, lower.z - large);
        if ((node->m_upper.x <= grownUpper.x && grownLower.x <= node->m_lower.x)
            && (node->m_upper.y <= grownUpper.y && grownLower.y <= node->m_lower.y)
            && (node->m_upper.z <= grownUpper.z && grownLower.z <= node->m_lower.z)) {
            return false;
        }
    }
    TreeRemoveLeaf(tree, proxy);
    tree.m_nodes[proxy].m_lower = MakeVec(lower.x - margin, lower.y - margin, lower.z - margin);
    tree.m_nodes[proxy].m_upper = MakeVec(margin + upper.x, margin + upper.y, margin + upper.z);
    TreeInsertLeaf(tree, proxy);
    return true;
}

// PhysicsDynamicTree::CreateProxy PhysicsAabb overload (PhysicsCore.cpp 928).
static int32_t TreeCreateProxy(TreeBroadPhase& tree, const Vec3& lower, const Vec3& upper, int64_t userId, float margin) {
    if (!(lower.x <= upper.x && lower.y <= upper.y && lower.z <= upper.z)
        || (TreeExponentAllOnes(lower.x) || TreeExponentAllOnes(lower.y) || TreeExponentAllOnes(lower.z))
        || (TreeExponentAllOnes(upper.x) || TreeExponentAllOnes(upper.y) || TreeExponentAllOnes(upper.z))) {
        return -1;
    }
    int32_t node = TreeAllocateNode(tree);
    tree.m_nodes[node].m_lower = MakeVec(lower.x - margin, lower.y - margin, lower.z - margin);
    tree.m_nodes[node].m_upper = MakeVec(margin + upper.x, margin + upper.y, margin + upper.z);
    tree.m_nodes[node].m_userId = userId;
    tree.m_nodes[node].m_height = 0;
    TreeInsertLeaf(tree, node);
    ++tree.m_proxyCount;
    return node;
}

// Tree part of PhysicsCoreBroadPhaseDestroyProxy (PhysicsCore.cpp 1836), proxy is proxyKey >> 2.
static void TreeDestroyProxy(TreeBroadPhase& tree, int32_t proxy) {
    if (proxy >= 0 && proxy < TreeCapacity(tree) && !tree.m_nodes[proxy].m_height) {
        TreeRemoveLeaf(tree, proxy);
        TreeFreeNode(tree, proxy);
        --tree.m_proxyCount;
    }
}

enum ContactShapeKind : uint8_t {
    CONTACT_SPHERE = 0,
    CONTACT_CAPSULE = 1,
    CONTACT_HULL = 2,
};

static const float CONTACT_EPSILON = 0x1.f4p-117f;
static const float CONTACT_SLOP = 0x1.47ae14p-8f;

// Per shape data retail keeps in PhysicsCoreSlot638 and its geometry pool, relative to the body origin.
struct ContactShape {
    uint8_t m_kind;
    Vec3 m_point1;
    Vec3 m_point2;
    float m_radius;
    float m_material[3];
    float m_hertz;
    float m_damping;
};

// PhysicsCoreManifoldPoint. m_feature is unk_0010..unk_0013, m_key the int feature key (m_separation).
struct ContactPoint {
    Vec3 m_point;
    uint8_t m_feature[4];
    int32_t m_key;
    float m_separation;
    float m_normalImpulse;
    uint16_t m_fresh;
};

// PhysicsCoreManifold.
struct ContactManifold {
    ContactPoint m_points[4];
    Vec3 m_normal;
    Vec3 m_frictionImpulse;
    Vec3 m_rollingImpulse;
    float m_twistImpulse;
    int32_t m_pointCount;
};

// PhysicsCoreSlot6C8, one per shape pair. m_manifoldClass is 1 while m_manifold holds a live manifold.
struct ContactPair {
    uint16_t m_bodyA;
    uint16_t m_bodyB;
    uint32_t m_shapeA;
    uint32_t m_shapeB;
    float m_friction;
    float m_restitution;
    float m_rollingResistance;
    uint8_t m_manifoldClass;
    ContactManifold m_manifold;
};

// Body state retail reads from PhysicsCoreBody in the prepare, captured before the velocity integration.
struct ContactBodyState {
    uint8_t m_type;
    float m_mass;
    Vec3 m_v;
    Vec3 m_w;
    bool m_marked;
};

// PhysicsCoreContactPoint plus PhysicsCorePositionPoint.
struct ContactSolverPoint {
    Vec3 m_rnA;
    Vec3 m_angularA;
    Vec3 m_rnB;
    Vec3 m_angularB;
    float m_normalMass;
    float m_softness;
    float m_bias;
    float m_normalImpulse;
    float m_fresh;
    float m_normalVelocity;
    float m_tangentSpeed;
    Vec3 m_anchorA;
    Vec3 m_anchorB;
    float m_separation;
    float m_positionMass;
};

// PhysicsCoreContactConstraint plus PhysicsCorePositionConstraint.
struct ContactSolver {
    uint16_t m_bodyA;
    uint16_t m_bodyB;
    ContactManifold* m_manifold;
    int32_t m_pointCount;
    int32_t m_positionPointCount;
    Vec3 m_normal;
    Mat33 m_invInertiaA;
    Mat33 m_invInertiaB;
    Mat33 m_localInvInertiaA;
    Mat33 m_localInvInertiaB;
    float m_masses[4];
    Mat33 m_rollingMass;
    Vec3 m_tangent1;
    Vec3 m_tangent2;
    Vec3 m_centroid;
    Vec3 m_arms[8];
    float m_frictionImpulse[4];
    Vec3 m_rollingImpulse;
    float m_frictionMass[4];
    float m_coefficients[4];
    ContactSolverPoint m_points[4];
};

// PhysicsCoreCompoundTransform, the body origin.
struct ContactTransform {
    Vec3 m_position;
    Quat m_rotation;
};

// M2PhysicsShapeFillDef material and soft contact values, geometry scaled and relative to the body origin.
static ContactShape ContactShapeBuild(const PhysShape& shape, float scale) {
    ContactShape result;
    result.m_kind = shape.m_kind == SHAPE_BOX ? CONTACT_HULL : (shape.m_sphere ? CONTACT_SPHERE : CONTACT_CAPSULE);
    result.m_point1 = shape.m_p0 * scale;
    result.m_point2 = shape.m_p1 * scale;
    result.m_radius = shape.m_radius * scale;
    result.m_material[0] = shape.m_friction;
    result.m_material[1] = shape.m_restitution;
    result.m_material[2] = 0.2f;
    result.m_hertz = 10.0f;
    result.m_damping = 0.7f;
    return result;
}

// PhysicsCoreRsqrtNewton (PhysicsCore.cpp 10424), with an exact reciprocal square root as the estimate.
static inline float ContactRsqrtNewton(float value) {
    float estimate = 1.0f / sqrtf(value);
    return (0.5f - (estimate * estimate) * (value * 0.5f)) * estimate + estimate;
}

// PhysicsCoreClamp01 (PhysicsCore.cpp 10430).
static inline float ContactClamp01(float value) {
    float low = value < 1.0f ? value : 1.0f;
    return 0.0f > low ? 0.0f : low;
}

// PhysicsCoreMultiplyRows (PhysicsCore.cpp 5538), the sum of the rows weighted by v.
static inline Vec3 ContactMulRows(const Mat33& m, const Vec3& v) {
    return MakeVec((v.y * m.m[1][0] + v.x * m.m[0][0]) + v.z * m.m[2][0], (v.y * m.m[1][1] + v.x * m.m[0][1]) + v.z * m.m[2][1], (v.y * m.m[1][2] + v.x * m.m[0][2]) + v.z * m.m[2][2]);
}

static inline Vec3 ContactRow(const Mat33& m, int r) {
    return MakeVec(m.m[r][0], m.m[r][1], m.m[r][2]);
}

static inline Vec3 ContactDivide(const Vec3& v, float s) {
    return MakeVec(v.x / s, v.y / s, v.z / s);
}

// PhysicsCoreNormalizeQuaternion (PhysicsCore.cpp 5366).
static inline Quat ContactNormalizeQuat(const Quat& q) {
    float scale = 1.0f / sqrtf((q.w * q.w + q.z * q.z) + (q.y * q.y + q.x * q.x));
    return MakeQuat(scale * q.x, scale * q.y, scale * q.z, scale * q.w);
}

// The swizzled q * (w, 0) product of the position solve (PhysicsCore.cpp 5420).
static inline Quat ContactQuatDelta(const Quat& q, const Vec3& w) {
    return MakeQuat((-q.z * w.y + w.x * q.w) + q.y * w.z, (q.w * w.y + w.x * q.z) + -q.x * w.z, (q.x * w.y + w.x * -q.y) + q.w * w.z, (-q.y * w.y + w.x * -q.x) + -q.z * w.z);
}

static inline void ContactClearFeature(ContactPoint& point) {
    point.m_feature[0] = 0;
    point.m_feature[1] = 0;
    point.m_feature[2] = 0;
    point.m_feature[3] = 0;
    point.m_key = 0;
}

// PhysicsCoreManifoldInit (PhysicsCore.cpp 4804).
static void ContactManifoldInit(ContactManifold& manifold) {
    manifold = ContactManifold();

    for (int p = 0; p < 4; p++) {
        ContactClearFeature(manifold.m_points[p]);
        manifold.m_points[p].m_normalImpulse = 0.0f;
        manifold.m_points[p].m_fresh = 1;
    }

    manifold.m_frictionImpulse = MakeVec(0.0f, 0.0f, 0.0f);
    manifold.m_rollingImpulse = MakeVec(0.0f, 0.0f, 0.0f);
    manifold.m_twistImpulse = 0.0f;
    manifold.m_pointCount = 0;
}

// PhysicsCoreShapeRadius (PhysicsCore.cpp 3132).
static float ContactShapeRadius(const ContactShape& shape) {
    if (shape.m_kind == CONTACT_SPHERE) {
        return shape.m_radius;
    }

    if (shape.m_kind == CONTACT_CAPSULE) {
        return shape.m_radius;
    }

    return 0.01f;
}

// PhysicsCoreWorldAddPair shape order (PhysicsCore.cpp 3026) and PhysicsCoreContactInit (PhysicsCore.cpp 3143).
static void ContactPairInit(ContactPair& pair, const ContactShape* shapes, uint16_t bodyI, uint32_t shapeI, uint16_t bodyJ, uint32_t shapeJ) {
    bool iFirst = shapes[shapeI].m_kind >= shapes[shapeJ].m_kind;
    pair.m_bodyA = iFirst ? bodyI : bodyJ;
    pair.m_bodyB = iFirst ? bodyJ : bodyI;
    pair.m_shapeA = iFirst ? shapeI : shapeJ;
    pair.m_shapeB = iFirst ? shapeJ : shapeI;
    const ContactShape& a = shapes[pair.m_shapeA];
    const ContactShape& b = shapes[pair.m_shapeB];
    pair.m_manifoldClass = 0;
    pair.m_friction = sqrtf(b.m_material[0] * a.m_material[0]);
    float restitution = 0.0f;
    float sum = b.m_material[1] + a.m_material[1];

    if (sum >= 0.0f) {
        restitution = fminf(sum, 1.0f);
    }

    pair.m_restitution = restitution;
    float rolling = sqrtf(b.m_material[2] * a.m_material[2]);
    float radiusB = ContactShapeRadius(b);
    float radiusA = ContactShapeRadius(a);
    pair.m_rollingResistance = fmaxf(radiusA, radiusB) * rolling;
    ContactManifoldInit(pair.m_manifold);
}

// PhysicsCoreShapeGetTransform (PhysicsCore.cpp 3101), the stored body origin and rotation.
static inline ContactTransform ContactBodyTransform(const SimBody& body) {
    ContactTransform t;
    t.m_position = body.m_origin;
    t.m_rotation = body.m_q;
    return t;
}

// PhysicsCoreCollideCapsuleSphere (PhysicsCore.cpp 10204).
static void ContactCollideCapsuleSphere(ContactManifold& manifold, const Vec3& p1, const Vec3& p2, float capsuleRadius, const Vec3& center, float sphereRadius) {
    Vec3 axis = p2 - p1;
    float t = Dot(center - p1, axis);
    Vec3 closest = p1;

    if (!(t <= 0.0f)) {
        float length = Dot(axis, axis);

        if (length <= t) {
            closest = p2;
        } else {
            closest = p1 + axis * (t / length);
        }
    }

    Vec3 pointA;
    Vec3 pointB = center;
    float distance;
    Vec3 delta = pointB - closest;
    float distanceSquared = Dot(delta, delta);

    if (distanceSquared <= CONTACT_EPSILON) {
        pointA = closest;
        pointB = closest;
        distance = 0.0f;
    } else {
        float root = sqrtf(distanceSquared);

        if (0.0f < distanceSquared) {
            pointA = closest;
            distance = root;
        } else {
            pointA = (pointB + closest) * 0.5f;
            pointB = pointA;
            distance = 0.0f;
        }
    }

    float radius = sphereRadius + capsuleRadius;

    if (radius < distance) {
        manifold.m_pointCount = 0;
        return;
    }

    manifold.m_pointCount = 1;
    ContactClearFeature(manifold.m_points[0]);

    if (distance < 0x1p-23f) {
        Vec3 segment = p2 - p1;
        Vec3 direction = segment * (1.0f / sqrtf(Dot(segment, segment)));
        Vec3 perpendicular;

        if (0.5f < fabsf(direction.z)) {
            perpendicular = MakeVec(direction.z, 0.0f, -direction.x);
        } else {
            perpendicular = MakeVec(direction.y, -direction.x, 0.0f);
        }

        manifold.m_points[0].m_point = pointA;
        manifold.m_normal = perpendicular * (1.0f / sqrtf(Dot(perpendicular, perpendicular)));
        manifold.m_points[0].m_separation = -radius;
    } else {
        Vec3 normal = ContactDivide(pointB - pointA, distance);
        manifold.m_normal = normal;
        manifold.m_points[0].m_separation = distance - radius;
        manifold.m_points[0].m_point = (normal * (capsuleRadius - sphereRadius) + (pointA + pointB)) * 0.5f;
    }
}

// PhysicsCoreCollideCapsules (PhysicsCore.cpp 10435).
static void ContactCollideCapsules(ContactManifold& manifold, const Vec3& p1, const Vec3& q1, float radiusA, const Vec3& p2, const Vec3& q2, float radiusB) {
    manifold.m_pointCount = 0;
    ContactClearFeature(manifold.m_points[0]);
    ContactClearFeature(manifold.m_points[1]);
    const Vec3 fallback = MakeVec(1.0f, 0.0f, 0.0f);
    const Vec3 endpoints[2] = { p1, q1 };
    Vec3 d1 = q1 - p1;
    Vec3 d2 = q2 - p2;
    float rA = radiusA;
    float rB = radiusB;
    Vec3 r = p1 - p2;
    float dd1 = Dot(d1, d1);
    float dd2 = Dot(d2, d2);
    float d12 = Dot(d2, d1);
    float rd1 = Dot(r, d1);
    float rd2 = Dot(r, d2);
    float radius = rB + rA;
    float degenerateA = (dd1 * dd1 + dd1 * dd1) + dd1 * dd1;
    float degenerateB = (dd2 * dd2 + dd2 * dd2) + dd2 * dd2;

    if (degenerateA <= CONTACT_EPSILON || degenerateB <= CONTACT_EPSILON) {
        Vec3 closestA;
        Vec3 closestB = p2;

        if (degenerateA <= CONTACT_EPSILON) {
            if (degenerateB > CONTACT_EPSILON) {
                closestB = p2 + d2 * ContactClamp01(rd2 / dd2);
            }

            closestA = p1;
        } else {
            closestA = d1 * ContactClamp01(-rd1 / dd1) + p1;
        }

        Vec3 delta = closestB - closestA;
        float distanceSquared = Dot(delta, delta);

        if (!(distanceSquared <= radius * radius)) {
            return;
        }

        manifold.m_pointCount = 1;
        float distance = sqrtf(distanceSquared);
        Vec3 normal = CONTACT_EPSILON < distanceSquared ? delta * ContactRsqrtNewton(distanceSquared) : fallback;
        Vec3 offset = normal * (((distance + rA) - rB) * 0.5f);
        manifold.m_normal = normal;
        manifold.m_points[0].m_separation = distance - radius;
        manifold.m_points[0].m_point = offset + closestA;
        return;
    }

    float parallel = (d12 * d12) / (dd2 * dd1);

    if (parallel < 0x1.ff605cp-1f) {
        float inverseLength1 = ContactRsqrtNewton(dd1);
        float inverseLength2 = ContactRsqrtNewton(dd2);
        Vec3 u1 = d1 * inverseLength1;
        Vec3 u2 = d2 * inverseLength2;
        float u12 = Dot(u1, u2);
        float u1r = Dot(u1, r);
        float u2r = Dot(u2, r);
        float s = ContactClamp01(((u2r * u12 - u1r) * inverseLength1) / (1.0f - parallel));
        float tB = (s * d12 + rd2) / dd2;

        if (tB < 0.0f) {
            tB = 0.0f;
            s = ContactClamp01(-rd1 / dd1);
        } else if (1.0f < tB) {
            tB = 1.0f;
            s = ContactClamp01((d12 - rd1) / dd1);
        }

        Vec3 closestA = d1 * s + p1;
        Vec3 delta = (d2 * tB + p2) - closestA;
        float distanceSquared = Dot(delta, delta);

        if (!(distanceSquared <= radius * radius)) {
            return;
        }

        ContactPoint& point = manifold.m_points[0];

        if (s == 0.0f) {
            point.m_feature[2] = 2;
        } else if (s == 1.0f) {
            point.m_feature[0] = 1;
            point.m_feature[2] = 2;
        } else {
            point.m_feature[2] = 1;
        }

        if (tB == 0.0f) {
            point.m_feature[3] = 2;
            point.m_feature[1] = 0;
        } else if (tB == 1.0f) {
            point.m_feature[1] = 1;
            point.m_feature[3] = 2;
        } else {
            point.m_feature[3] = 1;
            point.m_feature[1] = 0;
        }

        manifold.m_pointCount = 1;
        float distance = sqrtf(distanceSquared);
        Vec3 normal = CONTACT_EPSILON < distanceSquared ? delta * ContactRsqrtNewton(distanceSquared) : fallback;
        Vec3 offset = normal * (((distance + rA) - rB) * 0.5f);
        manifold.m_normal = normal;
        point.m_separation = distance - radius;
        point.m_point = offset + closestA;
        return;
    }

    manifold.m_normal = MakeVec(0.0f, 0.0f, 0.0f);
    float radiusSquared = radius * radius;
    Vec3 closestOnA[2];
    Vec3 closestOnB[2];
    int32_t slot = 0;

    for (uint8_t k = 0; k < 2; k++) {
        ContactPoint& point = manifold.m_points[slot];
        Vec3 endpoint = endpoints[k];
        float tB = Dot(endpoint - p2, d2) / dd2;
        Vec3 onB;
        Vec3 onA;
        bool interior = false;

        if (tB <= 0.0f) {
            onB = p2;
            closestOnB[k] = p2;
            point.m_feature[1] = 0;
        } else if (!(1.0f <= tB)) {
            onA = endpoint;
            point.m_feature[0] = k;
            closestOnA[k] = endpoint;
            point.m_feature[1] = 0;
            point.m_feature[2] = 2;
            point.m_feature[3] = 1;
            onB = d2 * tB + p2;
            closestOnB[k] = onB;
            interior = true;
        } else {
            onB = q2;
            closestOnB[k] = q2;
            point.m_feature[1] = 1;
        }

        if (!interior) {
            point.m_feature[3] = 2;
            float sA = Dot(onB - p1, d2) / d12;

            if (sA <= 0.0f) {
                point.m_feature[2] = 2;
                onA = p1;
                point.m_feature[0] = 0;
                closestOnA[k] = p1;
            } else if (1.0f <= sA) {
                point.m_feature[0] = 1;
                onA = q1;
                point.m_feature[2] = 2;
                closestOnA[k] = q1;
            } else {
                point.m_feature[2] = 1;
                point.m_feature[0] = 0;
                onA = d1 * sA + p1;
                closestOnA[k] = onA;
            }
        }

        Vec3 delta = onB - onA;
        float distanceSquared = Dot(delta, delta);

        if (distanceSquared <= radiusSquared) {
            float separation;
            Vec3 offset;

            if (CONTACT_EPSILON < distanceSquared) {
                float distance = sqrtf(distanceSquared);
                separation = distance - radius;
                offset = delta * ContactRsqrtNewton(distanceSquared) * (((distance + rA) - rB) * 0.5f);
            } else {
                separation = -radius;
                offset = fallback * ((rA - rB) * 0.5f);
            }

            point.m_point = onA + offset;
            point.m_separation = separation;
            manifold.m_pointCount++;
            slot++;
            manifold.m_normal = (closestOnB[k] - closestOnA[k]) + manifold.m_normal;
        }
    }

    Vec3 sum = manifold.m_normal;
    float length = Dot(sum, sum);
    manifold.m_normal = CONTACT_EPSILON < length ? sum * ContactRsqrtNewton(length) : fallback;

    if (manifold.m_pointCount && closestOnA[0].x == closestOnA[1].x && closestOnA[0].y == closestOnA[1].y && closestOnA[0].z == closestOnA[1].z) {
        manifold.m_pointCount = 1;
    }
}

// PhysicsCoreCollideManifold (PhysicsCore.cpp 10301), the sphere and capsule cases and the impulse carry over.
static bool ContactCollideManifold(const ContactManifold& oldManifold, ContactManifold& manifold, const ContactShape& shapeA, const ContactShape& shapeB, const ContactTransform& transformA, const ContactTransform& transformB) {
    manifold.m_pointCount = 0;
    manifold.m_normal = MakeVec(0.0f, 0.0f, 0.0f);

    if (shapeA.m_kind == CONTACT_SPHERE) {
        if (shapeB.m_kind == CONTACT_SPHERE) {
            Vec3 centerA = Rotate(transformA.m_rotation, shapeA.m_point1) + transformA.m_position;
            Vec3 centerB = Rotate(transformB.m_rotation, shapeB.m_point1) + transformB.m_position;
            float radiusA = shapeA.m_radius;
            float radius = shapeB.m_radius + radiusA;
            Vec3 delta = centerB - centerA;
            float distanceSquared = Dot(delta, delta);

            if (!(radius * radius < distanceSquared)) {
                manifold.m_pointCount = 1;
                ContactClearFeature(manifold.m_points[0]);

                if (distanceSquared < 0x1p-23f * 0x1p-23f) {
                    manifold.m_normal = MakeVec(0.0f, 1.0f, 0.0f);
                    manifold.m_points[0].m_separation = -radius;
                    manifold.m_points[0].m_point = centerA;
                } else {
                    float difference = radiusA - shapeB.m_radius;
                    Vec3 normal = delta * (1.0f / sqrtf(distanceSquared));
                    manifold.m_normal = normal;
                    manifold.m_points[0].m_point = (normal * difference + (centerB + centerA)) * 0.5f;
                    manifold.m_points[0].m_separation = sqrtf(distanceSquared) - radius;
                }
            }
        }
    } else if (shapeA.m_kind == CONTACT_CAPSULE) {
        Vec3 point2A = Rotate(transformA.m_rotation, shapeA.m_point2) + transformA.m_position;
        Vec3 point1A = Rotate(transformA.m_rotation, shapeA.m_point1) + transformA.m_position;

        if (shapeB.m_kind == CONTACT_SPHERE) {
            Vec3 centerB = Rotate(transformB.m_rotation, shapeB.m_point1) + transformB.m_position;
            ContactCollideCapsuleSphere(manifold, point1A, point2A, shapeA.m_radius, centerB, shapeB.m_radius);
        } else if (shapeB.m_kind == CONTACT_CAPSULE) {
            Vec3 point2B = Rotate(transformB.m_rotation, shapeB.m_point2) + transformB.m_position;
            Vec3 point1B = Rotate(transformB.m_rotation, shapeB.m_point1) + transformB.m_position;
            ContactCollideCapsules(manifold, point1A, point2A, shapeA.m_radius, point1B, point2B, shapeB.m_radius);
        }
    }

    if (manifold.m_pointCount <= 0) {
        return false;
    }

    manifold.m_frictionImpulse = oldManifold.m_frictionImpulse;
    manifold.m_rollingImpulse = oldManifold.m_rollingImpulse;
    manifold.m_twistImpulse = oldManifold.m_twistImpulse;
    uint8_t matched[8] = {};

    for (int32_t p = 0; p < manifold.m_pointCount; p++) {
        ContactPoint& point = manifold.m_points[p];
        float impulse = 0.0f;
        uint16_t fresh = 1;

        for (int32_t o = 0; o < oldManifold.m_pointCount; o++) {
            const ContactPoint& old = oldManifold.m_points[o];

            if (matched[o] == 1 || old.m_feature[0] != point.m_feature[0] || old.m_feature[1] != point.m_feature[1] || old.m_feature[2] != point.m_feature[2] || old.m_feature[3] != point.m_feature[3] || old.m_key != point.m_key) {
                continue;
            }

            impulse = old.m_normalImpulse;
            fresh = 0;
            matched[o] = 1;
            break;
        }

        point.m_normalImpulse = impulse;
        point.m_fresh = fresh;
    }

    return true;
}

// PhysicsCoreContactSimUpdate (PhysicsCore.cpp 4837). Returns true while the pair is touching.
static bool ContactUpdate(ContactPair& pair, const ContactShape& shapeA, const ContactShape& shapeB, const SimBody& a, const SimBody& b, const Vec3& lowerA, const Vec3& upperA, const Vec3& lowerB, const Vec3& upperB) {
    ContactManifold oldManifold;
    ContactManifoldInit(oldManifold);

    if (pair.m_manifoldClass == 1) {
        oldManifold = pair.m_manifold;

        for (int p = 0; p < 4; p++) {
            oldManifold.m_points[p].m_fresh = 0;
        }
    }

    ContactTransform transformA = ContactBodyTransform(a);
    ContactTransform transformB = ContactBodyTransform(b);

    // The sign bits of (upperB - lowerA) | (upperA - lowerB) on xyz.
    if (std::signbit(upperB.x - lowerA.x) || std::signbit(upperB.y - lowerA.y) || std::signbit(upperB.z - lowerA.z) || std::signbit(upperA.x - lowerB.x) || std::signbit(upperA.y - lowerB.y) || std::signbit(upperA.z - lowerB.z)) {
        pair.m_manifoldClass = 0;
        return false;
    }

    ContactManifold manifold;
    ContactManifoldInit(manifold);

    if (!ContactCollideManifold(oldManifold, manifold, shapeA, shapeB, transformA, transformB)) {
        pair.m_manifoldClass = 0;
        return false;
    }

    pair.m_manifold = manifold;
    pair.m_manifoldClass = 1;
    return true;
}

// PhysicsCoreContactSolverPrepare (PhysicsCore.cpp 5543) for one touching pair, warm start included.
static void ContactPrepare(ContactSolver& s, ContactPair& pair, const ContactShape& shapeA, const ContactShape& shapeB, SimBody& a, SimBody& b, const ContactBodyState& stateA, const ContactBodyState& stateB, const StepContext& ctx) {
    Mat33 worldInertiaA = WorldInvInertia(a);
    Mat33 worldInertiaB = WorldInvInertia(b);
    float mA = a.m_invMass;
    float mB = b.m_invMass;
    float massA = stateA.m_mass;
    float massB = stateB.m_mass;
    bool soft = false;
    float dampingRatio = 0.7f;
    float hertz = 10.0f;
    const ContactShape* softShape = nullptr;

    if (stateA.m_type == BODY_KINEMATIC) {
        softShape = &shapeB;
    } else if (stateA.m_type == BODY_DYNAMIC && stateB.m_type == BODY_DYNAMIC) {
        if (massB * hertz < massA || massA * hertz < massB) {
            soft = true;
        }
    } else if (stateB.m_type == BODY_KINEMATIC) {
        softShape = &shapeA;
    }

    if (softShape) {
        dampingRatio = softShape->m_damping;
        hertz = softShape->m_hertz;
        soft = 0.0f < hertz;
    }

    ContactManifold& manifold = pair.m_manifold;
    bool marked = stateA.m_marked || stateB.m_marked;
    float friction = pair.m_friction;
    float restitution = pair.m_restitution;
    float rollingResistance = pair.m_rollingResistance;
    Vec3 centerA = a.m_x;
    Vec3 centerB = b.m_x;
    Quat qA = a.m_q;
    Quat qB = b.m_q;
    Vec3 vA = a.m_v;
    Vec3 wA = a.m_w;
    Vec3 vB = b.m_v;
    Vec3 wB = b.m_w;
    float massSum = mB + mA;
    int32_t pointCount = manifold.m_pointCount;
    Vec3 normal = manifold.m_normal;
    s.m_bodyA = pair.m_bodyA;
    s.m_bodyB = pair.m_bodyB;
    s.m_manifold = &manifold;
    s.m_invInertiaA = worldInertiaA;
    s.m_invInertiaB = worldInertiaB;
    s.m_pointCount = pointCount;
    s.m_masses[0] = mA;
    s.m_masses[1] = mB;
    s.m_masses[2] = massA;
    s.m_masses[3] = massB;
    s.m_normal = normal;
    s.m_positionPointCount = soft ? 0 : pointCount;
    s.m_localInvInertiaA = a.m_invInertia;
    s.m_localInvInertiaB = b.m_invInertia;
    float inverseCount = 1.0f / float(pointCount);
    Vec3 pointSum = MakeVec(0.0f, 0.0f, 0.0f);

    for (int32_t p = 0; p < pointCount; p++) {
        const ContactPoint& manifoldPoint = manifold.m_points[p];
        ContactSolverPoint& point = s.m_points[p];
        float separation = manifoldPoint.m_separation;
        Vec3 rA = manifoldPoint.m_point - centerA;
        Vec3 rB = manifoldPoint.m_point - centerB;
        point.m_anchorA = Rotate(Conj(qA), rA);
        point.m_anchorB = Rotate(Conj(qB), rB);
        pointSum = pointSum + manifoldPoint.m_point;
        Vec3 rnA = Cross(rA, normal);
        Vec3 rnB = Cross(rB, normal);
        point.m_rnA = rnA;
        point.m_rnB = rnB;
        Vec3 angularA = ContactMulRows(worldInertiaA, rnA);
        point.m_angularA = angularA;
        Vec3 angularB = ContactMulRows(worldInertiaB, rnB);
        point.m_angularB = angularB;
        float kA = Dot(angularA, rnA);
        float kB = Dot(angularB, rnB);
        float kNormal = (massSum + kA) + kB;
        float normalMass = CoreSafeInverse(kNormal);
        float bias = 0.0f;
        float softness = 0.0f;

        if (soft) {
            float omega = hertz * 0x1.921fb6p+2f;
            float stiffness = ((omega * normalMass) * omega) * ctx.m_dt;
            float denominator = ((((normalMass * 2.0f) * dampingRatio) * omega) + stiffness) * ctx.m_dt;
            float inverse = CoreSafeInverse(denominator);
            bias = fmaxf(separation, -0.25f) * (inverse * stiffness);
            softness = inverse;
            normalMass = CoreSafeInverse(inverse + kNormal);
        }

        point.m_normalMass = normalMass;
        point.m_softness = softness;
        point.m_bias = bias;
        point.m_normalImpulse = 0.0f;
        point.m_separation = separation;
        point.m_positionMass = CoreSafeInverse((kB + mB) * massB + (kA + mA) * massA);
        Vec3 relative = ((Cross(stateB.m_w, rB) + stateB.m_v) - stateA.m_v) - Cross(stateA.m_w, rA);
        float normalVelocity = Dot(relative, normal);

        if (normalVelocity + 2.0f < 0.0f) {
            point.m_bias = normalVelocity * restitution + bias;
        }

        if (ctx.m_warmStart) {
            float impulse = manifoldPoint.m_normalImpulse * ctx.m_ratio;
            point.m_normalImpulse = impulse;
            Vec3 linear = normal * impulse;
            vA = vA - linear * mA;
            wA = wA - angularA * impulse;
            vB = vB + linear * mB;
            wB = wB + angularB * impulse;
        }

        Vec3 tangentVelocity = relative - normal * normalVelocity;
        point.m_fresh = manifoldPoint.m_fresh ? 1.0f : 0.0f;
        point.m_normalVelocity = normalVelocity;
        point.m_tangentSpeed = sqrtf(Dot(tangentVelocity, tangentVelocity));
    }

    Vec3 centroid = pointSum * inverseCount;
    Vec3 armA = centroid - centerA;
    s.m_centroid = centroid;
    Vec3 armB = centroid - centerB;
    Vec3 basis = 0.5f < fabsf(normal.y) ? MakeVec(normal.y, -normal.x, 0.0f) : MakeVec(normal.z, 0.0f, -normal.x);
    Vec3 tangent1 = basis * (1.0f / sqrtf(Dot(basis, basis)));
    s.m_tangent1 = tangent1;
    Vec3 tangent2 = Cross(normal, tangent1);
    s.m_tangent2 = tangent2;
    Vec3 rt1A = Cross(armA, tangent1);
    Vec3 rt1B = Cross(armB, tangent1);
    Vec3 rt2A = Cross(armA, tangent2);
    Vec3 rt2B = Cross(armB, tangent2);
    Vec3 it1A = ContactMulRows(worldInertiaA, rt1A);
    Vec3 it1B = ContactMulRows(worldInertiaB, rt1B);
    Vec3 it2A = ContactMulRows(worldInertiaA, rt2A);
    Vec3 it2B = ContactMulRows(worldInertiaB, rt2B);
    s.m_arms[0] = rt1A;
    s.m_arms[1] = rt1B;
    s.m_arms[2] = it1B;
    s.m_arms[3] = it1A;
    s.m_arms[4] = rt2A;
    s.m_arms[5] = rt2B;
    s.m_arms[6] = it2A;
    s.m_arms[7] = it2B;
    float k11 = (Dot(it1A, rt1A) + massSum) + Dot(it1B, rt1B);
    float k12 = Dot(it2A, rt1A) + Dot(it2B, rt1B);
    float k22 = (Dot(it2A, rt2A) + massSum) + Dot(it2B, rt2B);
    float inverseDeterminant = CoreSafeInverse(k22 * k11 - k12 * k12);
    float twistA = Dot(ContactMulRows(worldInertiaA, normal), normal);
    float twistB = Dot(ContactMulRows(worldInertiaB, normal), normal);
    float twist = twistB + twistA;
    s.m_frictionMass[0] = inverseDeterminant * k22;
    s.m_frictionMass[1] = -inverseDeterminant * k12;
    s.m_frictionMass[2] = inverseDeterminant * k11;
    s.m_frictionMass[3] = CoreSafeInverse(twist);
    float spread = 0.0f;

    for (int32_t p = 0; p < pointCount; p++) {
        Vec3 offset = manifold.m_points[p].m_point - centroid;
        spread = spread + Dot(offset, offset);
    }

    float frictionValue = friction;
    float radius = sqrtf(spread * inverseCount);

    // Retail drops friction for marked bodies on a downward facing normal, M2 bodies are never marked.
    if (marked && normal.y < -0x1.652bd4p-4f) {
        frictionValue = 0.0f;
    }

    s.m_coefficients[0] = frictionValue;
    s.m_coefficients[1] = (frictionValue * 0.5f) * radius;
    s.m_coefficients[2] = rollingResistance;
    s.m_coefficients[3] = 0.0f;

    if (0.0f < rollingResistance) {
        Vec3 row1 = ContactRow(s.m_invInertiaB, 1) + ContactRow(s.m_invInertiaA, 1);
        Vec3 row0 = ContactRow(s.m_invInertiaB, 0) + ContactRow(s.m_invInertiaA, 0);
        Vec3 row2 = ContactRow(s.m_invInertiaB, 2) + ContactRow(s.m_invInertiaA, 2);
        Vec3 c01 = Cross(row0, row1);
        Vec3 c20 = Cross(row2, row0);
        Vec3 c12 = Cross(row1, row2);
        float inverse = CoreSafeInverse(Dot(c12, row0));
        Vec3 bColumn = c20 * inverse;
        Vec3 aColumn = c12 * inverse;
        Vec3 cColumn = c01 * inverse;
        SetColumn(s.m_rollingMass, 0, aColumn);
        SetColumn(s.m_rollingMass, 1, bColumn);
        SetColumn(s.m_rollingMass, 2, cColumn);
    } else {
        s.m_rollingMass = ZeroMat();
    }

    if (ctx.m_warmStart) {
        Vec3 frictionImpulse = manifold.m_frictionImpulse;
        float twistImpulse = manifold.m_twistImpulse * ctx.m_ratio;
        float impulse1 = Dot(frictionImpulse, tangent1) * ctx.m_ratio;
        float impulse2 = Dot(frictionImpulse, tangent2) * ctx.m_ratio;
        Vec3 angular2A = s.m_arms[4] * impulse2;
        s.m_frictionImpulse[0] = impulse1;
        s.m_frictionImpulse[1] = impulse2;
        s.m_frictionImpulse[2] = twistImpulse;
        s.m_frictionImpulse[3] = 0.0f;
        Vec3 twistVector = normal * twistImpulse;
        Vec3 rolling = manifold.m_rollingImpulse * ctx.m_ratio;
        Vec3 linear = tangent2 * impulse2 + tangent1 * impulse1;
        Vec3 angular2B = s.m_arms[5] * impulse2;
        s.m_rollingImpulse = rolling;
        Vec3 angularA = ((angular2A + s.m_arms[0] * impulse1) + twistVector) + rolling;
        vA = vA - linear * mA;
        Vec3 angularB = ((angular2B + s.m_arms[1] * impulse1) + twistVector) + rolling;
        wA = wA - ContactMulRows(worldInertiaA, angularA);
        vB = vB + linear * mB;
        wB = wB + ContactMulRows(worldInertiaB, angularB);
    } else {
        for (int i = 0; i < 4; i++) {
            s.m_frictionImpulse[i] = 0.0f;
        }

        s.m_rollingImpulse = MakeVec(0.0f, 0.0f, 0.0f);
    }

    a.m_v = vA;
    a.m_w = wA;
    b.m_v = vB;
    b.m_w = wB;
}

// PhysicsCoreContactSolverSolveVelocity (PhysicsCore.cpp 5450), rolling, friction, twist and then the normal points.
static void ContactSolveVelocity(ContactSolver& s, SimBody& a, SimBody& b) {
    int32_t pointCount = s.m_pointCount;
    Vec3 normal = s.m_normal;
    Vec3 vA = a.m_v;
    Vec3 wA = a.m_w;
    Vec3 vB = b.m_v;
    float mB = s.m_masses[1];
    float mA = s.m_masses[0];
    float totalNormalImpulse = 0.0f;

    for (int32_t p = 0; p < pointCount; p++) {
        totalNormalImpulse = totalNormalImpulse + s.m_points[p].m_normalImpulse;
    }

    Vec3 oldRolling = s.m_rollingImpulse;
    Vec3 relativeAngular = wA - b.m_w;
    float maxRolling = s.m_coefficients[2] * totalNormalImpulse;
    Vec3 rolling = ContactMulRows(s.m_rollingMass, relativeAngular) + oldRolling;
    Vec3 newRolling = CoreClampLength(rolling, maxRolling);
    Vec3 rollingDelta = newRolling - oldRolling;
    Vec3 wA1 = wA - ContactMulRows(s.m_invInertiaA, rollingDelta);
    Vec3 wB1 = ContactMulRows(s.m_invInertiaB, rollingDelta) + b.m_w;
    s.m_rollingImpulse = newRolling;
    float oldFriction[4] = { s.m_frictionImpulse[0], s.m_frictionImpulse[1], s.m_frictionImpulse[2], s.m_frictionImpulse[3] };
    Vec3 dv = vB - vA;
    float vt1 = (Dot(dv, s.m_tangent1) + Dot(wB1, s.m_arms[1])) - Dot(wA1, s.m_arms[0]);
    float vt2 = (Dot(dv, s.m_tangent2) + Dot(wB1, s.m_arms[5])) - Dot(wA1, s.m_arms[4]);
    float massXY = s.m_frictionMass[1];
    float impulseX = -((s.m_frictionMass[0] * vt1) + (massXY * vt2));
    float impulseY = -((s.m_frictionMass[2] * vt2) + (massXY * vt1));
    Vec3 oldTangent = MakeVec(oldFriction[0], oldFriction[1], 0.0f);
    float maxFriction = s.m_coefficients[0] * totalNormalImpulse;
    float maxTwist = s.m_coefficients[1] * totalNormalImpulse;
    Vec3 tangent = MakeVec(impulseX, impulseY, 0.0f) + oldTangent;
    Vec3 newTangent = CoreClampLength(tangent, maxFriction);
    Vec3 tangentDelta = newTangent - oldTangent;
    float tx = tangentDelta.x;
    float ty = tangentDelta.y;
    Vec3 frictionImpulse = s.m_tangent2 * ty + s.m_tangent1 * tx;
    Vec3 vB1 = vB + frictionImpulse * mB;
    Vec3 vA1 = vA - frictionImpulse * mA;
    Vec3 wA2 = wA1 - (s.m_arms[6] * ty + s.m_arms[3] * tx);
    Vec3 wB2 = (s.m_arms[7] * ty + s.m_arms[2] * tx) + wB1;
    float twistVelocity = Dot(wB2 - wA2, normal);
    float oldTwist = oldFriction[2];
    float twistTarget = -s.m_frictionMass[3] * twistVelocity + oldTwist;
    float twistHigh = twistTarget < maxTwist ? twistTarget : maxTwist;
    float newTwist = -maxTwist > twistHigh ? -maxTwist : twistHigh;
    s.m_frictionImpulse[0] = newTangent.x;
    s.m_frictionImpulse[1] = newTangent.y;
    s.m_frictionImpulse[2] = newTwist;
    s.m_frictionImpulse[3] = oldFriction[3];
    Vec3 twistImpulse = normal * (newTwist - oldTwist);
    Vec3 wA3 = wA2 - ContactMulRows(s.m_invInertiaA, twistImpulse);
    Vec3 wB3 = ContactMulRows(s.m_invInertiaB, twistImpulse) + wB2;

    for (int32_t p = 0; p < pointCount; p++) {
        ContactSolverPoint& point = s.m_points[p];
        float impulse = point.m_normalImpulse;
        Vec3 relative = (Hadamard(vB1 - vA1, normal) + Hadamard(wB3, point.m_rnB)) - Hadamard(wA3, point.m_rnA);
        float softness = point.m_softness * impulse;
        float normalVelocity = ((relative.y + relative.x) + relative.z) + point.m_bias;
        float candidate = (normalVelocity + softness) * -point.m_normalMass + impulse;
        float newImpulse = candidate > 0.0f ? candidate : 0.0f;
        point.m_normalImpulse = newImpulse;
        float delta = newImpulse - impulse;
        Vec3 linearImpulse = normal * delta;
        vB1 = vB1 + linearImpulse * mB;
        vA1 = vA1 - linearImpulse * mA;
        wA3 = wA3 - point.m_angularA * delta;
        wB3 = wB3 + point.m_angularB * delta;
    }

    a.m_v = vA1;
    a.m_w = wA3;
    b.m_v = vB1;
    b.m_w = wB3;
}

// Impulse store after the velocity iterations (PhysicsCore.cpp 5033).
static void ContactStore(const ContactSolver& s) {
    ContactManifold& manifold = *s.m_manifold;

    for (int32_t p = 0; p < s.m_pointCount; p++) {
        manifold.m_points[p].m_normalImpulse = s.m_points[p].m_normalImpulse;
    }

    manifold.m_frictionImpulse = s.m_tangent2 * s.m_frictionImpulse[1] + s.m_tangent1 * s.m_frictionImpulse[0];
    // Retail stores lane 3, which stays zero, so the twist impulse never warm starts.
    manifold.m_twistImpulse = s.m_frictionImpulse[3];
    manifold.m_rollingImpulse = s.m_rollingImpulse;
}

// Inner loop of PhysicsCoreContactSolverSolvePosition (PhysicsCore.cpp 5374) for one manifold.
static void ContactSolvePositionManifold(const ContactSolver& s, SimBody& a, SimBody& b, float baumgarte, float& minSeparation) {
    float scaleA = s.m_masses[2];
    float scaleB = s.m_masses[3];
    Vec3 cB = b.m_x;
    Vec3 cA = a.m_x;
    Quat qA = a.m_q;
    Quat qB = b.m_q;
    Mat33 iA;
    Mat33 iB;

    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            iA.m[r][c] = scaleA * s.m_localInvInertiaA.m[r][c];
            iB.m[r][c] = scaleB * s.m_localInvInertiaB.m[r][c];
        }
    }

    float mA = s.m_masses[0] * scaleA;
    float mB = s.m_masses[1] * scaleB;

    for (int32_t p = 0; p < s.m_positionPointCount; p++) {
        const ContactSolverPoint& point = s.m_points[p];
        Vec3 rA = Rotate(qA, point.m_anchorA);
        Vec3 rB = Rotate(qB, point.m_anchorB);
        float separation = Dot((rB + cB) - (rA + cA), s.m_normal) + point.m_separation;
        minSeparation = minSeparation < separation ? minSeparation : separation;
        float scaled = (separation + CONTACT_SLOP) * baumgarte;
        float correction = scaled < 0.0f ? scaled : 0.0f;

        if (!(correction < 0.0f)) {
            continue;
        }

        Vec3 impulse = s.m_normal * (-point.m_positionMass * correction);
        cA = cA - impulse * mA;
        Vec3 localA = Rotate(Conj(qA), Cross(rA, impulse));
        Vec3 angularA = ContactMulRows(iA, localA);
        Quat deltaA = ContactQuatDelta(qA, angularA);
        qA = ContactNormalizeQuat(MakeQuat(qA.x - deltaA.x * 0.5f, qA.y - deltaA.y * 0.5f, qA.z - deltaA.z * 0.5f, qA.w - deltaA.w * 0.5f));
        cB = cB + impulse * mB;
        Vec3 localB = Rotate(Conj(qB), Cross(rB, impulse));
        Vec3 angularB = ContactMulRows(iB, localB);
        Quat deltaB = ContactQuatDelta(qB, angularB);
        qB = ContactNormalizeQuat(MakeQuat(deltaB.x * 0.5f + qB.x, deltaB.y * 0.5f + qB.y, deltaB.z * 0.5f + qB.z, deltaB.w * 0.5f + qB.w));
    }

    a.m_x = cA;
    a.m_q = qA;
    b.m_x = cB;
    b.m_q = qB;
}

// PhysicsCoreContactSolverSolvePosition (PhysicsCore.cpp 5374) over the island's manifolds, baumgarte 0.2 in the island solve.
static bool ContactSolvePosition(const ContactSolver* solvers, size_t count, std::vector<SimBody>& bodies, float baumgarte) {
    float minSeparation = 0.0f;

    for (size_t i = 0; i < count; i++) {
        ContactSolvePositionManifold(solvers[i], bodies[solvers[i].m_bodyA], bodies[solvers[i].m_bodyB], baumgarte, minSeparation);
    }

    return -(0.5f * CONTACT_SLOP + CONTACT_SLOP) <= minSeparation;
}

// PhysicsCoreSlot638, the broadphase side of a shape.
struct CoreShape {
    Vec3 m_lower;
    Vec3 m_upper;
    int32_t m_proxyKey;
    int32_t m_headContactKey;
    int32_t m_contactCount;
};

// PhysicsCoreSlot6C8. Edge keys are 2 * contact + edge, m_next == own index marks a live pool slot.
struct CoreContact {
    int32_t m_next;
    int32_t m_shape[2];
    int32_t m_prevKey[2];
    int32_t m_nextKey[2];
    int32_t m_mapIndex;
    uint32_t m_islandStamp;
    bool m_touching;
    ContactPair m_pair;
};

class PhysicsInstance {
    public:
    const PhysicsDef* m_def = nullptr;
    std::vector<SimBody> m_bodies;
    std::vector<SimBody> m_saved;
    std::vector<ContactBodyState> m_states;
    std::vector<PhysJoint> m_joints;
    std::vector<SphericalSolver> m_sphericals;
    std::vector<ShoulderSolver> m_shoulders;
    std::vector<WeldSolver> m_welds;
    std::vector<RevoluteSolver> m_revolutes;
    std::vector<PrismaticSolver> m_prismatics;
    std::vector<DistanceSolver> m_distances;
    std::vector<ContactShape> m_shapes;
    std::vector<CoreShape> m_coreShapes;
    std::vector<CoreContact> m_contacts;
    std::vector<ContactSolver> m_solvers;
    TreeBroadPhase m_trees[4];
    std::vector<int32_t> m_moveBuffer;
    std::vector<int64_t> m_newPairs;
    std::vector<int32_t> m_stack;
    std::vector<int32_t> m_contactIds;
    std::vector<int32_t> m_bodyIds;
    std::vector<int32_t> m_awakeIndex;
    std::vector<uint8_t> m_enabled;
    std::vector<uint32_t> m_bodyIsland;
    std::vector<uint32_t> m_jointIsland;
    std::vector<float> m_bodyScales;
    std::vector<uint16_t> m_islandBodies;
    std::vector<uint32_t> m_islandStarts;
    std::vector<int32_t> m_islandContacts;
    std::vector<uint32_t> m_islandJoints;
    Vec3 m_origin;
    Quat m_rotation;
    float m_scale = 1.0f;
    float m_prevInvDt = 0.0f;
    uint32_t m_lastTime = 0;
    uint32_t m_islandCounter = 0;
    int32_t m_contactFree = -1;
    int32_t m_contactUsed = 0;
    bool m_created = false;
    bool m_teleport = false;
    bool m_frozen = false;
    bool m_pairsDirty = false;
};

template <typename T>
static void ZeroSolvers(std::vector<T>& solvers, uint32_t count) {
    solvers.resize(count);
    memset(static_cast<void*>(solvers.data()), 0, solvers.size() * sizeof(T));
}

PhysicsInstance* CreatePhysicsInstance(const PhysicsDef* def) {
    if (!def) {
        return nullptr;
    }

    PhysicsInstance* instance = new PhysicsInstance();
    instance->m_def = def;
    ZeroSolvers(instance->m_bodies, static_cast<uint32_t>(def->m_bodies.size()));
    ZeroSolvers(instance->m_saved, static_cast<uint32_t>(def->m_bodies.size()));
    ZeroSolvers(instance->m_states, static_cast<uint32_t>(def->m_bodies.size()));
    ZeroSolvers(instance->m_shapes, static_cast<uint32_t>(def->m_shapes.size()));
    instance->m_origin = MakeVec(0.0f, 0.0f, 0.0f);
    instance->m_rotation = Identity();
    return instance;
}

void DestroyPhysicsInstance(PhysicsInstance* instance) {
    delete instance;
}

static inline Quat QuatScale(const Quat& q, float s) {
    return MakeQuat(q.x * s, q.y * s, q.z * s, q.w * s);
}

// M2 shape defs give every shape a 0.1 yard proxy margin.
static const float PROXY_MARGIN = 0.1f;

// PhysicsCoreTransformPoint (PhysicsCore.cpp 658) with the columns of PhysicsCoreRotationMatrix and the translation row.
static inline Vec3 CoreTransformPoint(const Vec3 columns[3], const Vec3& origin, const Vec3& p) {
    return MakeVec(((p.x * columns[0].x + origin.x) + p.y * columns[1].x) + p.z * columns[2].x, ((p.x * columns[0].y + origin.y) + p.y * columns[1].y) + p.z * columns[2].y, ((p.x * columns[0].z + origin.z) + p.y * columns[1].z) + p.z * columns[2].z);
}

static inline Vec3 CoreSubScalar(const Vec3& v, float s) {
    return MakeVec(v.x - s, v.y - s, v.z - s);
}

static inline Vec3 CoreAddScalar(const Vec3& v, float s) {
    return MakeVec(v.x + s, v.y + s, v.z + s);
}

// Boxes and polytopes are hulls in retail.
static inline bool CoreShapeIsHull(const PhysicsInstance* instance, uint32_t index) {
    return instance->m_def->m_shapes[index].m_kind != SHAPE_CAPSULE;
}

// Hull vertices are not kept here, so a box bounds its eight corners and a polytope its center.
static void CoreHullCorners(const PhysicsInstance* instance, uint32_t index, Vec3 corners[8]) {
    const PhysShape& shape = instance->m_def->m_shapes[index];
    float scale = instance->m_bodyScales[instance->m_def->m_shapeBody[index]];
    Vec3 center = shape.m_p0 * scale;
    Vec3 e = shape.m_extents * scale;

    for (int i = 0; i < 8; i++) {
        corners[i] = center + shape.m_axes[0] * ((i & 1) ? e.x : -e.x) + shape.m_axes[1] * ((i & 2) ? e.y : -e.y) + shape.m_axes[2] * ((i & 4) ? e.z : -e.z);
    }
}

// PhysicsCoreShapeComputeAabb (PhysicsCore.cpp 870).
static void CoreShapeComputeAabb(PhysicsInstance* instance, uint32_t index, const Vec3 columns[3], const Vec3& origin) {
    const ContactShape& shape = instance->m_shapes[index];
    CoreShape& core = instance->m_coreShapes[index];

    if (CoreShapeIsHull(instance, index)) {
        Vec3 corners[8];
        CoreHullCorners(instance, index, corners);
        Vec3 lower = MakeVec(FLT_MAX, FLT_MAX, FLT_MAX);
        Vec3 upper = MakeVec(-FLT_MAX, -FLT_MAX, -FLT_MAX);

        for (const Vec3& corner : corners) {
            Vec3 point = MakeVec((corner.y * columns[1].x + corner.x * columns[0].x) + corner.z * columns[2].x, (corner.y * columns[1].y + corner.x * columns[0].y) + corner.z * columns[2].y, (corner.y * columns[1].z + corner.x * columns[0].z) + corner.z * columns[2].z);
            lower = TreeMin(lower, point);
            upper = TreeMax(upper, point);
        }

        core.m_lower = CoreSubScalar(lower, 0.0099999998f) + origin;
        core.m_upper = CoreAddScalar(origin + upper, 0.0099999998f);
    } else if (shape.m_kind == CONTACT_SPHERE) {
        Vec3 center = CoreTransformPoint(columns, origin, shape.m_point1);
        core.m_lower = CoreSubScalar(center, shape.m_radius);
        core.m_upper = CoreAddScalar(center, shape.m_radius);
    } else if (shape.m_kind == CONTACT_CAPSULE) {
        Vec3 a = CoreTransformPoint(columns, origin, shape.m_point1);
        Vec3 b = CoreTransformPoint(columns, origin, shape.m_point2);
        core.m_lower = CoreSubScalar(TreeMin(a, b), shape.m_radius);
        core.m_upper = CoreAddScalar(TreeMax(a, b), shape.m_radius);
    }
}

// PhysicsCoreShapeComputeSweptAabb (PhysicsCore.cpp 3229), the bounds of the shape at the start and the end of the step.
static void CoreShapeSweptAabb(PhysicsInstance* instance, uint32_t index, const Vec3 startColumns[3], const Vec3& startOrigin, const Vec3 endColumns[3], const Vec3& endOrigin) {
    const ContactShape& shape = instance->m_shapes[index];
    CoreShape& core = instance->m_coreShapes[index];

    if (CoreShapeIsHull(instance, index)) {
        Vec3 corners[8];
        CoreHullCorners(instance, index, corners);
        Vec3 lower = MakeVec(FLT_MAX, FLT_MAX, FLT_MAX);
        Vec3 upper = MakeVec(-FLT_MAX, -FLT_MAX, -FLT_MAX);

        for (const Vec3& corner : corners) {
            Vec3 a = CoreTransformPoint(startColumns, startOrigin, corner);
            Vec3 b = CoreTransformPoint(endColumns, endOrigin, corner);
            lower = TreeMin(TreeMin(lower, a), b);
            upper = TreeMax(TreeMax(upper, a), b);
        }

        core.m_lower = CoreSubScalar(lower, 0.0099999998f);
        core.m_upper = CoreAddScalar(upper, 0.0099999998f);
    } else if (shape.m_kind == CONTACT_SPHERE) {
        Vec3 a = CoreTransformPoint(startColumns, startOrigin, shape.m_point1);
        Vec3 b = CoreTransformPoint(endColumns, endOrigin, shape.m_point1);
        core.m_lower = CoreSubScalar(TreeMin(a, b), shape.m_radius);
        core.m_upper = CoreAddScalar(TreeMax(a, b), shape.m_radius);
    } else if (shape.m_kind == CONTACT_CAPSULE) {
        Vec3 a0 = CoreTransformPoint(startColumns, startOrigin, shape.m_point1);
        Vec3 a1 = CoreTransformPoint(endColumns, endOrigin, shape.m_point1);
        Vec3 b0 = CoreTransformPoint(startColumns, startOrigin, shape.m_point2);
        Vec3 b1 = CoreTransformPoint(endColumns, endOrigin, shape.m_point2);
        core.m_lower = CoreSubScalar(TreeMin(TreeMin(a0, b0), TreeMin(a1, b1)), shape.m_radius);
        core.m_upper = CoreAddScalar(TreeMax(TreeMax(a0, b0), TreeMax(a1, b1)), shape.m_radius);
    }
}

// The core body shape list is built by inserting at its head, so it runs from the last shape of the body to the first.
static inline uint32_t CoreBodyShape(const PhysBody& body, uint32_t n) {
    return body.m_shapeFirst + body.m_shapeCount - 1 - n;
}

static inline int32_t CoreProxyType(uint8_t bodyType) {
    return bodyType ? (bodyType == BODY_KINEMATIC ? 1 : 0) : 2;
}

// The proxy part of PhysicsCoreBodyCreateShape (PhysicsCore.cpp 1229) and PhysicsCoreBodySetEnabledInternal.
static void CoreCreateProxy(PhysicsInstance* instance, uint32_t index, uint8_t bodyType, const Vec3 columns[3], const Vec3& origin) {
    CoreShapeComputeAabb(instance, index, columns, origin);
    CoreShape& core = instance->m_coreShapes[index];
    int32_t proxyType = CoreProxyType(bodyType);
    int32_t proxy = TreeCreateProxy(instance->m_trees[proxyType], core.m_lower, core.m_upper, index, PROXY_MARGIN);
    int32_t key = proxyType | (4 * proxy);
    instance->m_moveBuffer.push_back(key);
    core.m_proxyKey = key;
}

// PhysicsCoreBroadPhaseDestroyProxy (PhysicsCore.cpp 1836).
static void CoreDestroyProxy(PhysicsInstance* instance, int32_t key) {
    for (int32_t& moved : instance->m_moveBuffer) {
        if (moved == key) {
            moved = -1;
        }
    }

    TreeDestroyProxy(instance->m_trees[key & 3], key >> 2);
}

// PhysicsCoreShapeMoveProxy (PhysicsCore.cpp 3061).
static void CoreMoveProxy(PhysicsInstance* instance, uint32_t index) {
    const CoreShape& core = instance->m_coreShapes[index];
    int32_t key = core.m_proxyKey;

    if (key != -1 && TreeMoveProxy(instance->m_trees[key & 3], key >> 2, core.m_lower, core.m_upper, PROXY_MARGIN)) {
        instance->m_moveBuffer.push_back(key);
    }
}

// The fat bounds of a proxy, or an empty box for a key that is out of range.
static inline void CoreProxyBounds(const PhysicsInstance* instance, int32_t key, Vec3& lower, Vec3& upper) {
    const TreeBroadPhase& tree = instance->m_trees[key & 3];
    int32_t proxy = key >> 2;

    if (proxy < 0 || proxy >= TreeCapacity(tree)) {
        lower = MakeVec(0.0f, 0.0f, 0.0f);
        upper = lower;
        return;
    }

    lower = tree.m_nodes[proxy].m_lower;
    upper = tree.m_nodes[proxy].m_upper;
}

// The movemask test retail uses for two boxes that do not overlap.
static inline bool CoreBoxesApart(const Vec3& lowerA, const Vec3& upperA, const Vec3& lowerB, const Vec3& upperB) {
    return std::signbit(upperA.x - lowerB.x) || std::signbit(upperB.x - lowerA.x) || std::signbit(upperA.y - lowerB.y) || std::signbit(upperB.y - lowerA.y) || std::signbit(upperA.z - lowerB.z) || std::signbit(upperB.z - lowerA.z);
}

// PhysicsCorePool<T>::Alloc (PhysicsCore.cpp 581) for the contact pool.
static int32_t CoreContactAlloc(PhysicsInstance* instance) {
    std::vector<CoreContact>& pool = instance->m_contacts;

    if (instance->m_contactFree == -1) {
        int32_t old = static_cast<int32_t>(pool.size());
        int32_t capacity = old / 2 + old;

        if (capacity < 2) {
            capacity = 2;
        }

        pool.resize(capacity);
        instance->m_contactFree = old;

        for (int32_t i = old; i < capacity - 1; i++) {
            pool[i].m_next = i + 1;
        }

        pool[capacity - 1].m_next = -1;
    }

    int32_t index = instance->m_contactFree;
    instance->m_contactFree = pool[index].m_next;
    pool[index].m_next = index;

    if (instance->m_contactUsed < index + 1) {
        instance->m_contactUsed = index + 1;
    }

    return index;
}

// PhysicsCoreUnlinkEdge (PhysicsCore.cpp 476).
static inline void CoreUnlinkEdge(PhysicsInstance* instance, int32_t prevKey, int32_t nextKey) {
    if (prevKey != -1) {
        instance->m_contacts[prevKey >> 1].m_nextKey[prevKey & 1] = nextKey;
    }

    if (nextKey != -1) {
        instance->m_contacts[nextKey >> 1].m_prevKey[nextKey & 1] = prevKey;
    }
}

// PhysicsCoreRemoveContact (PhysicsCore.cpp 487) and the pool free after it.
static void CoreDestroyContact(PhysicsInstance* instance, int32_t id) {
    CoreContact& contact = instance->m_contacts[id];

    for (int edge = 0; edge < 2; edge++) {
        CoreShape& shape = instance->m_coreShapes[contact.m_shape[edge]];
        CoreUnlinkEdge(instance, contact.m_prevKey[edge], contact.m_nextKey[edge]);

        if (2 * id + edge == shape.m_headContactKey) {
            shape.m_headContactKey = contact.m_nextKey[edge];
        }

        shape.m_contactCount--;
    }

    contact.m_pair.m_manifoldClass = 0;

    if (contact.m_mapIndex != -1) {
        instance->m_contactIds[contact.m_mapIndex] = -1;
        contact.m_mapIndex = -1;
    }

    contact.m_next = instance->m_contactFree;
    instance->m_contactFree = id;
}

// PhysicsCoreShapeDestroyContacts (PhysicsCore.cpp 2688).
static void CoreShapeDestroyContacts(PhysicsInstance* instance, uint32_t index) {
    for (int32_t key = instance->m_coreShapes[index].m_headContactKey; key != -1;) {
        int32_t id = key >> 1;
        key = instance->m_contacts[id].m_nextKey[key & 1];
        CoreDestroyContact(instance, id);
    }
}

// PhysicsCoreBodySetEnabledInternal (PhysicsCore.cpp 2736). Every M2 body stays awake, so an enabled non static body rejoins the awake list.
static void CoreSetEnabled(PhysicsInstance* instance, uint16_t index, bool enabled) {
    if (enabled == (instance->m_enabled[index] != 0)) {
        return;
    }

    instance->m_enabled[index] = enabled;
    const PhysBody& source = instance->m_def->m_bodies[index];

    if (enabled) {
        const SimBody& body = instance->m_bodies[index];
        Vec3 columns[3];
        CoreRotationColumns(body.m_q, columns);

        for (uint32_t n = 0; n < source.m_shapeCount; n++) {
            CoreCreateProxy(instance, CoreBodyShape(source, n), source.m_type, columns, body.m_origin);
        }

        instance->m_pairsDirty = true;

        if (source.m_type != BODY_STATIC) {
            instance->m_awakeIndex[index] = static_cast<int32_t>(instance->m_bodyIds.size());
            instance->m_bodyIds.push_back(index);
        }

        return;
    }

    for (uint32_t n = 0; n < source.m_shapeCount; n++) {
        uint32_t shape = CoreBodyShape(source, n);
        CoreShapeDestroyContacts(instance, shape);
        CoreShape& core = instance->m_coreShapes[shape];

        if (core.m_proxyKey != -1) {
            CoreDestroyProxy(instance, core.m_proxyKey);
            core.m_proxyKey = -1;
        }
    }

    if (instance->m_awakeIndex[index] != -1) {
        instance->m_bodyIds[instance->m_awakeIndex[index]] = -1;
        instance->m_awakeIndex[index] = -1;
    }
}

// PhysicsCoreContactInit (PhysicsCore.cpp 3143): the shape of the higher type is edge 0, the lower proxy key wins a tie.
static void CoreContactInit(PhysicsInstance* instance, int32_t id, uint32_t shapeA, uint32_t shapeB) {
    const PhysicsDef* def = instance->m_def;
    CoreContact& contact = instance->m_contacts[id];
    ContactPairInit(contact.m_pair, instance->m_shapes.data(), def->m_shapeBody[shapeA], shapeA, def->m_shapeBody[shapeB], shapeB);
    contact.m_shape[0] = static_cast<int32_t>(contact.m_pair.m_shapeA);
    contact.m_shape[1] = static_cast<int32_t>(contact.m_pair.m_shapeB);
    contact.m_touching = false;
    contact.m_mapIndex = -1;

    if (!def->m_jointList) {
        contact.m_mapIndex = static_cast<int32_t>(instance->m_contactIds.size());
        instance->m_contactIds.push_back(id);
    }

    contact.m_islandStamp = 0;

    for (int edge = 0; edge < 2; edge++) {
        CoreShape& shape = instance->m_coreShapes[contact.m_shape[edge]];
        int32_t key = 2 * id + edge;
        contact.m_prevKey[edge] = -1;
        contact.m_nextKey[edge] = shape.m_headContactKey;
        shape.m_headContactKey = key;
        int32_t next = contact.m_nextKey[edge];

        if (next != -1) {
            instance->m_contacts[next >> 1].m_prevKey[next & 1] = key;
        }

        shape.m_contactCount++;
    }
}

// PhysicsCoreWorldAddPair (PhysicsCore.cpp 2963). One ragdoll's shapes share a positive group, so the category mask never applies.
static void CoreAddPair(PhysicsInstance* instance, uint32_t shapeA, uint32_t shapeB) {
    const PhysicsDef* def = instance->m_def;
    uint32_t shapeCount = static_cast<uint32_t>(def->m_shapes.size());

    if (shapeA >= shapeCount || shapeB >= shapeCount) {
        return;
    }

    uint16_t bodyA = def->m_shapeBody[shapeA];
    uint16_t bodyB = def->m_shapeBody[shapeB];

    if (bodyA == bodyB) {
        return;
    }

    const CoreShape& a = instance->m_coreShapes[shapeA];
    const CoreShape& b = instance->m_coreShapes[shapeB];
    uint32_t other = b.m_contactCount > a.m_contactCount ? shapeB : shapeA;

    for (int32_t key = (other == shapeB ? a : b).m_headContactKey; key != -1;) {
        const CoreContact& contact = instance->m_contacts[key >> 1];

        if (static_cast<uint32_t>(contact.m_shape[(key & 1) ^ 1]) == other) {
            return;
        }

        key = contact.m_nextKey[key & 1];
    }

    size_t bodyCount = def->m_bodies.size();

    if (def->m_bodies[bodyA].m_type != BODY_DYNAMIC && def->m_bodies[bodyB].m_type != BODY_DYNAMIC) {
        return;
    }

    if (def->m_jointed[static_cast<size_t>(bodyA) * bodyCount + bodyB]) {
        return;
    }

    // Polytope contacts are not ported, so those shapes never pair.
    if (def->m_shapes[shapeA].m_kind == SHAPE_NONE || def->m_shapes[shapeB].m_kind == SHAPE_NONE) {
        return;
    }

    CoreContactInit(instance, CoreContactAlloc(instance), shapeA, shapeB);
}

// PhysicsCoreBroadPhase::QueryTree (PhysicsCore.cpp 2845).
static void CoreQueryTree(PhysicsInstance* instance, int32_t treeIndex, const Vec3& lower, const Vec3& upper, int32_t query) {
    const TreeBroadPhase& tree = instance->m_trees[treeIndex];

    if (tree.m_root == -1) {
        return;
    }

    std::vector<int32_t>& stack = instance->m_stack;
    stack.clear();
    stack.push_back(tree.m_root);

    do {
        int32_t nodeId = stack.back();
        stack.pop_back();
        const TreeNode& node = tree.m_nodes[nodeId];

        if (std::signbit(node.m_upper.x - lower.x) || std::signbit(upper.x - node.m_lower.x) || std::signbit(node.m_upper.y - lower.y) || std::signbit(upper.y - node.m_lower.y) || std::signbit(node.m_upper.z - lower.z) || std::signbit(upper.z - node.m_lower.z)) {
            continue;
        }

        if (node.m_height) {
            stack.push_back(node.m_child1);
            stack.push_back(node.m_child2);
            continue;
        }

        int32_t key = (4 * nodeId) | treeIndex;

        if (key == query) {
            continue;
        }

        uint64_t low = static_cast<uint32_t>(key >= query ? query : key);
        uint64_t high = static_cast<uint32_t>(key >= query ? key : query);
        instance->m_newPairs.push_back(static_cast<int64_t>(low | (high << 32)));
    } while (!stack.empty());
}

// PhysicsCoreBroadPhase::UpdatePairs (PhysicsCore.cpp 2933) with FindNewPairs: new contacts are made in the order of the sorted proxy key pairs.
static void CoreUpdatePairs(PhysicsInstance* instance) {
    instance->m_newPairs.clear();

    for (size_t i = 0; i < instance->m_moveBuffer.size(); i++) {
        int32_t key = instance->m_moveBuffer[i];

        if (key == -1) {
            continue;
        }

        int32_t type = key & 3;
        Vec3 lower;
        Vec3 upper;
        CoreProxyBounds(instance, key, lower, upper);

        if (type == 1) {
            CoreQueryTree(instance, 2, lower, upper, key);
            CoreQueryTree(instance, 3, lower, upper, key);
        } else if (type == 2 || type == 3) {
            CoreQueryTree(instance, 2, lower, upper, key);
            CoreQueryTree(instance, 1, lower, upper, key);
            CoreQueryTree(instance, 0, lower, upper, key);
            CoreQueryTree(instance, 3, lower, upper, key);
        }
    }

    instance->m_moveBuffer.clear();
    std::vector<int64_t>& pairs = instance->m_newPairs;
    std::sort(pairs.begin(), pairs.end());

    for (size_t i = 0; i < pairs.size(); i++) {
        if (i > 0 && pairs[i] == pairs[i - 1]) {
            continue;
        }

        int32_t keyA = static_cast<int32_t>(pairs[i]);
        int32_t keyB = static_cast<int32_t>(pairs[i] >> 32);
        const TreeBroadPhase& treeA = instance->m_trees[keyA & 3];
        const TreeBroadPhase& treeB = instance->m_trees[keyB & 3];
        int32_t proxyA = keyA >> 2;
        int32_t proxyB = keyB >> 2;
        uint32_t shapeA = proxyA < 0 || proxyA >= TreeCapacity(treeA) ? 0 : static_cast<uint32_t>(treeA.m_nodes[proxyA].m_userId);
        uint32_t shapeB = proxyB < 0 || proxyB >= TreeCapacity(treeB) ? 0 : static_cast<uint32_t>(treeB.m_nodes[proxyB].m_userId);
        CoreAddPair(instance, shapeA, shapeB);
    }
}

// One contact after its fat proxies are checked: PhysicsCoreContactUpdate (PhysicsCore.cpp 4043) through the sim update.
static bool CoreCollideContact(PhysicsInstance* instance, int32_t id) {
    CoreContact& contact = instance->m_contacts[id];
    const CoreShape& a = instance->m_coreShapes[contact.m_shape[0]];
    const CoreShape& b = instance->m_coreShapes[contact.m_shape[1]];
    Vec3 lowerA;
    Vec3 upperA;
    Vec3 lowerB;
    Vec3 upperB;
    CoreProxyBounds(instance, a.m_proxyKey, lowerA, upperA);
    CoreProxyBounds(instance, b.m_proxyKey, lowerB, upperB);

    if (CoreBoxesApart(lowerA, upperA, lowerB, upperB)) {
        CoreDestroyContact(instance, id);
        return false;
    }

    ContactPair& pair = contact.m_pair;
    contact.m_touching = ContactUpdate(pair, instance->m_shapes[pair.m_shapeA], instance->m_shapes[pair.m_shapeB], instance->m_bodies[pair.m_bodyA], instance->m_bodies[pair.m_bodyB], a.m_lower, a.m_upper, b.m_lower, b.m_upper);
    return true;
}

// PhysicsCoreWorld::Collide (PhysicsCore.cpp 3657) through UpdateContacts: every contact the last solve or pair update listed.
static void CoreCollide(PhysicsInstance* instance) {
    for (size_t i = 0; i < instance->m_contactIds.size(); i++) {
        int32_t id = instance->m_contactIds[i];

        if (id == -1 || instance->m_contacts[id].m_next != id) {
            continue;
        }

        instance->m_contactIds[i] = -1;
        instance->m_contacts[id].m_mapIndex = -1;
        CoreCollideContact(instance, id);
    }

    instance->m_contactIds.clear();
}

// PhysicsCoreWorld::CollideJointList (PhysicsCore.cpp 3850): every live contact in pool order.
static void CoreCollideJointList(PhysicsInstance* instance) {
    int32_t count = instance->m_contactUsed;

    for (int32_t i = 0; i < count; i++) {
        if (instance->m_contacts[i].m_next == i) {
            CoreCollideContact(instance, i);
        }
    }
}

// PhysicsCoreBodyMoveProxies (PhysicsCore.cpp 4729).
static void CoreMoveBodyProxies(PhysicsInstance* instance, uint16_t index) {
    const PhysBody& source = instance->m_def->m_bodies[index];

    for (uint32_t n = 0; n < source.m_shapeCount; n++) {
        CoreMoveProxy(instance, CoreBodyShape(source, n));
    }
}

// PhysicsCoreBodySetTransform (PhysicsCore.cpp 2406): the rotation is normalized, the shape bounds follow and the proxies stay.
static void SetBodyTransform(PhysicsInstance* instance, uint16_t index, const Vec3& origin, const Quat& rotation) {
    if (!std::isfinite(rotation.x) || !std::isfinite(rotation.y) || !std::isfinite(rotation.z) || !std::isfinite(rotation.w)) {
        return;
    }

    float lengthSq = (rotation.z * rotation.z + rotation.w * rotation.w) + (rotation.x * rotation.x + rotation.y * rotation.y);

    if (lengthSq <= 1.17549435e-35f || !Finite(origin)) {
        return;
    }

    SimBody& body = instance->m_bodies[index];
    body.m_origin = origin;
    body.m_q = QuatScale(rotation, 1.0f / sqrtf(lengthSq));
    body.m_x = WeldRotate(body.m_q, body.m_com) + origin;
    Vec3 columns[3];
    CoreRotationColumns(body.m_q, columns);
    const PhysBody& source = instance->m_def->m_bodies[index];

    for (uint32_t n = 0; n < source.m_shapeCount; n++) {
        CoreShapeComputeAabb(instance, CoreBodyShape(source, n), columns, origin);
    }
}

// PhysicsCoreBodyTeleport (PhysicsCore.cpp 10775) and TeleportInternal (11053): a pose change moves the proxies too.
static void TeleportBody(PhysicsInstance* instance, uint16_t index, const Vec3& origin, const Quat& rotation) {
    if (!std::isfinite(rotation.x) || !std::isfinite(rotation.y) || !std::isfinite(rotation.z) || !std::isfinite(rotation.w)) {
        return;
    }

    float lengthSq = (rotation.z * rotation.z + rotation.w * rotation.w) + (rotation.x * rotation.x + rotation.y * rotation.y);

    if (lengthSq <= 1.1754944e-35f || !Finite(origin)) {
        return;
    }

    SimBody& body = instance->m_bodies[index];
    Quat q = QuatScale(rotation, 1.0f / sqrtf(lengthSq));
    bool samePosition = body.m_origin.x == origin.x && body.m_origin.y == origin.y && body.m_origin.z == origin.z;
    bool sameRotation = (body.m_q.x == rotation.x && body.m_q.y == rotation.y && body.m_q.z == rotation.z && body.m_q.w == rotation.w) || (body.m_q.x == q.x && body.m_q.y == q.y && body.m_q.z == q.z && body.m_q.w == q.w);

    if (samePosition && sameRotation) {
        return;
    }

    body.m_q = q;
    body.m_origin = origin;
    body.m_x = WeldRotate(q, body.m_com) + origin;
    Vec3 columns[3];
    CoreRotationColumns(q, columns);
    const PhysBody& source = instance->m_def->m_bodies[index];

    for (uint32_t n = 0; n < source.m_shapeCount; n++) {
        uint32_t shape = CoreBodyShape(source, n);
        CoreShapeComputeAabb(instance, shape, columns, origin);
        CoreMoveProxy(instance, shape);
    }

    instance->m_pairsDirty = true;
}

// PhysicsCoreInertiaShift (PhysicsCore.cpp 663), reads the upper triangle.
static Mat33 CoreInertiaShift(const Mat33& inertia, const Vec3& offset, float mass) {
    float x = offset.x;
    float y = offset.y;
    float z = offset.z;
    float mx = x * mass;
    float xy = inertia.m[0][1] - y * mx;
    float xz = inertia.m[0][2] - z * mx;
    float yz = inertia.m[1][2] - y * mass * z;
    Mat33 out;
    out.m[0][0] = inertia.m[0][0] + (z * z + y * y) * mass;
    out.m[0][1] = xy;
    out.m[0][2] = xz;
    out.m[1][0] = xy;
    out.m[1][1] = inertia.m[1][1] + (x * x + z * z) * mass;
    out.m[1][2] = yz;
    out.m[2][0] = xz;
    out.m[2][1] = yz;
    out.m[2][2] = (x * x + y * y) * mass + inertia.m[2][2];
    return out;
}

// PhysicsCoreRotateDiagonal (PhysicsCore.cpp 967), generalized to three diagonal values for boxes.
static Mat33 CoreRotateDiagonal(const Vec3 columns[3], float d0, float d1, float d2) {
    Mat33 out;

    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            out.m[i][j] = Component(columns[0], i) * d0 * Component(columns[0], j) + Component(columns[1], i) * d1 * Component(columns[1], j) + Component(columns[2], i) * d2 * Component(columns[2], j);
        }
    }

    return out;
}

// PhysicsCoreDot, the three lane dot in the retail add order.
static inline float CoreDot3(const Vec3& a, const Vec3& b) {
    return (a.x * b.x + a.y * b.y) + a.z * b.z;
}

// PhysicsCoreCapsuleMass (PhysicsCore.cpp 980).
static void CoreCapsuleMass(const Vec3& point1, const Vec3& point2, float radius, float density, const Vec3& center, float& mass, Mat33& inertia) {
    Vec3 delta = point2 - point1;
    float length = sqrtf(CoreDot3(delta, delta));
    float radius2 = radius * radius;
    float cylinder = length * density * (radius2 * 3.1415927f);
    float hemisphere = radius2 * radius * (density * 2.0943952f);
    float total = hemisphere + hemisphere + cylinder;
    mass = total;
    float offset = length * 0.5f + radius * 0.375f;
    Vec3 centroid = (point1 + point2) * 0.5f;
    float transverse = (offset + offset) * (offset * hemisphere) + radius2 * hemisphere * 0.51875001f + (length * length * 0.083333336f + radius2 * 0.25f) * cylinder;
    float axial = cylinder * 0.5f * radius2 + radius2 * hemisphere * 0.80000001f;
    Vec3 axis = delta * (1.0f / length);
    Vec3 up = MakeVec(0.0f, 1.0f, 0.0f);
    Vec3 halfway = (axis + up) * 0.5f;
    Vec3 cross = Cross(up, halfway);
    Quat rotation = MakeQuat(cross.x, cross.y, cross.z, CoreDot3(halfway, up));
    float lengthSq = CoreDot3(cross, cross) + rotation.w * rotation.w;

    if (lengthSq > 5.6843419e-12f) {
        float inv = 1.0f / sqrtf(lengthSq);
        rotation = MakeQuat(rotation.x * inv, rotation.y * inv, rotation.z * inv, rotation.w * inv);
    } else {
        rotation = MakeQuat(0.0f, 0.0f, -1.0f, 0.0f);
    }

    Vec3 columns[3];
    CoreRotationColumns(rotation, columns);
    inertia = CoreInertiaShift(CoreRotateDiagonal(columns, transverse, axial, transverse), centroid - center, total);
}

// PhysicsCoreShapeVolume (PhysicsCore.cpp 946). Spheres and capsules read the live scaled geometry, boxes and polytopes the body scale.
static float BodyShapeVolume(const PhysShape& shape, const ContactShape& geometry, float scale) {
    if (shape.m_kind == SHAPE_CAPSULE) {
        float radius = geometry.m_radius;

        if (shape.m_sphere) {
            return radius * radius * (radius * 4.1887903f);
        }

        Vec3 delta = geometry.m_point2 - geometry.m_point1;
        return radius * radius * (radius * 4.1887903f) + radius * sqrtf(CoreDot3(delta, delta)) * (radius * 3.1415927f);
    }

    if (shape.m_kind == SHAPE_BOX) {
        Vec3 extents = shape.m_extents * scale;
        return 8.0f * extents.x * extents.y * extents.z;
    }

    return shape.m_volume * scale * scale * scale;
}

static inline Vec3 BodyShapeCentroid(const PhysShape& shape, const ContactShape& geometry, float scale) {
    if (shape.m_kind == SHAPE_CAPSULE) {
        return shape.m_sphere ? geometry.m_point1 : (geometry.m_point2 + geometry.m_point1) * 0.5f;
    }

    return shape.m_p0 * scale;
}

// PhysicsCoreBodyUpdateMass (PhysicsCore.cpp 1091) over the first count shapes of the body, walked newest first like the core shape list. Boxes use the closed form of the hull integral.
static void BodyUpdateMass(PhysicsInstance* instance, uint16_t index, uint32_t count) {
    const PhysicsDef* def = instance->m_def;
    const PhysBody& source = def->m_bodies[index];
    SimBody& body = instance->m_bodies[index];
    float scale = instance->m_bodyScales[index];
    Vec3 weighted = MakeVec(0.0f, 0.0f, 0.0f);
    float totalMass = 0.0f;

    for (uint32_t n = 0; n < count; n++) {
        uint32_t i = source.m_shapeFirst + count - 1 - n;
        const PhysShape& shape = def->m_shapes[i];
        float density = source.m_type ? 1.0f : shape.m_density;

        if (std::isfinite(density) && density > 0.0f) {
            float shapeMass = BodyShapeVolume(shape, instance->m_shapes[i], scale) * density;
            totalMass = totalMass + shapeMass;
            weighted = weighted + BodyShapeCentroid(shape, instance->m_shapes[i], scale) * shapeMass;
        }
    }

    float inverseMass;
    Vec3 center;

    if (!std::isfinite(totalMass) || totalMass <= 1.17549435e-35f) {
        totalMass = 0.0f;
        inverseMass = 0.0f;
        center = MakeVec(0.0f, 0.0f, 0.0f);
    } else {
        inverseMass = 1.0f / totalMass;
        center = weighted * inverseMass;
    }

    Mat33 rows = ZeroMat();

    for (uint32_t n = 0; n < count; n++) {
        uint32_t i = source.m_shapeFirst + count - 1 - n;
        const PhysShape& shape = def->m_shapes[i];
        const ContactShape& geometry = instance->m_shapes[i];
        float density = source.m_type ? 1.0f : shape.m_density;

        if (!std::isfinite(density) || !(density > 0.0f)) {
            continue;
        }

        Mat33 inertia = ZeroMat();

        if (shape.m_kind == SHAPE_CAPSULE && shape.m_sphere) {
            float radius = geometry.m_radius;
            float sphereMass = radius * density * 4.1887903f * (radius * radius);
            float value = radius * radius * (radius * radius) * (radius * 1.6755161f * density);
            Mat33 diagonal = ZeroMat();
            diagonal.m[0][0] = value;
            diagonal.m[1][1] = value;
            diagonal.m[2][2] = value;
            inertia = CoreInertiaShift(diagonal, geometry.m_point1 - center, sphereMass);
        } else if (shape.m_kind == SHAPE_CAPSULE) {
            float capsuleMass;
            CoreCapsuleMass(geometry.m_point1, geometry.m_point2, geometry.m_radius, density, center, capsuleMass, inertia);
        } else if (shape.m_kind == SHAPE_BOX) {
            Vec3 e = shape.m_extents * scale;
            float boxMass = 8.0f * e.x * e.y * e.z * density;
            float third = boxMass / 3.0f;
            inertia = CoreInertiaShift(CoreRotateDiagonal(shape.m_axes, (e.y * e.y + e.z * e.z) * third, (e.x * e.x + e.z * e.z) * third, (e.x * e.x + e.y * e.y) * third), shape.m_p0 * scale - center, boxMass);
        } else {
            // Polytope hulls keep only their volume and center, so they get the inertia of a sphere of that volume.
            float hullMass = BodyShapeVolume(shape, geometry, scale) * density;
            float radius = cbrtf(fabsf(shape.m_volume) * scale * scale * scale * 0.23873240f);
            Mat33 diagonal = ZeroMat();
            diagonal.m[0][0] = 0.4f * hullMass * radius * radius;
            diagonal.m[1][1] = diagonal.m[0][0];
            diagonal.m[2][2] = diagonal.m[0][0];
            inertia = CoreInertiaShift(diagonal, shape.m_p0 * scale - center, hullMass);
        }

        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) {
                rows.m[r][c] = rows.m[r][c] + inertia.m[r][c];
            }
        }
    }

    Vec3 r0 = MakeVec(rows.m[0][0], rows.m[0][1], rows.m[0][2]);
    Vec3 r1 = MakeVec(rows.m[1][0], rows.m[1][1], rows.m[1][2]);
    Vec3 r2 = MakeVec(rows.m[2][0], rows.m[2][1], rows.m[2][2]);
    float determinant = CoreDot3(Cross(r1, r2), r0);
    Mat33 inertia = ZeroMat();
    Mat33 inverse = ZeroMat();

    if (std::isfinite(determinant) && determinant > 1.17549435e-35f) {
        float scaleInertia = source.m_inertiaScale;
        Vec3 i0 = r0 * scaleInertia;
        Vec3 i1 = r1 * scaleInertia;
        Vec3 i2 = r2 * scaleInertia;
        Vec3 c12 = Cross(i1, i2);
        Vec3 c20 = Cross(i2, i0);
        Vec3 c01 = Cross(i0, i1);
        float det = CoreDot3(c12, i0);
        float invDet = fabsf(det) > 1.17549435e-35f ? 1.0f / det : 0.0f;
        c12 = c12 * invDet;
        c20 = c20 * invDet;
        c01 = c01 * invDet;

        for (int c = 0; c < 3; c++) {
            inertia.m[0][c] = Component(i0, c);
            inertia.m[1][c] = Component(i1, c);
            inertia.m[2][c] = Component(i2, c);
            inverse.m[c][0] = Component(c12, c);
            inverse.m[c][1] = Component(c20, c);
            inverse.m[c][2] = Component(c01, c);
        }
    }

    if (source.m_type) {
        body.m_mass = 0.0f;
        body.m_invMass = 0.0f;
        body.m_inertia = ZeroMat();
        body.m_invInertia = ZeroMat();
        body.m_inertiaTrace = 0.0f;
    } else {
        body.m_mass = totalMass;
        body.m_invMass = inverseMass;
        body.m_inertia = inertia;
        body.m_invInertia = inverse;
        body.m_inertiaTrace = (inertia.m[1][1] + inertia.m[0][0]) + inertia.m[2][2];
    }

    Vec3 delta = center - body.m_com;
    body.m_com = center;
    body.m_x = WeldRotate(body.m_q, delta) + body.m_x;
}

// Retail reads a rotation off normalized rows and flips the c row of a left handed matrix.
static Quat RowsRotation(const Vec3& a, const Vec3& b, Vec3 c) {
    if (CoreDot3(Cross(a, b), c) < 0.0f) {
        c = -c;
    }

    return QuatFromRows(a, b, c);
}

// The rotation retail reads off a bone matrix in PhysicsRagdollDriveBone, row lengths summed y first.
static Quat MatrixRotation(const C44Matrix& m, float threshold, float minimum) {
    Vec3 a = RowA(m);
    Vec3 b = RowB(m);
    Vec3 c = RowC(m);
    float squareA = a.y * a.y + a.x * a.x + a.z * a.z;
    float squareB = b.y * b.y + b.x * b.x + b.z * b.z;
    float squareC = c.y * c.y + c.x * c.x + c.z * c.z;
    float lengthA = squareA > threshold ? sqrtf(squareA) : 0.0f;
    float lengthB = squareB > threshold ? sqrtf(squareB) : 0.0f;
    float lengthC = squareC > threshold ? sqrtf(squareC) : 0.0f;

    if (!(lengthA > minimum && lengthB > minimum && lengthC > minimum)) {
        return Identity();
    }

    return RowsRotation(a * (1.0f / lengthA), b * (1.0f / lengthB), c * (1.0f / lengthC));
}

static inline float RowLength(const Vec3& row) {
    float square = row.x * row.x + row.y * row.y + row.z * row.z;
    return square > 2.3841858e-7f ? sqrtf(square) : 0.0f;
}

// The b row length in PhysicsBodyReset and PhysicsRagdollUpdate, summed y first.
static inline float RowLengthB(const Vec3& row) {
    float square = row.y * row.y + row.x * row.x + row.z * row.z;
    return square > 2.3841858e-7f ? sqrtf(square) : 0.0f;
}

// CM2Model flag 0x4000000: a mirrored model has its b row negated before the pose is read off it.
static inline C44Matrix UnmirrorMatrix(const C44Matrix& m, bool mirrored) {
    C44Matrix out = m;

    if (mirrored) {
        out.b0 = m.b0 * -1.0f;
        out.b1 = m.b1 * -1.0f;
        out.b2 = m.b2 * -1.0f;
    }

    return out;
}

// PhysicsBodyReset (PhysicsInt.cpp 330): bodies start at their file position in the model, turned and scaled with it. Each shape gets its proxy and a mass update as it is added, then the joints are made in file order with their anchors at the model scale.
static void CreateBodies(PhysicsInstance* instance, const C44Matrix& modelWorld, bool mirrored) {
    const PhysicsDef* def = instance->m_def;
    size_t bodyCount = def->m_bodies.size();
    size_t shapeCount = def->m_shapes.size();
    C44Matrix matrix = UnmirrorMatrix(modelWorld, mirrored);
    Vec3 origin = RowD(matrix);
    float scaleA = RowLength(RowA(matrix));
    float scaleB = RowLengthB(RowB(matrix));
    float scaleC = Length(RowC(matrix));
    float scale;
    bool degenerate = false;

    if (scaleA >= 0.016f) {
        scale = scaleA;
        degenerate = scaleA <= 0.016f;
    } else {
        scale = 1.0f;
        scaleA = 1.0f;
    }

    Quat rotation = Identity();

    if (!degenerate && scaleB > 0.016f && scaleC > 0.016f) {
        rotation = RowsRotation(RowA(matrix) * (1.0f / scaleA), RowB(matrix) * (1.0f / scaleB), RowC(matrix) * (1.0f / scaleC));
    }

    instance->m_scale = scale;
    instance->m_origin = origin;
    instance->m_rotation = rotation;

    for (TreeBroadPhase& tree : instance->m_trees) {
        tree = TreeBroadPhase();
    }

    instance->m_contacts.clear();
    instance->m_contactFree = -1;
    instance->m_contactUsed = 0;
    instance->m_moveBuffer.clear();
    instance->m_contactIds.clear();
    instance->m_bodyIds.clear();
    instance->m_awakeIndex.assign(bodyCount, -1);
    instance->m_enabled.assign(bodyCount, 1);
    instance->m_bodyIsland.assign(bodyCount, 0);
    instance->m_jointIsland.assign(def->m_joints.size(), 0);
    instance->m_bodyScales.assign(bodyCount, scale);
    instance->m_islandCounter = 0;
    CoreShape empty = { MakeVec(0.0f, 0.0f, 0.0f), MakeVec(0.0f, 0.0f, 0.0f), -1, -1, 0 };
    instance->m_coreShapes.assign(shapeCount, empty);
    Vec3 columns[3];
    CoreRotationColumns(rotation, columns);

    for (size_t i = 0; i < bodyCount; i++) {
        const PhysBody& source = def->m_bodies[i];
        SimBody& body = instance->m_bodies[i];
        memset(static_cast<void*>(&body), 0, sizeof(SimBody));
        body.m_q = rotation;
        body.m_origin = WeldRotate(rotation, source.m_position) * scale + origin;
        body.m_x = body.m_origin;

        if (source.m_type != BODY_STATIC) {
            instance->m_awakeIndex[i] = static_cast<int32_t>(instance->m_bodyIds.size());
            instance->m_bodyIds.push_back(static_cast<int32_t>(i));
        }

        for (uint32_t n = 0; n < source.m_shapeCount; n++) {
            uint32_t shape = source.m_shapeFirst + n;
            instance->m_shapes[shape] = ContactShapeBuild(def->m_shapes[shape], scale);
            CoreCreateProxy(instance, shape, source.m_type, columns, body.m_origin);
            BodyUpdateMass(instance, static_cast<uint16_t>(i), n + 1);
        }
    }

    instance->m_joints = def->m_joints;

    for (PhysJoint& joint : instance->m_joints) {
        joint.m_anchorA = joint.m_anchorA * scale;
        joint.m_anchorB = joint.m_anchorB * scale;

        if (joint.m_kind == JOINT_DISTANCE) {
            joint.m_length = scale * joint.m_length;
        }
    }

    ZeroSolvers(instance->m_sphericals, def->m_jointCounts[JOINT_SPHERICAL]);
    ZeroSolvers(instance->m_shoulders, def->m_jointCounts[JOINT_SHOULDER]);
    ZeroSolvers(instance->m_welds, def->m_jointCounts[JOINT_WELD]);
    ZeroSolvers(instance->m_revolutes, def->m_jointCounts[JOINT_REVOLUTE]);
    ZeroSolvers(instance->m_prismatics, def->m_jointCounts[JOINT_PRISMATIC]);
    ZeroSolvers(instance->m_distances, def->m_jointCounts[JOINT_DISTANCE]);
    instance->m_solvers.clear();
    instance->m_pairsDirty = true;
    instance->m_prevInvDt = 0.0f;
    instance->m_created = true;
    instance->m_teleport = true;
    instance->m_frozen = false;
}

// PhysicsCoreShapeApplyScale (PhysicsCore.cpp 11191) for one shape of a body at its current pose.
static void ShapeApplyScale(PhysicsInstance* instance, uint32_t index, const Vec3 columns[3], const Vec3& origin, float scale) {
    ContactShape& shape = instance->m_shapes[index];
    CoreShape& core = instance->m_coreShapes[index];
    Vec3 lower;
    Vec3 upper;
    float margin;

    if (CoreShapeIsHull(instance, index)) {
        Vec3 corners[8];
        CoreHullCorners(instance, index, corners);
        Vec3 minimum = MakeVec(FLT_MAX, FLT_MAX, FLT_MAX);
        Vec3 maximum = MakeVec(-FLT_MAX, -FLT_MAX, -FLT_MAX);

        for (const Vec3& corner : corners) {
            Vec3 point = MakeVec((corner.x * columns[0].x + corner.y * columns[1].x) + corner.z * columns[2].x, (corner.x * columns[0].y + corner.y * columns[1].y) + corner.z * columns[2].y, (corner.x * columns[0].z + corner.y * columns[1].z) + corner.z * columns[2].z);
            minimum = TreeMin(minimum, point);
            maximum = TreeMax(maximum, point);
        }

        shape.m_point1 = shape.m_point1 * scale;
        shape.m_point2 = shape.m_point2 * scale;
        margin = 0.01f;
        upper = maximum + origin;
        lower = CoreSubScalar(minimum, margin) + origin;
    } else if (shape.m_kind == CONTACT_SPHERE) {
        Vec3 center = shape.m_point1 * scale;
        float radius = scale * shape.m_radius;
        shape.m_point1 = center;
        shape.m_radius = radius;
        margin = radius;
        upper = CoreTransformPoint(columns, origin, center);
        lower = CoreSubScalar(upper, margin);
    } else {
        float radius = scale * shape.m_radius;
        Vec3 point1 = shape.m_point1 * scale;
        Vec3 point2 = shape.m_point2 * scale;
        shape.m_radius = radius;
        shape.m_point1 = point1;
        shape.m_point2 = point2;
        margin = radius;
        Vec3 world1 = CoreTransformPoint(columns, origin, point1);
        Vec3 world2 = CoreTransformPoint(columns, origin, point2);
        upper = TreeMax(world1, world2);
        lower = CoreSubScalar(TreeMin(world1, world2), margin);
    }

    core.m_lower = lower;
    core.m_upper = MakeVec(margin + upper.x, margin + upper.y, margin + upper.z);
    CoreMoveProxy(instance, index);
}

// PhysicsRagdollUpdate rescale: PhysicsCoreBodySetScale and PhysicsCoreBodyApplyScale (PhysicsCore.cpp 11169) on each listed body in turn. Shapes scale about the body origin, the mass is rebuilt and every joint anchor on the body scales with it.
static void ApplyBodyScale(PhysicsInstance* instance, float ratio) {
    if (!std::isfinite(ratio) || ratio < 0.01f || fabsf(ratio - 1.0f) < FLT_EPSILON) {
        return;
    }

    const PhysicsDef* def = instance->m_def;

    for (uint16_t index : def->m_order) {
        const PhysBody& source = def->m_bodies[index];
        const SimBody& body = instance->m_bodies[index];
        Vec3 columns[3];
        CoreRotationColumns(body.m_q, columns);
        instance->m_bodyScales[index] = instance->m_bodyScales[index] * ratio;

        for (uint32_t n = 0; n < source.m_shapeCount; n++) {
            ShapeApplyScale(instance, CoreBodyShape(source, n), columns, body.m_origin, ratio);
        }

        if (source.m_type != BODY_STATIC) {
            BodyUpdateMass(instance, index, source.m_shapeCount);
        }

        for (int32_t key : def->m_bodyJoints[index]) {
            PhysJoint& joint = instance->m_joints[key >> 1];

            if (key & 1) {
                joint.m_anchorB = joint.m_anchorB * ratio;
            } else {
                joint.m_anchorA = joint.m_anchorA * ratio;
            }
        }
    }
}

struct DriveGains {
    float m_values[10];
};

// PhysicsDriveBlend (Physics.cpp 51), in the SSE min and max operand order.
static float DriveBlend(float lengthSq, const DriveGains& gains, uint32_t base, float blendMin, float range) {
    if (!(gains.m_values[base + 1] < lengthSq)) {
        return 0.0f;
    }

    if (gains.m_values[base + 3] < lengthSq) {
        return 1.0f;
    }

    float ratio = (sqrtf(lengthSq) - gains.m_values[base]) / gains.m_values[base + 4];
    float low = ratio < 1.0f ? ratio : 1.0f;
    float scaled = 0.0f > low ? 0.0f : low;
    return scaled * range + blendMin;
}

static inline float QuatDot4(const Quat& a, const Quat& b) {
    float x = a.x * b.x;
    float y = a.y * b.y;
    float z = a.z * b.z;
    float w = a.w * b.w;
    return (z + w) + (x + y);
}

static inline Quat QuatSub(const Quat& a, const Quat& b) {
    return MakeQuat(a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w);
}

struct DriveDelta {
    Vec3 m_position;
    Quat m_rotation;
};
// The animated frame a kinematic body is driven to, the bone pivot and bone rotation. PHYT 0 and 1 and mirrored models keep the model pose.
static void DriveTarget(const PhysicsInstance* instance, const PhysicsFrame& frame, const C44Matrix& modelWorld, const PhysBody& source, Vec3& position, Quat& rotation) {
    if (instance->m_def->m_phyt < 2 || frame.m_mirrored) {
        return;
    }

    C44Matrix world = source.m_bone != NO_BONE && source.m_bone < frame.m_boneCount ? frame.m_boneMatrices[source.m_bone] * *frame.m_viewInv : modelWorld;
    rotation = MatrixRotation(world, 2.38418579e-07f, 1.17549435e-35f);
    position = TransformPoint(source.m_pivot, world);
}

// PhysicsRagdollDriveBone (Physics.cpp 64).
static bool DriveBone(PhysicsInstance* instance, uint16_t index, const DriveGains& gains, float invDt, bool root, DriveDelta* delta, Vec3& pivot, const Vec3& position, const Quat& rotation) {
    SimBody& body = instance->m_bodies[index];
    const PhysBody& source = instance->m_def->m_bodies[index];
    Quat bodyRotation = body.m_q;
    Quat target = rotation;
    Vec3 bodyPosition = body.m_origin;
    pivot = bodyPosition;
    Vec3 localCenter = body.m_com;
    Vec3 currentCenter = WeldRotate(bodyRotation, localCenter);
    Vec3 targetCenter = WeldRotate(target, localCenter) + (position - bodyPosition);
    Vec3 linearError = targetCenter - currentCenter;
    Vec3 linearVelocity = linearError * invDt;
    float dot = QuatDot4(bodyRotation, target);
    Quat negated = MakeQuat(-target.x, -target.y, -target.z, -target.w);
    Quat closest = 0.0f <= dot ? target : negated;
    Quat conjugate = Conj(bodyRotation);
    Quat angular = WeldQuatMul(QuatScale(QuatSub(closest, bodyRotation), invDt), conjugate);
    Vec3 angularVelocity = MakeVec(angular.x + angular.x, angular.y + angular.y, angular.z + angular.z);
    float blendMin = source.m_blend;
    float range = 1.0f - blendMin;
    float angularBlend = DriveBlend(Dot(angularVelocity, angularVelocity), gains, 5, blendMin, range);
    float linearBlend = DriveBlend(Dot(linearVelocity, linearVelocity), gains, 0, blendMin, range);
    float blend = angularBlend > linearBlend ? angularBlend : linearBlend;
    blend = blend > blendMin ? blend : blendMin;

    if (!(0.0f < blend)) {
        body.m_v = linearVelocity;
        body.m_w = angularVelocity;
        return false;
    }

    if (dot < 0.0f) {
        target = negated;
    }

    Quat mixed = MakeQuat((target.x - bodyRotation.x) * blend + bodyRotation.x, (target.y - bodyRotation.y) * blend + bodyRotation.y, (target.z - bodyRotation.z) * blend + bodyRotation.z, (target.w - bodyRotation.w) * blend + bodyRotation.w);
    float mixedSq = QuatDot4(mixed, mixed);
    Quat newRotation = bodyRotation;

    if (mixedSq > 1.17549435e-35f) {
        newRotation = QuatScale(mixed, 1.0f / sqrtf(mixedSq));
    }

    Vec3 newCenter = linearError * blend + currentCenter;
    Vec3 offset = newCenter - WeldRotate(newRotation, localCenter);
    SetBodyTransform(instance, index, bodyPosition + offset, newRotation);
    Vec3 residualLinear = (targetCenter - newCenter) * invDt;
    Quat closestNew = 0.0f <= QuatDot4(newRotation, target) ? target : MakeQuat(-target.x, -target.y, -target.z, -target.w);
    Quat residual = WeldQuatMul(QuatScale(QuatSub(closestNew, newRotation), invDt), Conj(newRotation));

    if (root) {
        delta->m_rotation = WeldQuatMul(newRotation, conjugate);
        delta->m_position = offset;
    }

    body.m_v = residualLinear;
    body.m_w = MakeVec(residual.x + residual.x, residual.y + residual.y, residual.z + residual.z);
    return true;
}

// Moves the dynamic bodies listed after a kinematic one rigidly with it, as PhysicsRagdollUpdate does. Returns the last index it touched.
static size_t CarryChildren(PhysicsInstance* instance, size_t i, const DriveDelta& delta, const Vec3& pivot, bool move) {
    const PhysicsDef* def = instance->m_def;
    size_t j = i + 1;

    for (; j < def->m_order.size(); j++) {
        uint16_t child = def->m_order[j];

        if (def->m_bodies[child].m_type != BODY_DYNAMIC) {
            break;
        }

        if (move) {
            const SimBody& body = instance->m_bodies[child];
            Quat childRotation = body.m_q;
            Vec3 offset = body.m_origin - pivot;
            SetBodyTransform(instance, child, WeldRotate(delta.m_rotation, offset) + delta.m_position + pivot, WeldQuatMul(delta.m_rotation, childRotation));
        }
    }

    return j - 1;
}

// PhysicsRagdollUpdate (Physics.cpp 1211): far models turn their listed bodies off, then the model pose, scale, first frame teleport and drive.
static void RagdollUpdate(PhysicsInstance* instance, const PhysicsFrame& frame, const C44Matrix& modelWorld, float dt, const DriveGains& gains) {
    const PhysicsDef* def = instance->m_def;

    if (frame.m_cameraDistanceSq > FREEZE_DISTANCE_SQ) {
        instance->m_frozen = true;

        // PhysicsCoreBodyWake(false) does nothing on a disabled body, so the bodies keep their velocities.
        for (uint16_t index : def->m_order) {
            CoreSetEnabled(instance, index, false);
        }

        return;
    }

    if (instance->m_frozen) {
        for (uint16_t index : def->m_order) {
            CoreSetEnabled(instance, index, true);
        }
    }

    instance->m_frozen = false;
    C44Matrix matrix = UnmirrorMatrix(modelWorld, frame.m_mirrored);
    Vec3 position = RowD(matrix);
    float scaleX = RowLength(RowA(matrix));
    float scaleY = RowLengthB(RowB(matrix));
    float scaleZ = RowLength(RowC(matrix));
    Quat rotation = Identity();

    if (scaleX > 0.016f && scaleY > 0.016f && scaleZ > 0.016f) {
        rotation = RowsRotation(RowA(matrix) * (1.0f / scaleX), RowB(matrix) * (1.0f / scaleY), RowC(matrix) * (1.0f / scaleZ));
    }

    float scale = fmaxf(scaleX, 0.016f);
    instance->m_origin = position;
    instance->m_rotation = rotation;
    float current = instance->m_scale;

    if (scale < current * 0.999f || current * 1.001f < scale) {
        ApplyBodyScale(instance, fmaxf(scale / current, 0.016f));
        instance->m_scale = scale;
    }

    if (instance->m_teleport) {
        instance->m_teleport = false;

        for (uint16_t index : def->m_order) {
            const PhysBody& source = def->m_bodies[index];
            Vec3 target = position;

            if (source.m_bone != NO_BONE) {
                target = source.m_bone < frame.m_boneCount ? TransformPoint(source.m_pivot, frame.m_boneMatrices[source.m_bone] * *frame.m_viewInv) : MakeVec(0.0f, 0.0f, 0.0f);
            }

            TeleportBody(instance, index, target, rotation);
        }

        return;
    }

    DriveDelta rootDelta;
    rootDelta.m_position = MakeVec(0.0f, 0.0f, 0.0f);
    rootDelta.m_rotation = Identity();
    Vec3 rootPivot = MakeVec(0.0f, 0.0f, 0.0f);
    float invDt = 1.0f / dt;
    int32_t root = def->m_root;

    if (root != -1) {
        Vec3 rootPosition = position;
        Quat rootRotation = rotation;
        DriveTarget(instance, frame, modelWorld, def->m_bodies[def->m_order[root]], rootPosition, rootRotation);
        DriveBone(instance, def->m_order[root], gains, invDt, true, &rootDelta, rootPivot, rootPosition, rootRotation);
    }

    for (size_t i = 0; i < def->m_order.size(); i++) {
        uint16_t index = def->m_order[i];
        const PhysBody& source = def->m_bodies[index];

        if (source.m_type == BODY_KINEMATIC && static_cast<int32_t>(i) != root) {
            bool parentIsRoot = source.m_parent == 0x8000;
            Vec3 bonePosition = position;
            Quat boneRotation = rotation;
            DriveTarget(instance, frame, modelWorld, source, bonePosition, boneRotation);
            DriveDelta delta;
            delta.m_position = MakeVec(0.0f, 0.0f, 0.0f);
            delta.m_rotation = Identity();
            Vec3 pivot;

            if (DriveBone(instance, index, gains, invDt, parentIsRoot, &delta, pivot, bonePosition, boneRotation)) {
                if (!parentIsRoot && root == -1) {
                    continue;
                }

                if (root != -1) {
                    delta = rootDelta;
                }

                i = CarryChildren(instance, i, delta, pivot, true);
                continue;
            }

            if (parentIsRoot) {
                i = CarryChildren(instance, i, delta, pivot, false);
            }

            continue;
        }

        if (root != -1) {
            i = CarryChildren(instance, i, rootDelta, rootPivot, true);
        }
    }
}

static void JointPrepare(PhysicsInstance* instance, uint32_t i, const StepContext& ctx) {
    const PhysJoint& joint = instance->m_joints[i];
    uint32_t slot = instance->m_def->m_jointSlots[i];
    SimBody& a = instance->m_bodies[joint.m_bodyA];
    SimBody& b = instance->m_bodies[joint.m_bodyB];

    switch (joint.m_kind) {
        case JOINT_SPHERICAL:
            SphericalPrepare(joint, a, b, instance->m_sphericals[slot], ctx, 1.0f);
            break;
        case JOINT_SHOULDER:
            ShoulderPrepare(joint, a, b, instance->m_shoulders[slot], ctx, 1.0f);
            break;
        case JOINT_WELD:
            WeldPrepare(joint, a, b, instance->m_welds[slot], ctx, 1.0f);
            break;
        case JOINT_REVOLUTE:
            RevolutePrepare(joint, a, b, instance->m_revolutes[slot], ctx, 1.0f);
            break;
        case JOINT_PRISMATIC:
            PrismaticPrepare(joint, a, b, instance->m_prismatics[slot], ctx, 1.0f);
            break;
        case JOINT_DISTANCE:
            DistancePrepare(joint, a, b, instance->m_distances[slot], ctx, 1.0f);
            break;
        default:
            break;
    }
}

// PhysicsCoreJointSolveVelocity (PhysicsCore.cpp 5309).
static void JointSolveVelocity(PhysicsInstance* instance, uint32_t i, const StepContext& ctx) {
    const PhysJoint& joint = instance->m_joints[i];
    uint32_t slot = instance->m_def->m_jointSlots[i];
    SimBody& a = instance->m_bodies[joint.m_bodyA];
    SimBody& b = instance->m_bodies[joint.m_bodyB];

    switch (joint.m_kind) {
        case JOINT_SPHERICAL:
            SphericalSolveVelocity(joint, a, b, instance->m_sphericals[slot], ctx);
            break;
        case JOINT_SHOULDER:
            ShoulderSolveVelocity(joint, a, b, instance->m_shoulders[slot], ctx);
            break;
        case JOINT_WELD:
            WeldSolveVelocity(joint, a, b, instance->m_welds[slot], ctx);
            break;
        case JOINT_REVOLUTE:
            RevoluteSolveVelocity(joint, a, b, instance->m_revolutes[slot], ctx);
            break;
        case JOINT_PRISMATIC:
            PrismaticSolveVelocity(joint, a, b, instance->m_prismatics[slot], ctx);
            break;
        case JOINT_DISTANCE:
            DistanceSolveVelocity(joint, a, b, instance->m_distances[slot], ctx);
            break;
        default:
            break;
    }
}

static void JointSolvePosition(PhysicsInstance* instance, uint32_t i, const StepContext& ctx) {
    const PhysJoint& joint = instance->m_joints[i];
    uint32_t slot = instance->m_def->m_jointSlots[i];
    SimBody& a = instance->m_bodies[joint.m_bodyA];
    SimBody& b = instance->m_bodies[joint.m_bodyB];

    switch (joint.m_kind) {
        case JOINT_SPHERICAL:
            SphericalSolvePosition(joint, a, b, instance->m_sphericals[slot], ctx, 1.0f);
            break;
        case JOINT_SHOULDER:
            ShoulderSolvePosition(joint, a, b, instance->m_shoulders[slot], ctx, 1.0f);
            break;
        case JOINT_WELD:
            WeldSolvePosition(joint, a, b, instance->m_welds[slot], ctx, 1.0f);
            break;
        case JOINT_REVOLUTE:
            RevoluteSolvePosition(joint, a, b, instance->m_revolutes[slot], ctx, 1.0f);
            break;
        case JOINT_PRISMATIC:
            PrismaticSolvePosition(joint, a, b, instance->m_prismatics[slot], ctx, 1.0f);
            break;
        case JOINT_DISTANCE:
            DistanceSolvePosition(joint, a, b, instance->m_distances[slot], ctx, 1.0f);
            break;
        default:
            break;
    }
}

// PhysicsCoreSolveGyroscopic (PhysicsCore.cpp 10632): one Newton step of the implicit gyroscopic torque in body space.
static Vec3 SolveGyroscopic(const Quat& q, const Mat33& inertia, const Vec3& omega, float dt) {
    Vec3 row0 = WeldRow(inertia, 0);
    Vec3 row1 = WeldRow(inertia, 1);
    Vec3 row2 = WeldRow(inertia, 2);
    Vec3 local = WeldInverseRotate(q, omega);
    Vec3 momentum = WeldTransformRow(local, row0, row1, row2);
    Vec3 rhs = MakeVec((momentum.z * local.y - local.z * momentum.y) * dt, (momentum.x * local.z - local.x * momentum.z) * dt, (momentum.y * local.x - local.y * momentum.x) * dt);
    Vec3 skew0 = MakeVec(-local.z, 0.0f, local.x);
    Vec3 skew1 = MakeVec(0.0f, local.z, -local.y);
    Vec3 skew2 = MakeVec(local.y, -local.x, 0.0f);
    Vec3 skewMomentum[3] = { MakeVec(0.0f, momentum.z, -momentum.y), MakeVec(-momentum.z, 0.0f, momentum.x), MakeVec(momentum.y, -momentum.x, 0.0f) };
    const Vec3 rows[3] = { row0, row1, row2 };
    Vec3 jacobian[3];

    for (int k = 0; k < 3; k++) {
        const Vec3& row = rows[k];
        jacobian[k] = ((((skew0 * row.y + skew1 * row.x) + skew2 * row.z) - skewMomentum[k]) * dt) + row;
    }

    const Vec3& j0 = jacobian[0];
    const Vec3& j1 = jacobian[1];
    const Vec3& j2 = jacobian[2];
    Vec3 cross12 = MakeVec(j1.y * j2.z - j1.z * j2.y, j1.z * j2.x - j1.x * j2.z, j1.x * j2.y - j1.y * j2.x);
    Vec3 detA = Hadamard(cross12, j0);
    float det = (detA.y + detA.x) + detA.z;
    Vec3 detB = Hadamard(cross12, rhs);
    Vec3 detY = Hadamard(MakeVec(j1.y * rhs.z - j1.z * rhs.y, j1.z * rhs.x - j1.x * rhs.z, j1.x * rhs.y - j1.y * rhs.x), j0);
    Vec3 detZ = Hadamard(MakeVec(j2.z * rhs.y - j2.y * rhs.z, j2.x * rhs.z - j2.z * rhs.x, j2.y * rhs.x - j2.x * rhs.y), j0);
    Vec3 solution = MakeVec((detB.y + detB.x) + detB.z, (detZ.y + detZ.x) + detZ.z, (detY.y + detY.x) + detY.z);
    float inverse = 0x1.f4p-117f < fabsf(det) ? 1.0f / det : 0.0f;
    Vec3 corrected = local - solution * inverse;
    return WeldRotate(q, corrected);
}

static inline bool QuatFinite(const Quat& q) {
    return std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z) && std::isfinite(q.w);
}

// PhysicsCoreIslandSolve (PhysicsCore.cpp 4921) for one island: bodies, touching contacts and joints in the order the island found them. M2 bodies never sleep, so the sleep pass is left out.
static void IslandSolve(PhysicsInstance* instance, const StepContext& ctx, const uint16_t* islandBodies, size_t bodyCount, const int32_t* islandContacts, size_t contactCount, const uint32_t* islandJoints, size_t jointCount) {
    const PhysicsDef* def = instance->m_def;
    std::vector<SimBody>& bodies = instance->m_bodies;
    float dt = ctx.m_dt;
    const Vec3 gravity = MakeVec(0.0f, 0.0f, GRAVITY);

    for (size_t k = 0; k < bodyCount; k++) {
        uint16_t i = islandBodies[k];
        const PhysBody& source = def->m_bodies[i];
        SimBody& body = bodies[i];
        instance->m_saved[i] = body;
        ContactBodyState& state = instance->m_states[i];
        state.m_type = source.m_type;
        state.m_mass = body.m_mass;
        state.m_v = body.m_v;
        state.m_w = body.m_w;
        state.m_marked = false;

        if (source.m_type == BODY_STATIC) {
            body.m_v = MakeVec(0.0f, 0.0f, 0.0f);
            body.m_w = MakeVec(0.0f, 0.0f, 0.0f);
        } else if (source.m_type == BODY_DYNAMIC) {
            float gravityMass = source.m_gravityScale * body.m_mass;
            float step = body.m_invMass * dt;
            Vec3 linear = MakeVec((gravityMass * gravity.x + 0.0f) * step + body.m_v.x, (gravityMass * gravity.y + 0.0f) * step + body.m_v.y, (gravityMass * gravity.z + 0.0f) * step + body.m_v.z);
            Vec3 angular = body.m_w;

            // Retail turns gyroscopic torque on for every M2 body.
            angular = SolveGyroscopic(body.m_q, body.m_inertia, angular, dt);
            float angularDamp = 1.0f - source.m_angularDamping * dt;
            float linearDamp = 1.0f - source.m_linearDamping * dt;
            angularDamp = angularDamp < 1.0f ? angularDamp : 1.0f;
            linearDamp = linearDamp < 1.0f ? linearDamp : 1.0f;
            angularDamp = 0.0f > angularDamp ? 0.0f : angularDamp;
            linearDamp = 0.0f > linearDamp ? 0.0f : linearDamp;
            body.m_v = linear * linearDamp;
            body.m_w = angular * angularDamp;
        }
    }

    for (size_t k = 0; k < jointCount; k++) {
        JointPrepare(instance, islandJoints[k], ctx);
    }

    size_t first = instance->m_solvers.size();

    for (size_t k = 0; k < contactCount; k++) {
        ContactPair& pair = instance->m_contacts[islandContacts[k]].m_pair;

        if (pair.m_manifoldClass != 1 || !pair.m_manifold.m_pointCount) {
            continue;
        }

        instance->m_solvers.emplace_back();
        ContactSolver& solver = instance->m_solvers.back();
        memset(static_cast<void*>(&solver), 0, sizeof(ContactSolver));
        ContactPrepare(solver, pair, instance->m_shapes[pair.m_shapeA], instance->m_shapes[pair.m_shapeB], bodies[pair.m_bodyA], bodies[pair.m_bodyB], instance->m_states[pair.m_bodyA], instance->m_states[pair.m_bodyB], ctx);
    }

    ContactSolver* solvers = instance->m_solvers.data() + first;
    size_t solverCount = instance->m_solvers.size() - first;

    for (uint32_t iteration = 0; iteration < VELOCITY_ITERATIONS; iteration++) {
        for (size_t k = 0; k < jointCount; k++) {
            JointSolveVelocity(instance, islandJoints[k], ctx);
        }

        for (size_t k = 0; k < solverCount; k++) {
            ContactSolveVelocity(solvers[k], bodies[solvers[k].m_bodyA], bodies[solvers[k].m_bodyB]);
        }
    }

    for (size_t k = 0; k < solverCount; k++) {
        ContactStore(solvers[k]);
    }

    for (size_t k = 0; k < bodyCount; k++) {
        uint16_t i = islandBodies[k];

        if (def->m_bodies[i].m_type == BODY_STATIC) {
            continue;
        }

        SimBody& body = bodies[i];
        Vec3 linear = body.m_v;
        Vec3 angular = body.m_w;

        if (!Finite(linear) || !Finite(angular)) {
            linear = MakeVec(0.0f, 0.0f, 0.0f);
            angular = MakeVec(0.0f, 0.0f, 0.0f);
        }

        float scale = 1.0f;
        Vec3 moved = linear * dt;
        float translation = moved.x * moved.x + moved.y * moved.y + moved.z * moved.z;

        if (16.0f < translation) {
            scale = 4.0f / sqrtf(translation);
        }

        Vec3 turned = angular * dt;
        float rotation = turned.x * turned.x + turned.y * turned.y + turned.z * turned.z;

        if (0x1.3bd3cep-1f < rotation) {
            float limit = 0x1.921fb6p-1f / sqrtf(rotation);
            scale = scale < limit ? scale : limit;
        }

        Vec3 scaledAngular = angular * scale;
        Vec3 scaledLinear = linear * scale;
        body.m_x = scaledLinear * dt + body.m_x;
        Quat q = body.m_q;
        Quat derivative = CoreQuatDerivative(q, scaledAngular);
        float half = 0.5f * dt;
        Quat integrated = MakeQuat(derivative.x * half + q.x, derivative.y * half + q.y, derivative.z * half + q.z, derivative.w * half + q.w);
        float length = (integrated.z * integrated.z + integrated.w * integrated.w) + (integrated.x * integrated.x + integrated.y * integrated.y);

        if (length > 0x1.f4p-117f) {
            body.m_q = QuatScale(integrated, 1.0f / sqrtf(length));
        }

        body.m_v = scaledLinear;
        body.m_w = scaledAngular;
    }

    for (uint32_t iteration = 0; iteration < def->m_positionIterations; iteration++) {
        for (size_t k = 0; k < jointCount; k++) {
            JointSolvePosition(instance, islandJoints[k], ctx);
        }

        ContactSolvePosition(solvers, solverCount, bodies, 0.2f);
    }

    for (size_t k = 0; k < bodyCount; k++) {
        uint16_t i = islandBodies[k];
        const PhysBody& source = def->m_bodies[i];

        if (source.m_type == BODY_STATIC) {
            continue;
        }

        SimBody& body = bodies[i];
        const SimBody& saved = instance->m_saved[i];

        if (Finite(body.m_x) && QuatFinite(body.m_q)) {
            body.m_origin = body.m_x - WeldRotate(body.m_q, body.m_com);
        } else {
            body.m_x = saved.m_x;
            body.m_q = saved.m_q;
        }

        if (!Finite(body.m_v) || !Finite(body.m_w)) {
            body.m_v = saved.m_v;
            body.m_w = saved.m_w;
        }

        // PhysicsCoreBodySynchronize (PhysicsCore.cpp 5253): the shape bounds sweep from the pose at the start of the solve to the new one.
        Vec3 startColumns[3];
        Vec3 endColumns[3];
        CoreRotationColumns(saved.m_q, startColumns);
        CoreRotationColumns(body.m_q, endColumns);
        Vec3 startOrigin = saved.m_x - WeldRotate(saved.m_q, body.m_com);

        for (uint32_t n = 0; n < source.m_shapeCount; n++) {
            CoreShapeSweptAabb(instance, CoreBodyShape(source, n), startColumns, startOrigin, endColumns, body.m_origin);
        }
    }
}

// PhysicsCoreIslandFinalizeBodies (PhysicsCore.cpp 4736): moved proxies are queued and the bodies rejoin the awake list in island order.
static void FinalizeBodies(PhysicsInstance* instance, size_t begin, size_t end) {
    const PhysicsDef* def = instance->m_def;

    for (size_t k = begin; k < end; k++) {
        uint16_t index = instance->m_islandBodies[k];

        if (def->m_bodies[index].m_type == BODY_STATIC) {
            continue;
        }

        CoreMoveBodyProxies(instance, index);
        instance->m_awakeIndex[index] = static_cast<int32_t>(instance->m_bodyIds.size());
        instance->m_bodyIds.push_back(index);
    }
}

// Adds a body the island reached, and walks it later unless it is static.
static inline void IslandAddBody(PhysicsInstance* instance, uint16_t index, uint32_t stamp) {
    if (instance->m_bodyIsland[index] == stamp) {
        return;
    }

    if (instance->m_def->m_bodies[index].m_type != BODY_STATIC) {
        instance->m_stack.push_back(index);
    }

    instance->m_islandBodies.push_back(index);
    instance->m_bodyIsland[index] = stamp;
}

// PhysicsCoreWorld::Solve (PhysicsCore.cpp 4104): islands grow depth first from the awake list through touching contacts and joints, each is solved, then the islands are finalized newest first and the broadphase looks for new pairs.
static void CoreSolve(PhysicsInstance* instance, const StepContext& ctx) {
    const PhysicsDef* def = instance->m_def;
    uint32_t islandId = instance->m_islandCounter;

    if (islandId >= 0x7FFFFFFF) {
        std::fill(instance->m_bodyIsland.begin(), instance->m_bodyIsland.end(), 0u);
        std::fill(instance->m_jointIsland.begin(), instance->m_jointIsland.end(), 0u);

        for (CoreContact& contact : instance->m_contacts) {
            contact.m_islandStamp = 0;
        }

        instance->m_islandCounter = 0;
        islandId = 0;
    }

    instance->m_solvers.clear();
    instance->m_islandBodies.clear();
    instance->m_islandStarts.clear();
    std::vector<int32_t>& stack = instance->m_stack;
    size_t seedCount = instance->m_bodyIds.size();

    for (size_t seed = 0; seed < seedCount; seed++) {
        int32_t seedId = instance->m_bodyIds[seed];

        if (seedId == -1 || instance->m_bodyIsland[seedId] > islandId || !instance->m_enabled[seedId]) {
            continue;
        }

        size_t begin = instance->m_islandBodies.size();
        instance->m_islandStarts.push_back(static_cast<uint32_t>(begin));
        instance->m_islandContacts.clear();
        instance->m_islandJoints.clear();
        stack.clear();
        stack.push_back(seedId);
        instance->m_islandBodies.push_back(static_cast<uint16_t>(seedId));
        uint32_t stamp = ++instance->m_islandCounter;
        instance->m_bodyIsland[seedId] = stamp;

        do {
            uint16_t bodyId = static_cast<uint16_t>(stack.back());
            stack.pop_back();
            instance->m_awakeIndex[bodyId] = -1;
            const PhysBody& source = def->m_bodies[bodyId];

            for (uint32_t n = 0; n < source.m_shapeCount; n++) {
                for (int32_t key = instance->m_coreShapes[CoreBodyShape(source, n)].m_headContactKey; key != -1;) {
                    int32_t edge = key & 1;
                    int32_t contactId = key >> 1;
                    CoreContact& contact = instance->m_contacts[contactId];
                    key = contact.m_nextKey[edge];

                    if (contact.m_islandStamp == stamp) {
                        continue;
                    }

                    if (contact.m_mapIndex == -1) {
                        contact.m_mapIndex = static_cast<int32_t>(instance->m_contactIds.size());
                        instance->m_contactIds.push_back(contactId);
                    }

                    if (!contact.m_touching) {
                        continue;
                    }

                    instance->m_islandContacts.push_back(contactId);
                    contact.m_islandStamp = stamp;
                    IslandAddBody(instance, def->m_shapeBody[contact.m_shape[edge ^ 1]], stamp);
                }
            }

            for (int32_t key : def->m_bodyJoints[bodyId]) {
                uint32_t jointId = static_cast<uint32_t>(key >> 1);

                if (instance->m_jointIsland[jointId] == stamp) {
                    continue;
                }

                const PhysJoint& joint = instance->m_joints[jointId];
                uint16_t otherId = (key & 1) ? joint.m_bodyA : joint.m_bodyB;

                if (!instance->m_enabled[otherId] || (source.m_type == BODY_KINEMATIC && def->m_bodies[otherId].m_type == BODY_KINEMATIC)) {
                    continue;
                }

                instance->m_islandJoints.push_back(jointId);
                instance->m_jointIsland[jointId] = stamp;
                IslandAddBody(instance, otherId, stamp);
            }
        } while (!stack.empty());

        IslandSolve(instance, ctx, instance->m_islandBodies.data() + begin, instance->m_islandBodies.size() - begin, instance->m_islandContacts.data(), instance->m_islandContacts.size(), instance->m_islandJoints.data(), instance->m_islandJoints.size());
    }

    instance->m_bodyIds.clear();

    for (size_t k = instance->m_islandStarts.size(); k-- > 0;) {
        size_t end = k + 1 < instance->m_islandStarts.size() ? instance->m_islandStarts[k + 1] : instance->m_islandBodies.size();
        FinalizeBodies(instance, instance->m_islandStarts[k], end);
    }

    CoreUpdatePairs(instance);
}

// PhysicsCoreWorld::SolveJointList (PhysicsCore.cpp 3897): one island of every enabled body, every joint and every touching contact in pool order.
static void CoreSolveJointList(PhysicsInstance* instance, const StepContext& ctx) {
    const PhysicsDef* def = instance->m_def;
    instance->m_solvers.clear();
    instance->m_islandBodies.clear();
    instance->m_islandContacts.clear();
    instance->m_islandJoints.clear();
    instance->m_bodyIds.clear();

    for (size_t i = 0; i < def->m_bodies.size(); i++) {
        if (instance->m_enabled[i]) {
            instance->m_awakeIndex[i] = -1;
            instance->m_islandBodies.push_back(static_cast<uint16_t>(i));
        }
    }

    for (size_t i = 0; i < instance->m_joints.size(); i++) {
        instance->m_islandJoints.push_back(static_cast<uint32_t>(i));
    }

    for (int32_t i = 0; i < instance->m_contactUsed; i++) {
        const CoreContact& contact = instance->m_contacts[i];

        if (contact.m_next == i && contact.m_touching) {
            instance->m_islandContacts.push_back(i);
        }
    }

    IslandSolve(instance, ctx, instance->m_islandBodies.data(), instance->m_islandBodies.size(), instance->m_islandContacts.data(), instance->m_islandContacts.size(), instance->m_islandJoints.data(), instance->m_islandJoints.size());
    FinalizeBodies(instance, 0, instance->m_islandBodies.size());
    CoreUpdatePairs(instance);
}

// PhysicsCoreWorld::Step (PhysicsCore.cpp 3468) and StepJointList (3768). PhysicsRagdollStep only steps a joint list world while every listed body is enabled.
static void WorldStep(PhysicsInstance* instance, float dt) {
    const PhysicsDef* def = instance->m_def;

    if (def->m_jointList) {
        for (uint16_t index : def->m_order) {
            if (!instance->m_enabled[index]) {
                return;
            }
        }
    }

    StepContext ctx;
    ctx.m_dt = dt;
    ctx.m_invDt = 1.17549435e-35f < fabsf(dt) ? 1.0f / dt : 0.0f;
    ctx.m_ratio = instance->m_prevInvDt * dt;
    ctx.m_warmStart = true;

    if (!def->m_jointList) {
        ctx.m_ratio = ctx.m_ratio < 2.0f ? ctx.m_ratio : 2.0f;
    }

    if (instance->m_pairsDirty) {
        CoreUpdatePairs(instance);
        instance->m_pairsDirty = false;
    }

    if (def->m_jointList) {
        CoreCollideJointList(instance);
    } else {
        CoreCollide(instance);
    }

    if (0.0f < dt) {
        if (def->m_jointList) {
            CoreSolveJointList(instance, ctx);
        } else {
            CoreSolve(instance, ctx);
        }

        instance->m_prevInvDt = ctx.m_invDt;
    }

    TreeRebalance(instance->m_trees[0], 10);
    TreeRebalance(instance->m_trees[2], 4);
    TreeRebalance(instance->m_trees[1], 4);
    TreeRebalance(instance->m_trees[3], 4);
}

// PhysicsCoreTransformRow, lane k of the result is the dot of v with row k.
static inline Vec3 CoreTransformRow(const Vec3& v, const Vec3& m0, const Vec3& m1, const Vec3& m2) {
    return MakeVec((v.y * m1.x + v.x * m0.x) + v.z * m2.x, (v.y * m1.y + v.x * m0.y) + v.z * m2.y, (v.y * m1.z + v.x * m0.z) + v.z * m2.z);
}

// PhysicsRagdollUpdateKinematic (Physics.cpp 1445), the writeback of a mirrored model: the bodies are taken through the raw model rows and the y axis flipped, which hands the mirror back to the bones.
static void StoreMirroredOverrides(PhysicsInstance* instance, const C44Matrix& modelWorld) {
    const PhysicsDef* def = instance->m_def;
    float invScale = 0x1.f4p-117f < fabsf(instance->m_scale) ? 1.0f / instance->m_scale : 0.0f;
    Vec3 column0 = MakeVec(1.0f, 0.0f, 0.0f);
    Vec3 column1 = MakeVec(0.0f, 1.0f, 0.0f);
    Vec3 column2 = MakeVec(0.0f, 0.0f, 1.0f);
    float length0 = RowLength(RowA(modelWorld));
    float length1 = RowLength(RowB(modelWorld));
    float length2 = RowLength(RowC(modelWorld));

    if (length0 > 1.1754944e-35f && length1 > 1.1754944e-35f && length2 > 1.1754944e-35f) {
        Vec3 row0 = RowA(modelWorld) * (1.0f / length0);
        Vec3 row1 = RowB(modelWorld) * (1.0f / length1);
        Vec3 row2 = RowC(modelWorld) * (1.0f / length2);
        column0 = MakeVec(row0.x, row1.x, row2.x);
        column1 = MakeVec(row0.y, row1.y, row2.y);
        column2 = MakeVec(row0.z, row1.z, row2.z);
    }

    for (uint16_t index : def->m_order) {
        const PhysBody& source = def->m_bodies[index];

        if (source.m_bone == NO_BONE || source.m_type != BODY_DYNAMIC) {
            continue;
        }

        SimBody& body = instance->m_bodies[index];
        Vec3 axis0 = CoreTransformRow(WeldRotate(body.m_q, MakeVec(1.0f, 0.0f, 0.0f)), column0, column1, column2);
        Vec3 axis1 = CoreTransformRow(WeldRotate(body.m_q, MakeVec(0.0f, 1.0f, 0.0f)) * -1.0f, column0, column1, column2);
        Vec3 axis2 = CoreTransformRow(WeldRotate(body.m_q, MakeVec(0.0f, 0.0f, 1.0f)), column0, column1, column2);
        Vec3 position = CoreTransformRow(body.m_origin - instance->m_origin, column0, column1, column2) * invScale;
        body.m_override = C44Matrix(axis0.x, axis0.y, axis0.z, 0.0f, axis1.x, axis1.y, axis1.z, 0.0f, axis2.x, axis2.y, axis2.z, 0.0f, position.x, position.y, position.z, 1.0f);
        body.m_hasOverride = true;
    }
}

// PhysicsWorldUpdateRagdolls (Physics.cpp 1127): each drawn dynamic body overrides its bone in model space.
static void StoreOverrides(PhysicsInstance* instance) {
    const PhysicsDef* def = instance->m_def;
    Quat inverse = Conj(instance->m_rotation);
    float invScale = 1.17549435e-35f < fabsf(instance->m_scale) ? 1.0f / instance->m_scale : 0.0f;

    for (uint16_t index : def->m_order) {
        const PhysBody& source = def->m_bodies[index];

        if (source.m_bone == NO_BONE || source.m_type != BODY_DYNAMIC) {
            continue;
        }

        SimBody& body = instance->m_bodies[index];
        Vec3 position = WeldRotate(inverse, body.m_origin - instance->m_origin) * invScale;
        Quat local = WeldQuatMul(inverse, body.m_q);
        Vec3 columns[3];
        CoreRotationColumns(local, columns);
        body.m_override = C44Matrix(columns[0].x, columns[0].y, columns[0].z, 0.0f, columns[1].x, columns[1].y, columns[1].z, 0.0f, columns[2].x, columns[2].y, columns[2].z, 0.0f, position.x, position.y, position.z, 1.0f);
        body.m_hasOverride = true;
    }
}

// CM2Model::SetBoneOverride (M2ModelVirtuals.cpp 1451): the bone matrix is the override after moving the pivot to the origin.
static void WriteBack(PhysicsInstance* instance, const PhysicsFrame& frame) {
    const PhysicsDef* def = instance->m_def;

    for (size_t i = 0; i < def->m_bodies.size(); i++) {
        const PhysBody& source = def->m_bodies[i];
        SimBody& body = instance->m_bodies[i];

        if (!source.m_writes || !body.m_hasOverride || source.m_bone >= frame.m_boneCount) {
            continue;
        }

        const C44Matrix& o = body.m_override;
        Vec3 a = RowA(o);
        Vec3 b = RowB(o);
        Vec3 c = RowC(o);
        Vec3 d = RowD(o) - (a * source.m_pivot.x + b * source.m_pivot.y + c * source.m_pivot.z);
        C44Matrix local(a.x, a.y, a.z, 0.0f, b.x, b.y, b.z, 0.0f, c.x, c.y, c.z, 0.0f, d.x, d.y, d.z, 1.0f);
        C44Matrix view = local * *frame.m_modelView;

        if (source.m_hasDescendants) {
            body.m_delta = AffineInverseScaled(frame.m_boneMatrices[source.m_bone]) * view;
        }

        frame.m_boneMatrices[source.m_bone] = view;
    }

    for (uint32_t entry : def->m_descendants) {
        uint32_t bone = entry >> 16;
        const SimBody& owner = instance->m_bodies[entry & 0xFFFF];

        if (bone < frame.m_boneCount && owner.m_hasOverride) {
            frame.m_boneMatrices[bone] = frame.m_boneMatrices[bone] * owner.m_delta;
        }
    }
}

// PhysicsWorldStep (Physics.cpp 832) for one model: a step of at most a thirtieth of a second and the drive gains for it. A frozen model keeps its last overrides while its unlisted bodies, if any, go on simulating.
void StepPhysics(PhysicsInstance* instance, const PhysicsFrame& frame) {
    if (!instance || !frame.m_boneMatrices || !frame.m_modelView || !frame.m_view || !frame.m_viewInv) {
        return;
    }

    C44Matrix modelWorld = *frame.m_modelView * *frame.m_viewInv;

    if (!instance->m_created) {
        CreateBodies(instance, modelWorld, frame.m_mirrored);
        instance->m_lastTime = frame.m_time;
        return;
    }

    float elapsed = static_cast<float>(frame.m_time - instance->m_lastTime) * 0.001f;
    instance->m_lastTime = frame.m_time;

    if (elapsed > 0.0f) {
        float dt = fminf(elapsed, 1.0f / 30.0f);
        float rate = fminf(1.0f / dt, MAX_DRIVE_RATE);
        float a = 0.25f * rate;
        float b = 0.5f * rate;
        float c = 0.125f * rate * 3.1415927f;
        float d = a * 3.1415927f;
        DriveGains gains = { { a, a * a, b, b * b, b - a, c, c * c, d, d * d, d - c } };
        RagdollUpdate(instance, frame, modelWorld, dt, gains);
        WorldStep(instance, dt);

        if (!instance->m_frozen) {
            if (frame.m_mirrored) {
                StoreMirroredOverrides(instance, modelWorld);
            } else {
                StoreOverrides(instance);
            }
        }
    }

    WriteBack(instance, frame);
}

}
