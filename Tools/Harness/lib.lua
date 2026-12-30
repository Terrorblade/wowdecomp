-- Helpers every hc.ts job gets, built on the client's Harness* functions

-- A GM or chat command, as typed
function GM(text)
    SendChatMessage(text, "SAY")
end

-- Runs steps one after another inside the client: each is a function(next) that calls next() when done,
-- or a number of milliseconds to wait
function Steps(list, done)
    local i = 0
    local function step()
        i = i + 1
        local s = list[i]
        if s == nil then
            if done then
                done()
            end
        elseif type(s) == "number" then
            HarnessAfter(s, step)
        else
            s(step)
        end
    end
    step()
end

-- A step that waits until cond() is true (or ms pass), writing what happened
function WaitFor(label, cond, ms)
    return function(nxt)
        HarnessUntil(cond, ms or 10000, function(ok)
            local t = HarnessTime()
            HarnessWrite(string.format("%s: %s at %d ms", label, ok and "yes" or "TIMED OUT", t))
            nxt()
        end)
    end
end

-- Takes a screenshot with the interface hidden (names over heads stay), writing its path
local function Capture(label, nxt)
    if UIParent then
        UIParent:Hide()
    end
    HarnessAfter(50, function()
        HarnessScreenshot(function(path)
            if UIParent then
                UIParent:Show()
            end
            HarnessWrite("shot", label, path or "FAILED")
            nxt()
        end)
    end)
end

-- A step that places the camera, lets the frame settle and takes a screenshot
function Shot(label, eye, target, settleMs)
    return function(nxt)
        HarnessCamera(eye[1], eye[2], eye[3], target[1], target[2], target[3])
        HarnessAfter(settleMs or 350, function()
            Capture(label, nxt)
        end)
    end
end

-- A step that keeps the camera on a unit (it may be moving) at a distance, height and world angle, and takes a screenshot
-- guid may be a function, read when the step runs (for units that are not loaded yet when the steps are built)
function FollowShot(label, guid, dist, height, angle, look, settleMs)
    return function(nxt)
        local g = type(guid) == "function" and guid() or guid
        if not g then
            HarnessWrite("shot", label, "SKIPPED: no unit")
            nxt()
            return
        end
        HarnessCameraFollow(g, dist, height, angle, look or 1.5)
        HarnessAfter(settleMs or 350, function()
            Capture(label, nxt)
        end)
    end
end

-- Steps taking n shots round a unit, following it
function FollowOrbit(label, guid, dist, height, n, look)
    local list = {}
    for k = 0, n - 1 do
        list[#list + 1] = FollowShot(string.format("%s %d", label, k + 1), guid, dist, height, k * 2 * math.pi / n, look)
    end
    return list
end

-- Steps taking n shots round a point at a distance and height, facing it
function Orbit(label, cx, cy, cz, dist, height, n, startAngle)
    local list = {}
    for k = 0, n - 1 do
        local a = (startAngle or 0) + k * 2 * math.pi / n
        list[#list + 1] = Shot(string.format("%s %d", label, k + 1),
            { cx + dist * math.cos(a), cy + dist * math.sin(a), cz + height }, { cx, cy, cz })
    end
    return list
end

-- Joins step lists
function Concat(...)
    local out = {}
    for _, l in ipairs({ ... }) do
        for _, s in ipairs(l) do
            out[#out + 1] = s
        end
    end
    return out
end

-- The first loaded unit with this entry (or name), nearest the player
function FindUnit(entryOrName)
    local best, bestD
    local px, py, pz = 0, 0, 0
    for _, u in ipairs(HarnessUnits(0)) do
        if u.player == 1 and u.name == UnitName("player") then
            px, py, pz = u.x, u.y, u.z
        end
    end
    for _, u in ipairs(HarnessUnits(0)) do
        if u.entry == entryOrName or u.name == entryOrName then
            local d = (u.x - px) ^ 2 + (u.y - py) ^ 2
            if not bestD or d < bestD then
                best, bestD = u, d
            end
        end
    end
    return best
end
