#include "HoT/Features/TransmogCamera.h"
#include <cmath>
#include <unordered_map>
#include "Engine/Source/Services/Camera.h"
#include "Engine/Source/Services/CameraInt.h"
#include "Engine/Source/Tempest/C3Vector.h"
#include "HoT/DB/Custom.h"
#include "HoT/DB/Tables.h"

namespace HoT::TransmogCamera {

enum CameraField : uint32_t {
    CAMERA_PITCH = 0,
    CAMERA_DISTANCE = 1,
    CAMERA_FAR_CLIP = 2,
    CAMERA_NEAR_CLIP = 3,
    CAMERA_FIELD_OF_VIEW = 4,
    CAMERA_ROLL = 5,
    CAMERA_YAW = 6,
    CAMERA_POSITION = 7,
    CAMERA_TARGET = 8,
};

static constexpr uint32_t FALLBACK_RACE = 0;
static constexpr uint32_t HD_SEX_OFFSET = 2;
static constexpr uint32_t MAX_SLOT = 0xFF;

static std::unordered_map<uint32_t, CCamera*> s_cameras;
static bool s_built;

static uint32_t Key(uint32_t race, uint32_t sex, uint32_t slot) {
    return ((race & 0xFFFF) << 16) | ((sex & 0xFF) << 8) | (slot & 0xFF);
}

// Cameras are reused per key so a dress-up frame never holds one that was freed by a reload.
static CCamera* CameraFor(uint32_t key) {
    auto it = s_cameras.find(key);

    if (it != s_cameras.end()) {
        return it->second;
    }

    CCamera* camera = CameraCreate();

    if (camera) {
        s_cameras[key] = camera;
    }

    return camera;
}

static void Configure(CCamera* camera, float pitch, float distance, float farClip, float nearClip, float fieldOfView, float roll, float yaw, const C3Vector& position, const C3Vector& target) {
    CameraSetFloat(camera, CAMERA_PITCH, pitch);
    CameraSetFloat(camera, CAMERA_DISTANCE, distance);
    CameraSetFloat(camera, CAMERA_FAR_CLIP, farClip);
    CameraSetFloat(camera, CAMERA_NEAR_CLIP, nearClip);
    CameraSetFloat(camera, CAMERA_FIELD_OF_VIEW, fieldOfView);
    CameraSetFloat(camera, CAMERA_ROLL, roll);
    CameraSetFloat(camera, CAMERA_YAW, yaw);
    CameraSetCoord(camera, CAMERA_POSITION, position, 0);
    CameraSetCoord(camera, CAMERA_TARGET, target, 0);
}

static void Build() {
    s_built = true;

    if (!DB::g_transmogrificationCameraDB.m_loaded) {
        return;
    }

    for (int32_t i = 0; i < DB::g_transmogrificationCameraDB.m_numRecords; i++) {
        const DB::TransmogrificationCameraRec& record = DB::g_transmogrificationCameraDB.m_records[i];

        if (record.m_slotIndex > MAX_SLOT) {
            continue;
        }

        CCamera* camera = CameraFor(Key(record.m_raceID, record.m_sex, record.m_slotIndex));

        if (camera) {
            Configure(camera, record.m_pitch, record.m_distance, record.m_farClip, record.m_nearClip, record.m_fieldOfView, record.m_roll, record.m_yaw, record.m_position, record.m_target);
        }
    }
}

static void OnCamerasReloaded(const char* stem) {
    s_built = false;
}

static CCamera* Find(uint32_t race, uint32_t sex, uint32_t slot) {
    auto it = s_cameras.find(Key(race, sex, slot));
    return it != s_cameras.end() ? it->second : nullptr;
}

void Initialize() {
    DB::OnTableReloaded("TransmogrificationCamera", OnCamerasReloaded);
}

CCamera* GetCamera(uint32_t race, uint32_t sex, uint32_t slot, bool hd) {
    if (slot > MAX_SLOT) {
        return nullptr;
    }

    if (!s_built) {
        Build();
    }

    CCamera* camera = hd ? Find(race, sex + HD_SEX_OFFSET, slot) : nullptr;

    if (!camera) {
        camera = Find(race, sex, slot);
    }

    if (!camera && hd) {
        camera = Find(FALLBACK_RACE, HD_SEX_OFFSET, slot);
    }

    if (!camera) {
        camera = Find(FALLBACK_RACE, 0, slot);
    }

    return camera;
}

uint32_t RowSex(uint32_t sex, bool hd) {
    return hd ? sex + HD_SEX_OFFSET : sex;
}

bool GetValues(uint32_t race, uint32_t sex, uint32_t slot, bool hd, CameraValues& out) {
    CCamera* camera = GetCamera(race, sex, slot, hd);

    if (!camera) {
        return false;
    }

    C3Vector position;
    C3Vector target;
    DataMgrGetCoord(camera, CAMERA_POSITION, &position);
    DataMgrGetCoord(camera, CAMERA_TARGET, &target);

    out.m_fieldOfView = CameraGetFloat(camera, CAMERA_FIELD_OF_VIEW);
    out.m_nearClip = CameraGetFloat(camera, CAMERA_NEAR_CLIP);
    out.m_farClip = CameraGetFloat(camera, CAMERA_FAR_CLIP);
    out.m_positionX = position.x;
    out.m_positionY = position.y;
    out.m_positionZ = position.z;
    out.m_targetX = target.x;
    out.m_targetY = target.y;
    out.m_targetZ = target.z;
    return true;
}

CCamera* SetValues(uint32_t race, uint32_t sex, uint32_t slot, bool hd, const CameraValues& values) {
    if (slot > MAX_SLOT) {
        return nullptr;
    }

    if (!s_built) {
        Build();
    }

    CCamera* camera = CameraFor(Key(race, RowSex(sex, hd), slot));

    if (!camera) {
        return nullptr;
    }

    C3Vector position(values.m_positionX, values.m_positionY, values.m_positionZ);
    C3Vector target(values.m_targetX, values.m_targetY, values.m_targetZ);
    C3Vector delta(target.x - position.x, target.y - position.y, target.z - position.z);
    Configure(camera, 0.0f, std::sqrt(delta.SquaredMag()), values.m_farClip, values.m_nearClip, values.m_fieldOfView, 0.0f, 0.0f, position, target);
    return camera;
}

}
