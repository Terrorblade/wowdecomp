#include "HoT/Core/Hotkeys.h"
#include <cstdlib>
#include <string>
#include <vector>
#include "Engine/Source/Event/Event.h"
#include "Engine/Source/FrameScript/FrameScript.h"
#include "Engine/Source/FrameXML/XMLTree.h"
#include "HoT/Core/CVars.h"
#include "HoT/Lua/Script.h"
#include "WoW/Source/Ui/UIBindings.h"

namespace HoT::Hotkeys {

struct Binding {
    const char* m_command;
    const char* m_label;
    const char* m_defaultKey;
    const char* m_script;
};

struct GlueKey {
    const char* m_cvar;
    KEY m_key;
    PressFn m_onPress;
};

static const char* const kHeader = "HOTPERFORMANCE";
static const char* const kHeaderLabel = "Performance";

static std::vector<Binding> s_bindings;
static std::vector<GlueKey> s_glueKeys;
static bool s_installed = false;

static KEY ParseKey(const char* value) {
    if (!value || (value[0] != 'F' && value[0] != 'f')) {
        return KEY_NONE;
    }

    int32_t number = atoi(value + 1);

    if (number < 1 || number > 12) {
        return KEY_NONE;
    }

    return static_cast<KEY>(KEY_F1 + number - 1);
}

template <size_t N>
static void OnSlotChanged(const char* value) {
    if (N < s_glueKeys.size()) {
        s_glueKeys[N].m_key = ParseKey(value);
    }
}

static const CVars::ChangeFn s_slotHandlers[] = {
    OnSlotChanged<0>, OnSlotChanged<1>, OnSlotChanged<2>, OnSlotChanged<3>,
    OnSlotChanged<4>, OnSlotChanged<5>, OnSlotChanged<6>, OnSlotChanged<7>,
};

static int32_t OnKeyDown(const void* data, void* param) {
    if (!data || Lua::CurrentState() == Lua::State::Game) {
        return 1;
    }

    const EVENT_DATA_KEY* key = static_cast<const EVENT_DATA_KEY*>(data);

    if (key->m_metaKeyState & 0x3F) {
        return 1;
    }

    for (const GlueKey& glueKey : s_glueKeys) {
        if (glueKey.m_key != KEY_NONE && glueKey.m_key == key->m_key) {
            glueKey.m_onPress();
            return 0;
        }
    }

    return 1;
}

void RegisterBinding(const char* command, const char* label, const char* defaultKey, const char* script) {
    s_bindings.push_back({ command, label, defaultKey, script });
}

void RegisterGlueKey(const char* cvar, const char* help, const char* defaultKey, PressFn onPress) {
    size_t slot = s_glueKeys.size();

    if (slot >= sizeof(s_slotHandlers) / sizeof(s_slotHandlers[0])) {
        return;
    }

    s_glueKeys.push_back({ cvar, ParseKey(defaultKey), onPress });
    CVars::Register(cvar, help, defaultKey, s_slotHandlers[slot]);
}

void Install() {
    if (s_installed) {
        return;
    }

    EventRegisterEx(EVENT_ID_KEYDOWN, OnKeyDown, nullptr, 20.0f);
    s_installed = true;
}

void LoadBindingCommands(CStatus* status) {
    CGUIBindings* bindings = CGUIBindings::s_bindings;

    if (!bindings || s_bindings.empty()) {
        return;
    }

    std::string xml = "<Bindings>";
    std::string names = std::string("BINDING_HEADER_") + kHeader + " = \"" + kHeaderLabel + "\"\n";

    for (size_t i = 0; i < s_bindings.size(); i++) {
        const Binding& binding = s_bindings[i];

        xml += std::string("<Binding name=\"") + binding.m_command + "\"";

        if (i == 0) {
            xml += std::string(" header=\"") + kHeader + "\"";
        }

        xml += std::string(">") + binding.m_script + "</Binding>";
        names += std::string("BINDING_NAME_") + binding.m_command + " = \"" + binding.m_label + "\"\n";
    }

    xml += "</Bindings>";

    if (XMLTree* tree = XMLTree_Load(xml.c_str(), static_cast<uint32_t>(xml.size()))) {
        for (XMLNode* node = XMLTree_GetRoot(tree)->m_child; node; node = node->m_next) {
            bindings->LoadBinding("HoTBindings", node, status);
        }

        XMLTree_Free(tree);
    }

    FrameScript_Execute(names.c_str(), "HoTBindings", nullptr);
}

void AddDefaultBindings() {
    CGUIBindings* bindings = CGUIBindings::s_bindings;

    if (!bindings) {
        return;
    }

    for (const Binding& binding : s_bindings) {
        if (binding.m_defaultKey && *binding.m_defaultKey) {
            bindings->Bind(BINDING_SET_DEFAULT, BINDING_MODE_0, binding.m_defaultKey, binding.m_command);
        }
    }
}

}
