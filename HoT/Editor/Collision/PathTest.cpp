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
static const float kSmoothSlop = 0.3f;
static const float kFarFromPoly = 7.0f;
static const uint32_t kMaxSteerPoints = 3;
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

static bool InRangeYZX(const float* v1, const float* v2, float r, float h) {
    float dx = v2[0] - v1[0];
    float dy = v2[1] - v1[1];
    float dz = v2[2] - v1[2];
    return (dx * dx + dz * dz) < r * r && fabsf(dy) < h;
}

static uint32_t FixupCorridor(dtPolyRef* path, uint32_t npath, uint32_t maxPath, const dtPolyRef* visited, uint32_t nvisited) {
    int32_t furthestPath = -1;
    int32_t furthestVisited = -1;

    for (int32_t i = static_cast<int32_t>(npath) - 1; i >= 0; i--) {
        bool found = false;

        for (int32_t j = static_cast<int32_t>(nvisited) - 1; j >= 0; j--) {
            if (path[i] == visited[j]) {
                furthestPath = i;
                furthestVisited = j;
                found = true;
            }
        }

        if (found) {
            break;
        }
    }

    if (furthestPath == -1 || furthestVisited == -1) {
        return npath;
    }

    uint32_t req = nvisited - furthestVisited;
    uint32_t orig = static_cast<uint32_t>(furthestPath + 1) < npath ? furthestPath + 1 : npath;
    uint32_t size = npath > orig ? npath - orig : 0;

    if (req + size > maxPath) {
        size = maxPath - req;
    }

    if (size) {
        memmove(path + req, path + orig, size * sizeof(dtPolyRef));
    }

    for (uint32_t i = 0; i < req; i++) {
        path[i] = visited[(nvisited - 1) - i];
    }

    return req + size;
}

static bool GetSteerTarget(Context& ctx, const float* startPos, const float* endPos, float minTargetDist, const dtPolyRef* path, uint32_t pathSize, float* steerPos, uint8_t& steerPosFlag, dtPolyRef& steerPosRef) {
    float steerPath[kMaxSteerPoints * 3];
    uint8_t steerPathFlags[kMaxSteerPoints];
    dtPolyRef steerPathPolys[kMaxSteerPoints];
    int nsteerPath = 0;
    dtStatus status = ctx.m_query->findStraightPath(startPos, endPos, path, static_cast<int>(pathSize), steerPath, steerPathFlags, steerPathPolys, &nsteerPath, kMaxSteerPoints);

    if (!nsteerPath || dtStatusFailed(status)) {
        return false;
    }

    int ns = 0;

    while (ns < nsteerPath) {
        if ((steerPathFlags[ns] & DT_STRAIGHTPATH_OFFMESH_CONNECTION) || !InRangeYZX(&steerPath[ns * 3], startPos, minTargetDist, 1000.0f)) {
            break;
        }

        ns++;
    }

    if (ns >= nsteerPath) {
        return false;
    }

    dtVcopy(steerPos, &steerPath[ns * 3]);
    steerPos[1] = startPos[1];
    steerPosFlag = steerPathFlags[ns];
    steerPosRef = steerPathPolys[ns];
    return true;
}

static dtStatus FindSmoothPath(Context& ctx, const float* startPos, const float* endPos, const dtPolyRef* polyPath, uint32_t polyPathSize, float* smoothPath, int* smoothPathSize, uint32_t maxSmoothPathSize) {
    *smoothPathSize = 0;
    uint32_t nsmoothPath = 0;
    uint32_t stalledSteps = 0;
    bool reachedEnd = false;

    dtPolyRef polys[kMaxPathLength];
    memcpy(polys, polyPath, sizeof(dtPolyRef) * polyPathSize);
    uint32_t npolys = polyPathSize;

    float iterPos[3];
    float targetPos[3];

    if (polyPathSize > 1) {
        if (dtStatusFailed(ctx.m_query->closestPointOnPolyBoundary(polys[0], startPos, iterPos))) {
            return DT_FAILURE;
        }

        if (dtStatusFailed(ctx.m_query->closestPointOnPolyBoundary(polys[npolys - 1], endPos, targetPos))) {
            return DT_FAILURE;
        }
    } else {
        dtVcopy(iterPos, startPos);
        dtVcopy(targetPos, endPos);
    }

    dtVcopy(&smoothPath[nsmoothPath * 3], iterPos);
    nsmoothPath++;

    while (npolys && nsmoothPath < maxSmoothPathSize) {
        float stepStart[3];
        dtVcopy(stepStart, iterPos);

        float steerPos[3];
        uint8_t steerPosFlag = 0;
        dtPolyRef steerPosRef = 0;

        if (!GetSteerTarget(ctx, iterPos, targetPos, kSmoothSlop, polys, npolys, steerPos, steerPosFlag, steerPosRef)) {
            break;
        }

        bool endOfPath = (steerPosFlag & DT_STRAIGHTPATH_END) != 0;
        bool offMeshConnection = (steerPosFlag & DT_STRAIGHTPATH_OFFMESH_CONNECTION) != 0;

        float delta[3];
        dtVsub(delta, steerPos, iterPos);
        float len = sqrtf(dtVdot(delta, delta));

        if ((endOfPath || offMeshConnection) && len < kSmoothStepSize) {
            len = 1.0f;
        } else {
            len = kSmoothStepSize / len;
        }

        float moveTgt[3];
        dtVmad(moveTgt, iterPos, delta, len);

        float result[3];
        dtPolyRef visited[kMaxVisitPolys];
        int nvisited = 0;

        if (dtStatusFailed(ctx.m_query->moveAlongSurface(polys[0], iterPos, moveTgt, &ctx.m_filter, result, visited, &nvisited, kMaxVisitPolys))) {
            return DT_FAILURE;
        }

        npolys = FixupCorridor(polys, npolys, kMaxPathLength, visited, static_cast<uint32_t>(nvisited));
        ctx.m_query->getPolyHeight(polys[0], result, &result[1]);
        result[1] += 0.5f;
        dtVcopy(iterPos, result);

        if (endOfPath && InRangeYZX(iterPos, steerPos, kSmoothSlop, 1.0f)) {
            dtVcopy(iterPos, targetPos);

            if (nsmoothPath < maxSmoothPathSize) {
                dtVcopy(&smoothPath[nsmoothPath * 3], iterPos);
                nsmoothPath++;
                reachedEnd = true;
            }

            break;
        } else if (offMeshConnection && InRangeYZX(iterPos, steerPos, kSmoothSlop, 1.0f)) {
            dtPolyRef prevRef = 0;
            dtPolyRef polyRef = polys[0];
            uint32_t npos = 0;

            while (npos < npolys && polyRef != steerPosRef) {
                prevRef = polyRef;
                polyRef = polys[npos];
                npos++;
            }

            for (uint32_t i = npos; i < npolys; i++) {
                polys[i - npos] = polys[i];
            }

            npolys -= npos;

            float connectionStart[3];
            float connectionEnd[3];

            if (dtStatusSucceed(ctx.m_mesh->getOffMeshConnectionPolyEndPoints(prevRef, polyRef, connectionStart, connectionEnd))) {
                if (nsmoothPath < maxSmoothPathSize) {
                    dtVcopy(&smoothPath[nsmoothPath * 3], connectionStart);
                    nsmoothPath++;
                }

                dtVcopy(iterPos, connectionEnd);

                if (dtStatusFailed(ctx.m_query->getPolyHeight(polys[0], iterPos, &iterPos[1]))) {
                    return DT_FAILURE;
                }

                iterPos[1] += 0.5f;
            }
        }

        float stepDx = iterPos[0] - stepStart[0];
        float stepDz = iterPos[2] - stepStart[2];

        if (stepDx * stepDx + stepDz * stepDz < 0.0001f) {
            if (++stalledSteps >= 2) {
                return DT_FAILURE;
            }
        } else {
            stalledSteps = 0;
        }

        if (nsmoothPath < maxSmoothPathSize) {
            dtVcopy(&smoothPath[nsmoothPath * 3], iterPos);
            nsmoothPath++;
        }
    }

    *smoothPathSize = static_cast<int>(nsmoothPath);

    if (!reachedEnd && nsmoothPath >= maxSmoothPathSize) {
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
