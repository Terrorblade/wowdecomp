#ifndef HOT_DB_PARAMETERCURVE_H
#define HOT_DB_PARAMETERCURVE_H

#include <cstdint>

// Retail parameter curves from RetailCurve and RetailCurvePoint, a port of midnightdecomp
// WoW/Source/DB/DBEngine/ParameterCurve_C.cpp. The table is built the first time a curve is read.
namespace HoT::ParameterCurve {

// Retail GlobalCurve types the client reads.
enum GlobalCurveType : int32_t {
    GLOBAL_CURVE_AREA_WARNING_MODEL_SCALE = 26,
};

// ParameterCurveEvaluate: the curve's value at x, 0 for an unknown curve.
float Evaluate(int32_t curveId, float x);

// FindRecordByUniqueInt on GlobalCurve: the curve for a type, 0 when there is none.
int32_t GlobalCurve(int32_t type);

}

#endif
