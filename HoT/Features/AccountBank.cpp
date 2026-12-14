#include <array>
#include <cctype>
#include <cstdio>
#include <string>
#include <vector>
#include "HoT/Core/Modules.h"
#include "HoT/Features/Features.h"
#include "HoT/Lua/Script.h"
#include "HoT/Net/Handlers.h"
#include "HoT/Net/Opcodes.h"
#include "HoT/Net/Packet.h"
#include "WoW/Source/Ui/GameUI.h"

namespace HoT::AccountBank {

static constexpr uint32_t MAX_TABS = 6;
static constexpr uint32_t TAB_SLOTS = 98;
static constexpr uint8_t SWAP_BANK_TO_BANK = 0;
static constexpr uint8_t SWAP_BANK_TO_CHAR = 1;
static constexpr uint8_t SWAP_CHAR_TO_BANK = 2;
static constexpr uint8_t SWAP_ITEM_TO_BANK = 3;
static constexpr uint8_t NULL_BAG = 0;
static constexpr uint8_t NULL_SLOT = 255;
static constexpr const char* ICON_PREFIX = "Interface\\Icons\\";
static constexpr const char* DEFAULT_ICON = "INV_Misc_Bag_10_Blue";

struct Slot {
    uint32_t itemId = 0;
    uint32_t count = 0;
    uint32_t enchant = 0;
    std::array<uint32_t, 3> gems = {};
    int32_t randomProperty = 0;
    uint32_t suffixFactor = 0;
};

struct Tab {
    std::string name;
    std::string icon;
    uint8_t sections = 0;
    uint32_t nextSectionCost = 0;
    std::array<Slot, TAB_SLOTS> slots = {};
};

static bool s_open = false;
static uint32_t s_maxTabs = 0;
static uint32_t s_numSections = 0;
static uint32_t s_sectionSlots = 0;
static uint32_t s_sectionCurrencyItem = 0;
static uint32_t s_sectionCurrencyOwned = 0;
static uint32_t s_tabCurrencyItem = 0;
static uint32_t s_tabCurrencyOwned = 0;
static uint32_t s_tabCost = 0;
static std::vector<Tab> s_tabs;

static void Reset() {
    s_open = false;
    s_maxTabs = 0;
    s_numSections = 0;
    s_sectionSlots = 0;
    s_sectionCurrencyItem = 0;
    s_sectionCurrencyOwned = 0;
    s_tabCurrencyItem = 0;
    s_tabCurrencyOwned = 0;
    s_tabCost = 0;
    s_tabs.clear();
}

static uint32_t NumberArg(lua_State* L, int32_t index) {
    if (lua_gettop(L) < index || !lua_isnumber(L, index)) {
        return 0;
    }

    double value = lua_tonumber(L, index);
    return value < 1.0 ? 0 : static_cast<uint32_t>(value);
}

static bool HasArg(lua_State* L, int32_t index) {
    return lua_gettop(L) >= index && lua_isnumber(L, index);
}

static Tab* TabArg(lua_State* L, int32_t index, uint8_t& tabId) {
    uint32_t tab = NumberArg(L, index);

    if (!tab || tab > s_tabs.size()) {
        return nullptr;
    }

    tabId = static_cast<uint8_t>(tab - 1);
    return &s_tabs[tabId];
}

static bool SlotArg(lua_State* L, int32_t index, uint8_t& slotId) {
    uint32_t slot = NumberArg(L, index);

    if (!slot || slot > TAB_SLOTS) {
        return false;
    }

    slotId = static_cast<uint8_t>(slot - 1);
    return true;
}

static bool ContainerToServer(int32_t bag, int32_t slot, uint8_t& serverBag, uint8_t& serverSlot) {
    if (slot < 1) {
        return false;
    }

    if (bag == 0) {
        if (slot > 16) {
            return false;
        }

        serverBag = 255;
        serverSlot = static_cast<uint8_t>(23 + slot - 1);
        return true;
    }

    if (bag >= 1 && bag <= 4) {
        serverBag = static_cast<uint8_t>(19 + bag - 1);
        serverSlot = static_cast<uint8_t>(slot - 1);
        return true;
    }

    if (bag == -1) {
        if (slot > 28) {
            return false;
        }

        serverBag = 255;
        serverSlot = static_cast<uint8_t>(39 + slot - 1);
        return true;
    }

    if (bag >= 5 && bag <= 11) {
        serverBag = static_cast<uint8_t>(67 + bag - 5);
        serverSlot = static_cast<uint8_t>(slot - 1);
        return true;
    }

    if (bag == -2) {
        if (slot > 32) {
            return false;
        }

        serverBag = 255;
        serverSlot = static_cast<uint8_t>(86 + slot - 1);
        return true;
    }

    return false;
}

static std::string IconPath(const std::string& icon) {
    return std::string(ICON_PREFIX) + (icon.empty() ? DEFAULT_ICON : icon);
}

static std::string IconName(const char* text) {
    std::string icon = text ? text : "";
    size_t prefix = std::char_traits<char>::length(ICON_PREFIX);

    if (icon.size() >= prefix) {
        bool match = true;

        for (size_t i = 0; i < prefix; i++) {
            if (std::tolower(static_cast<unsigned char>(icon[i])) != std::tolower(static_cast<unsigned char>(ICON_PREFIX[i]))) {
                match = false;
                break;
            }
        }

        if (match) {
            icon = icon.substr(prefix);
        }
    }

    return icon;
}

static int32_t Packet_SMSG_ACCOUNT_BANK_INFO(void* param, NETMESSAGE msgId, uint32_t time, CDataStore* msg) {
    bool open = false;

    {
        Net::Packet packet(msg);
        open = packet.GetUInt8() != 0;
        s_maxTabs = packet.GetUInt8();
        s_numSections = packet.GetUInt8();
        s_sectionSlots = packet.GetUInt8();
        s_sectionCurrencyItem = packet.GetUInt32();
        s_sectionCurrencyOwned = packet.GetUInt32();
        s_tabCurrencyItem = packet.GetUInt32();
        s_tabCurrencyOwned = packet.GetUInt32();
        s_tabCost = packet.GetUInt32();

        uint32_t count = packet.GetUInt8();

        if (count > MAX_TABS) {
            count = MAX_TABS;
        }

        if (open) {
            s_tabs.clear();
        }

        s_tabs.resize(count);

        for (uint32_t i = 0; i < count && packet.CanRead(3); i++) {
            char text[128] = {};
            packet.GetString(text, sizeof(text));
            s_tabs[i].name = text;
            packet.GetString(text, sizeof(text));
            s_tabs[i].icon = text;
            s_tabs[i].sections = packet.GetUInt8();
            s_tabs[i].nextSectionCost = packet.GetUInt32();
        }
    }

    if (open) {
        s_open = true;
        Lua::SignalEvent("HOT_ACCOUNT_BANK_OPEN", nullptr);
    } else {
        Lua::SignalEvent("HOT_ACCOUNT_BANK_TABS_UPDATE", nullptr);
    }

    return 1;
}

static int32_t Packet_SMSG_ACCOUNT_BANK_SLOTS(void* param, NETMESSAGE msgId, uint32_t time, CDataStore* msg) {
    uint32_t tabId = 0;

    {
        Net::Packet packet(msg);
        tabId = packet.GetUInt8();
        bool full = packet.GetUInt8() != 0;
        uint32_t count = packet.GetUInt8();

        if (tabId >= s_tabs.size()) {
            return 1;
        }

        Tab& tab = s_tabs[tabId];

        if (full) {
            tab.slots = {};
        }

        for (uint32_t i = 0; i < count && packet.CanRead(5); i++) {
            uint32_t slotId = packet.GetUInt8();
            Slot slot;
            slot.itemId = packet.GetUInt32();

            if (slot.itemId) {
                slot.count = packet.GetUInt32();
                slot.enchant = packet.GetUInt32();

                for (uint32_t& gem : slot.gems) {
                    gem = packet.GetUInt32();
                }

                slot.randomProperty = packet.GetInt32();
                slot.suffixFactor = packet.GetUInt32();
            }

            if (slotId < TAB_SLOTS) {
                tab.slots[slotId] = slot;
            }
        }
    }

    Lua::SignalEvent("HOT_ACCOUNT_BANK_SLOTS_UPDATE", "%u", tabId + 1);
    return 1;
}

static int32_t Packet_SMSG_ACCOUNT_BANK_RESULT(void* param, NETMESSAGE msgId, uint32_t time, CDataStore* msg) {
    uint32_t code = 0;

    {
        Net::Packet packet(msg);
        code = packet.GetUInt8();
    }

    Lua::SignalEvent("HOT_ACCOUNT_BANK_RESULT", "%u", code);
    return 1;
}

static int32_t Packet_SMSG_ACCOUNT_BANK_CLOSE(void* param, NETMESSAGE msgId, uint32_t time, CDataStore* msg) {
    {
        Net::Packet packet(msg);
    }

    s_open = false;
    Lua::SignalEvent("HOT_ACCOUNT_BANK_CLOSE", nullptr);
    return 1;
}

static int32_t Script_OpenAccountBank(lua_State* L) {
    Net::Packet(Net::CMSG_ACCOUNT_BANK_OPEN).Send();
    return 0;
}

static int32_t Script_CloseAccountBank(lua_State* L) {
    s_open = false;
    return 0;
}

static int32_t Script_IsAccountBankOpen(lua_State* L) {
    lua_pushboolean(L, s_open ? 1 : 0);
    return 1;
}

static int32_t Script_GetAccountBankInfo(lua_State* L) {
    if (!s_open) {
        return 0;
    }

    lua_pushnumber(L, static_cast<double>(s_tabs.size()));
    lua_pushnumber(L, s_maxTabs);
    lua_pushnumber(L, s_numSections);
    lua_pushnumber(L, s_sectionSlots);
    lua_pushnumber(L, s_sectionCurrencyItem);
    lua_pushnumber(L, s_sectionCurrencyOwned);
    lua_pushnumber(L, s_tabCurrencyItem);
    lua_pushnumber(L, s_tabCurrencyOwned);
    lua_pushnumber(L, s_tabCost);
    return 9;
}

static int32_t Script_GetAccountBankTabInfo(lua_State* L) {
    uint8_t tabId = 0;
    Tab* tab = TabArg(L, 1, tabId);

    if (!tab) {
        return 0;
    }

    uint32_t unlocked = 0;

    for (uint32_t i = 0; i < s_numSections; i++) {
        if (tab->sections & (1u << i)) {
            unlocked++;
        }
    }

    std::string icon = IconPath(tab->icon);
    lua_pushstring(L, tab->name.c_str());
    lua_pushstring(L, icon.c_str());
    lua_pushnumber(L, unlocked);
    lua_pushnumber(L, tab->nextSectionCost);
    return 4;
}

static int32_t Script_IsAccountBankSectionUnlocked(lua_State* L) {
    uint8_t tabId = 0;
    Tab* tab = TabArg(L, 1, tabId);
    uint32_t section = NumberArg(L, 2);

    lua_pushboolean(L, (tab && section && section <= s_numSections && (tab->sections & (1u << (section - 1)))) ? 1 : 0);
    return 1;
}

static int32_t Script_GetAccountBankItemInfo(lua_State* L) {
    uint8_t tabId = 0;
    uint8_t slotId = 0;
    Tab* tab = TabArg(L, 1, tabId);

    if (!tab || !SlotArg(L, 2, slotId)) {
        return 0;
    }

    const Slot& slot = tab->slots[slotId];

    if (!slot.itemId) {
        return 0;
    }

    char link[128];
    std::snprintf(link, sizeof(link), "item:%u:%u:%u:%u:%u:0:%d:%u:0", slot.itemId, slot.enchant, slot.gems[0], slot.gems[1], slot.gems[2], slot.randomProperty, slot.suffixFactor);

    lua_pushnumber(L, slot.itemId);
    lua_pushnumber(L, slot.count);
    lua_pushstring(L, link);
    return 3;
}

static int32_t Script_AccountBankMoveItem(lua_State* L) {
    uint8_t tabId = 0;
    uint8_t slotId = 0;
    uint8_t destTabId = 0;
    uint8_t destSlotId = 0;

    if (!s_open || !TabArg(L, 1, tabId) || !SlotArg(L, 2, slotId) || !TabArg(L, 3, destTabId) || !SlotArg(L, 4, destSlotId)) {
        return 0;
    }

    Net::Packet packet(Net::CMSG_ACCOUNT_BANK_SWAP);
    packet.PutUInt8(SWAP_BANK_TO_BANK);
    packet.PutUInt8(tabId);
    packet.PutUInt8(slotId);
    packet.PutUInt8(destTabId);
    packet.PutUInt8(destSlotId);
    packet.PutUInt32(NumberArg(L, 5));
    packet.Send();
    return 0;
}

static int32_t Script_AccountBankWithdrawItem(lua_State* L) {
    uint8_t tabId = 0;
    uint8_t slotId = 0;

    if (!s_open || !TabArg(L, 1, tabId) || !SlotArg(L, 2, slotId)) {
        return 0;
    }

    uint8_t bag = NULL_BAG;
    uint8_t bagSlot = NULL_SLOT;

    if (HasArg(L, 3) && HasArg(L, 4)) {
        if (!ContainerToServer(static_cast<int32_t>(lua_tonumber(L, 3)), static_cast<int32_t>(lua_tonumber(L, 4)), bag, bagSlot)) {
            return 0;
        }
    }

    Net::Packet packet(Net::CMSG_ACCOUNT_BANK_SWAP);
    packet.PutUInt8(SWAP_BANK_TO_CHAR);
    packet.PutUInt8(tabId);
    packet.PutUInt8(slotId);
    packet.PutUInt8(bag);
    packet.PutUInt8(bagSlot);
    packet.PutUInt32(NumberArg(L, 5));
    packet.Send();
    return 0;
}

static int32_t Script_AccountBankDepositItem(lua_State* L) {
    uint8_t bag = 0;
    uint8_t bagSlot = 0;
    uint8_t tabId = 0;
    uint8_t slotId = NULL_SLOT;

    if (!s_open || !HasArg(L, 1) || !HasArg(L, 2) || !TabArg(L, 3, tabId)) {
        return 0;
    }

    if (!ContainerToServer(static_cast<int32_t>(lua_tonumber(L, 1)), static_cast<int32_t>(lua_tonumber(L, 2)), bag, bagSlot)) {
        return 0;
    }

    if (HasArg(L, 4) && !SlotArg(L, 4, slotId)) {
        return 0;
    }

    Net::Packet packet(Net::CMSG_ACCOUNT_BANK_SWAP);
    packet.PutUInt8(SWAP_CHAR_TO_BANK);
    packet.PutUInt8(bag);
    packet.PutUInt8(bagSlot);
    packet.PutUInt8(tabId);
    packet.PutUInt8(slotId);
    packet.PutUInt32(NumberArg(L, 5));
    packet.Send();
    return 0;
}

static int32_t Script_AccountBankDepositCursorItem(lua_State* L) {
    uint8_t tabId = 0;
    uint8_t slotId = NULL_SLOT;

    if (!s_open || !TabArg(L, 1, tabId)) {
        lua_pushboolean(L, 0);
        return 1;
    }

    if (HasArg(L, 2) && !SlotArg(L, 2, slotId)) {
        lua_pushboolean(L, 0);
        return 1;
    }

    WOWGUID item = CGGameUI::GetCursorItem();

    if (!item) {
        lua_pushboolean(L, 0);
        return 1;
    }

    int32_t split = CGGameUI::m_stackSplit;

    Net::Packet packet(Net::CMSG_ACCOUNT_BANK_SWAP);
    packet.PutUInt8(SWAP_ITEM_TO_BANK);
    packet.PutUInt64(item.m_guid);
    packet.PutUInt8(tabId);
    packet.PutUInt8(slotId);
    packet.PutUInt32(split > 0 ? static_cast<uint32_t>(split) : 0);
    packet.Send();

    CGGameUI::ClearCursor(1, 1);
    lua_pushboolean(L, 1);
    return 1;
}

static int32_t Script_BuyAccountBankTab(lua_State* L) {
    if (!s_open) {
        return 0;
    }

    Net::Packet(Net::CMSG_ACCOUNT_BANK_BUY_TAB).Send();
    return 0;
}

static int32_t Script_BuyAccountBankSection(lua_State* L) {
    uint8_t tabId = 0;
    uint32_t section = NumberArg(L, 2);

    if (!s_open || !TabArg(L, 1, tabId) || !section || section > s_numSections) {
        return 0;
    }

    Net::Packet packet(Net::CMSG_ACCOUNT_BANK_BUY_SECTION);
    packet.PutUInt8(tabId);
    packet.PutUInt8(static_cast<uint8_t>(section - 1));
    packet.Send();
    return 0;
}

static int32_t Script_SetAccountBankTabInfo(lua_State* L) {
    uint8_t tabId = 0;

    if (!s_open || !TabArg(L, 1, tabId) || lua_gettop(L) < 3) {
        return 0;
    }

    const char* name = lua_tolstring(L, 2, nullptr);
    std::string icon = IconName(lua_tolstring(L, 3, nullptr));

    Net::Packet packet(Net::CMSG_ACCOUNT_BANK_SET_TAB_INFO);
    packet.PutUInt8(tabId);
    packet.PutString(name ? name : "");
    packet.PutString(icon.c_str());
    packet.Send();
    return 0;
}

class AccountBankModule : public Module {
    public:
    const char* Name() const override {
        return "AccountBank";
    }

    void OnInitializeGlobal() override {
        Net::RegisterWorldHandler(Net::SMSG_ACCOUNT_BANK_INFO, Packet_SMSG_ACCOUNT_BANK_INFO);
        Net::RegisterWorldHandler(Net::SMSG_ACCOUNT_BANK_SLOTS, Packet_SMSG_ACCOUNT_BANK_SLOTS);
        Net::RegisterWorldHandler(Net::SMSG_ACCOUNT_BANK_RESULT, Packet_SMSG_ACCOUNT_BANK_RESULT);
        Net::RegisterWorldHandler(Net::SMSG_ACCOUNT_BANK_CLOSE, Packet_SMSG_ACCOUNT_BANK_CLOSE);

        Lua::RegisterFunction("OpenAccountBank", Script_OpenAccountBank);
        Lua::RegisterFunction("CloseAccountBank", Script_CloseAccountBank);
        Lua::RegisterFunction("IsAccountBankOpen", Script_IsAccountBankOpen);
        Lua::RegisterFunction("GetAccountBankInfo", Script_GetAccountBankInfo);
        Lua::RegisterFunction("GetAccountBankTabInfo", Script_GetAccountBankTabInfo);
        Lua::RegisterFunction("IsAccountBankSectionUnlocked", Script_IsAccountBankSectionUnlocked);
        Lua::RegisterFunction("GetAccountBankItemInfo", Script_GetAccountBankItemInfo);
        Lua::RegisterFunction("AccountBankMoveItem", Script_AccountBankMoveItem);
        Lua::RegisterFunction("AccountBankWithdrawItem", Script_AccountBankWithdrawItem);
        Lua::RegisterFunction("AccountBankDepositItem", Script_AccountBankDepositItem);
        Lua::RegisterFunction("AccountBankDepositCursorItem", Script_AccountBankDepositCursorItem);
        Lua::RegisterFunction("BuyAccountBankTab", Script_BuyAccountBankTab);
        Lua::RegisterFunction("BuyAccountBankSection", Script_BuyAccountBankSection);
        Lua::RegisterFunction("SetAccountBankTabInfo", Script_SetAccountBankTabInfo);
    }

    void OnScriptsLoaded(Lua::State state) override {
        if (state == Lua::State::Glue) {
            Reset();
        }
    }
};

Module* GetModule() {
    static AccountBankModule module;
    return &module;
}

}
