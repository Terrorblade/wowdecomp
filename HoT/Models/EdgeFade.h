#ifndef HOT_MODELS_EDGEFADE_H
#define HOT_MODELS_EDGEFADE_H

#include <cstdint>

class M2Batch;

namespace HoT::Models {

class ModernModel;

// The Diffuse_EdgeFade twin of a stock M2 vertex shader name, or the stock name when the device cannot run it.
const char* EdgeFadeVertexShader(const char* stockName);

// Uploads the fade curve of an edge fade batch to its vertex shader constant, fading color too when the blend ignores alpha.
void SetEdgeFadeConstants(const ModernModel* model, const M2Batch* batch, int32_t fadeColor);

}

#endif
