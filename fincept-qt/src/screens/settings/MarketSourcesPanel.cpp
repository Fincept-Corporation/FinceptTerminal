// MarketSourcesPanel.cpp — see MarketSourcesPanel.h.

#include "screens/settings/MarketSourcesPanel.h"

#include "core/logging/Logger.h"
#include "screens/settings/SettingsStyles.h"
#include "services/markets/MarketDataService.h"
#include "storage/repositories/SettingsRepository.h"
#include "ui/formatting/DateFormat.h"
#include "ui/theme/Theme.h"
#include "ui/theme/ThemeManager.h"
#include "ui/widgets/Requirements.h"

#include <QCheckBox>
#include <QEvent>
#include <QGridLayout>
#include <QLabel>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace fincept::screens {

using services::MarketFallback;
using services::MarketSource;
using services::MarketSourceChoice;
using services::provider_quotes::Outcome;

namespace {

QString msp_name(MarketSource id) {
    return id == MarketSource::Broker ? MarketSourcesPanel::tr("Connected broker")
                                      : QString::fromLatin1(services::market_source_info(id).name);
}

QString msp_offers(MarketSource id) {
    switch (id) {
        case MarketSource::Broker:
            return MarketSourcesPanel::tr("Shares on NSE and BSE, live");
        case MarketSource::Finnhub:
            return MarketSourcesPanel::tr("US shares, real time");
        case MarketSource::TwelveData:
            return MarketSourcesPanel::tr("US shares, currencies and the largest coins, real time; charts");
        case MarketSource::Tiingo:
            return MarketSourcesPanel::tr("US shares, real-time reference price; daily charts");
        case MarketSource::Massive:
            return MarketSourcesPanel::tr("US shares: real time or 15 minutes late, as your plan has it; the last "
                                          "close on the free plan");
    }
    return {};
}

} // namespace

QString MarketSourcesPanel::status_text(const MarketFallback::SourceState& s, const QStringList& brokers) {
    namespace fmt = ui::formatting;
    if (!s.on)
        return tr("Off");
    if (s.id == MarketSource::Broker)
        return brokers.isEmpty() ? tr("No signed-in broker can do this") : brokers.join(QStringLiteral(", "));
    if (!s.ready)
        return tr("No key");
    if (!s.asked_at.isValid())
        return tr("Key stored, not needed so far");
    if (s.rests_until.isValid() && s.rests_until > QDateTime::currentDateTime())
        return tr("Not asked again before %1: %2")
            .arg(fmt::time(s.rests_until.toLocalTime()),
                 s.outcome == Outcome::Busy ? tr("your allowance there is used up") : tr("it does not answer"));
    const QString at = fmt::date_time(s.asked_at.toLocalTime(), fmt::DateStyle::Short);
    switch (s.outcome) {
        case Outcome::KeyRefused:
            return s.problem.isEmpty() ? tr("It refuses the key") : tr("It refuses the key: %1").arg(s.problem);
        case Outcome::NotInPlan:
            return tr("Your plan there did not have what was asked for (%1)").arg(at);
        case Outcome::Busy:
            return tr("Your allowance there was used up (%1)").arg(at);
        case Outcome::Failed:
            return tr("No usable answer (%1)").arg(at);
        case Outcome::Found:
        case Outcome::Nothing:
            break;
    }
    return tr("Works, last asked %1").arg(at);
}

MarketSourcesPanel::MarketSourcesPanel(QWidget* parent) : QFrame(parent) {
    setObjectName(QStringLiteral("marketSources"));
    auto* vl = new QVBoxLayout(this);
    vl->setContentsMargins(12, 8, 12, 10);
    vl->setSpacing(6);
    title_ = new QLabel;
    title_->setObjectName(QStringLiteral("msTitle"));
    vl->addWidget(title_);
    info_ = new QLabel;
    info_->setWordWrap(true);
    vl->addWidget(info_);
    grid_ = new QGridLayout;
    grid_->setContentsMargins(0, 4, 0, 0);
    grid_->setHorizontalSpacing(10);
    grid_->setVerticalSpacing(6);
    grid_->setColumnStretch(1, 1);
    grid_->setColumnStretch(2, 1);
    vl->addLayout(grid_);
    problem_ = new QLabel;
    problem_->setObjectName(QStringLiteral("msProblem"));
    problem_->setWordWrap(true);
    problem_->hide();
    vl->addWidget(problem_);
    apply_theme();
    retranslateUi();

    connect(&services::MarketDataService::instance().fallback(), &MarketFallback::states_changed, this, [this]() {
        if (isVisible())
            reload();
    });
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::theme_changed, this,
            [this](const ui::ThemeTokens&) { apply_theme(); });
}

void MarketSourcesPanel::apply_theme() {
    setStyleSheet(QString("QFrame#marketSources{background:%1;border:1px solid %2;}"
                          "QLabel{background:transparent;color:%3;}"
                          "QLabel#msTitle{color:%4;font-weight:700;letter-spacing:0.5px;}"
                          "QLabel#msName{color:%5;font-weight:600;}"
                          "QLabel#msProblem{color:%6;}"
                          "QPushButton{background:%7;color:%5;border:1px solid %2;padding:2px 8px;}"
                          "QPushButton:hover{border-color:%4;}"
                          "QPushButton:disabled{color:%8;}")
                      .arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM(), ui::colors::TEXT_SECONDARY(),
                           ui::colors::AMBER(), ui::colors::TEXT_PRIMARY(), ui::colors::NEGATIVE(),
                           ui::colors::BG_RAISED(), ui::colors::TEXT_DIM()) +
                  settings_styles::check_ss());
}

void MarketSourcesPanel::retranslateUi() {
    title_->setText(tr("WHEN YAHOO FINANCE HAS NO PRICE"));
    info_->setText(
        tr("Prices and charts come from Yahoo Finance. When it does not answer, limits the terminal or does not know a "
           "symbol, these are asked in this order. A price is used only if it is newer and in the same currency, and "
           "the terminal names its source. Each question counts against your allowance at that provider; the terminal "
           "stays below the smallest plan's."));
    if (isVisible())
        reload();
}

void MarketSourcesPanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslateUi();
    QFrame::changeEvent(e);
}

void MarketSourcesPanel::showEvent(QShowEvent* e) {
    QFrame::showEvent(e);
    reload();
}

void MarketSourcesPanel::reload() {
    while (QLayoutItem* item = grid_->takeAt(0)) {
        if (item->widget())
            item->widget()->deleteLater(); // one of them may have sent us here
        delete item;
    }
    const auto states = services::MarketDataService::instance().fallback().states();
    for (int i = 0; i < states.size(); ++i)
        add_row(i, states.at(i), i == 0, i == states.size() - 1);
}

void MarketSourcesPanel::add_row(int row, const MarketFallback::SourceState& state, bool first, bool last) {
    const MarketSource id = state.id;
    const QString name = msp_name(id);

    auto* on = new QCheckBox;
    on->setChecked(state.on);
    on->setAccessibleName(tr("Ask %1").arg(name));
    connect(on, &QCheckBox::toggled, this, [this, id](bool checked) {
        auto choices = QVector<MarketSourceChoice>();
        for (const auto& s : services::MarketDataService::instance().fallback().states())
            choices.append({s.id, s.id == id ? checked : s.on});
        save(choices);
        QTimer::singleShot(0, this, [this]() { reload(); });
    });
    grid_->addWidget(on, row, 0);

    auto* what = new QWidget;
    auto* wl = new QVBoxLayout(what);
    wl->setContentsMargins(0, 0, 0, 0);
    wl->setSpacing(0);
    auto* title = new QLabel(name);
    title->setObjectName(QStringLiteral("msName"));
    wl->addWidget(title);
    auto* offers = new QLabel(msp_offers(id));
    offers->setWordWrap(true);
    wl->addWidget(offers);
    grid_->addWidget(what, row, 1);

    auto* status = new QLabel(status_text(state, services::MarketDataService::stand_in_brokers()));
    status->setWordWrap(true);
    status->setTextFormat(Qt::PlainText); // a provider's own words
    status->setAccessibleName(tr("%1: state").arg(name));
    grid_->addWidget(status, row, 2);

    const char* credential = services::market_source_info(id).credential;
    if (credential && (!state.ready || state.outcome == Outcome::KeyRefused)) {
        auto* key = new QPushButton(state.ready ? tr("CHANGE KEY") : tr("ADD KEY"));
        key->setAccessibleName(state.ready ? tr("Change the key of %1").arg(name) : tr("Add a key for %1").arg(name));
        connect(key, &QPushButton::clicked, this, [this, credential]() {
            ui::SetupLink link;
            link.screen_id = QStringLiteral("settings");
            link.section = QStringLiteral("credentials");
            link.focus = QString::fromLatin1(credential);
            ui::open_setup_link(link, this);
        });
        grid_->addWidget(key, row, 3);
    }

    const auto mover = [this, id, row](const QString& sign, const QString& says, int by, int column, bool can) {
        auto* b = new QPushButton(sign);
        b->setAccessibleName(says);
        b->setToolTip(says);
        b->setEnabled(can);
        connect(b, &QPushButton::clicked, this, [this, id, by]() { move(id, by); });
        grid_->addWidget(b, row, column);
    };
    mover(QStringLiteral("▲"), tr("Ask %1 earlier").arg(name), -1, 4, !first);
    mover(QStringLiteral("▼"), tr("Ask %1 later").arg(name), 1, 5, !last);
}

void MarketSourcesPanel::move(MarketSource id, int by) {
    QVector<MarketSourceChoice> choices;
    for (const auto& s : services::MarketDataService::instance().fallback().states())
        choices.append({s.id, s.on});
    const auto at = std::find_if(choices.cbegin(), choices.cend(), [id](const auto& c) { return c.id == id; });
    const qsizetype from = at - choices.cbegin(), to = from + by;
    if (at == choices.cend() || to < 0 || to >= choices.size())
        return;
    choices.swapItemsAt(from, to);
    save(choices);
    QTimer::singleShot(0, this, [this]() { reload(); });
}

void MarketSourcesPanel::save(const QVector<MarketSourceChoice>& choices) {
    const auto r =
        SettingsRepository::instance().set(QLatin1String(services::kMarketSourcesSetting),
                                           services::market_source_setting(choices), QStringLiteral("market"));
    problem_->setVisible(r.is_err());
    if (r.is_err()) {
        const QString why = QString::fromStdString(r.error());
        problem_->setText(tr("This could not be saved: %1").arg(why));
        LOG_ERROR("Settings", "Could not store the order of the market data sources: " + why);
        return;
    }
    LOG_INFO("Settings", "Market data sources: " + services::market_source_setting(choices));
}

} // namespace fincept::screens
