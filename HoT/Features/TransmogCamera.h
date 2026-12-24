#ifndef HOT_FEATURES_TRANSMOGCAMERA_H
#define HOT_FEATURES_TRANSMOGCAMERA_H

#include <cstdint>

class C3Vector;
class CCamera;

namespace HoT::TransmogCamera {

struct CameraValues {
    float m_fieldOfView;
    float m_nearClip;
    float m_farClip;
    float m_positionX;
    float m_positionY;
    float m_positionZ;
    float m_targetX;
    float m_targetY;
    float m_targetZ;
};

void Initialize();

// Exact race and sex first, then the race 0 sex 0 row, null keeps the stock paperdoll camera.
CCamera* GetCamera(uint32_t race, uint32_t sex, uint32_t slot);

bool GetValues(uint32_t race, uint32_t sex, uint32_t slot, CameraValues& out);
CCamera* SetValues(uint32_t race, uint32_t sex, uint32_t slot, const CameraValues& values);

}

#endif
