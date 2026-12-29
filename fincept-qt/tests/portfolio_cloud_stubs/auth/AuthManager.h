// Stand-in for src/auth/AuthManager.h in tst_portfolio_cloud: the signed-in account, as the test sets it.
#pragma once

namespace fincept::auth {

struct CloudTestSession {
    struct {
        int id = 1;
    } user_info;
    bool authenticated = true;
};

class AuthManager {
  public:
    static AuthManager& instance() {
        static AuthManager s;
        return s;
    }
    const CloudTestSession& session() const { return current; }
    CloudTestSession current;
};

} // namespace fincept::auth
