#pragma once

namespace lock_guard {
enum class Action { Home, Power, Tasks, Back, Long, Other };
enum class ScreenState { Active, Dim, Locked };

constexpr bool pin_blocks_navigation(bool pin_enabled, bool verified,
                                     bool lock_top, Action action) {
    return pin_enabled && lock_top && !verified && action != Action::Other &&
           action != Action::Power;
}

constexpr bool pin_allows_action(bool pin_enabled, bool verified,
                                 bool lock_top, Action action) {
    return !pin_enabled || verified || !lock_top || action == Action::Power ||
           action == Action::Other;
}

constexpr bool swallow_touch(ScreenState state, bool burst_already_awake) {
    // Only a truly dark screen (Locked, backlight 0) swallows the wake burst.
    // Dim is still readable and interactive; gating it makes the UI feel dead.
    return state == ScreenState::Locked && !burst_already_awake;
}

constexpr bool unlock_swipe(bool pin_enabled, int dx, int dy, bool completed) {
    return !pin_enabled && completed && dy <= -96 &&
           (dy < 0 ? -dy : dy) > (dx < 0 ? -dx : dx);
}

struct ScreenView;
void lock_complete_swipe(ScreenView *screen, int x, int y);
}
