// AttachmentMenu.cpp — see AttachmentMenu.h.

#include "screens/ai_chat/AttachmentMenu.h"

#include "mcp/core/ScreenReadout.h"
#include "storage/repositories/PortfolioRepository.h"
#include "storage/repositories/WatchlistRepository.h"
#include "ui/widgets/MnemonicText.h"

#include <QCoreApplication>
#include <QMenu>
#include <QPointer>

namespace fincept::screens::aichat {

namespace {

QString am_tr(const char* text) {
    return QCoreApplication::translate("AttachmentMenu", text);
}

} // namespace

void fill_attachment_menu(QMenu* menu, Attachment::Kind kind, QWidget* from,
                          const std::function<void(const Attachment&)>& chosen) {
    menu->clear();
    const auto say = [menu](const QString& text) { menu->addAction(text)->setEnabled(false); };
    const auto offer = [menu, kind, chosen](const QString& name, const QString& id) {
        Attachment a;
        a.kind = kind;
        a.name = name;
        a.ref = id;
        QObject::connect(menu->addAction(ui::literal_ampersands(name)), &QAction::triggered, menu,
                         [chosen, a]() { chosen(a); });
    };
    // Small reads, only while the menu opens.
    if (kind == Attachment::Kind::Portfolio) {
        const auto r = PortfolioRepository::instance().list_portfolios();
        if (r.is_err())
            say(am_tr("Could not read the portfolios"));
        else if (r.value().isEmpty())
            say(am_tr("No portfolios yet"));
        else
            for (const auto& p : r.value())
                offer(p.name, p.id);
    } else if (kind == Attachment::Kind::Watchlist) {
        const auto r = WatchlistRepository::instance().list_all();
        if (r.is_err())
            say(am_tr("Could not read the watchlists"));
        else if (r.value().isEmpty())
            say(am_tr("No watchlists yet"));
        else
            for (const auto& w : r.value())
                offer(w.name, w.id);
    } else if (kind == Attachment::Kind::Screen) {
        const QVector<mcp::core::OpenScreen> open = mcp::core::open_screens(from);
        if (open.isEmpty())
            say(am_tr("No other screen is open"));
        for (const mcp::core::OpenScreen& s : open)
            offer(s.title, s.id);
    }
}

void add_attachment_submenus(QMenu* menu, QWidget* from, const std::function<void(const Attachment&)>& chosen) {
    const auto add = [menu, from, chosen](Attachment::Kind kind, const QString& title, const QString& tip) {
        QMenu* sub = menu->addMenu(title);
        sub->menuAction()->setToolTip(tip);
        sub->addAction(QStringLiteral("…"))->setEnabled(false); // an empty submenu would not open
        QPointer<QWidget> own(from);
        QObject::connect(sub, &QMenu::aboutToShow, menu,
                         [sub, kind, own, chosen]() { fill_attachment_menu(sub, kind, own, chosen); });
    };
    menu->setToolTipsVisible(true);
    add(Attachment::Kind::Screen, am_tr("Screen"), am_tr("What another open screen shows, as text"));
    add(Attachment::Kind::Portfolio, am_tr("Portfolio"), am_tr("Its positions, values and results"));
    add(Attachment::Kind::Watchlist, am_tr("Watchlist"), am_tr("Its symbols with the latest prices"));
}

} // namespace fincept::screens::aichat
