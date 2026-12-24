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

// HD models use the rows with sex + 2, falling back to the stock row, then race 0, null keeps the paperdoll camera.
CCamera* GetCamera(uint32_t race, uint32_t sex, uint32_t slot, bool hd);

uint32_t RowSex(uint32_t sex, bool hd);
bool GetValues(uint32_t race, uint32_t sex, uint32_t slot, bool hd, CameraValues& out);
CCamera* SetValues(uint32_t race, uint32_t sex, uint32_t slot, bool hd, const CameraValues& values);

}

#endif
