#include "lock_guard.h"
#include <cassert>
#include <initializer_list>

int main() {
    using namespace lock_guard;
    const Action nav[] = {Action::Home, Action::Tasks, Action::Back, Action::Long};
    const ScreenState states[] = {ScreenState::Active, ScreenState::Dim,
                                  ScreenState::Locked};
    const int distances[] = {20, 96, 120};
    for (bool pin : {false, true}) {
        for (ScreenState s : states) {
            assert(swallow_touch(s, false) == (s == ScreenState::Locked));
            assert(!swallow_touch(s, true));
            for (int d : distances) {
                assert(unlock_swipe(pin, 0, -d, true) == (!pin && d >= 96));
                assert(!unlock_swipe(pin, 0, d, true));
                assert(!unlock_swipe(pin, d, 0, true));
            }
            assert(!unlock_swipe(pin, 0, 0, true));
            assert(!unlock_swipe(pin, 0, -120, false));
            for (Action a : nav)
                assert(pin_blocks_navigation(pin, false, true, a) == pin);
            assert(!pin_blocks_navigation(pin, false, true, Action::Power));
            assert(pin_allows_action(pin, false, true, Action::Power));
            assert(pin_allows_action(pin, false, true, Action::Other));
            assert(pin_allows_action(pin, false, true, Action::Home) == !pin);
        }
        assert(!pin_blocks_navigation(pin, true, true, Action::Home));
        assert(!pin_blocks_navigation(pin, false, false, Action::Home));
    }
}
