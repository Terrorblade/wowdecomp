#ifndef HOT_CHARACTER_RANGEDLOOK_H
#define HOT_CHARACTER_RANGEDLOOK_H

#include <cstdint>

// A ranged weapon is held, loaded and fired like the look it shows. Only what is drawn changes, item rules keep the real type.
namespace HoT::RangedLook {

// Reads the real item type while in scope, for weapon skill lookups.
class ItemTypeScope {
    public:
    ItemTypeScope();
    ~ItemTypeScope();

    private:
    bool m_previous;
};

// Replaces the type of a ranged weapon with the type of the display it shows.
void Apply(uint32_t displayId, uint32_t& subclass, uint32_t& inventoryType);

}

#endif
