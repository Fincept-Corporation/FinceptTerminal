#include "screens/about/AboutScreen.h"

#include "core/config/AppPaths.h"
#include "services/updater/UpdateService.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/EnterprisePromo.h"
#include "ui/widgets/UpdateDialog.h"

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QEvent>
#include <QFrame>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPushButton>
#include <QScrollArea>
#include <QSysInfo>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

namespace fincept::screens {

// ── Style constants ───────────────────────────────────────────────────────────

static QString SECTION_LABEL() {
    return QString("color: %1; font-size: " + fincept::ui::fonts::px(-3) + "px; font-weight: bold; letter-spacing: 0.5px; "
                   "text-transform: uppercase; background: transparent; ")
        .arg(ui::colors::TEXT_SECONDARY());
}

static QString BODY() {
    return QString("color: %1; font-size: " + fincept::ui::fonts::px(-1) + "px; background: transparent; ")
        .arg(ui::colors::TEXT_PRIMARY());
}

static QString MUTED() {
    return QString("color: %1; font-size: " + fincept::ui::fonts::px(-2) + "px; background: transparent; ")
        .arg(ui::colors::TEXT_TERTIARY());
}

static QString LINK_STYLE() {
    return QString("color: %1; font-size: " + fincept::ui::fonts::px(-1) + "px; background: transparent; ")
        .arg(ui::colors::CYAN());
}

static QString PANEL() {
    return QString("background: %1; border: 1px solid %2; border-radius: 2px;")
        .arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM());
}

static QString LINK_BTN() {
    return QString("QPushButton { background: %1; color: %2; border: 1px solid %3; "
                   "border-radius: 2px; padding: 8px 12px; font-size: " + fincept::ui::fonts::px(-2) + "px; text-align: left; "
                   "}"
                   "QPushButton:hover { background: %4; color: %5; }")
        .arg(ui::colors::BG_RAISED(), ui::colors::CYAN(), ui::colors::BORDER_DIM(), ui::colors::BG_HOVER(),
             ui::colors::TEXT_PRIMARY());
}

// ── Helpers ───────────────────────────────────────────────────────────────────

static QWidget* makePanel() {
    auto* w = new QWidget(nullptr);
    w->setStyleSheet(PANEL());
    return w;
}

static QLabel* makePanelHeader(const QString& icon, const QString& title, const QString& iconColor) {
    auto* lbl = new QLabel(icon.isEmpty() ? title : QString("%1  %2").arg(icon, title));
    lbl->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(-3) + "px; font-weight: bold; letter-spacing: 0.5px; "
                               "background: %2; padding: 10px 14px; border-bottom: 1px solid %3; ")
                           .arg(iconColor, ui::colors::BG_RAISED(), ui::colors::BORDER_DIM()));
    return lbl;
}

static QLabel* makeBullet(const QString& text) {
    auto* lbl = new QLabel(QString("■  %1").arg(text));
    lbl->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(-2) + "px; background: transparent; ")
                           .arg(ui::colors::TEXT_SECONDARY()));
    lbl->setWordWrap(true);
    return lbl;
}

// A clickable link label: shows `text`, opens `href` (https:// or mailto:) in the
// system handler. The contact addresses and licence/Enterprise footers used to be
// plain QLabels that looked like links but did nothing when clicked. The link is
// drawn in the palette's link colour (the theme's CYAN), so it follows a theme
// switch without rebuilding the rich text.
static QLabel* makeLinkLabel(const QString& text, const QString& href, const QString& style) {
    auto* lbl = new QLabel(QString("<a href=\"%1\" style=\"text-decoration:none;\">%2</a>")
                               .arg(href, text.toHtmlEscaped()));
    lbl->setTextFormat(Qt::RichText);
    lbl->setOpenExternalLinks(true);
    lbl->setTextInteractionFlags(Qt::TextBrowserInteraction);
    lbl->setCursor(Qt::PointingHandCursor);
    lbl->setStyleSheet(style);
    return lbl;
}

// Re-apply icon + title to a panel header (mirrors makePanelHeader's text format).
static void setPanelHeaderText(QLabel* lbl, const QString& icon, const QString& title) {
    if (lbl)
        lbl->setText(icon.isEmpty() ? title : QString("%1  %2").arg(icon, title));
}

// Re-apply bullet text (mirrors makeBullet's "■  %1" format).
static void setBulletText(QLabel* lbl, const QString& text) {
    if (lbl)
        lbl->setText(QString("■  %1").arg(text));
}

// ── Constructor ───────────────────────────────────────────────────────────────

AboutScreen::AboutScreen(QWidget* parent) : QWidget(parent) {
    setStyleSheet(QString("QWidget#AboutRoot { background: %1; }").arg(ui::colors::BG_BASE()));
    setObjectName("AboutRoot");

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // ── Scrollable content ────────────────────────────────────────────────────
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setStyleSheet("QScrollArea { border: none; background: transparent; }");

    auto* page = new QWidget(this);
    page->setStyleSheet(QString("background: %1;").arg(ui::colors::BG_BASE()));
    auto* vl = new QVBoxLayout(page);
    vl->setContentsMargins(24, 24, 24, 24);
    vl->setSpacing(12);

    // ── Version Information ───────────────────────────────────────────────────
    {
        auto* panel = makePanel();
        auto* pvl = new QVBoxLayout(panel);
        pvl->setContentsMargins(0, 0, 0, 0);
        pvl->setSpacing(0);

        version_header_ = makePanelHeader("ℹ", tr("VERSION INFORMATION"), ui::colors::AMBER);
        pvl->addWidget(version_header_);

        auto* body = new QWidget(this);
        body->setStyleSheet("background: transparent;");
        auto* bhl = new QHBoxLayout(body);
        bhl->setContentsMargins(14, 12, 14, 12);

        auto* left = new QVBoxLayout;
        left->setSpacing(4);
        app_name_ = new QLabel(QStringLiteral("Fincept Terminal"));
        app_name_->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(1) + "px; font-weight: bold; background: transparent; ")
                                     .arg(ui::colors::TEXT_PRIMARY()));
        left->addWidget(app_name_);
        app_subtitle_ = new QLabel(tr("NATIVE DESKTOP FINANCIAL INTELLIGENCE TERMINAL"));
        app_subtitle_->setStyleSheet(MUTED());
        left->addWidget(app_subtitle_);
        bhl->addLayout(left);
        bhl->addStretch();

        auto* right = new QVBoxLayout;
        right->setSpacing(4);
        right->setAlignment(Qt::AlignRight);
        auto* ver = new QLabel(QStringLiteral("v%1").arg(QApplication::applicationVersion()));
        ver->setStyleSheet(QString("color: %1; font-size: " + fincept::ui::fonts::px(4) + "px; font-weight: bold; background: transparent; ")
                               .arg(ui::colors::AMBER()));
        ver->setAlignment(Qt::AlignRight);
        right->addWidget(ver);

        // Check for Updates — opens the update window with a user-initiated
        // check, which reports the result (latest / newer release / failure).
        // A development build has no release to compare with: the releases page.
        check_btn_ = new QPushButton(tr("Check for Updates"));
        check_btn_->setStyleSheet(LINK_BTN());
        check_btn_->setCursor(Qt::PointingHandCursor);
        if (!services::UpdateService::update_checks_available())
            check_btn_->setToolTip(tr("Development build — opens the releases page."));
        connect(check_btn_, &QPushButton::clicked, this, [this]() {
            if (!services::UpdateService::update_checks_available()) {
                QDesktopServices::openUrl(QUrl(services::UpdateService::releases_page_url()));
                return;
            }
            ui::UpdateDialog::check_now(this);
        });
        right->addWidget(check_btn_);

        // A newer release known to the updater (the check at start-up included):
        // a link that opens the update window — also while an update runs.
        update_status_ = new QPushButton;
        update_status_->setCursor(Qt::PointingHandCursor);
        update_status_->setStyleSheet(QString("QPushButton { color: %1; font-size: " + fincept::ui::fonts::px(-2) +
                                              "px; font-weight: bold; background: transparent; border: none; "
                                              "padding: 0; text-align: right; }"
                                              "QPushButton:hover { color: %2; text-decoration: underline; }")
                                          .arg(ui::colors::AMBER(), ui::colors::TEXT_PRIMARY()));
        update_status_->hide();
        connect(update_status_, &QPushButton::clicked, this, [this]() { ui::UpdateDialog::present(this); });
        right->addWidget(update_status_, 0, Qt::AlignRight);
        auto& updates = services::UpdateService::instance();
        connect(&updates, &services::UpdateService::check_finished, this, [this](bool) { refresh_update_status(); });
        connect(&updates, &services::UpdateService::stage_changed, this,
                [this](services::updater::UpdateStage) { refresh_update_status(); });
        refresh_update_status(); // the startup check may have finished before this screen existed
        bhl->addLayout(right);

        pvl->addWidget(body);

        // Footer bar
        copyright_ = new QLabel(tr("© 2024-2026 Fincept Corporation. All rights reserved."));
        copyright_->setStyleSheet(
            QString("color: %1; font-size: " + fincept::ui::fonts::px(-3) + "px; background: %2; "
                    "padding: 6px 14px; border-top: 1px solid %3; ")
                .arg(ui::colors::TEXT_SECONDARY(), ui::colors::BG_RAISED(), ui::colors::BORDER_DIM()));
        pvl->addWidget(copyright_);

        vl->addWidget(panel);
    }

    // ── License — two columns ─────────────────────────────────────────────────
    {
        auto* row = new QWidget(this);
        row->setStyleSheet("background: transparent;");
        auto* rl = new QHBoxLayout(row);
        rl->setContentsMargins(0, 0, 0, 0);
        rl->setSpacing(12);

        // Open Source
        {
            auto* panel = makePanel();
            auto* pvl = new QVBoxLayout(panel);
            pvl->setContentsMargins(0, 0, 0, 0);
            pvl->setSpacing(0);
            oss_header_ = makePanelHeader("", tr("OPEN SOURCE LICENSE"), ui::colors::POSITIVE);
            pvl->addWidget(oss_header_);

            auto* body = new QWidget(this);
            body->setStyleSheet("background: transparent;");
            auto* bvl = new QVBoxLayout(body);
            bvl->setContentsMargins(14, 10, 14, 10);
            bvl->setSpacing(6);
            // First bullet is the license SPDX identifier (a code value) — not translated.
            auto* oss_b0 = makeBullet(QStringLiteral("AGPL-3.0-or-later"));
            oss_bullets_ = {oss_b0, makeBullet(tr("Free for personal & educational use")),
                            makeBullet(tr("Share modifications under same license")),
                            makeBullet(tr("Network use counts as distribution"))};
            for (auto* b : oss_bullets_)
                bvl->addWidget(b);
            pvl->addWidget(body);

            // Footer link
            auto* foot = makeLinkLabel(QStringLiteral("gnu.org/licenses/agpl-3.0"),
                                       QStringLiteral("https://www.gnu.org/licenses/agpl-3.0.html"),
                                       QString("color: %1; font-size: " + fincept::ui::fonts::px(-3) + "px; background: transparent; "
                                               "padding: 6px 14px; border-top: 1px solid %2; ")
                                           .arg(ui::colors::CYAN(), ui::colors::BORDER_DIM()));
            pvl->addWidget(foot);

            rl->addWidget(panel, 1);
        }

        // Enterprise — the separate closed-source product, not a licence for this build.
        // Fincept no longer sells a commercial licence for the open-source edition;
        // commercial, institutional and academic use is served by Enterprise instead.
        {
            auto* panel = makePanel();
            auto* pvl = new QVBoxLayout(panel);
            pvl->setContentsMargins(0, 0, 0, 0);
            pvl->setSpacing(0);
            enterprise_header_ = makePanelHeader("★", tr("FINCEPT TERMINAL ENTERPRISE"), ui::colors::AMBER);
            pvl->addWidget(enterprise_header_);

            auto* body = new QWidget(this);
            body->setStyleSheet("background: transparent;");
            auto* bvl = new QVBoxLayout(body);
            bvl->setContentsMargins(14, 10, 14, 10);
            bvl->setSpacing(6);
            // No prices in-app: the Enterprise price list lives on the website.
            enterprise_bullets_ = {makeBullet(tr("41 modules · private & proprietary datasets")),
                                   makeBullet(tr("Multi-agent research · AI credits included")),
                                   makeBullet(tr("SSO/SAML, audit logs & SLA-backed support")),
                                   makeBullet(tr("Separate product & account · no copyleft"))};
            for (auto* b : enterprise_bullets_)
                bvl->addWidget(b);
            pvl->addWidget(body);

            // Actions — a layout, not a container widget, so the panel's
            // blanket sheet has nothing to box in; the buttons style themselves.
            auto* cta_row = new QHBoxLayout;
            cta_row->setContentsMargins(14, 2, 14, 12);
            cta_row->setSpacing(16);
            auto* see = ui::enterprise::make_cta_button(
                tr("SEE ENTERPRISE ↗"), ui::enterprise::url_with_ref(ui::enterprise::site_url(), QStringLiteral("about")),
                ui::enterprise::CtaStyle::Primary, panel);
            see->setObjectName("aboutEntSee");
            cta_row->addWidget(see);
            auto* compare = ui::enterprise::make_cta_button(
                tr("COMPARE EDITIONS"),
                ui::enterprise::url_with_ref(ui::enterprise::comparison_url(), QStringLiteral("about")),
                ui::enterprise::CtaStyle::Link, panel);
            compare->setObjectName("aboutEntCompare");
            cta_row->addWidget(compare);
            cta_row->addStretch();
            pvl->addLayout(cta_row);

            // Footer link
            auto* foot = makeLinkLabel(QStringLiteral("finceptterminal.ai/enterprise"),
                                       ui::enterprise::url_with_ref(ui::enterprise::site_url(), QStringLiteral("about")),
                                       QString("color: %1; font-size: " + fincept::ui::fonts::px(-3) + "px; background: transparent; "
                                               "padding: 6px 14px; border-top: 1px solid %2; ")
                                           .arg(ui::colors::CYAN(), ui::colors::BORDER_DIM()));
            pvl->addWidget(foot);

            rl->addWidget(panel, 1);
        }

        vl->addWidget(row);
    }

    // ── Diagnostics ───────────────────────────────────────────────────────────
    // Surfaces the crash-dump folder path so users filing bug reports can
    // attach minidumps without hunting through %LOCALAPPDATA% (see issue #215).
    {
        auto* panel = makePanel();
        auto* pvl = new QVBoxLayout(panel);
        pvl->setContentsMargins(0, 0, 0, 0);
        pvl->setSpacing(0);
        diag_header_ = makePanelHeader("⚙", tr("DIAGNOSTICS"), ui::colors::AMBER);
        pvl->addWidget(diag_header_);

        auto* body = new QWidget(this);
        body->setStyleSheet("background: transparent;");
        auto* bhl = new QHBoxLayout(body);
        bhl->setContentsMargins(14, 10, 14, 10);
        bhl->setSpacing(12);

        auto* left = new QVBoxLayout;
        left->setSpacing(2);
        crash_dumps_label_ = new QLabel(tr("CRASH DUMPS"));
        crash_dumps_label_->setStyleSheet(SECTION_LABEL());
        left->addWidget(crash_dumps_label_);
        const QString crash_dir = QDir::toNativeSeparators(AppPaths::crashdumps());
        auto* path = new QLabel(crash_dir);
        path->setStyleSheet(MUTED());
        path->setTextInteractionFlags(Qt::TextSelectableByMouse);
        path->setWordWrap(true);
        left->addWidget(path);
        bhl->addLayout(left, 1);

        auto* diag_btns = new QVBoxLayout;
        diag_btns->setSpacing(6);

        open_folder_btn_ = new QPushButton(tr("Open Folder"));
        open_folder_btn_->setStyleSheet(LINK_BTN());
        open_folder_btn_->setCursor(Qt::PointingHandCursor);
        connect(open_folder_btn_, &QPushButton::clicked, this, [crash_dir]() {
            // mkpath is idempotent; ensures the folder exists before
            // QDesktopServices::openUrl on a freshly installed terminal
            // that hasn't crashed yet.
            QDir().mkpath(crash_dir);
            QDesktopServices::openUrl(QUrl::fromLocalFile(crash_dir));
        });
        diag_btns->addWidget(open_folder_btn_);

        // Support and Help both ask for "your OS, version and any error messages"
        // when filing a bug. Put that block on the clipboard in one click. Only
        // build/OS facts — no paths, account or hardware identifiers.
        copy_info_btn_ = new QPushButton(tr("Copy System Info"));
        copy_info_btn_->setStyleSheet(LINK_BTN());
        copy_info_btn_->setCursor(Qt::PointingHandCursor);
        copy_info_btn_->setToolTip(tr("Copy version and OS details to the clipboard for bug reports"));
        connect(copy_info_btn_, &QPushButton::clicked, this, [this]() {
            const QString info = QStringLiteral("Fincept Terminal v%1\nQt: %2 (built with %3)\nOS: %4 (%5 %6)\n"
                                                "CPU architecture: %7\nBuild ABI: %8\nLocale: %9")
                                     .arg(QApplication::applicationVersion(), QString::fromLatin1(qVersion()),
                                          QStringLiteral(QT_VERSION_STR), QSysInfo::prettyProductName(),
                                          QSysInfo::kernelType(), QSysInfo::kernelVersion(),
                                          QSysInfo::currentCpuArchitecture(), QSysInfo::buildAbi(),
                                          QLocale::system().name());
            if (auto* cb = QGuiApplication::clipboard())
                cb->setText(info);
            copy_info_btn_->setText(tr("Copied"));
            QTimer::singleShot(1500, copy_info_btn_, [this]() { copy_info_btn_->setText(tr("Copy System Info")); });
        });
        diag_btns->addWidget(copy_info_btn_);
        diag_btns->addStretch();
        bhl->addLayout(diag_btns);

        pvl->addWidget(body);
        vl->addWidget(panel);
    }

    // ── Trademarks ────────────────────────────────────────────────────────────
    {
        auto* panel = makePanel();
        auto* pvl = new QVBoxLayout(panel);
        pvl->setContentsMargins(0, 0, 0, 0);
        pvl->setSpacing(0);
        trademarks_header_ = makePanelHeader("", tr("TRADEMARKS"), ui::colors::AMBER);
        pvl->addWidget(trademarks_header_);

        auto* body = new QWidget(this);
        body->setStyleSheet("background: transparent;");
        auto* bvl = new QVBoxLayout(body);
        bvl->setContentsMargins(14, 10, 14, 12);
        bvl->setSpacing(6);

        trademarks_desc_ =
            new QLabel(tr("\"Fincept\", \"Fincept Terminal\", and associated logos are trademarks of "
                          "Fincept Corporation. Use of these marks requires explicit written permission."));
        trademarks_desc_->setStyleSheet(BODY());
        trademarks_desc_->setWordWrap(true);
        bvl->addWidget(trademarks_desc_);

        trademarks_perm_ =
            new QLabel(tr("Permission is not granted to use Fincept trademarks in a way that suggests "
                          "affiliation with or endorsement by Fincept Corporation without prior written consent."));
        trademarks_perm_->setStyleSheet(MUTED());
        trademarks_perm_->setWordWrap(true);
        bvl->addWidget(trademarks_perm_);

        pvl->addWidget(body);
        vl->addWidget(panel);
    }

    // ── Resources — 3×2 grid ─────────────────────────────────────────────────
    {
        auto* panel = makePanel();
        auto* pvl = new QVBoxLayout(panel);
        pvl->setContentsMargins(0, 0, 0, 0);
        pvl->setSpacing(0);
        resources_header_ = makePanelHeader("", tr("RESOURCES"), ui::colors::AMBER);
        pvl->addWidget(resources_header_);

        auto* body = new QWidget(this);
        body->setStyleSheet("background: transparent;");
        auto* grid = new QGridLayout(body);
        grid->setContentsMargins(14, 10, 14, 12);
        grid->setSpacing(8);

        struct Link {
            QString label;
            QString url;
        };
        // Every URL here must resolve. docs/TRADEMARK.md and docs/CLA.md do NOT
        // exist in the repository — those two buttons opened GitHub 404 pages.
        // Replaced with documents that are actually checked in.
        const Link links[] = {
            {tr("GitHub Repository"), "https://github.com/Fincept-Corporation/FinceptTerminal"},
            {tr("License (AGPL-3.0)"), "https://github.com/Fincept-Corporation/FinceptTerminal/blob/main/LICENSE"},
            {tr("Fincept Enterprise"), ui::enterprise::url_with_ref(ui::enterprise::site_url(), QStringLiteral("about"))},
            {tr("Documentation"), "https://github.com/Fincept-Corporation/FinceptTerminal/tree/main/docs"},
            {tr("Contributing Guide"),
             "https://github.com/Fincept-Corporation/FinceptTerminal/blob/main/docs/CONTRIBUTING.md"},
            {tr("Official Website"), "https://finceptterminal.ai"},
        };

        for (int i = 0; i < 6; ++i) {
            auto* btn = new QPushButton(links[i].label);
            btn->setStyleSheet(LINK_BTN());
            btn->setMinimumHeight(36);
            const QString url = links[i].url;
            btn->setAccessibleName(links[i].label);
            btn->setToolTip(url);
            connect(btn, &QPushButton::clicked, this, [url]() { QDesktopServices::openUrl(QUrl(url)); });
            grid->addWidget(btn, i / 3, i % 3);
            resource_btns_.append(btn);
        }

        pvl->addWidget(body);
        vl->addWidget(panel);
    }

    // ── Contact ───────────────────────────────────────────────────────────────
    {
        auto* panel = makePanel();
        auto* pvl = new QVBoxLayout(panel);
        pvl->setContentsMargins(0, 0, 0, 0);
        pvl->setSpacing(0);
        contact_header_ = makePanelHeader("✉", tr("CONTACT"), ui::colors::AMBER);
        pvl->addWidget(contact_header_);

        auto* body = new QWidget(this);
        body->setStyleSheet("background: transparent;");
        auto* grid = new QGridLayout(body);
        grid->setContentsMargins(14, 10, 14, 12);
        grid->setSpacing(12);

        struct Contact {
            QString label;
            QString email;
        };
        const Contact contacts[] = {
            {tr("GENERAL"), "support@fincept.in"},
            {tr("COMMERCIAL"), "support@fincept.in"},
            {tr("SECURITY"), "support@fincept.in"},
            {tr("LEGAL"), "support@fincept.in"},
        };

        for (int i = 0; i < 4; ++i) {
            auto* col = new QWidget(this);
            col->setStyleSheet("background: transparent;");
            auto* cvl = new QVBoxLayout(col);
            cvl->setContentsMargins(0, 0, 0, 0);
            cvl->setSpacing(2);

            auto* lbl = new QLabel(contacts[i].label);
            lbl->setStyleSheet(SECTION_LABEL());
            cvl->addWidget(lbl);
            contact_labels_.append(lbl);

            auto* email = makeLinkLabel(contacts[i].email, QStringLiteral("mailto:") + contacts[i].email, LINK_STYLE());
            cvl->addWidget(email);

            grid->addWidget(col, 0, i);
        }

        pvl->addWidget(body);
        vl->addWidget(panel);
    }

    vl->addStretch();
    scroll->setWidget(page);
    root->addWidget(scroll, 1);
}

void AboutScreen::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    QWidget::changeEvent(event);
}

void AboutScreen::refresh_update_status() {
    if (!update_status_)
        return;
    const auto& svc = services::UpdateService::instance();
    const bool available = svc.update_available() && !svc.latest_version().isEmpty();
    update_status_->setVisible(available);
    if (!available)
        return;
    using services::updater::UpdateStage;
    const UpdateStage stage = svc.stage();
    const bool updating = stage == UpdateStage::Downloading || stage == UpdateStage::Verifying ||
                          stage == UpdateStage::Installing || stage == UpdateStage::Restarting;
    update_status_->setText(updating ? tr("UPDATING TO v%1…").arg(svc.latest_version())
                                     : tr("UPDATE AVAILABLE — v%1").arg(svc.latest_version()));
    update_status_->setToolTip(tr("Show the update"));
}

void AboutScreen::retranslateUi() {
    refresh_update_status();
    // Version panel
    setPanelHeaderText(version_header_, "ℹ", tr("VERSION INFORMATION"));
    if (app_subtitle_)
        app_subtitle_->setText(tr("NATIVE DESKTOP FINANCIAL INTELLIGENCE TERMINAL"));
    if (check_btn_) {
        check_btn_->setText(tr("Check for Updates"));
        if (!services::UpdateService::update_checks_available())
            check_btn_->setToolTip(tr("Development build — opens the releases page."));
    }
    if (copyright_)
        copyright_->setText(tr("© 2024-2026 Fincept Corporation. All rights reserved."));

    // Open source license — bullet 0 is the SPDX identifier (untranslated).
    setPanelHeaderText(oss_header_, "", tr("OPEN SOURCE LICENSE"));
    if (oss_bullets_.size() == 4) {
        setBulletText(oss_bullets_[1], tr("Free for personal & educational use"));
        setBulletText(oss_bullets_[2], tr("Share modifications under same license"));
        setBulletText(oss_bullets_[3], tr("Network use counts as distribution"));
    }

    // Enterprise (separate closed-source product)
    setPanelHeaderText(enterprise_header_, "★", tr("FINCEPT TERMINAL ENTERPRISE"));
    if (enterprise_bullets_.size() == 4) {
        setBulletText(enterprise_bullets_[0], tr("41 modules · private & proprietary datasets"));
        setBulletText(enterprise_bullets_[1], tr("Multi-agent research · AI credits included"));
        setBulletText(enterprise_bullets_[2], tr("SSO/SAML, audit logs & SLA-backed support"));
        setBulletText(enterprise_bullets_[3], tr("Separate product & account · no copyleft"));
    }
    if (auto* see = findChild<QPushButton*>(QStringLiteral("aboutEntSee")))
        see->setText(tr("SEE ENTERPRISE ↗"));
    if (auto* compare = findChild<QPushButton*>(QStringLiteral("aboutEntCompare")))
        compare->setText(tr("COMPARE EDITIONS"));

    // Diagnostics
    setPanelHeaderText(diag_header_, "⚙", tr("DIAGNOSTICS"));
    if (crash_dumps_label_)
        crash_dumps_label_->setText(tr("CRASH DUMPS"));
    if (open_folder_btn_)
        open_folder_btn_->setText(tr("Open Folder"));
    if (copy_info_btn_) {
        copy_info_btn_->setText(tr("Copy System Info"));
        copy_info_btn_->setToolTip(tr("Copy version and OS details to the clipboard for bug reports"));
    }

    // Trademarks
    setPanelHeaderText(trademarks_header_, "", tr("TRADEMARKS"));
    if (trademarks_desc_)
        trademarks_desc_->setText(tr("\"Fincept\", \"Fincept Terminal\", and associated logos are trademarks of "
                                     "Fincept Corporation. Use of these marks requires explicit written permission."));
    if (trademarks_perm_)
        trademarks_perm_->setText(
            tr("Permission is not granted to use Fincept trademarks in a way that suggests "
               "affiliation with or endorsement by Fincept Corporation without prior written consent."));

    // Resources
    setPanelHeaderText(resources_header_, "", tr("RESOURCES"));
    if (resource_btns_.size() == 6) {
        resource_btns_[0]->setText(tr("GitHub Repository"));
        resource_btns_[1]->setText(tr("License (AGPL-3.0)"));
        resource_btns_[2]->setText(tr("Fincept Enterprise"));
        resource_btns_[3]->setText(tr("Documentation"));
        resource_btns_[4]->setText(tr("Contributing Guide"));
        resource_btns_[5]->setText(tr("Official Website"));
    }

    // Contact
    setPanelHeaderText(contact_header_, "✉", tr("CONTACT"));
    if (contact_labels_.size() == 4) {
        contact_labels_[0]->setText(tr("GENERAL"));
        contact_labels_[1]->setText(tr("COMMERCIAL"));
        contact_labels_[2]->setText(tr("SECURITY"));
        contact_labels_[3]->setText(tr("LEGAL"));
    }
}

} // namespace fincept::screens
