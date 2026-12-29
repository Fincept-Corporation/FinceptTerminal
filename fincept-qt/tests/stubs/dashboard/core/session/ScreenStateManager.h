#pragma once
// TEST STUB — shadows src/core/session/ScreenStateManager.h for tst_dashboard_screen: counts the
// changes a dashboard reports. The real one writes the panel's state to the cache database.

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
