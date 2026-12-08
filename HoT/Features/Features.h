#ifndef HOT_FEATURES_FEATURES_H
#define HOT_FEATURES_FEATURES_H

#include <cstdint>

struct lua_State;

namespace HoT {
class Module;
}

namespace HoT::Feature {

enum FeatureId : uint32_t {
    FEATURE_GEM_SYSTEM = 0,
    FEATURE_AOE_LOOT = 1,
    FEATURE_TRANSMOG = 2,
    FEATURE_PET_AUTO_LOOT = 3,
};

// Server toggled systems, false until the server sent its mask.
bool IsEnabled(uint32_t featureId);

Module* GetModule();

}

namespace HoT::CinematicSkip {

// Returns true when the cinematic was already watched and skipping is on, the server is told it completed.
bool SkipCinematic(int32_t cinematicId);
bool SkipMovie(uint32_t movieId);

// The server marks a sequence just before starting it; Escape then does not end it.
bool IsPlayingLocked();

Module* GetModule();

}

namespace HoT::CooldownRate {

// Resets the rate, called after Spell_C_ClearCooldowns.
void Forget();

// Called from CGCooldown::SetCooldown, OnLayerUpdate and the destructor to keep scaled cooldown frames in sync.
void OnCooldownSet(const void* frame, uint32_t start, uint32_t duration);
void OnCooldownUpdate(const void* frame, uint32_t& startTime);
void OnCooldownDestroyed(const void* frame);

Module* GetModule();

}

namespace HoT::Crafting {

bool IsOpen();

// Returns true when crafting took the click, called from Script_UseContainerItem with its (bag, slot) arguments.
bool HandleUseContainerItem(lua_State* L);

Module* GetModule();

}

namespace HoT::GameTele {
Module* GetModule();
}

namespace HoT::GroupFinder {
Module* GetModule();
}

namespace HoT::ItemGen {
Module* GetModule();
}

namespace HoT::ItemLevel {
Module* GetModule();
}

namespace HoT::LootWindow {

// The lootStayOpenWhileMoving setting.
bool StaysOpenWhileMoving();

Module* GetModule();

}

namespace HoT::Minigame {
Module* GetModule();
}

namespace HoT::MovementForce {
Module* GetModule();
}

namespace HoT::LFGQueueStatus {
Module* GetModule();
}

namespace HoT::CustomTutorial {
Module* GetModule();
}

namespace HoT::Codex {
Module* GetModule();
}

namespace HoT::Feast {
Module* GetModule();
}

namespace HoT::Ping {
Module* GetModule();
}

namespace HoT::PlayerSettings {
Module* GetModule();
}

namespace HoT::Talent {
Module* GetModule();
}

namespace HoT::TestFrame {
Module* GetModule();
}

namespace HoT::TowerDefence {
Module* GetModule();
}

namespace HoT::Transmog {
Module* GetModule();
}

#endif
