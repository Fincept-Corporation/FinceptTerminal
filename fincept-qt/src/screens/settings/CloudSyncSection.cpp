#include "screens/settings/CloudSyncSection.h"

#include "screens/settings/SettingsRowHelpers.h"
#include "screens/settings/SettingsStyles.h"
#include "services/cloud/CloudSyncEngine.h"
#include "storage/sync/CloudSyncSettings.h"
#include "ui/widgets/EnterprisePromo.h"

#include <QCoreApplication>
#include <QMessageBox>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>
#include <QVector>

namespace fincept::screens {

using fincept::services::cloud::CloudSyncEngine;
// NOTE: settings_styles / settings_helpers using-directives are kept FUNCTION-LOCAL
// (inside build_ui) — a namespace-scope `using namespace` would leak into the shared
// unity-build translation unit and clash with other sections' file-local style helpers.

namespace {
struct DomainRow {
    const char* entity;
    const char* label;
    const char* desc;
};

// The single source of truth for which domains appear in the UI. Add a synced
// domain here (must match the adapter's entity() tag) and it gets a toggle + a
// status line automatically.
const QVector<DomainRow>& cloud_domains() {
    static const QVector<DomainRow> v = {
        {"watchlist", QT_TRANSLATE_NOOP("fincept::screens::CloudSyncSection", "Watchlists"),
         QT_TRANSLATE_NOOP("fincept::screens::CloudSyncSection", "Sync watchlists and their symbols.")},
        {"note", QT_TRANSLATE_NOOP("fincept::screens::CloudSyncSection", "Notes"),
         QT_TRANSLATE_NOOP("fincept::screens::CloudSyncSection",
                           "Sync financial notes (title, content, tags, favourites).")},
        {"portfolio", QT_TRANSLATE_NOOP("fincept::screens::CloudSyncSection", "Portfolios"),
         QT_TRANSLATE_NOOP("fincept::screens::CloudSyncSection",
                           "Sync portfolios, holdings, transactions and snapshots.")},
        {"agent_config", QT_TRANSLATE_NOOP("fincept::screens::CloudSyncSection", "Agent configs"),
         QT_TRANSLATE_NOOP("fincept::screens::CloudSyncSection", "Sync AI agent configurations.")},
        {"report", QT_TRANSLATE_NOOP("fincept::screens::CloudSyncSection", "Reports"),
         QT_TRANSLATE_NOOP("fincept::screens::CloudSyncSection", "Sync report-builder documents.")},
        {"workflow", QT_TRANSLATE_NOOP("fincept::screens::CloudSyncSection", "Workflows"),
         QT_TRANSLATE_NOOP("fincept::screens::CloudSyncSection", "Sync node-editor workflows (nodes + edges).")},
        {"dashboard", QT_TRANSLATE_NOOP("fincept::screens::CloudSyncSection", "Dashboard"),
         QT_TRANSLATE_NOOP("fincept::screens::CloudSyncSection", "Sync dashboard layouts (grid + widgets).")},
        {"setting", QT_TRANSLATE_NOOP("fincept::screens::CloudSyncSection", "Preferences"),
         QT_TRANSLATE_NOOP("fincept::screens::CloudSyncSection",
                           "Sync UI preferences (appearance, general, notifications, keybindings).")},
        {"news_monitor", QT_TRANSLATE_NOOP("fincept::screens::CloudSyncSection", "News monitors"),
         QT_TRANSLATE_NOOP("fincept::screens::CloudSyncSection", "Sync news keyword monitors.")},
        {"news_feed", QT_TRANSLATE_NOOP("fincept::screens::CloudSyncSection", "News feeds"),
         QT_TRANSLATE_NOOP("fincept::screens::CloudSyncSection", "Sync your custom RSS feeds.")},
        {"notebook", QT_TRANSLATE_NOOP("fincept::screens::CloudSyncSection", "Notebooks"),
         QT_TRANSLATE_NOOP("fincept::screens::CloudSyncSection", "Sync notebooks (cells + metadata).")},
    };
    return v;
}

// make_row() builds the label (and optional description) QLabel internally and
// returns only the row widget. Grab them back from the row's direct child
// QLabels so retranslateUi() can re-apply text. Order is deterministic: title
// label first, description label (when present) second.
void capture_row_labels(QWidget* row, QLabel** label_out, QLabel** desc_out = nullptr) {
    const auto labels = row->findChildren<QLabel*>(QString(), Qt::FindDirectChildrenOnly);
    if (!labels.isEmpty() && label_out)
        *label_out = labels.at(0);
    if (labels.size() > 1 && desc_out)
        *desc_out = labels.at(1);
}

/// Out-of-credits banner: the warning plus an in-app link to Plans & Pricing
/// (handled by linkActivated — the href never leaves the terminal).
QString cloud_credits_banner_html() {
    return QStringLiteral("%1 <a href=\"fincept:plans\" style=\"color:%2;\">%3</a>")
        .arg(QCoreApplication::translate("CloudSyncSection", "Out of credits — cloud sync is paused.").toHtmlEscaped(),
             QString(ui::colors::AMBER()),
             QCoreApplication::translate("CloudSyncSection", "Get more credits with Pro").toHtmlEscaped());
}

QString cloud_status_text(CloudSyncEngine::Status s, int pending, const QString& error) {
    switch (s) {
        case CloudSyncEngine::Status::Disabled:
            return QCoreApplication::translate("CloudSyncSection", "off");
        case CloudSyncEngine::Status::Idle:
            return pending > 0 ? QCoreApplication::translate("CloudSyncSection", "%1 pending").arg(pending)
                               : QCoreApplication::translate("CloudSyncSection", "synced");
        case CloudSyncEngine::Status::Syncing:
            return QCoreApplication::translate("CloudSyncSection", "syncing…");
        case CloudSyncEngine::Status::Paused:
            return QCoreApplication::translate("CloudSyncSection", "paused — out of credits");
        case CloudSyncEngine::Status::Unavailable:
            return QCoreApplication::translate("CloudSyncSection", "paused — cloud service unavailable");
        case CloudSyncEngine::Status::Error:
            return QCoreApplication::translate("CloudSyncSection", "error: %1").arg(error);
    }
    return {};
}
} // namespace

CloudSyncSection::CloudSyncSection(QWidget* parent) : QWidget(parent) {
    build_ui();
    // The banner's link colour lives in its rich text, which the theme's
    // stylesheet pass does not reach.
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::theme_changed, this, [this](const ui::ThemeTokens&) {
        if (credits_banner_)
            credits_banner_->setText(cloud_credits_banner_html());
    });
}

void CloudSyncSection::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    reload();
}

void CloudSyncSection::build_ui() {
    using namespace settings_styles;
    using namespace settings_helpers;

    auto* vl = new QVBoxLayout(this);
    vl->setContentsMargins(16, 16, 16, 16);
    vl->setSpacing(8);

    title_ = new QLabel(tr("Fincept Cloud Sync"));
    title_->setStyleSheet(section_title_ss());
    vl->addWidget(title_);

    blurb_ = new QLabel(tr("Mirror your data to your Fincept account. Your local copy stays the working "
                           "copy — sync runs in the background, on this device and across your devices."));
    blurb_->setWordWrap(true);
    blurb_->setStyleSheet(label_ss());
    vl->addWidget(blurb_);

    credits_banner_ = new QLabel(cloud_credits_banner_html());
    credits_banner_->setTextFormat(Qt::RichText);
    credits_banner_->setWordWrap(true);
    credits_banner_->setTextInteractionFlags(Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
    credits_banner_->setStyleSheet(
        QString("color:%1;background:transparent;font-weight:700;").arg(ui::colors::NEGATIVE()));
    credits_banner_->setVisible(false);
    connect(credits_banner_, &QLabel::linkActivated, this, [this](const QString&) { ui::billing::open_plans(this); });
    vl->addWidget(credits_banner_);

    master_toggle_ = new QCheckBox(tr("Enable cloud sync"));
    master_toggle_->setStyleSheet(check_ss());
    auto* cloud_sync_row = make_row(tr("Cloud Sync"), master_toggle_,
                                    tr("When on, changes mirror to your account and pull on this device."));
    capture_row_labels(cloud_sync_row, &cloud_sync_label_, &cloud_sync_desc_);
    vl->addWidget(cloud_sync_row);

    sign_in_hint_ = new QLabel(tr("Sign in to enable cloud sync."));
    sign_in_hint_->setStyleSheet(QString("color:%1;background:transparent;").arg(ui::colors::TEXT_DIM()));
    sign_in_hint_->setVisible(false);
    vl->addWidget(sign_in_hint_);

    availability_label_ = new QLabel;
    availability_label_->setWordWrap(true);
    availability_label_->setVisible(false);
    vl->addWidget(availability_label_);

    vl->addWidget(make_sep());

    adv_title_ = new QLabel(tr("ADVANCED — DOMAINS"));
    adv_title_->setStyleSheet(sub_title_ss());
    vl->addWidget(adv_title_);

    for (const DomainRow& d : cloud_domains()) {
        const QString entity = QString::fromLatin1(d.entity);
        auto* cb = new QCheckBox(tr("Sync this domain"));
        cb->setStyleSheet(check_ss());
        auto* domain_row = make_row(tr(d.label), cb, tr(d.desc));
        QLabel* row_label = nullptr;
        QLabel* row_desc = nullptr;
        capture_row_labels(domain_row, &row_label, &row_desc);
        if (row_label)
            domain_row_label_.insert(entity, row_label);
        if (row_desc)
            domain_row_desc_.insert(entity, row_desc);
        vl->addWidget(domain_row);
        domain_toggles_.insert(entity, cb);

        auto* st = new QLabel(QStringLiteral("—"));
        st->setStyleSheet(QString("color:%1;background:transparent;padding-left:8px;").arg(ui::colors::TEXT_DIM()));
        vl->addWidget(st);
        domain_status_.insert(entity, st);

        connect(cb, &QCheckBox::toggled, this,
                [entity](bool on) { CloudSyncEngine::instance().set_domain_excluded(entity, !on); });
    }

    refresh_btn_ = new QPushButton(tr("Refresh now"));
    refresh_btn_->setMinimumWidth(140);
    refresh_btn_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    refresh_btn_->setStyleSheet(btn_secondary_ss());
    vl->addWidget(refresh_btn_);

    vl->addStretch();

    auto& engine = CloudSyncEngine::instance();

    // Switching on is asynchronous: the engine first checks that the cloud
    // service exists and only then enables (enable_finished). The box stays
    // disabled meanwhile and reverts to off — with the reason — when refused.
    connect(master_toggle_, &QCheckBox::toggled, this, [this](bool on) {
        show_availability(on ? tr("Checking the Fincept Cloud service…") : QString(), false);
        CloudSyncEngine::instance().set_master_enabled(on);
        update_enabled_state();
    });
    connect(&engine, &CloudSyncEngine::enable_finished, this, [this](bool enabled, QString message) {
        if (master_toggle_) {
            const QSignalBlocker b(master_toggle_);
            master_toggle_->setChecked(CloudSyncEngine::instance().master_enabled());
        }
        show_availability(enabled ? QString() : message, true);
        update_enabled_state();
    });
    connect(&engine, &CloudSyncEngine::service_state_changed, this,
            [this](bool paused, QString message) { show_availability(paused ? message : QString(), true); });
    connect(refresh_btn_, &QPushButton::clicked, this, []() { CloudSyncEngine::instance().refresh_all(); });

    connect(&engine, &CloudSyncEngine::status_changed, this,
            [this](QString entity, CloudSyncEngine::Status status, int pending, QString error) {
                if (auto* lbl = domain_status_.value(entity, nullptr))
                    lbl->setText(cloud_status_text(status, pending, error));
                update_credits_banner();
            });
    connect(&engine, &CloudSyncEngine::credits_exhausted, this, [this]() {
        if (credits_banner_)
            credits_banner_->setVisible(true);
    });
    connect(&engine, &CloudSyncEngine::first_enable_conflict, this, [this](QString entity) {
        QMessageBox box(this);
        box.setWindowTitle(tr("Cloud Sync"));
        box.setText(tr("You have local data and existing cloud data for \"%1\".").arg(entity));
        box.setInformativeText(tr("Upload & merge keeps your local items (recommended). "
                                  "Use cloud replaces this device's copy with your cloud account "
                                  "— a local backup is saved first."));
        auto* upload = box.addButton(tr("Upload && merge"), QMessageBox::AcceptRole);
        auto* use_cloud = box.addButton(tr("Use cloud"), QMessageBox::DestructiveRole);
        // Closing the box without choosing (Esc / the window's X) must fall back to
        // the safe option that keeps the local copy, not to the destructive one.
        box.setDefaultButton(upload);
        box.setEscapeButton(upload);
        box.exec();
        CloudSyncEngine::instance().resolve_first_enable(entity, box.clickedButton() != use_cloud);
    });
}

void CloudSyncSection::update_credits_banner() {
    if (!credits_banner_)
        return;
    // The banner used to be switched on by credits_exhausted() and never off again,
    // so it kept telling the user to top up after sync had resumed. Derive it from
    // the live per-domain status instead.
    auto& engine = CloudSyncEngine::instance();
    bool paused = false;
    for (const DomainRow& d : cloud_domains()) {
        if (engine.status(QString::fromLatin1(d.entity)) == CloudSyncEngine::Status::Paused) {
            paused = true;
            break;
        }
    }
    credits_banner_->setVisible(paused);
}

void CloudSyncSection::update_enabled_state() {
    auto& engine = CloudSyncEngine::instance();
    const bool can = engine.can_enable();
    if (master_toggle_)
        master_toggle_->setEnabled(can && !engine.enable_in_progress());
    if (sign_in_hint_)
        sign_in_hint_->setVisible(!can);
}

void CloudSyncSection::show_availability(const QString& text, bool warn) {
    if (!availability_label_)
        return;
    availability_label_->setText(text);
    availability_label_->setStyleSheet(QString("color:%1;background:transparent;")
                                           .arg(warn ? ui::colors::NEGATIVE() : ui::colors::TEXT_DIM()));
    availability_label_->setVisible(!text.isEmpty());
}

void CloudSyncSection::reload() {
    if (!master_toggle_)
        return;
    auto& engine = CloudSyncEngine::instance();
    {
        const QSignalBlocker b(master_toggle_);
        master_toggle_->setChecked(engine.master_enabled());
    }
    for (auto it = domain_toggles_.constBegin(); it != domain_toggles_.constEnd(); ++it) {
        const QSignalBlocker b(it.value());
        it.value()->setChecked(!fincept::CloudSyncSettings::is_domain_excluded(it.key()));
    }
    for (auto it = domain_status_.constBegin(); it != domain_status_.constEnd(); ++it)
        it.value()->setText(cloud_status_text(engine.status(it.key()), engine.pending_count(it.key()), {}));
    // A pause is live state; a refused enable keeps its message until the next try.
    if (engine.service_paused())
        show_availability(engine.service_message(), true);
    else if (engine.enable_in_progress())
        show_availability(tr("Checking the Fincept Cloud service…"), false);
    update_enabled_state();
    update_credits_banner();
}

void CloudSyncSection::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange)
        retranslateUi();
    QWidget::changeEvent(event);
}

void CloudSyncSection::retranslateUi() {
    if (title_)
        title_->setText(tr("Fincept Cloud Sync"));
    if (blurb_)
        blurb_->setText(tr("Mirror your data to your Fincept account. Your local copy stays the working "
                           "copy — sync runs in the background, on this device and across your devices."));
    if (credits_banner_)
        credits_banner_->setText(cloud_credits_banner_html());
    if (master_toggle_)
        master_toggle_->setText(tr("Enable cloud sync"));
    if (cloud_sync_label_)
        cloud_sync_label_->setText(tr("Cloud Sync"));
    if (cloud_sync_desc_)
        cloud_sync_desc_->setText(tr("When on, changes mirror to your account and pull on this device."));
    if (sign_in_hint_)
        sign_in_hint_->setText(tr("Sign in to enable cloud sync."));
    if (adv_title_)
        adv_title_->setText(tr("ADVANCED — DOMAINS"));

    // Per-domain rows: re-apply checkbox text, row label, and description.
    for (const DomainRow& d : cloud_domains()) {
        const QString entity = QString::fromLatin1(d.entity);
        if (auto* cb = domain_toggles_.value(entity, nullptr))
            cb->setText(tr("Sync this domain"));
        if (auto* lbl = domain_row_label_.value(entity, nullptr))
            lbl->setText(tr(d.label));
        if (auto* desc = domain_row_desc_.value(entity, nullptr))
            desc->setText(tr(d.desc));
    }

    if (refresh_btn_)
        refresh_btn_->setText(tr("Refresh now"));
}

} // namespace fincept::screens
