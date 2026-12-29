#pragma once
// TEST STUB — shadows src/auth/InactivityGuard.h for tst_notifications_ui: the locked state only.

namespace fincept::auth {

class InactivityGuard {
  public:
    static InactivityGuard& instance() {
        static InactivityGuard g;
        return g;
    }
    bool is_terminal_locked() const { return locked; }

    bool locked = false;
};

} // namespace fincept::auth
