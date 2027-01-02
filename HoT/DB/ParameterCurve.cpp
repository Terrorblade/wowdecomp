#include "HoT/DB/ParameterCurve.h"
#include "HoT/DB/Custom.h"
#include "Engine/Source/Tempest/C2Vector.h"
#include <cmath>
#include <cstring>
#include <vector>

namespace HoT::ParameterCurve {

using namespace DB;

namespace {

struct GatherPoint {
    int32_t m_order;
    C2Vector m_point;
};

struct Table {
    bool m_built = false;
    std::vector<uint32_t> m_curves;
    std::vector<C2Vector> m_points;
};

Table s_table;

float InterpolateLinear(const C2Vector* a, const C2Vector* b, float x) {
    float dx = b->x - a->x;

    if (dx > 0.0f) {
        return (x - a->x) / dx * (b->y - a->y) + a->y;
    }

    return b->y;
}

float InterpolateCosine(const C2Vector* a, const C2Vector* b, float x) {
    float dx = b->x - a->x;

    if (dx > 0.0f) {
        float y = a->y;
        float c = cosf((x - a->x) / dx * 3.14159274f);
        return (1.0f - c) * 0.5f * (b->y - y) + y;
    }

    return b->y;
}

float InterpolateCatmullRom(const C2Vector* p0, const C2Vector* p1, const C2Vector* p2, const C2Vector* p3, float x) {
    float dx = p2->x - p1->x;
    float y1 = p1->y;

    if (dx > 0.0f) {
        float y0 = p0->y;
        float y2 = p2->y;
        float y3 = p3->y;
        float t = (x - p1->x) / dx;
        float a = y1 * 1.5f - y0 * 0.5f - y2 * 1.5f + y3 * 0.5f;
        float b = y0 - y1 * 2.5f + (y2 + y2) - y3 * 0.5f;
        float c = y2 * 0.5f - y0 * 0.5f;
        return (a * t + b) * (t * t) + c * t + y1;
    }

    return y1;
}

float InterpolateBezier(const C2Vector* points, uint32_t count, float x) {
    uint32_t last = count - 1;
    float range = points[count - 1].x - points[0].x;

    if (range <= 0.0f) {
        return points[count - 1].y;
    }

    float t = (x - points[0].x) / range;
    float values[256];

    for (uint32_t i = 0; i <= last; ++i) {
        values[i] = points[i].y;
    }

    float s = 1.0f - t;

    for (uint32_t level = 1; level <= last; ++level) {
        for (uint32_t i = 0; i <= last - level; ++i) {
            values[i] = t * values[i + 1] + s * values[i];
        }
    }

    return values[0];
}

// ParameterCurveEvaluateRecord. A record is a constant when bit 0 is set (the float with
// that bit cleared), else bits 1-4 are the mode, 5-23 the first point and 24-31 the count.
float EvaluateRecord(uint32_t value, const C2Vector* points, float x) {
    uint32_t count = value >> 24;

    if (value & 1) {
        uint32_t bits = value & 0xFFFFFFFE;
        float constant;
        memcpy(&constant, &bits, sizeof(constant));
        return constant;
    }

    if (count < 2) {
        return 0.0f;
    }

    uint32_t first = (value >> 5) & 0x7FFFF;
    uint32_t end = first + count;
    uint32_t mode = (value >> 1) & 0xF;

    switch (mode) {
        case 0:
        case 1:
        case 6:
        case 7: {
            uint32_t index = first;

            while (index < end && x >= points[index].x) {
                ++index;
            }

            if (index == first) {
                return points[first].y;
            }

            if (index >= end) {
                return points[end - 1].y;
            }

            if (mode == 0) {
                return InterpolateLinear(&points[index - 1], &points[index], x);
            }

            if (mode == 1) {
                return InterpolateCosine(&points[index - 1], &points[index], x);
            }

            if (mode == 6) {
                return 0.0f;
            }

            return points[index - 1].y;
        }

        case 2: {
            uint32_t start = first + 1;
            uint32_t index = start;

            if (start >= end) {
                return points[first + 1].y;
            }

            while (index < end && x >= points[index].x) {
                ++index;
            }

            if (index <= start) {
                return points[first + 1].y;
            }

            if (index >= end - 1) {
                return points[end - 2].y;
            }

            return InterpolateCatmullRom(&points[index - 2], &points[index - 1], &points[index], &points[index + 1], x);
        }

        case 3: {
            const C2Vector* p = &points[first];
            float range = p[2].x - p[0].x;

            if (range <= 0.0f) {
                return p[1].y;
            }

            float t = (x - p[0].x) / range;
            float s = 1.0f - t;
            return s * s * p[0].y + (s + s) * t * p[1].y + t * t * p[2].y;
        }

        case 4: {
            const C2Vector* p = &points[first];
            float range = p[3].x - p[0].x;

            if (range <= 0.0f) {
                return p[1].y;
            }

            float t = (x - p[0].x) / range;
            float s = 1.0f - t;
            float t2 = t * t;
            float s2 = s * s;
            return (s * p[2].y * (t2 * 3.0f) + t2 * t * p[3].y) + (p[1].y * t * (s2 * 3.0f) + s * s2 * p[0].y);
        }

        case 5:
            return InterpolateBezier(&points[first], count, x);

        default:
            return 0.0f;
    }
}

// ParameterCurveGather and ParameterCurveInitialize: points sorted by OrderIndex, a curve
// of one point becomes a constant, and Curve.Type picks the interpolation mode.
void Build() {
    s_table.m_built = true;

    if (g_retailCurveDB.m_maxID < 0) {
        return;
    }

    std::vector<std::vector<GatherPoint>> gather(static_cast<size_t>(g_retailCurveDB.m_maxID) + 1);

    for (int32_t i = 0; i < g_retailCurvePointDB.m_numRecords; i++) {
        const RetailCurvePointRec* row = g_retailCurvePointDB.GetRecordByIndex(i);

        if (!row || row->m_curveID < 0 || row->m_curveID > g_retailCurveDB.m_maxID || !g_retailCurveDB.GetRecord(row->m_curveID)) {
            continue;
        }

        std::vector<GatherPoint>& points = gather[row->m_curveID];
        auto at = points.begin();
        auto last = points.end();

        while (at != last) {
            auto middle = at + (last - at) / 2;

            if (middle->m_order >= row->m_orderIndex) {
                last = middle;
            } else {
                at = middle + 1;
            }
        }

        GatherPoint point;
        point.m_order = row->m_orderIndex;
        point.m_point.x = row->m_pos[0];
        point.m_point.y = row->m_pos[1];
        points.insert(at, point);
    }

    s_table.m_curves.assign(gather.size(), 0);

    for (size_t index = 0; index < gather.size(); ++index) {
        const std::vector<GatherPoint>& entries = gather[index];
        size_t points = entries.size();

        if (!points) {
            continue;
        }

        uint32_t& record = s_table.m_curves[index];

        if (points == 1) {
            memcpy(&record, &entries[0].m_point.y, sizeof(uint32_t));
            record |= 1;
            continue;
        }

        const RetailCurveRec* curve = g_retailCurveDB.GetRecord(static_cast<int32_t>(index));
        size_t start = s_table.m_points.size();
        int32_t type = curve ? curve->m_type : 0;

        if (type == 1) {
            s_table.m_points.push_back(entries[0].m_point);
        }

        for (const GatherPoint& entry : entries) {
            s_table.m_points.push_back(entry.m_point);
        }

        if (type == 1) {
            s_table.m_points.push_back(entries.back().m_point);
            points += 2;
        }

        uint32_t mode = 0;
        record ^= (record ^ static_cast<uint32_t>(32 * start)) & 0xFFFFE0;
        record = (record & 0x00FFFFFF) | (static_cast<uint32_t>(points & 0xFF) << 24);

        if (type == 1) {
            mode = points < 4 ? 1 : 2;
        } else if (type == 2) {
            if (points == 2) {
                mode = 1;
            } else if (points == 3) {
                mode = 3;
            } else if (points == 4) {
                mode = 4;
            } else {
                mode = 5;
            }
        } else if (type == 3) {
            mode = 1;
        } else if (type == 4) {
            mode = 6;
        } else if (type == 5) {
            mode = 7;
        }

        record = (2 * mode) | (record & 0xFFFFFFE0);
    }
}

}

float Evaluate(int32_t curveId, float x) {
    if (!s_table.m_built) {
        Build();
    }

    if (curveId < 0 || static_cast<size_t>(curveId) >= s_table.m_curves.size()) {
        return 0.0f;
    }

    return EvaluateRecord(s_table.m_curves[curveId], s_table.m_points.data(), x);
}

int32_t GlobalCurve(int32_t type) {
    for (int32_t i = 0; i < g_retailGlobalCurveDB.m_numRecords; i++) {
        const RetailGlobalCurveRec* row = g_retailGlobalCurveDB.GetRecordByIndex(i);

        if (row && row->m_type == type) {
            return row->m_curveID;
        }
    }

    return 0;
}

}
