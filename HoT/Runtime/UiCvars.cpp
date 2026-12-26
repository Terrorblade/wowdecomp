#include "HoT/Core/CVars.h"
#include "HoT/Runtime/Cvars.h"

namespace HoT::UiCvars {

// Storage for FrameXML options nothing in HoT reads. Lua RegisterCVar marks its cvars session only, so these have to come from here to reach Config.wtf.
void Register() {
    CVars::Register("showLegendaryAnnouncements", "Show a chat message when any player on the realm obtains a legendary item.", "1");
}

}
