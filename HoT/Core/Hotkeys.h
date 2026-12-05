#ifndef HOT_CORE_HOTKEYS_H
#define HOT_CORE_HOTKEYS_H

class CStatus;

namespace HoT::Hotkeys {

using PressFn = void (*)();

void RegisterBinding(const char* command, const char* label, const char* defaultKey, const char* script);

void RegisterGlueKey(const char* cvar, const char* help, const char* defaultKey, PressFn onPress);

void Install();

void LoadBindingCommands(CStatus* status);

void AddDefaultBindings();

}

#endif
