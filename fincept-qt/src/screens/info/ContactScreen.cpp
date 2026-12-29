#include "screens/info/ContactScreen.h"

#include "core/config/Brand.h"
#include "core/events/EventBus.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/EnterprisePromo.h"

#include <QDesktopServices>
#include <QEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMetaMethod>
#include <QPushButton>
#include <QScrollArea>
#include <QShowEvent>
#include <QUrl>
#include <QVBoxLayout>

namespace fincept::screens {

using namespace fincept::ui;

// ── Style constants ──────────────────────────────────────────────────────────

static QString PANEL() {
    return QString("background: %1; border: 1px solid %2; border-radius: 2px;")
        .arg(colors::BG_SURFACE(), colors::BORDER_DIM());
}

// The user's font as a stylesheet declaration, for labels that set their own size.
static QString MF() {
    return QStringLiteral("font-family:%1;").arg(QString(fonts::DATA_FAMILY));
}

static QLabel* make_header(const QString& icon, const QString& title, const QString& icon_color) {
    auto* lbl = new QLabel(QString("%1  %2").arg(icon, title));
    lbl->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(-3) + "px; font-weight: bold; letter-spacing: 0.5px; "
                               "background: %2; padding: 10px 14px; border-bottom: 1px solid %3; %4")
                           .arg(icon_color, colors::BG_RAISED(), colors::BORDER_DIM(), MF()));
    return lbl;
}

/// `url` (optional) turns the value into a link that opens in the browser.
static QWidget* make_contact_card(const QString& title, const QString& value, const QString& detail,
                                  const QString& url = {}) {
    auto* card = new QWidget(nullptr);
    card->setStyleSheet(PANEL());
    auto* vl = new QVBoxLayout(card);
    vl->setContentsMargins(14, 12, 14, 12);
    vl->setSpacing(4);

    auto* t = new QLabel(title);
    t->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(-4) + "px; font-weight: bold; "
                             "letter-spacing: 0.5px; background: transparent; %2")
                         .arg(colors::TEXT_SECONDARY(), MF()));
    vl->addWidget(t);

    auto* v = new QLabel;
    if (url.isEmpty()) {
        v->setText(value);
    } else {
        v->setTextFormat(Qt::RichText);
        // Drawn in the palette's link colour (the theme's CYAN), so the link
        // follows a theme switch without rebuilding the rich text.
        v->setText(QStringLiteral("<a href=\"%1\" style=\"text-decoration:none;\">%2</a>")
                       .arg(url.toHtmlEscaped(), value.toHtmlEscaped()));
        v->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
        v->setCursor(Qt::PointingHandCursor);
        v->setToolTip(url);
        QObject::connect(v, &QLabel::linkActivated, v, [](const QString& link) { enterprise::open_url(link); });
    }
    v->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(-1) + "px; font-weight: 600; background: transparent; %2")
                         .arg(colors::TEXT_PRIMARY(), MF()));
    vl->addWidget(v);

    auto* d = new QLabel(detail);
    d->setStyleSheet(
        QString("color: %1; font-size: " + fincept::ui::fonts::px(-3) + "px; background: transparent; %2").arg(colors::TEXT_TERTIARY(), MF()));
    d->setWordWrap(true);
    vl->addWidget(d);
    vl->addStretch(); // beside a taller card the texts stay together at the top

    return card;
}

// ── Constructor ──────────────────────────────────────────────────────────────

ContactScreen::ContactScreen(QWidget* parent) : QWidget(parent) {
    setStyleSheet(QString("QWidget#ContactRoot { background: %1; }").arg(colors::BG_BASE()));
    setObjectName("ContactRoot");

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    scroll_ = new QScrollArea;
    scroll_->setWidgetResizable(true);
    scroll_->setStyleSheet("QScrollArea { border: none; background: transparent; }");
    root->addWidget(scroll_, 1);
    // The page itself is built on first show (see showEvent): this screen is
    // constructed eagerly for the pre-login info stack, and a full page of
    // labels with per-widget stylesheets is wasted work for a screen that is
    // usually never opened.
}

void ContactScreen::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (!page_built_) {
        page_built_ = true;
        scroll_->setWidget(build_page());
    }
}

// ── Re-translation ────────────────────────────────────────────────────────────
// Static-content screen with no live state — on language change we rebuild
// the page from scratch rather than caching every label/button as a member.
// QScrollArea::setWidget() takes ownership and deletes the previous content.

void ContactScreen::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange && scroll_ && page_built_) {
        scroll_->setWidget(build_page());
    }
    QWidget::changeEvent(event);
}

// ── Page builder ──────────────────────────────────────────────────────────────

QWidget* ContactScreen::build_page() {
    auto* page = new QWidget(this);
    page->setStyleSheet(QString("background: %1;").arg(colors::BG_BASE()));
    auto* vl = new QVBoxLayout(page);
    vl->setContentsMargins(24, 24, 24, 24);
    vl->setSpacing(12);

    // The pre-login info stack connects navigate_back to "return to login". A
    // docked copy (opened from the Help menu once signed in) has no listener, so
    // a BACK button there would be dead — omit it and let the dock tab's own
    // close button do the job.
    const bool in_auth_stack = isSignalConnected(QMetaMethod::fromSignal(&ContactScreen::navigate_back));

    // ── Header ───────────────────────────────────────────────────────────────
    if (in_auth_stack) {
        auto* back_btn = new QPushButton(tr("< BACK"));
        back_btn->setCursor(Qt::PointingHandCursor);
        back_btn->setStyleSheet(QString("QPushButton { color: %1; background: transparent; border: none; "
                                        "font-size: " + fincept::ui::fonts::px(-2) + "px; %2 } QPushButton:hover { color: %3; }")
                                    .arg(colors::TEXT_SECONDARY(), MF(), colors::TEXT_PRIMARY()));
        connect(back_btn, &QPushButton::clicked, this, &ContactScreen::navigate_back);
        vl->addWidget(back_btn, 0, Qt::AlignLeft);
    }

    auto* title = new QLabel(tr("CONTACT US"));
    title->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(6) + "px; font-weight: 700; letter-spacing: 1px; "
                                 "background: transparent; %2")
                             .arg(colors::AMBER(), MF()));
    vl->addWidget(title);

    auto* subtitle = new QLabel(tr("Get in touch with our team"));
    subtitle->setStyleSheet(
        QString("color: %1; font-size: " + fincept::ui::fonts::px(-1) + "px; background: transparent; %2").arg(colors::TEXT_TERTIARY(), MF()));
    vl->addWidget(subtitle);

    vl->addSpacing(8);

    // ── Contact Information ──────────────────────────────────────────────────
    {
        auto* panel = new QWidget(this);
        panel->setStyleSheet(PANEL());
        auto* pvl = new QVBoxLayout(panel);
        pvl->setContentsMargins(0, 0, 0, 0);
        pvl->setSpacing(0);

        pvl->addWidget(make_header("@", tr("CONTACT INFORMATION"), colors::AMBER));

        auto* body = new QWidget(this);
        body->setStyleSheet("background: transparent;");
        auto* grid = new QGridLayout(body);
        grid->setContentsMargins(14, 12, 14, 12);
        grid->setSpacing(10);
        grid->setColumnStretch(0, 1);
        grid->setColumnStretch(1, 1);

        // Brand/contact values (email, handles, company name) are shown verbatim
        // — not translated.
        //
        // Only channels that actually exist are listed. The previous version
        // advertised a "+1-800-FINCEPT" phone line, staffed weekend support
        // hours, a "response within 4-6 hours" SLA and a New York office —
        // none of which are documented anywhere in this project. Publishing
        // unreachable contact details on a contact page is worse than
        // publishing none.
        grid->addWidget(make_contact_card(tr("EMAIL SUPPORT"), brand::kSupportEmail, tr("Primary support channel"),
                                          brand::support_mailto()),
                        0, 0);
        grid->addWidget(make_contact_card(tr("COMMUNITY"), "discord.gg/ae87a8ygbN", tr("Discussion and peer help"),
                                          QStringLiteral("https://discord.gg/ae87a8ygbN")),
                        0, 1);
        grid->addWidget(
            make_contact_card(tr("ISSUE TRACKER"), "github.com/Fincept-Corporation/FinceptTerminal",
                              tr("Bug reports and feature requests"),
                              QStringLiteral("https://github.com/Fincept-Corporation/FinceptTerminal/issues")),
            1, 0);
        grid->addWidget(make_contact_card(tr("IN-APP TICKETS"), tr("Support tab"),
                                          tr("Open a tracked ticket from inside the terminal")),
                        1, 1);
        grid->addWidget(make_contact_card(tr("WEBSITE"), brand::kWebsiteName,
                                          tr("Editions, plans and the manual of the private edition"),
                                          enterprise::url_with_ref(brand::kWebsiteUrl, QStringLiteral("contact"))),
                        2, 0);
        grid->addWidget(make_contact_card(tr("FINCEPT TERMINAL ENTERPRISE"), tr("Discuss custom requirements ↗"),
                                          enterprise::pitch_line() + QLatin1Char(' ') +
                                              tr("It has its own account and its own support. For partnerships "
                                                 "write to %1.")
                                                  .arg(brand::kSupportEmail),
                                          enterprise::meeting_url()),
                        2, 1);

        pvl->addWidget(body);
        vl->addWidget(panel);
    }

    // ── Quick Actions ────────────────────────────────────────────────────────
    {
        auto* panel = new QWidget(this);
        panel->setStyleSheet(PANEL());
        auto* pvl = new QVBoxLayout(panel);
        pvl->setContentsMargins(0, 0, 0, 0);
        pvl->setSpacing(0);

        pvl->addWidget(make_header(">>", tr("QUICK ACTIONS"), colors::CYAN));

        auto* body = new QWidget(this);
        body->setStyleSheet("background: transparent;");
        auto* hl = new QHBoxLayout(body);
        hl->setContentsMargins(14, 12, 14, 12);
        hl->setSpacing(10);

        auto make_action = [](const QString& text) {
            auto* btn = new QPushButton(text);
            btn->setMinimumHeight(36);
            btn->setCursor(Qt::PointingHandCursor);
            btn->setStyleSheet(QString("QPushButton { background: %1; color: %2; border: 1px solid %3; "
                                       "border-radius: 2px; padding: 8px 16px; font-size: " + fincept::ui::fonts::px(-2) + "px; "
                                       "}"
                                       "QPushButton:hover { background: %4; color: %5; }")
                                   .arg(colors::BG_RAISED(), colors::CYAN(), colors::BORDER_DIM(), colors::BG_HOVER(),
                                        colors::TEXT_PRIMARY()));
            return btn;
        };

        auto* email_btn = make_action(tr("Send Email"));
        email_btn->setAccessibleName(tr("Send an email to support"));
        connect(email_btn, &QPushButton::clicked, this,
                []() { QDesktopServices::openUrl(QUrl(brand::support_mailto())); });
        hl->addWidget(email_btn);

        auto* discord_btn = make_action(tr("Join Discord"));
        discord_btn->setAccessibleName(tr("Open the Fincept Discord server"));
        connect(discord_btn, &QPushButton::clicked, this,
                []() { QDesktopServices::openUrl(QUrl("https://discord.gg/ae87a8ygbN")); });
        hl->addWidget(discord_btn);

        auto* github_btn = make_action(tr("GitHub Issues"));
        github_btn->setAccessibleName(tr("Open the GitHub issue tracker"));
        connect(github_btn, &QPushButton::clicked, this, []() {
            QDesktopServices::openUrl(QUrl("https://github.com/Fincept-Corporation/FinceptTerminal/issues"));
        });
        hl->addWidget(github_btn);

        // Signed in (docked copy): the "IN-APP TICKETS" channel above is one click
        // away, so offer it instead of leaving it as a description.
        if (!in_auth_stack) {
            auto* tickets_btn = make_action(tr("Open Support Tab"));
            tickets_btn->setAccessibleName(tr("Open the in-app support tickets tab"));
            connect(tickets_btn, &QPushButton::clicked, this, []() {
                EventBus::instance().publish(QStringLiteral("nav.switch_screen"),
                                             QVariantMap{{QStringLiteral("screen_id"), QStringLiteral("support")}});
            });
            hl->addWidget(tickets_btn);
        }

        hl->addStretch();
        setTabOrder(email_btn, discord_btn);
        setTabOrder(discord_btn, github_btn);
        pvl->addWidget(body);
        vl->addWidget(panel);
    }

    // ── Common Issues ────────────────────────────────────────────────────────
    {
        auto* panel = new QWidget(this);
        panel->setStyleSheet(PANEL());
        auto* pvl = new QVBoxLayout(panel);
        pvl->setContentsMargins(0, 0, 0, 0);
        pvl->setSpacing(0);

        pvl->addWidget(make_header("?", tr("COMMON ISSUES"), colors::AMBER));

        auto* body = new QWidget(this);
        body->setStyleSheet("background: transparent;");
        auto* bvl = new QVBoxLayout(body);
        bvl->setContentsMargins(14, 10, 14, 12);
        bvl->setSpacing(6);

        struct Issue {
            QString q;
            QString a;
        };
        const Issue issues[] = {
            {tr("Cannot log in or forgot password"),
             tr("Use the Forgot Password option on the login screen, or contact %1").arg(brand::kSupportEmail)},
            {tr("Python setup fails or times out"),
             tr("Ensure you have a stable internet connection. Retry setup or check firewall settings.")},
            {tr("Data not loading or showing stale"),
             tr("Check your internet connection. Try refreshing the screen or restarting the terminal.")},
        };

        for (const auto& issue : issues) {
            auto* q = new QLabel(QString("> %1").arg(issue.q));
            q->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(-2) + "px; font-weight: 600; background: transparent; %2")
                                 .arg(colors::TEXT_PRIMARY(), MF()));
            bvl->addWidget(q);

            auto* a = new QLabel(QString("  %1").arg(issue.a));
            a->setWordWrap(true);
            a->setStyleSheet(
                QString("color: %1; font-size: " + fincept::ui::fonts::px(-3) + "px; background: transparent; %2").arg(colors::TEXT_TERTIARY(), MF()));
            bvl->addWidget(a);
            bvl->addSpacing(4);
        }

        pvl->addWidget(body);
        vl->addWidget(panel);
    }

    vl->addStretch();
    return page;
}

} // namespace fincept::screens
