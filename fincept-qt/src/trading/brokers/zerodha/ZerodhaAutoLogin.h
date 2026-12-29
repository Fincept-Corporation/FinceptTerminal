#pragma once
// Signs in on Kite's own pages the way a browser does: user id and password, the code a TOTP app
// would show, and then the page that sends people back to the app they came from, with the request
// token in its address. For accounts that keep their password and TOTP secret here, to be signed in
// anew every morning.
//
// Blocks in a QEventLoop: worker threads only. Covered by tests/tst_broker_zerodha.cpp.

#include <QByteArray>
#include <QString>
#include <QUrl>

#include <functional>

namespace fincept::trading::zerodha {

/// A page as it came; where it sends the browser on to is not followed.
struct KitePage {
    int status = 0; // 0: it never came, and `error` says why
    QByteArray body{};
    QUrl moved_to{};
    QString error{};
};

/// Opens `url`, with `form` posted to it when there is one; cookies last from page to page.
using KiteBrowser = std::function<KitePage(const QUrl& url, const QByteArray& form)>;

struct KiteSignIn {
    QString request_token{};
    QString error{}; // why there is none
};

/// `progress` hears what is going on. `browser` is for tests; without one the real pages are opened.
KiteSignIn kite_sign_in(const QString& user_id, const QString& password, const QString& api_key,
                        const QString& totp_secret, const std::function<void(const QString&)>& progress = {},
                        const KiteBrowser& browser = {});

} // namespace fincept::trading::zerodha
