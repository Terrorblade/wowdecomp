#include "HoT/Runtime/Display.h"
#include <vector>
#include "Engine/Source/ConsoleBase/ConsoleVar.h"
#include "Engine/Source/Gx/CGxDevice/Types.h"
#include "HoT/Core/CVars.h"

namespace HoT::Display {

static bool s_cacheValid = false;
static std::vector<CGxMonitorMode> s_modes;
static CVar* s_monitorCvar = nullptr;

bool GetCachedMonitorModes(TSGrowableArray<CGxMonitorMode>& modes) {
    if (!s_cacheValid) {
        return false;
    }

    modes.SetCount(static_cast<uint32_t>(s_modes.size()));

    for (uint32_t i = 0; i < s_modes.size(); i++) {
        modes.Ptr()[i] = s_modes[i];
    }

    return true;
}

void CacheMonitorModes(TSGrowableArray<CGxMonitorMode>& modes) {
    if (modes.Count() == 0) {
        return;
    }

    s_modes.assign(modes.Ptr(), modes.Ptr() + modes.Count());
    s_cacheValid = true;
}

void InvalidateMonitorModes() {
    s_cacheValid = false;
}

void RegisterMonitorCvar() {
    s_monitorCvar = CVars::Register("gxMonitor", "Display the game window opens on, 0 is the primary display.", "0");
}

int32_t GetWindowMonitor() {
    return s_monitorCvar && s_monitorCvar->m_intValue > 0 ? s_monitorCvar->m_intValue : 0;
}

void SetWindowMonitor(int32_t monitor) {
    if (!s_monitorCvar || monitor < 0 || monitor == s_monitorCvar->m_intValue) {
        return;
    }

    s_monitorCvar->Set(monitor, true, false, false, true);
    InvalidateMonitorModes();
}

}
