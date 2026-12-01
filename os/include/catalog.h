// The launcher catalog: built-in shell screens plus every visible .desktop
// application. Owned by screens/apps.cpp (the launcher) and shared with
// screens/home.cpp so tiles and the list never disagree. UI helper app_icon()
// keeps the glyph/badge rule in one place.
#pragma once

#include <stdint.h>
#include <string>
#include <vector>

#include "desktop.h"

struct Gfx;

struct AppEntry {
    std::string id;     // "player" for screens, "desktop:<file>.desktop" for apps
    std::string name;   // localized label
    std::string meta;   // second line: counter, path or "dillo · .desktop"
    std::string glyph;  // icon name; empty means draw a letter badge
    std::string exec;   // display-only argv rendering for .desktop entries
    std::string desktop_id = {}; // source DesktopApp id; empty for built-in screens
};

// Built-in screens first, then .desktop apps sorted by name. Rebuilt only when
// the .desktop scan reloads (see desktop::Catalog::generation()).
const std::vector<AppEntry> &app_catalog();
const AppEntry *app_entry(const std::string &id);
int app_catalog_count();

// Launch a trusted catalog .desktop entry through argv, optionally with a file.
// Returns false for a missing entry, an unsafe desktop file, invalid Exec, or
// a failed apphost launch. The caller owns the user-facing toast.
bool app_launch(const AppEntry &entry, const std::string &path = "");

// Icon name for a .desktop app from the known-names table; empty when the app
// should fall back to a letter badge.
std::string app_glyph(const DesktopApp &app);

// Draws the glyph, or a 1 px badge with the first letter for unknown apps.
// size is the icon box in px; the letter stays >= 12 px, so text stays legible.
void app_icon(Gfx &g, const std::string &glyph, const std::string &name,
              int x, int y, int size, uint16_t color);
void app_icon(Gfx &g, const AppEntry &entry, int x, int y, int size,
              uint16_t color);
