#include "HoT/Editor/Collision/PathTest.h"
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include "DetourCommon.h"
#include "DetourNavMeshQuery.h"
#include "HoT/Editor/Collision/NavMeshStore.h"

namespace HoT::Editor::Collision::PathTest {

static const float kSmoothStepSize = 4.0f;
static const float kFarFromPoly = 7.0f;
static const uint32_t kMaxVisitPolys = 16;

struct Context {
    const dtNavMesh* m_mesh;
    const dtNavMeshQuery* m_query;
    dtQueryFilter m_filter;
};

// The server's NearestPolyQuery: Detour's distance rule, ties broken by vertical distance so stacked floors pick the right layer.
class NearestPolyQuery : public dtPolyQuery {
    public:
    NearestPolyQuery(const dtNavMeshQuery* query, const float* center) : m_query(query), m_center(center) {}

    void process(const dtMeshTile* tile, dtPoly** polys, dtPolyRef* refs, int count) override {
        for (int i = 0; i < count; i++) {
            float closest[3];
            bool overPoly = false;

            if (dtStatusFailed(this->m_query->closestPointOnPoly(refs[i], this->m_center, closest, &overPoly))) {
                continue;
            }

            float diff[3];
            dtVsub(diff, this->m_center, closest);
            float heightDiff = dtAbs(diff[1]);
            float distanceSqr;

            if (overPoly) {
                distanceSqr = heightDiff - tile->header->walkableClimb;
                distanceSqr = distanceSqr > 0.0f ? distanceSqr * distanceSqr : 0.0f;
            } else {
                distanceSqr = dtVlenSqr(diff);
            }

            if (distanceSqr < this->m_nearestDistanceSqr || (distanceSqr == this->m_nearestDistanceSqr && heightDiff < this->m_nearestHeightDiff)) {
                dtVcopy(this->m_nearestPoint, closest);
                this->m_nearestDistanceSqr = distanceSqr;
                this->m_nearestHeightDiff = heightDiff;
                this->m_nearestRef = refs[i];
            }
        }
    }

    dtPolyRef m_nearestRef = 0;
    float m_nearestPoint[3] = { 0.0f, 0.0f, 0.0f };

    private:
    const dtNavMeshQuery* m_query;
    const float* m_center;
    float m_nearestDistanceSqr = FLT_MAX;
    float m_nearestHeightDiff = FLT_MAX;
};

static dtPolyRef FindNearestPoly(Context& ctx, const float* point, const float* extents, float* distance) {
    NearestPolyQuery query(ctx.m_query, point);

    if (dtStatusFailed(ctx.m_query->queryPolygons(point, extents, &ctx.m_filter, &query)) || !query.m_nearestRef) {
        return 0;
    }

    *distance = dtVdist(query.m_nearestPoint, point);
    return query.m_nearestRef;
}

static dtPolyRef GetPolyByLocation(Context& ctx, const float* point, float* distance) {
    float extents[3] = { 3.0f, 5.0f, 3.0f };
    dtPolyRef ref = FindNearestPoly(ctx, point, extents, distance);

    if (ref) {
        return ref;
    }

    extents[1] = 50.0f;
    ref = FindNearestPoly(ctx, point, extents, distance);

    if (ref) {
        return ref;
    }

    *distance = FLT_MAX;
    return 0;
}

static bool HaveTile(const dtNavMesh* mesh, const C3Vector& p) {
    float point[3];
    NavMesh::ToNav(p, point);
    int tx = -1;
    int ty = -1;
    mesh->calcTileLoc(point, &tx, &ty);
    return tx >= 0 && ty >= 0 && mesh->getTileAt(tx, ty, 0) != nullptr;
}

static dtStatus FindSmoothPath(Context& ctx, const float* startPos, const float* endPos, const dtPolyRef* polyPath, uint32_t polyPathSize, float* smoothPath, int* smoothPathSize, uint32_t maxSmoothPathSize) {
    *smoothPathSize = 0;

    if (!polyPathSize || !maxSmoothPathSize) {
        return DT_FAILURE;
    }

    float corners[kMaxPointPathLength * 3];
    uint8_t cornerFlags[kMaxPointPathLength];
    dtPolyRef cornerRefs[kMaxPointPathLength];
    int cornerCount = 0;
    dtStatus cornerStatus = ctx.m_query->findStraightPath(startPos, endPos, polyPath, static_cast<int>(polyPathSize), corners, cornerFlags, cornerRefs, &cornerCount, kMaxPointPathLength);

    if (dtStatusFailed(cornerStatus) || cornerCount < 1) {
        return DT_FAILURE;
    }

    uint32_t nsmoothPath = 0;
    dtVcopy(&smoothPath[nsmoothPath++ * 3], corners);

    float iterPos[3];
    dtVcopy(iterPos, corners);
    dtPolyRef currentRef = cornerRefs[0] ? cornerRefs[0] : polyPath[0];

    int corner = 1;

    for (; corner < cornerCount && nsmoothPath < maxSmoothPathSize; corner++) {
        const float* cornerPos = &corners[corner * 3];

        if (cornerFlags[corner - 1] & DT_STRAIGHTPATH_OFFMESH_CONNECTION) {
            dtVcopy(iterPos, cornerPos);
            dtVcopy(&smoothPath[nsmoothPath++ * 3], iterPos);

            if (cornerRefs[corner]) {
                currentRef = cornerRefs[corner];
            }

            continue;
        }

        float segmentStart[3];
        dtVcopy(segmentStart, iterPos);
        uint32_t steps = std::max(1u, static_cast<uint32_t>(ceilf(dtVdist2D(segmentStart, cornerPos) / kSmoothStepSize)));

        for (uint32_t step = 1; step <= steps && nsmoothPath < maxSmoothPathSize; step++) {
            float moveTarget[3];
            dtVlerp(moveTarget, segmentStart, cornerPos, static_cast<float>(step) / static_cast<float>(steps));

            float result[3];
            dtPolyRef visited[kMaxVisitPolys];
            int nvisited = 0;

            if (dtStatusSucceed(ctx.m_query->moveAlongSurface(currentRef, iterPos, moveTarget, &ctx.m_filter, result, visited, &nvisited, kMaxVisitPolys)) && nvisited > 0) {
                currentRef = visited[nvisited - 1];
            } else {
                dtVcopy(result, moveTarget);
            }

            if (step == steps) {
                dtVcopy(result, cornerPos);
            }

            if (dtStatusFailed(ctx.m_query->getPolyHeight(currentRef, result, &result[1]))) {
                float closest[3];

                if (dtStatusSucceed(ctx.m_query->closestPointOnPoly(currentRef, result, closest, nullptr))) {
                    result[1] = closest[1];
                }
            }

            dtVcopy(iterPos, result);
            float* stored = &smoothPath[nsmoothPath++ * 3];
            dtVcopy(stored, result);
            stored[1] += 0.5f;
        }

        if (cornerRefs[corner]) {
            currentRef = cornerRefs[corner];
        }
    }

    *smoothPathSize = static_cast<int>(nsmoothPath);

    bool reachedEnd = corner >= cornerCount && (cornerFlags[cornerCount - 1] & DT_STRAIGHTPATH_END) != 0;

    if (!reachedEnd && (nsmoothPath >= maxSmoothPathSize || dtStatusDetail(cornerStatus, DT_BUFFER_TOO_SMALL))) {
        return DT_SUCCESS | DT_BUFFER_TOO_SMALL;
    }

    return DT_SUCCESS;
}

static void Shortcut(const C3Vector& start, const C3Vector& end, Result& result) {
    result.m_points.clear();
    result.m_points.push_back(start);
    result.m_points.push_back(end);
}

static void AddFarFlags(Result& result, bool startFar, bool endFar) {
    if (startFar) {
        result.m_type |= PATHFIND_FARFROMPOLY_START;
    }

    if (endFar) {
        result.m_type |= PATHFIND_FARFROMPOLY_END;
    }
}

static void BuildPointPath(Context& ctx, const Settings& settings, const C3Vector& start, const C3Vector& end, const float* startPoint, const float* endPoint, Result& result) {
    float pathPoints[kMaxPointPathLength * 3];
    int pointCount = 0;
    dtStatus status;
    uint32_t limit = std::clamp<uint32_t>(settings.m_pointLimit, 2, kMaxPointPathLength);

    if (settings.m_straight) {
        status = ctx.m_query->findStraightPath(startPoint, endPoint, result.m_polys.data(), static_cast<int>(result.m_polys.size()), pathPoints, nullptr, nullptr, &pointCount, static_cast<int>(limit));
    } else {
        status = FindSmoothPath(ctx, startPoint, endPoint, result.m_polys.data(), static_cast<uint32_t>(result.m_polys.size()), pathPoints, &pointCount, limit);
    }

    if (result.m_polys.size() == 1 && pointCount == 1) {
        dtVcopy(&pathPoints[3], endPoint);
        pointCount++;
    } else if (pointCount < 2 || dtStatusFailed(status)) {
        Shortcut(start, end, result);
        result.m_type |= PATHFIND_NOPATH;
        return;
    } else if (dtStatusDetail(status, DT_BUFFER_TOO_SMALL)) {
        result.m_type = (result.m_type & ~PATHFIND_NORMAL) | PATHFIND_INCOMPLETE | PATHFIND_SHORT;
    }

    result.m_points.clear();

    for (int i = 0; i < pointCount; i++) {
        result.m_points.push_back(NavMesh::ToWorld(&pathPoints[i * 3]));
    }

    result.m_actualEnd = result.m_points.back();
}

void Compute(const dtNavMesh* mesh, const dtNavMeshQuery* query, const C3Vector& start, const C3Vector& end, const Settings& settings, Result& result) {
    result = Result();
    result.m_actualEnd = end;

    if (!mesh || !query || !HaveTile(mesh, start) || !HaveTile(mesh, end)) {
        Shortcut(start, end, result);
        result.m_type = PATHFIND_NORMAL | PATHFIND_NOT_USING_PATH;
        result.m_noTile = true;
        return;
    }

    Context ctx;
    ctx.m_mesh = mesh;
    ctx.m_query = query;
    ctx.m_filter.setIncludeFlags(settings.m_includeFlags);
    ctx.m_filter.setExcludeFlags(settings.m_excludeFlags);

    float startPoint[3];
    float endPoint[3];
    NavMesh::ToNav(start, startPoint);
    NavMesh::ToNav(end, endPoint);

    dtPolyRef startPoly = GetPolyByLocation(ctx, startPoint, &result.m_startDistance);
    dtPolyRef endPoly = GetPolyByLocation(ctx, endPoint, &result.m_endDistance);
    result.m_type = PATHFIND_NORMAL;

    // The server lets flyers and swimmers through here, the tester only reports it.
    if (!startPoly || !endPoly) {
        Shortcut(start, end, result);

        if (!settings.m_raycast || !startPoly) {
            result.m_type = PATHFIND_NOPATH;
            return;
        }
    }

    bool startFar = result.m_startDistance > kFarFromPoly;
    bool endFar = result.m_endDistance > kFarFromPoly;

    if (startFar || endFar) {
        float closest[3];

        if (endPoly && dtStatusSucceed(query->closestPointOnPoly(endPoly, endPoint, closest, nullptr))) {
            dtVcopy(endPoint, closest);
            result.m_actualEnd = NavMesh::ToWorld(endPoint);
        }

        result.m_type = PATHFIND_INCOMPLETE;
        AddFarFlags(result, startFar, endFar);
    }

    if (startPoly == endPoly && !settings.m_raycast) {
        result.m_polys.push_back(startPoly);
        result.m_type = (startFar || endFar) ? (PATHFIND_INCOMPLETE | result.m_type) : PATHFIND_NORMAL;
        BuildPointPath(ctx, settings, start, end, startPoint, endPoint, result);
        return;
    }

    dtPolyRef polys[kMaxPathLength];
    int polyCount = 0;

    if (settings.m_raycast) {
        float hit = 0.0f;
        float hitNormal[3] = { 0.0f, 0.0f, 0.0f };
        dtStatus status = query->raycast(startPoly, startPoint, endPoint, &ctx.m_filter, &hit, hitNormal, polys, &polyCount, kMaxPathLength);

        if (!polyCount || dtStatusFailed(status)) {
            Shortcut(start, end, result);
            result.m_type = PATHFIND_NOPATH;
            AddFarFlags(result, startFar, endFar);
            return;
        }

        result.m_polys.assign(polys, polys + polyCount);
        float hitPos[3];

        if (hit != FLT_MAX) {
            hit *= 0.99f;
            dtVlerp(hitPos, startPoint, endPoint, hit);
            result.m_type = PATHFIND_INCOMPLETE;
            AddFarFlags(result, startFar, false);
        } else {
            dtVcopy(hitPos, endPoint);
            result.m_type = (startFar || endFar) ? PATHFIND_INCOMPLETE : PATHFIND_NORMAL;
            AddFarFlags(result, startFar, endFar);
        }

        if (dtStatusFailed(query->getPolyHeight(polys[polyCount - 1], hitPos, &hitPos[1]))) {
            query->closestPointOnPolyBoundary(polys[polyCount - 1], hitPos, hitPos);
        }

        Shortcut(start, NavMesh::ToWorld(hitPos), result);
        result.m_actualEnd = result.m_points.back();
        return;
    }

    dtStatus status = query->findPath(startPoly, endPoly, startPoint, endPoint, &ctx.m_filter, polys, &polyCount, kMaxPathLength);
    result.m_budgetExhausted = dtStatusDetail(status, DT_OUT_OF_NODES) || dtStatusDetail(status, DT_BUFFER_TOO_SMALL);

    if (!polyCount || dtStatusFailed(status)) {
        Shortcut(start, end, result);
        result.m_type = PATHFIND_NOPATH;
        return;
    }

    result.m_polys.assign(polys, polys + polyCount);
    result.m_type = (polys[polyCount - 1] == endPoly && !(result.m_type & PATHFIND_INCOMPLETE)) ? PATHFIND_NORMAL : PATHFIND_INCOMPLETE;
    AddFarFlags(result, startFar, endFar);
    BuildPointPath(ctx, settings, start, end, startPoint, endPoint, result);
}

void TypeText(uint32_t type, char* buffer, uint32_t size) {
    static const struct {
        uint32_t m_bit;
        const char* m_name;
    } names[] = {
        { PATHFIND_NORMAL, "NORMAL" },
        { PATHFIND_SHORTCUT, "SHORTCUT" },
        { PATHFIND_INCOMPLETE, "INCOMPLETE" },
        { PATHFIND_NOPATH, "NOPATH" },
        { PATHFIND_NOT_USING_PATH, "NOT_USING_PATH" },
        { PATHFIND_SHORT, "SHORT" },
        { PATHFIND_FARFROMPOLY_START, "FARFROMPOLY_START" },
        { PATHFIND_FARFROMPOLY_END, "FARFROMPOLY_END" },
    };

    buffer[0] = '\0';

    for (const auto& name : names) {
        if (!(type & name.m_bit)) {
            continue;
        }

        size_t used = strlen(buffer);
        snprintf(buffer + used, size - used, "%s%s", used ? " | " : "", name.m_name);
    }

    if (!buffer[0]) {
        snprintf(buffer, size, "BLANK");
    }
}

}
