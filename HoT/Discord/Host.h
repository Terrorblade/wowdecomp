#ifndef HOT_DISCORD_HOST_H
#define HOT_DISCORD_HOST_H

// Finding the Discord SDK library and the Discord client on this OS.
namespace HoT::Discord::Host {

// The DiscordCreate export of the SDK library, nullptr while it cannot be loaded.
void* LoadCreateFunction();

// Skips the Core::Create attempt while no Discord client is running. Create must still use NoRequireDiscord, since the
// default flags end the game whenever Discord is half up, which happens while it is closing or still starting.
bool IsDiscordRunning();

}

#endif
