#include "HoT/Models/PhysicsBones.h"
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
static const uint32_t MAX_PAIRS = 1024;
static const uint16_t NO_BONE = 0xFFFF;

static const float STEP = 1.0f / 120.0f;
static const uint32_t MAX_STEPS = 8;
static const uint32_t ITERATIONS = 2;
static const uint32_t RESET_MS = 250;
static const float GRAVITY = -10.0f;
static const float FREEZE_DISTANCE_SQ = 133.0f * 133.0f;
static const float MAX_LINEAR_SPEED = 200.0f;
static const float MAX_ANGULAR_SPEED = 60.0f;
static const float PI = 3.14159265f;
static const float DEG_TO_RAD = PI / 180.0f;
static const float EPSILON = 1.0e-7f;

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

static inline Vec3 ClampLength(const Vec3& a, float limit) {
    float length = Length(a);
    return length > limit ? a * (limit / length) : a;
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

// Rotation vector (axis times angle) of q, taking the short way round.
static Vec3 RotationVector(const Quat& q) {
    Quat r = q.w < 0.0f ? MakeQuat(-q.x, -q.y, -q.z, -q.w) : q;
    Vec3 v = MakeVec(r.x, r.y, r.z);
    float s = Length(v);

    if (s < EPSILON) {
        return v * 2.0f;
    }

    return v * (2.0f * atan2f(s, r.w) / s);
}

static Quat QuatFromRotationVector(const Vec3& v) {
    float angle = Length(v);

    if (angle < EPSILON) {
        return Normalize(MakeQuat(v.x * 0.5f, v.y * 0.5f, v.z * 0.5f, 1.0f));
    }

    float s = sinf(angle * 0.5f) / angle;
    return MakeQuat(v.x * s, v.y * s, v.z * s, cosf(angle * 0.5f));
}

static inline Quat Nlerp(const Quat& a, const Quat& b, float t) {
    float dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    float sign = dot < 0.0f ? -1.0f : 1.0f;
    return Normalize(MakeQuat(a.x + (b.x * sign - a.x) * t, a.y + (b.y * sign - a.y) * t, a.z + (b.z * sign - a.z) * t, a.w + (b.w * sign - a.w) * t));
}

static inline Vec3 MulMat(const Mat33& m, const Vec3& v) {
    return MakeVec(m.m[0][0] * v.x + m.m[0][1] * v.y + m.m[0][2] * v.z, m.m[1][0] * v.x + m.m[1][1] * v.y + m.m[1][2] * v.z, m.m[2][0] * v.x + m.m[2][1] * v.y + m.m[2][2] * v.z);
}

static Mat33 ZeroMat() {
    Mat33 m;
    memset(&m, 0, sizeof(m));
    return m;
}

// Adds scale * (u u^T), used to build inertia tensors out of principal axes.
static void AddOuter(Mat33& m, const Vec3& u, float scale) {
    float v[3] = { u.x, u.y, u.z };

    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++) {
            m.m[i][j] += v[i] * v[j] * scale;
        }
    }
}

static void AddIdentity(Mat33& m, float scale) {
    m.m[0][0] += scale;
    m.m[1][1] += scale;
    m.m[2][2] += scale;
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

static float ClampFloat(float value, float low, float high) {
    return value < low ? low : (value > high ? high : value);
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
    Vec3 m_p0;
    Vec3 m_p1;
    float m_radius = 0.0f;
    Vec3 m_axes[3];
    Vec3 m_extents;
};

struct PhysBody {
    uint8_t m_type = BODY_KINEMATIC;
    bool m_root = false;
    bool m_writes = false;
    bool m_hasDescendants = false;
    uint16_t m_bone = NO_BONE;
    int32_t m_group = -1;
    Vec3 m_position;
    Vec3 m_pivot;
    Vec3 m_com;
    float m_invMass = 0.0f;
    Mat33 m_invInertia;
    float m_gravityScale = 1.0f;
    float m_linearDamping = 0.0f;
    float m_angularDamping = 0.0f;
    float m_blend = 0.9f;
    float m_radius = 0.0f;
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
};

class PhysicsDef {
    public:
    std::vector<PhysBody> m_bodies;
    std::vector<PhysShape> m_shapes;
    std::vector<PhysJoint> m_joints;
    std::vector<uint32_t> m_pairs;
    std::vector<uint32_t> m_descendants;
};

struct SimBody {
    Vec3 m_x;
    Vec3 m_xPrev;
    Vec3 m_v;
    Vec3 m_w;
    Quat m_q;
    Quat m_qPrev;
    Vec3 m_origin0;
    Vec3 m_origin1;
    Quat m_rotation0;
    Quat m_rotation1;
    Vec3 m_rowScale;
    float m_mirror;
    Vec3 m_com;
    float m_invMass;
    Mat33 m_invInertia;
    C44Matrix m_anim;
    C44Matrix m_delta;
};

class PhysicsInstance {
    public:
    const PhysicsDef* m_def = nullptr;
    std::vector<SimBody> m_bodies;
    uint32_t m_lastTime = 0;
    float m_accumulator = 0.0f;
    float m_scale = 0.0f;
    bool m_reset = true;
    bool m_valid = false;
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

// Mass, center and inertia about the center of one shape, with the shape built in body space.
static void ShapeMass(const PhysShape& shape, float density, float& mass, Vec3& center, Mat33& inertia) {
    inertia = ZeroMat();
    mass = 0.0f;
    center = MakeVec(0.0f, 0.0f, 0.0f);

    if (shape.m_kind == SHAPE_CAPSULE) {
        float r = shape.m_radius;
        Vec3 axis = shape.m_p1 - shape.m_p0;
        float length = Length(axis);
        float cylinder = density * PI * r * r * length;
        float sphere = density * (4.0f / 3.0f) * PI * r * r * r;
        mass = cylinder + sphere;
        center = (shape.m_p0 + shape.m_p1) * 0.5f;
        float along = cylinder * r * r * 0.5f + sphere * 0.4f * r * r;
        float across = cylinder * (length * length / 12.0f + r * r * 0.25f) + sphere * (0.4f * r * r + length * length * 0.25f + 0.375f * length * r);
        AddIdentity(inertia, across);

        if (length > EPSILON) {
            AddOuter(inertia, axis * (1.0f / length), along - across);
        }
    } else if (shape.m_kind == SHAPE_BOX) {
        float x = shape.m_extents.x;
        float y = shape.m_extents.y;
        float z = shape.m_extents.z;
        mass = density * 8.0f * x * y * z;
        center = shape.m_p0;
        AddOuter(inertia, shape.m_axes[0], mass * (y * y + z * z) / 3.0f);
        AddOuter(inertia, shape.m_axes[1], mass * (x * x + z * z) / 3.0f);
        AddOuter(inertia, shape.m_axes[2], mass * (x * x + y * y) / 3.0f);
    }

    if (!(mass > 0.0f) || !std::isfinite(mass)) {
        mass = 0.0f;
        inertia = ZeroMat();
    }
}

static bool ReadShape(const PhysFile& file, uint32_t index, PhysShape& shape, float& density, float& polytopeVolume, Vec3& polytopeCenter) {
    const uint8_t* record = file.m_shapes.Record(index);
    uint16_t type = ReadU16(record, 0);
    uint16_t source = ReadU16(record, 2);
    density = ReadFloat(record, 16, 0.0f);
    polytopeVolume = 0.0f;
    shape = PhysShape();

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
            shape.m_radius = fabsf(ReadFloat(capsule, 24, 0.0f));

            // Old exporters dropped pi from the capsule end caps, retail rescales the density to match.
            if (file.m_version <= 4) {
                float r = shape.m_radius;
                float cylinder = Length(shape.m_p1 - shape.m_p0) * PI * r * r;
                float sphere = r * r * r;
                float denominator = sphere * (4.0f / 3.0f) * PI + cylinder;

                if (denominator > EPSILON) {
                    density = (sphere * (4.0f / 3.0f) + cylinder) * density / denominator;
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
            shape.m_p0 = ReadVec(sphere, 0);
            shape.m_p1 = shape.m_p0;
            shape.m_radius = fabsf(ReadFloat(sphere, 12, 0.0f));
            return true;
        }
        case 3: {
            if (source >= file.m_polytopes.size()) {
                return false;
            }

            // Polytopes only add mass here, they do not collide.
            shape.m_kind = SHAPE_NONE;
            polytopeVolume = fabsf(file.m_polytopes[source].m_volume);
            polytopeCenter = file.m_polytopes[source].m_center;
            return true;
        }
        default:
            return false;
    }
}

static void BuildBody(const PhysFile& file, const RawBody& raw, const M2Data* data, PhysicsDef& def, PhysBody& body) {
    uint32_t boneCount = data->m_bones.m_count;
    body.m_bone = raw.m_bone < boneCount ? raw.m_bone : NO_BONE;
    body.m_position = raw.m_position;
    body.m_pivot = body.m_bone != NO_BONE ? MakeVec(data->m_bones[body.m_bone].m_pivot.x, data->m_bones[body.m_bone].m_pivot.y, data->m_bones[body.m_bone].m_pivot.z) : raw.m_position;
    body.m_gravityScale = raw.m_gravityScale;
    body.m_linearDamping = raw.m_linearDamping > 0.0f ? raw.m_linearDamping : 0.0f;
    body.m_angularDamping = raw.m_angularDamping > 0.0f ? raw.m_angularDamping : 0.0f;
    body.m_blend = ClampFloat(raw.m_blend, 0.0f, 1.0f);
    body.m_type = raw.m_type == 0 ? BODY_KINEMATIC : (raw.m_type == 1 ? BODY_DYNAMIC : BODY_STATIC);
    body.m_shapeFirst = static_cast<uint32_t>(def.m_shapes.size());

    uint64_t first = raw.m_shapeIndex;
    uint64_t count = raw.m_shapeCount;

    if (first + count > file.m_shapes.m_count) {
        count = 0;
    }

    float totalMass = 0.0f;
    Vec3 weighted = MakeVec(0.0f, 0.0f, 0.0f);
    std::vector<float> masses;
    std::vector<Vec3> centers;
    std::vector<Mat33> inertias;

    for (uint64_t i = 0; i < count; i++) {
        PhysShape shape;
        float density = 0.0f;
        float volume = 0.0f;
        Vec3 polytopeCenter = MakeVec(0.0f, 0.0f, 0.0f);

        if (!ReadShape(file, static_cast<uint32_t>(first + i), shape, density, volume, polytopeCenter)) {
            continue;
        }

        float mass = 0.0f;
        Vec3 center;
        Mat33 inertia;

        if (shape.m_kind == SHAPE_NONE) {
            mass = density * volume;
            center = polytopeCenter;
            inertia = ZeroMat();

            if (mass > 0.0f && std::isfinite(mass)) {
                float r = cbrtf(volume * 3.0f / (4.0f * PI));
                AddIdentity(inertia, 0.4f * mass * r * r);
            } else {
                mass = 0.0f;
            }
        } else {
            ShapeMass(shape, density, mass, center, inertia);
        }

        totalMass += mass;
        weighted = weighted + center * mass;
        masses.push_back(mass);
        centers.push_back(center);
        inertias.push_back(inertia);

        if (shape.m_kind != SHAPE_NONE) {
            def.m_shapes.push_back(shape);
        }
    }

    body.m_shapeCount = static_cast<uint32_t>(def.m_shapes.size()) - body.m_shapeFirst;
    body.m_com = totalMass > 0.0f ? weighted * (1.0f / totalMass) : MakeVec(0.0f, 0.0f, 0.0f);
    body.m_invInertia = ZeroMat();

    for (uint32_t i = body.m_shapeFirst; i < def.m_shapes.size(); i++) {
        const PhysShape& shape = def.m_shapes[i];
        float reach = shape.m_radius + (Length(shape.m_p0 - body.m_com) > Length(shape.m_p1 - body.m_com) ? Length(shape.m_p0 - body.m_com) : Length(shape.m_p1 - body.m_com));
        body.m_radius = reach > body.m_radius ? reach : body.m_radius;
    }

    // Retail turns a dynamic body with nothing to simulate into a kinematic one.
    if (body.m_type == BODY_DYNAMIC && (!body.m_shapeCount || !(totalMass > 0.0f))) {
        body.m_type = BODY_KINEMATIC;
    }

    if (body.m_type != BODY_DYNAMIC) {
        return;
    }

    Mat33 inertia = ZeroMat();

    for (size_t i = 0; i < masses.size(); i++) {
        Vec3 d = centers[i] - body.m_com;

        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) {
                inertia.m[r][c] += inertias[i].m[r][c];
            }
        }

        AddIdentity(inertia, masses[i] * Dot(d, d));
        AddOuter(inertia, d, -masses[i]);
    }

    float inertiaScale = raw.m_inertiaScale > 0.0f ? raw.m_inertiaScale : 1.0f;

    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) {
            inertia.m[r][c] *= inertiaScale;
        }
    }

    body.m_invMass = 1.0f / totalMass;

    if (!InvertMat(inertia, body.m_invInertia)) {
        float r = body.m_radius > EPSILON ? body.m_radius : 0.1f;
        body.m_invInertia = ZeroMat();
        AddIdentity(body.m_invInertia, 1.0f / (0.4f * totalMass * r * r));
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
            joint.m_length = fabsf(ReadFloat(data, 24, 0.0f));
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
            joint.m_lower = ClampFloat(ReadFloat(data, 96, 0.0f) * DEG_TO_RAD, -PI, PI);
            joint.m_upper = ClampFloat(ReadFloat(data, 100, 0.0f) * DEG_TO_RAD, -PI, PI);
            joint.m_cone = ClampFloat(ReadFloat(data, 104, 0.0f) * DEG_TO_RAD, 10.0f * DEG_TO_RAD, 170.0f * DEG_TO_RAD);
            joint.m_mode = data[112];
            joint.m_limit = joint.m_upper > joint.m_lower;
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
            joint.m_lower = ClampFloat(ReadFloat(data, 96, 0.0f) * DEG_TO_RAD, -2.0f * PI, 2.0f * PI);
            joint.m_upper = ClampFloat(ReadFloat(data, 100, 0.0f) * DEG_TO_RAD, joint.m_lower, 2.0f * PI);
            joint.m_mode = data[108];
            joint.m_limit = joint.m_upper > joint.m_lower;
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
            joint.m_mode = data[116];
            joint.m_limit = joint.m_upper > joint.m_lower;
            joint.m_hertz = file.m_prismatics.m_stride >= 128 ? ReadFloat(data, 120, 1.0f) : 1.0f;
            joint.m_damping = file.m_prismatics.m_stride >= 128 ? ReadFloat(data, 124, 0.7f) : 0.7f;
            return true;
        }
        default:
            return false;
    }
}

static bool BuildDef(const PhysFile& file, const M2Data* data, PhysicsDef& def) {
    uint32_t bodyCount = file.m_bodies.m_count;
    std::vector<uint16_t> parents(bodyCount, 0);
    def.m_bodies.resize(bodyCount);
    bool anyDynamic = false;

    for (uint32_t i = 0; i < bodyCount; i++) {
        RawBody raw = ReadBody(file.m_bodies, i);
        parents[i] = raw.m_parent;
        BuildBody(file, raw, data, def, def.m_bodies[i]);
        anyDynamic = anyDynamic || def.m_bodies[i].m_type == BODY_DYNAMIC;
    }

    if (!anyDynamic) {
        return false;
    }

    // Kinematic roots carry part of their motion straight to the dynamic bodies that name them as parent.
    uint32_t roots = 0;

    for (uint32_t i = 0; i < bodyCount; i++) {
        if (def.m_bodies[i].m_type == BODY_KINEMATIC && static_cast<int16_t>(parents[i]) < 0) {
            roots++;
        }
    }

    if (!roots) {
        uint32_t root = 0;

        while (root < bodyCount && def.m_bodies[root].m_type != BODY_KINEMATIC) {
            root++;
        }

        for (uint32_t i = 0; i < bodyCount && root < bodyCount; i++) {
            parents[i] = i == root ? 0x8000 : static_cast<uint16_t>(root);
        }
    }

    for (uint32_t i = 0; i < bodyCount; i++) {
        PhysBody& body = def.m_bodies[i];
        body.m_root = body.m_type == BODY_KINEMATIC && static_cast<int16_t>(parents[i]) < 0;
    }

    for (uint32_t i = 0; i < bodyCount; i++) {
        PhysBody& body = def.m_bodies[i];
        uint16_t parent = parents[i];

        if (body.m_type == BODY_DYNAMIC && parent < bodyCount && def.m_bodies[parent].m_root) {
            body.m_group = parent;
        }
    }

    std::vector<uint8_t> jointed(static_cast<size_t>(bodyCount) * bodyCount, 0);

    for (uint32_t i = 0; i < file.m_joints.m_count; i++) {
        PhysJoint joint;

        if (!BuildJoint(file, i, def, joint)) {
            continue;
        }

        jointed[static_cast<size_t>(joint.m_bodyA) * bodyCount + joint.m_bodyB] = 1;
        jointed[static_cast<size_t>(joint.m_bodyB) * bodyCount + joint.m_bodyA] = 1;
        def.m_joints.push_back(joint);
    }

    for (uint32_t i = 0; i < bodyCount && def.m_pairs.size() < MAX_PAIRS; i++) {
        for (uint32_t j = i + 1; j < bodyCount && def.m_pairs.size() < MAX_PAIRS; j++) {
            const PhysBody& a = def.m_bodies[i];
            const PhysBody& b = def.m_bodies[j];

            if (!a.m_shapeCount || !b.m_shapeCount || jointed[static_cast<size_t>(i) * bodyCount + j]) {
                continue;
            }

            if (a.m_type != BODY_DYNAMIC && b.m_type != BODY_DYNAMIC) {
                continue;
            }

            def.m_pairs.push_back((i << 16) | j);
        }
    }

    // The first dynamic body on a bone owns it, and bones below it follow its simulated motion.
    uint32_t boneCount = data->m_bones.m_count;
    std::vector<int32_t> owner(boneCount, -1);

    for (uint32_t i = 0; i < bodyCount; i++) {
        PhysBody& body = def.m_bodies[i];

        if (body.m_type == BODY_DYNAMIC && body.m_bone != NO_BONE && owner[body.m_bone] < 0) {
            owner[body.m_bone] = static_cast<int32_t>(i);
            body.m_writes = true;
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

    PhysicsDef* def = new PhysicsDef();

    if (!BuildDef(file, data, *def)) {
        delete def;
        return nullptr;
    }

    return def;
}

void DestroyPhysicsDef(PhysicsDef* def) {
    delete def;
}

PhysicsInstance* CreatePhysicsInstance(const PhysicsDef* def) {
    if (!def) {
        return nullptr;
    }

    PhysicsInstance* instance = new PhysicsInstance();
    instance->m_def = def;
    instance->m_bodies.resize(def->m_bodies.size());
    memset(static_cast<void*>(instance->m_bodies.data()), 0, instance->m_bodies.size() * sizeof(SimBody));

    for (SimBody& body : instance->m_bodies) {
        body.m_q = Identity();
        body.m_qPrev = Identity();
        body.m_rotation0 = Identity();
        body.m_rotation1 = Identity();
        body.m_mirror = 1.0f;
    }

    return instance;
}

void DestroyPhysicsInstance(PhysicsInstance* instance) {
    delete instance;
}

static inline Vec3 ApplyInvInertia(const SimBody& body, const Vec3& v) {
    if (!body.m_invMass) {
        return MakeVec(0.0f, 0.0f, 0.0f);
    }

    return Rotate(body.m_q, MulMat(body.m_invInertia, Rotate(Conj(body.m_q), v)));
}

static inline void ApplyRotation(SimBody& body, const Vec3& angle) {
    Quat spin = Mul(MakeQuat(angle.x, angle.y, angle.z, 0.0f), body.m_q);
    body.m_q = Normalize(MakeQuat(body.m_q.x + spin.x * 0.5f, body.m_q.y + spin.y * 0.5f, body.m_q.z + spin.z * 0.5f, body.m_q.w + spin.w * 0.5f));
}

static inline float PointWeight(const SimBody& body, const Vec3& arm, const Vec3& n) {
    if (!body.m_invMass) {
        return 0.0f;
    }

    Vec3 rn = Cross(arm, n);
    return body.m_invMass + Dot(rn, ApplyInvInertia(body, rn));
}

static inline float AngularWeight(const SimBody& body, const Vec3& n) {
    return body.m_invMass ? Dot(n, ApplyInvInertia(body, n)) : 0.0f;
}

// XPBD softness of a spring at hertz, one for a rigid constraint.
static inline float Softness(float hertz) {
    if (!(hertz > 0.0f)) {
        return 1.0f;
    }

    float omegaStep = 2.0f * PI * hertz * STEP;
    return 1.0f + 1.0f / (omegaStep * omegaStep);
}

static inline float DampingFactor(float hertz, float damping) {
    return ClampFloat(2.0f * damping * 2.0f * PI * hertz * STEP, 0.0f, 1.0f);
}

// Moves B along n by the separation error c, with A taking its share of the opposite push.
static void SolvePositional(SimBody& a, SimBody& b, const Vec3& armA, const Vec3& armB, const Vec3& n, float c, float softness) {
    float w = PointWeight(a, armA, n) + PointWeight(b, armB, n);

    if (w <= EPSILON) {
        return;
    }

    Vec3 p = n * (-c / (w * softness));

    if (b.m_invMass) {
        b.m_x = b.m_x + p * b.m_invMass;
        ApplyRotation(b, ApplyInvInertia(b, Cross(armB, p)));
    }

    if (a.m_invMass) {
        a.m_x = a.m_x - p * a.m_invMass;
        ApplyRotation(a, -ApplyInvInertia(a, Cross(armA, p)));
    }
}

static void SolvePoint(SimBody& a, SimBody& b, const Vec3& armA, const Vec3& armB, float softness) {
    Vec3 d = (b.m_x + armB) - (a.m_x + armA);
    float c = Length(d);

    if (c > EPSILON) {
        SolvePositional(a, b, armA, armB, d * (1.0f / c), c, softness);
    }
}

// Removes the rotation error of B relative to A, error given as axis times angle.
static void SolveAngular(SimBody& a, SimBody& b, const Vec3& error, float softness) {
    float angle = Length(error);

    if (angle < EPSILON) {
        return;
    }

    Vec3 n = error * (1.0f / angle);
    float w = AngularWeight(a, n) + AngularWeight(b, n);

    if (w <= EPSILON) {
        return;
    }

    Vec3 p = n * (angle / (w * softness));
    ApplyRotation(a, ApplyInvInertia(a, p));
    ApplyRotation(b, -ApplyInvInertia(b, p));
}

static Vec3 RelativeRotation(const Quat& frameA, const Quat& frameB) {
    return RotationVector(Mul(frameB, Conj(frameA)));
}

// Angle between the two frame Z axes beyond limit, as a correction for B.
static Vec3 SwingError(const Quat& frameA, const Quat& frameB, float limit) {
    Vec3 zA = RowZ(frameA);
    Vec3 zB = RowZ(frameB);
    Vec3 axis = Cross(zA, zB);
    float sine = Length(axis);
    float angle = atan2f(sine, Dot(zA, zB));

    if (angle <= limit || sine < EPSILON) {
        return MakeVec(0.0f, 0.0f, 0.0f);
    }

    return axis * ((angle - limit) / sine);
}

// Twist of B about the frame Z axes measured from A, with the axis it turns about.
static float TwistAngle(const Quat& frameA, const Quat& frameB, Vec3& axis) {
    Vec3 sum = RowZ(frameA) + RowZ(frameB);
    float length = Length(sum);

    if (length < EPSILON) {
        axis = MakeVec(0.0f, 0.0f, 0.0f);
        return 0.0f;
    }

    axis = sum * (1.0f / length);
    Vec3 xA = RowX(frameA);
    Vec3 xB = RowX(frameB);
    xA = xA - axis * Dot(axis, xA);
    xB = xB - axis * Dot(axis, xB);
    return atan2f(Dot(axis, Cross(xA, xB)), Dot(xA, xB));
}

static Vec3 TwistLimitError(const Quat& frameA, const Quat& frameB, float lower, float upper) {
    Vec3 axis;
    float twist = TwistAngle(frameA, frameB, axis);

    // Retail locks a twist range narrower than four degrees.
    if (upper - lower < 4.0f * DEG_TO_RAD) {
        float middle = (upper + lower) * 0.5f;
        lower = middle;
        upper = middle;
    }

    float clamped = ClampFloat(twist, lower, upper);
    return axis * (twist - clamped);
}

static void SolveJoint(PhysicsInstance* instance, const PhysJoint& joint) {
    SimBody& a = instance->m_bodies[joint.m_bodyA];
    SimBody& b = instance->m_bodies[joint.m_bodyB];
    float scale = instance->m_scale;
    Vec3 armA = Rotate(a.m_q, joint.m_anchorA * scale - a.m_com);
    Vec3 armB = Rotate(b.m_q, joint.m_anchorB * scale - b.m_com);

    switch (joint.m_kind) {
        case JOINT_SPHERICAL:
            SolvePoint(a, b, armA, armB, 1.0f);
            break;

        case JOINT_SHOULDER: {
            SolvePoint(a, b, armA, armB, 1.0f);
            SolveAngular(a, b, SwingError(Mul(a.m_q, joint.m_frameA), Mul(b.m_q, joint.m_frameB), joint.m_cone), 1.0f);

            if (joint.m_limit) {
                SolveAngular(a, b, TwistLimitError(Mul(a.m_q, joint.m_frameA), Mul(b.m_q, joint.m_frameB), joint.m_lower, joint.m_upper), 1.0f);
            }

            if (joint.m_mode == 1 && joint.m_hertz > 0.0f) {
                SolveAngular(a, b, RelativeRotation(Mul(a.m_q, joint.m_frameA), Mul(b.m_q, joint.m_frameB)), Softness(joint.m_hertz));
            }

            break;
        }

        case JOINT_WELD:
            SolvePoint(a, b, armA, armB, Softness(joint.m_linearHertz));
            SolveAngular(a, b, RelativeRotation(Mul(a.m_q, joint.m_frameA), Mul(b.m_q, joint.m_frameB)), Softness(joint.m_hertz));
            break;

        case JOINT_REVOLUTE: {
            SolvePoint(a, b, armA, armB, 1.0f);
            SolveAngular(a, b, SwingError(Mul(a.m_q, joint.m_frameA), Mul(b.m_q, joint.m_frameB), 0.0f), 1.0f);

            if (joint.m_limit) {
                SolveAngular(a, b, TwistLimitError(Mul(a.m_q, joint.m_frameA), Mul(b.m_q, joint.m_frameB), joint.m_lower, joint.m_upper), 1.0f);
            }

            if (joint.m_mode == 1 && joint.m_hertz > 0.0f) {
                Vec3 axis;
                float twist = TwistAngle(Mul(a.m_q, joint.m_frameA), Mul(b.m_q, joint.m_frameB), axis);
                SolveAngular(a, b, axis * twist, Softness(joint.m_hertz));
            }

            break;
        }

        case JOINT_PRISMATIC: {
            Quat frameA = Mul(a.m_q, joint.m_frameA);
            SolveAngular(a, b, RelativeRotation(frameA, Mul(b.m_q, joint.m_frameB)), 1.0f);
            armA = Rotate(a.m_q, joint.m_anchorA * scale - a.m_com);
            armB = Rotate(b.m_q, joint.m_anchorB * scale - b.m_com);
            Vec3 axis = RowZ(frameA);
            Vec3 d = (b.m_x + armB) - (a.m_x + armA);
            float along = Dot(d, axis);
            Vec3 across = d - axis * along;
            float acrossLength = Length(across);

            if (acrossLength > EPSILON) {
                SolvePositional(a, b, armA, armB, across * (1.0f / acrossLength), acrossLength, 1.0f);
            }

            if (joint.m_limit) {
                float clamped = ClampFloat(along, joint.m_lower * scale, joint.m_upper * scale);

                if (along != clamped) {
                    SolvePositional(a, b, armA, armB, axis, along - clamped, 1.0f);
                }
            }

            if (joint.m_mode == 1 && joint.m_hertz > 0.0f) {
                SolvePositional(a, b, armA, armB, axis, along - joint.m_length * scale, Softness(joint.m_hertz));
            }

            break;
        }

        case JOINT_DISTANCE: {
            Vec3 d = (b.m_x + armB) - (a.m_x + armA);
            float length = Length(d);

            if (length > EPSILON) {
                SolvePositional(a, b, armA, armB, d * (1.0f / length), length - joint.m_length * scale, 1.0f);
            }

            break;
        }
    }
}

// Velocity level damping for the spring parts of a joint.
static void DampAngular(SimBody& a, SimBody& b, const Vec3* axis, float factor) {
    Vec3 relative = b.m_w - a.m_w;

    if (axis) {
        relative = *axis * Dot(relative, *axis);
    }

    Vec3 change = relative * -factor;
    float length = Length(change);

    if (length < EPSILON) {
        return;
    }

    Vec3 n = change * (1.0f / length);
    float w = AngularWeight(a, n) + AngularWeight(b, n);

    if (w <= EPSILON) {
        return;
    }

    Vec3 p = n * (length / w);
    b.m_w = b.m_w + ApplyInvInertia(b, p);
    a.m_w = a.m_w - ApplyInvInertia(a, p);
}

static void DampLinear(SimBody& a, SimBody& b, const Vec3& armA, const Vec3& armB, float factor) {
    Vec3 relative = (b.m_v + Cross(b.m_w, armB)) - (a.m_v + Cross(a.m_w, armA));
    Vec3 change = relative * -factor;
    float length = Length(change);

    if (length < EPSILON) {
        return;
    }

    Vec3 n = change * (1.0f / length);
    float w = PointWeight(a, armA, n) + PointWeight(b, armB, n);

    if (w <= EPSILON) {
        return;
    }

    Vec3 p = n * (length / w);

    if (b.m_invMass) {
        b.m_v = b.m_v + p * b.m_invMass;
        b.m_w = b.m_w + ApplyInvInertia(b, Cross(armB, p));
    }

    if (a.m_invMass) {
        a.m_v = a.m_v - p * a.m_invMass;
        a.m_w = a.m_w - ApplyInvInertia(a, Cross(armA, p));
    }
}

static void DampJoint(PhysicsInstance* instance, const PhysJoint& joint) {
    SimBody& a = instance->m_bodies[joint.m_bodyA];
    SimBody& b = instance->m_bodies[joint.m_bodyB];

    switch (joint.m_kind) {
        case JOINT_WELD:
            if (joint.m_hertz > 0.0f) {
                DampAngular(a, b, nullptr, DampingFactor(joint.m_hertz, joint.m_damping));
            }

            if (joint.m_linearHertz > 0.0f) {
                Vec3 armA = Rotate(a.m_q, joint.m_anchorA * instance->m_scale - a.m_com);
                Vec3 armB = Rotate(b.m_q, joint.m_anchorB * instance->m_scale - b.m_com);
                DampLinear(a, b, armA, armB, DampingFactor(joint.m_linearHertz, joint.m_linearDamping));
            }

            break;

        case JOINT_SHOULDER:
            if (joint.m_mode == 1 && joint.m_hertz > 0.0f) {
                DampAngular(a, b, nullptr, DampingFactor(joint.m_hertz, joint.m_damping));
            }

            break;

        case JOINT_REVOLUTE:
            if (joint.m_mode == 1 && joint.m_hertz > 0.0f) {
                Vec3 axis = RowZ(Mul(a.m_q, joint.m_frameA));
                DampAngular(a, b, &axis, DampingFactor(joint.m_hertz, joint.m_damping));
            }

            break;
    }
}

static inline Vec3 ClosestOnSegment(const Vec3& p0, const Vec3& p1, const Vec3& point) {
    Vec3 d = p1 - p0;
    float lengthSq = Dot(d, d);

    if (lengthSq < EPSILON) {
        return p0;
    }

    return p0 + d * ClampFloat(Dot(point - p0, d) / lengthSq, 0.0f, 1.0f);
}

static void ClosestBetweenSegments(const Vec3& p0, const Vec3& p1, const Vec3& q0, const Vec3& q1, Vec3& onP, Vec3& onQ) {
    Vec3 d1 = p1 - p0;
    Vec3 d2 = q1 - q0;
    Vec3 r = p0 - q0;
    float a = Dot(d1, d1);
    float e = Dot(d2, d2);
    float f = Dot(d2, r);
    float s = 0.0f;
    float t = 0.0f;

    if (a < EPSILON && e < EPSILON) {
        onP = p0;
        onQ = q0;
        return;
    }

    if (a < EPSILON) {
        t = ClampFloat(f / e, 0.0f, 1.0f);
    } else {
        float c = Dot(d1, r);

        if (e < EPSILON) {
            s = ClampFloat(-c / a, 0.0f, 1.0f);
        } else {
            float b = Dot(d1, d2);
            float denominator = a * e - b * b;
            s = denominator > EPSILON ? ClampFloat((b * f - c * e) / denominator, 0.0f, 1.0f) : 0.0f;
            t = (b * s + f) / e;

            if (t < 0.0f) {
                t = 0.0f;
                s = ClampFloat(-c / a, 0.0f, 1.0f);
            } else if (t > 1.0f) {
                t = 1.0f;
                s = ClampFloat((b - c) / a, 0.0f, 1.0f);
            }
        }
    }

    onP = p0 + d1 * s;
    onQ = q0 + d2 * t;
}

struct WorldShape {
    uint8_t m_kind;
    Vec3 m_p0;
    Vec3 m_p1;
    float m_radius;
    Vec3 m_axes[3];
    Vec3 m_extents;
};

static WorldShape ToWorld(const PhysShape& shape, const SimBody& body, float scale) {
    WorldShape world;
    world.m_kind = shape.m_kind;
    world.m_p0 = body.m_x + Rotate(body.m_q, shape.m_p0 * scale - body.m_com);
    world.m_p1 = body.m_x + Rotate(body.m_q, shape.m_p1 * scale - body.m_com);
    world.m_radius = shape.m_radius * scale;

    if (shape.m_kind == SHAPE_BOX) {
        for (int i = 0; i < 3; i++) {
            world.m_axes[i] = Rotate(body.m_q, shape.m_axes[i]);
        }

        world.m_extents = shape.m_extents * scale;
    }

    return world;
}

static Vec3 ClosestOnBox(const WorldShape& box, const Vec3& point) {
    Vec3 d = point - box.m_p0;
    float extents[3] = { box.m_extents.x, box.m_extents.y, box.m_extents.z };
    Vec3 result = box.m_p0;

    for (int i = 0; i < 3; i++) {
        result = result + box.m_axes[i] * ClampFloat(Dot(d, box.m_axes[i]), -extents[i], extents[i]);
    }

    return result;
}

// Contact between a capsule and a box, normal pointing from the box to the capsule.
static bool CapsuleBoxContact(const WorldShape& capsule, const WorldShape& box, Vec3& onBox, Vec3& normal, float& separation) {
    Vec3 axisPoint = ClosestOnSegment(capsule.m_p0, capsule.m_p1, box.m_p0);

    for (int i = 0; i < 2; i++) {
        axisPoint = ClosestOnSegment(capsule.m_p0, capsule.m_p1, ClosestOnBox(box, axisPoint));
    }

    onBox = ClosestOnBox(box, axisPoint);
    Vec3 d = axisPoint - onBox;
    float distance = Length(d);

    if (distance > EPSILON) {
        separation = distance - capsule.m_radius;
        normal = d * (1.0f / distance);
        return separation < 0.0f;
    }

    // The capsule axis is inside the box, push out through the nearest face.
    Vec3 local = axisPoint - box.m_p0;
    float extents[3] = { box.m_extents.x, box.m_extents.y, box.m_extents.z };
    int best = 0;
    float bestDepth = 0.0f;

    for (int i = 0; i < 3; i++) {
        float depth = extents[i] - fabsf(Dot(local, box.m_axes[i]));

        if (i == 0 || depth < bestDepth) {
            best = i;
            bestDepth = depth;
        }
    }

    normal = box.m_axes[best] * (Dot(local, box.m_axes[best]) < 0.0f ? -1.0f : 1.0f);
    onBox = axisPoint + normal * bestDepth;
    separation = -(bestDepth + capsule.m_radius);
    return true;
}

static void SolveShapePair(SimBody& a, SimBody& b, const WorldShape& sa, const WorldShape& sb) {
    Vec3 pointA;
    Vec3 pointB;
    Vec3 normal;
    float separation;

    if (sa.m_kind == SHAPE_CAPSULE && sb.m_kind == SHAPE_CAPSULE) {
        Vec3 onA;
        Vec3 onB;
        ClosestBetweenSegments(sa.m_p0, sa.m_p1, sb.m_p0, sb.m_p1, onA, onB);
        Vec3 d = onB - onA;
        float distance = Length(d);
        separation = distance - sa.m_radius - sb.m_radius;

        if (separation >= 0.0f) {
            return;
        }

        normal = distance > EPSILON ? d * (1.0f / distance) : MakeVec(0.0f, 0.0f, 1.0f);
        pointA = onA + normal * sa.m_radius;
        pointB = onB - normal * sb.m_radius;
    } else if (sa.m_kind == SHAPE_BOX && sb.m_kind == SHAPE_CAPSULE) {
        if (!CapsuleBoxContact(sb, sa, pointA, normal, separation)) {
            return;
        }

        pointB = pointA + normal * separation;
    } else if (sa.m_kind == SHAPE_CAPSULE && sb.m_kind == SHAPE_BOX) {
        if (!CapsuleBoxContact(sa, sb, pointB, normal, separation)) {
            return;
        }

        normal = -normal;
        pointA = pointB - normal * separation;
    } else {
        return;
    }

    SolvePositional(a, b, pointA - a.m_x, pointB - b.m_x, normal, separation, 1.0f);
}

static void SolveContacts(PhysicsInstance* instance) {
    const PhysicsDef* def = instance->m_def;
    float scale = instance->m_scale;

    for (uint32_t pair : def->m_pairs) {
        uint32_t i = pair >> 16;
        uint32_t j = pair & 0xFFFF;
        const PhysBody& bodyA = def->m_bodies[i];
        const PhysBody& bodyB = def->m_bodies[j];
        SimBody& a = instance->m_bodies[i];
        SimBody& b = instance->m_bodies[j];
        float reach = (bodyA.m_radius + bodyB.m_radius) * scale;
        Vec3 d = b.m_x - a.m_x;

        if (Dot(d, d) > reach * reach) {
            continue;
        }

        for (uint32_t s = 0; s < bodyA.m_shapeCount; s++) {
            WorldShape sa = ToWorld(def->m_shapes[bodyA.m_shapeFirst + s], a, scale);

            for (uint32_t t = 0; t < bodyB.m_shapeCount; t++) {
                SolveShapePair(a, b, sa, ToWorld(def->m_shapes[bodyB.m_shapeFirst + t], b, scale));
            }
        }
    }
}

static void Substep(PhysicsInstance* instance, float t) {
    const PhysicsDef* def = instance->m_def;
    size_t count = def->m_bodies.size();

    for (size_t i = 0; i < count; i++) {
        SimBody& body = instance->m_bodies[i];

        if (def->m_bodies[i].m_type == BODY_DYNAMIC) {
            body.m_xPrev = body.m_x;
            body.m_qPrev = body.m_q;
            body.m_v.z += GRAVITY * def->m_bodies[i].m_gravityScale * STEP;
            body.m_x = body.m_x + body.m_v * STEP;
            ApplyRotation(body, body.m_w * STEP);
        } else {
            Vec3 origin = body.m_origin0 + (body.m_origin1 - body.m_origin0) * t;
            body.m_q = Nlerp(body.m_rotation0, body.m_rotation1, t);
            body.m_x = origin + Rotate(body.m_q, body.m_com);
        }
    }

    for (uint32_t iteration = 0; iteration < ITERATIONS; iteration++) {
        for (const PhysJoint& joint : def->m_joints) {
            SolveJoint(instance, joint);
        }

        SolveContacts(instance);
    }

    for (size_t i = 0; i < count; i++) {
        const PhysBody& source = def->m_bodies[i];

        if (source.m_type != BODY_DYNAMIC) {
            continue;
        }

        SimBody& body = instance->m_bodies[i];
        body.m_v = ClampLength((body.m_x - body.m_xPrev) * (1.0f / STEP), MAX_LINEAR_SPEED);
        Quat delta = Mul(body.m_q, Conj(body.m_qPrev));
        float sign = delta.w < 0.0f ? -1.0f : 1.0f;
        body.m_w = ClampLength(MakeVec(delta.x, delta.y, delta.z) * (2.0f * sign / STEP), MAX_ANGULAR_SPEED);
        body.m_v = body.m_v * ClampFloat(1.0f - source.m_linearDamping * STEP, 0.0f, 1.0f);
        body.m_w = body.m_w * ClampFloat(1.0f - source.m_angularDamping * STEP, 0.0f, 1.0f);
    }

    for (const PhysJoint& joint : def->m_joints) {
        DampJoint(instance, joint);
    }
}

static float DriveRamp(float speed, float low, float high, float blend) {
    if (speed <= low) {
        return 0.0f;
    }

    if (speed >= high) {
        return 1.0f;
    }

    return blend + (1.0f - blend) * (speed - low) / (high - low);
}

// Retail moves the dynamic bodies under a kinematic root rigidly by part of the root's motion, more of it when the root moves fast.
static void CarryGroups(PhysicsInstance* instance, float elapsed) {
    const PhysicsDef* def = instance->m_def;
    size_t count = def->m_bodies.size();
    float dt = elapsed < 1.0f / 30.0f ? elapsed : 1.0f / 30.0f;
    float rate = 1.0f / dt < 45.0f ? 1.0f / dt : 45.0f;

    for (size_t k = 0; k < count; k++) {
        const PhysBody& root = def->m_bodies[k];

        if (!root.m_root) {
            continue;
        }

        SimBody& kinematic = instance->m_bodies[k];
        Vec3 turn = RotationVector(Mul(kinematic.m_rotation1, Conj(kinematic.m_rotation0)));
        Vec3 move = kinematic.m_origin1 - kinematic.m_origin0;
        float linear = DriveRamp(Length(move) / elapsed, 0.25f * rate, 0.5f * rate, root.m_blend);
        float angular = DriveRamp(Length(turn) / elapsed, 0.125f * PI * rate, 0.25f * PI * rate, root.m_blend);
        float blend = linear > angular ? linear : angular;
        blend = blend > root.m_blend ? blend : root.m_blend;

        if (!(blend > 0.0f)) {
            continue;
        }

        Quat partial = QuatFromRotationVector(turn * blend);

        for (size_t i = 0; i < count; i++) {
            if (def->m_bodies[i].m_group != static_cast<int32_t>(k)) {
                continue;
            }

            SimBody& body = instance->m_bodies[i];
            body.m_x = kinematic.m_origin0 + Rotate(partial, body.m_x - kinematic.m_origin0) + move * blend;
            body.m_q = Normalize(Mul(partial, body.m_q));
            body.m_v = Rotate(partial, body.m_v);
            body.m_w = Rotate(partial, body.m_w);
        }
    }
}

// Animated pose of a body's frame in world space: the bone pivot, the bone rotation and the bone's row scale.
static bool AnimatedPose(PhysicsInstance* instance, const PhysicsFrame& frame, const C44Matrix& modelWorld, size_t index) {
    const PhysBody& source = instance->m_def->m_bodies[index];
    SimBody& body = instance->m_bodies[index];
    C44Matrix world;
    Vec3 pivot;

    if (source.m_bone != NO_BONE && source.m_bone < frame.m_boneCount) {
        body.m_anim = frame.m_boneMatrices[source.m_bone];
        world = body.m_anim * *frame.m_viewInv;
        pivot = source.m_pivot;
    } else {
        world = modelWorld;
        pivot = source.m_position;
    }

    Vec3 a = RowA(world);
    Vec3 b = RowB(world);
    Vec3 c = RowC(world);
    float lengthA = Length(a);
    float lengthB = Length(b);
    float lengthC = Length(c);

    if (!(lengthA > 1.0e-4f) || !(lengthB > 1.0e-4f) || !(lengthC > 1.0e-4f) || !std::isfinite(lengthA + lengthB + lengthC)) {
        return false;
    }

    a = a * (1.0f / lengthA);
    b = b * (1.0f / lengthB);
    c = c * (1.0f / lengthC);
    body.m_mirror = Dot(Cross(a, b), c) < 0.0f ? -1.0f : 1.0f;
    body.m_rotation1 = QuatFromRows(a, b, c * body.m_mirror);
    body.m_origin1 = TransformPoint(pivot, world);
    body.m_rowScale = MakeVec(lengthA, lengthB, lengthC);
    return true;
}

static void ResetBodies(PhysicsInstance* instance) {
    for (SimBody& body : instance->m_bodies) {
        body.m_origin0 = body.m_origin1;
        body.m_rotation0 = body.m_rotation1;
        body.m_q = body.m_rotation1;
        body.m_qPrev = body.m_q;
        body.m_x = body.m_origin1 + Rotate(body.m_q, body.m_com);
        body.m_xPrev = body.m_x;
        body.m_v = MakeVec(0.0f, 0.0f, 0.0f);
        body.m_w = MakeVec(0.0f, 0.0f, 0.0f);
    }
}

static void ApplyScale(PhysicsInstance* instance, float scale) {
    const PhysicsDef* def = instance->m_def;
    float invScaleSq = 1.0f / (scale * scale);
    instance->m_scale = scale;

    for (size_t i = 0; i < def->m_bodies.size(); i++) {
        const PhysBody& source = def->m_bodies[i];
        SimBody& body = instance->m_bodies[i];
        body.m_com = source.m_com * scale;
        body.m_invMass = source.m_type == BODY_DYNAMIC ? source.m_invMass : 0.0f;

        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) {
                body.m_invInertia.m[r][c] = source.m_type == BODY_DYNAMIC ? source.m_invInertia.m[r][c] * invScaleSq : 0.0f;
            }
        }
    }
}

static void WriteBack(PhysicsInstance* instance, const PhysicsFrame& frame) {
    const PhysicsDef* def = instance->m_def;

    for (size_t i = 0; i < def->m_bodies.size(); i++) {
        const PhysBody& source = def->m_bodies[i];

        if (!source.m_writes || source.m_bone >= frame.m_boneCount) {
            continue;
        }

        SimBody& body = instance->m_bodies[i];
        Vec3 origin = body.m_x - Rotate(body.m_q, body.m_com);
        Vec3 a = RowX(body.m_q) * body.m_rowScale.x;
        Vec3 b = RowY(body.m_q) * body.m_rowScale.y;
        Vec3 c = RowZ(body.m_q) * (body.m_rowScale.z * body.m_mirror);
        Vec3 d = origin - (a * source.m_pivot.x + b * source.m_pivot.y + c * source.m_pivot.z);
        C44Matrix world(a.x, a.y, a.z, 0.0f, b.x, b.y, b.z, 0.0f, c.x, c.y, c.z, 0.0f, d.x, d.y, d.z, 1.0f);
        C44Matrix view = world * *frame.m_view;

        if (source.m_hasDescendants) {
            body.m_delta = AffineInverseScaled(body.m_anim) * view;
        }

        frame.m_boneMatrices[source.m_bone] = view;
    }

    for (uint32_t entry : def->m_descendants) {
        uint32_t bone = entry >> 16;

        if (bone < frame.m_boneCount) {
            frame.m_boneMatrices[bone] = frame.m_boneMatrices[bone] * instance->m_bodies[entry & 0xFFFF].m_delta;
        }
    }
}

static bool StateFinite(const PhysicsInstance* instance) {
    for (const SimBody& body : instance->m_bodies) {
        if (!Finite(body.m_x) || !Finite(body.m_v) || !Finite(body.m_w) || !std::isfinite(body.m_q.x + body.m_q.y + body.m_q.z + body.m_q.w)) {
            return false;
        }
    }

    return true;
}

void StepPhysics(PhysicsInstance* instance, const PhysicsFrame& frame) {
    if (!instance || !frame.m_boneMatrices || !frame.m_modelView || !frame.m_view || !frame.m_viewInv) {
        return;
    }

    // Far away models keep their animated pose and start fresh when they come back.
    if (frame.m_cameraDistanceSq > FREEZE_DISTANCE_SQ) {
        instance->m_reset = true;
        return;
    }

    float scale = Length(RowA(*frame.m_modelView));

    if (!(scale > 1.0e-3f) || !std::isfinite(scale)) {
        instance->m_reset = true;
        return;
    }

    if (instance->m_scale > 0.0f && fabsf(scale / instance->m_scale - 1.0f) > 0.05f) {
        instance->m_reset = true;
    }

    if (scale != instance->m_scale) {
        ApplyScale(instance, scale);
    }

    C44Matrix modelWorld = *frame.m_modelView * *frame.m_viewInv;

    for (size_t i = 0; i < instance->m_bodies.size(); i++) {
        if (!AnimatedPose(instance, frame, modelWorld, i)) {
            instance->m_reset = true;
            return;
        }
    }

    uint32_t elapsedMs = frame.m_time - instance->m_lastTime;

    if (instance->m_reset || !instance->m_valid || elapsedMs > RESET_MS) {
        ResetBodies(instance);
        instance->m_accumulator = 0.0f;
        instance->m_reset = false;
        instance->m_valid = true;
    } else {
        float accumulator = instance->m_accumulator + elapsedMs * 0.001f;
        accumulator = accumulator < MAX_STEPS * STEP ? accumulator : MAX_STEPS * STEP;
        uint32_t steps = static_cast<uint32_t>(accumulator / STEP);
        instance->m_accumulator = accumulator - steps * STEP;

        if (steps) {
            CarryGroups(instance, steps * STEP);

            for (uint32_t i = 0; i < steps; i++) {
                Substep(instance, static_cast<float>(i + 1) / static_cast<float>(steps));
            }

            for (SimBody& body : instance->m_bodies) {
                body.m_origin0 = body.m_origin1;
                body.m_rotation0 = body.m_rotation1;
            }

            if (!StateFinite(instance)) {
                ResetBodies(instance);
            }
        }
    }

    instance->m_lastTime = frame.m_time;
    WriteBack(instance, frame);
}

}
