#pragma once
// TEST STUB — shadows src/core/session/ScreenStateManager.h for tst_spreadsheet_screen, which
// saves and restores the screen's state itself. The real one writes to the cache database.

namespace fincept {

namespace screens {
class IStatefulScreen;
}

class ScreenStateManager {
  public:
    static ScreenStateManager& instance() {
        static ScreenStateManager m;
        return m;
    }
    void notify_changed(screens::IStatefulScreen*) { ++changes; }
    int changes = 0;
};

} // namespace fincept
