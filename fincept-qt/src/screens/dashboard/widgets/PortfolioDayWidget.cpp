#include "screens/dashboard/widgets/PortfolioDayWidget.h"

#include "datahub/DataHub.h"
#include "datahub/DataHubMetaTypes.h"
#include "screens/dashboard/widgets/PortfolioDayView.h"
#include "services/markets/MarketDataService.h"
#include "services/portfolio/PortfolioDay.h"
#include "services/portfolio/PortfolioService.h"
#include "ui/theme/Theme.h"

#include <QTimer>

#include <utility>

namespace fincept::screens::widgets {

using fincept::services::MarketDataService;
using fincept::services::PortfolioService;

PortfolioDayWidget::PortfolioDayWidget(const QJsonObject& cfg, QWidget* parent)
    : PortfolioTileBase(tr("WHAT MOVED MY PORTFOLIO"), parent, ui::colors::AMBER()) {
    view_ = new PortfolioDayView(this);
    content_layout()->addWidget(view_, 1);
    connect(view_, &PortfolioDayView::symbol_activated, this, [this](const QString& symbol) { open_symbol(symbol); });

    settle_ = new QTimer(this);
    settle_->setSingleShot(true);
    settle_->setInterval(500);
    connect(settle_, &QTimer::timeout, this, &PortfolioDayWidget::show_day);

    auto& svc = PortfolioService::instance();
    connect(&svc, &PortfolioService::summary_loaded, this, [this](const portfolio::PortfolioSummary& s) {
        if (!has_portfolio() || s.portfolio.id != portfolio_id())
            return;
        have_summary_ = true;
        summary_ = s;
        set_loading(false);
        show_day();
        if (isVisible())
            subscribe_quotes();
    });
    connect(&svc, &PortfolioService::summary_error, this, [this](const QString& pid, const QString& err) {
        if (pid == portfolio_id() && !have_summary_)
            set_error(err);
    });
    for (auto sig : {&PortfolioService::asset_added, &PortfolioService::asset_sold, &PortfolioService::ledger_changed})
        connect(&svc, sig, this, [this](const QString& pid) {
            if (pid == portfolio_id() && isVisible())
                PortfolioService::instance().refresh_summary(pid);
        });
    connect(this, &BaseWidget::refresh_requested, this, [this]() {
        if (!has_portfolio())
            return;
        PortfolioService::instance().refresh_summary(portfolio_id());
        datahub::DataHub::instance().request(topics_, true);
    });

    set_loading(true);
    apply_config(cfg);
}

void PortfolioDayWidget::on_portfolio_selected() {
    datahub::DataHub::instance().unsubscribe(this);
    hub_active_ = false;
    settle_->stop();
    untrack_topics();
    topics_.clear();
    quotes_.clear();
    summary_ = {};
    have_summary_ = false;
    view_->clear();
    set_loading(has_portfolio());
    if (has_portfolio() && isVisible())
        PortfolioService::instance().load_summary(portfolio_id());
}

void PortfolioDayWidget::subscribe_quotes() {
    QStringList topics;
    for (const portfolio::HoldingWithQuote& h : std::as_const(summary_.holdings))
        topics.append(MarketDataService::quote_topic(h.symbol));
    topics.sort();
    if (hub_active_ && topics == topics_)
        return;
    auto& hub = datahub::DataHub::instance();
    hub.unsubscribe(this);
    hub_active_ = true;
    topics_ = topics;
    track_topics(topics_);
    for (const portfolio::HoldingWithQuote& h : std::as_const(summary_.holdings)) {
        const QString symbol = h.symbol;
        const QString topic = MarketDataService::quote_topic(symbol);
        if (h.priced) {
            // The summary has a price for it: a quote that fails makes the tile stale, it must not cover it.
            const QString failure = topic_error(topic);
            note_topic_value(topic);
            if (!failure.isEmpty())
                note_topic_error(topic, failure);
        }
        hub.subscribe(this, topic, [this, symbol, topic](const QVariant& v) {
            if (!v.canConvert<services::QuoteData>())
                return;
            auto q = v.value<services::QuoteData>();
            q.fetched_at =
                MarketDataService::quote_fetched_ms(q, datahub::DataHub::instance().last_publish_ms(topic)) / 1000;
            quotes_.insert(symbol, q);
            note_topic_value(topic);
            if (isVisible() && !settle_->isActive())
                settle_->start();
        });
    }
}

void PortfolioDayWidget::show_day() {
    if (have_summary_)
        view_->set_summary(portfolio::with_quotes(summary_, quotes_));
}

void PortfolioDayWidget::showEvent(QShowEvent* e) {
    PortfolioTileBase::showEvent(e);
    if (!has_portfolio())
        return;
    PortfolioService::instance().load_summary(portfolio_id());
    if (have_summary_) // a new valuation may take a moment
        subscribe_quotes();
}

void PortfolioDayWidget::hideEvent(QHideEvent* e) {
    PortfolioTileBase::hideEvent(e); // unsubscribes this tile from the hub
    hub_active_ = false;
    settle_->stop();
}

void PortfolioDayWidget::retranslateUi() {
    PortfolioTileBase::retranslateUi();
    set_title(tr("WHAT MOVED MY PORTFOLIO"));
}

} // namespace fincept::screens::widgets
