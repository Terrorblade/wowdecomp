#ifndef HOT_MODELS_PHYSICSBONES_H
#define HOT_MODELS_PHYSICSBONES_H

#include <cstdint>

class C44Matrix;
class M2Data;

// Retail physics bones (.phys from PFDC or PFID) simulated per model instance and written over the animated bone matrices.
namespace HoT::Models {

class ModernModel;
class PhysicsDef;
class PhysicsInstance;

// What one AnimateMT call hands the simulation, all matrices in the scene's view space.
struct PhysicsFrame {
    C44Matrix* m_boneMatrices = nullptr;
    uint32_t m_boneCount = 0;
    const C44Matrix* m_modelView = nullptr;
    const C44Matrix* m_view = nullptr;
    const C44Matrix* m_viewInv = nullptr;
    uint32_t m_time = 0;
    float m_cameraDistanceSq = 0.0f;
    // Retail CM2Model flag 0x1000000, set here when the model or a parent it hangs from is mirrored.
    bool m_mirrored = false;
};

// Parses the PFDC bytes or the PFID file of a modern model, or returns null when it has no dynamic bodies or the data is bad.
PhysicsDef* CreatePhysicsDef(const ModernModel* model, const M2Data* data, const char* modelName);

void DestroyPhysicsDef(PhysicsDef* def);

// All per instance memory is sized here, stepping never allocates.
PhysicsInstance* CreatePhysicsInstance(const PhysicsDef* def);

void DestroyPhysicsInstance(PhysicsInstance* instance);

// Runs after the bone loop of AnimateMT and before anything reads the bone matrices. Only touches this instance.
void StepPhysics(PhysicsInstance* instance, const PhysicsFrame& frame);

}

#endif
