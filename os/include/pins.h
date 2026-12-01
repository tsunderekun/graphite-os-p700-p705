#pragma once
#include <string>
#include <vector>

// Home-screen pins, stored one id per line in ~/.config/graphite/pins.
// Definitions live in screens/apps.cpp; apps, edit and home share the state.
namespace gpins {

// The home screen draws the live now-playing tile plus this many app tiles:
// three rows of 2 x 212 px, 176 px tall, starting at y=224 on 480x800. The
// store enforces the same number, so a pin can never be added that home would
// not show (P2-05). The live "player" tile is counted separately.
constexpr int kMaxTiles = 6;

enum class Toggle {
    Added,     // the id was pinned
    Removed,   // the id was already pinned and is now gone
    Full,      // an app tile was requested while kMaxTiles are already pinned
};

const std::vector<std::string> &list();
bool has(const std::string &id);
Toggle toggle(const std::string &id);
void remove(const std::string &id);

// App tiles home can draw, in file order (the live player is not counted).
// A legacy file with extra ids keeps them: tile_count() can exceed kMaxTiles
// and overflow() reports how many tiles do not fit, so the editor can show
// and remove them instead of dropping them silently.
int tile_count();
int overflow();
bool full();

} // namespace gpins
