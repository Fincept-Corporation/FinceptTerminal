// src/screens/equity_research/EquityFinancialsTab.cpp
//
// Service wiring of the Financials tab; the UI is EquityFinancialsView (see the header).
#include "screens/equity_research/EquityFinancialsTab.h"

#include "screens/equity_research/EquityFinancialsView.h"
#include "services/equity/EquityResearchService.h"
#include "services/markets/FxRateService.h"
#include "ui/formatting/FormatWidgets.h"

#include <QDateTime>
#include <QPointer>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrent>

#include <cmath>

namespace fincept::screens {

EquityFinancialsTab::EquityFinancialsTab(QWidget* parent) : QWidget(parent) {
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    view_ = new EquityFinancialsView(this);
    lay->addWidget(view_);
    watcher_ = new QFutureWatcher<FinBundlePtr>(this);
    connect(watcher_, &QFutureWatcherBase::finished, this, &EquityFinancialsTab::on_computed);
    connect(view_, &EquityFinancialsView::retry_requested, this, [this]() {
        if (!view_->bundle())
            view_->show_loading(current_symbol_);
        request();
    });
    connect(view_, &EquityFinancialsView::peers_requested, this, &EquityFinancialsTab::request_peers);
    connect(view_, &EquityFinancialsView::compare_requested, this, &EquityFinancialsTab::load_other);
    other_watcher_ = new QFutureWatcher<FinBundlePtr>(this);
    connect(other_watcher_, &QFutureWatcherBase::finished, this, [this]() {
        const FinBundlePtr b = other_watcher_->result();
        if (!b || b->symbol != other_symbol_)
            return;
        remember(b);
        view_->set_other(b);
    });
    // The market value of a share that trades in another currency than its accounts enters the
    // scores once the exchange rate is here.
    connect(&services::FxRateService::instance(), &services::FxRateService::rates_changed, this, [this]() {
        const FinBundlePtr b = view_->bundle();
        if (!b || !b->waits_for_rate || b->symbol != current_symbol_ ||
            !std::isfinite(fin_score_context(b->data, b->info).market_cap))
            return;
        raw_ = b->data;
        info_ = b->info;
        have_raw_ = true;
        compute();
    });
    // A currency / number-format change re-formats what is held (no request).
    ui::formatting::on_format_changed(this, [this]() { view_->refresh_format(); });

    auto& svc = services::equity::EquityResearchService::instance();
    connect(&svc, &services::equity::EquityResearchService::financials_loaded, this,
            &EquityFinancialsTab::on_financials_loaded);
    // Sector / industry (template, Altman variant), reporting currency and market value.
    connect(&svc, &services::equity::EquityResearchService::info_loaded, this,
            [this](const services::equity::StockInfo& info) {
                if (info.symbol == other_symbol_ && other_symbol_ != current_symbol_) {
                    other_info_ = info;
                    if (other_raw_.symbol == other_symbol_)
                        compute_other();
                }
                if (info.symbol != current_symbol_)
                    return;
                const bool changed = info.sector != info_.sector || info.industry != info_.industry ||
                                     info.financial_currency != info_.financial_currency ||
                                     info.currency != info_.currency || info.market_cap != info_.market_cap ||
                                     info.company_name != info_.company_name;
                info_ = info;
                if (have_raw_ && changed)
                    compute();
            });
    connect(&svc, &services::equity::EquityResearchService::load_failed, this,
            [this](const services::equity::LoadFailure& f) { on_load_failed(f); });
    // PEERS: the group the Peers / Valuation tabs load, whoever asked for it.
    connect(&svc, &services::equity::EquityResearchService::peers_loaded, this,
            [this](const QVector<services::equity::PeerData>& peers, const QStringList& requested) {
                if (peers.isEmpty() || requested.value(0).compare(current_symbol_, Qt::CaseInsensitive) != 0)
                    return; // nothing, or the peers of another company (this one may be among them)
                peers_pending_ = false;
                view_->set_peers(peers);
            });
    connect(&svc, &services::equity::EquityResearchService::suggested_peers_loaded, this,
            [this](const QString& symbol, const QStringList& peers) {
                if (!peers_pending_ || symbol.compare(current_symbol_, Qt::CaseInsensitive) != 0)
                    return;
                if (peers.isEmpty()) {
                    peers_pending_ = false;
                    view_->set_peers_state(2, tr("No same-industry peers found for %1.").arg(symbol));
                    return;
                }
                services::equity::EquityResearchService::instance().fetch_peers(current_symbol_, peers);
            });
}

EquityFinancialsTab::~EquityFinancialsTab() = default;

void EquityFinancialsTab::set_symbol(const QString& symbol) {
    if (symbol == current_symbol_)
        return;
    current_symbol_ = symbol;
    raw_ = {};
    have_raw_ = false;
    peers_pending_ = false;
    pending_failure_.clear();
    pending_failure_code_.clear();
    if (info_.symbol != symbol)
        info_ = {};
    if (symbol.isEmpty()) {
        view_->show_idle();
        return;
    }
    // Remembered this session: on screen at once; refreshed quietly only once a day old.
    if (const FinBundlePtr b = memo_.value(symbol)) {
        info_ = b->info;
        view_->set_bundle(b);
        const qint64 age = QDateTime::currentSecsSinceEpoch() - b->fetched_at;
        if (b->fetched_at > 0 && !b->stale && age < kQuietRefreshSec)
            return;
        request();
        return;
    }
    view_->show_loading(symbol);
    request();
}

report::ReportPayload EquityFinancialsTab::report_payload() const {
    return view_->report_payload();
}

void EquityFinancialsTab::show_section(const QString& key) {
    view_->show_section(key);
}

void EquityFinancialsTab::request() {
    if (current_symbol_.isEmpty())
        return;
    auto& svc = services::equity::EquityResearchService::instance();
    svc.load_info_only(current_symbol_);
    svc.fetch_financials(current_symbol_); // cached / in-flight requests are folded by the service
}

void EquityFinancialsTab::on_financials_loaded(services::equity::FinancialsData data) {
    if (data.symbol == other_symbol_ && other_symbol_ != current_symbol_) {
        other_raw_ = std::move(data);
        compute_other();
        return;
    }
    if (data.symbol != current_symbol_)
        return;
    // The same payload broadcast again (another tab asked): nothing new to compute.
    if (have_raw_ && view_->bundle() && data.fetched_at == raw_.fetched_at && data.stale == raw_.stale)
        return;
    raw_ = std::move(data);
    have_raw_ = true;
    if (!raw_.stale) {
        pending_failure_.clear();
        pending_failure_code_.clear();
    }
    compute();
}

void EquityFinancialsTab::compute() {
    // Parsing is done by the service off the GUI thread; the analytics run on a worker too.
    const services::equity::FinancialsData data = raw_;
    const services::equity::StockInfo info = info_;
    const fin_an::Context ctx = fin_score_context(data, info);
    watcher_->setFuture(QtConcurrent::run([data, info, ctx]() { return fin_bundle(data, info, ctx); }));
}

void EquityFinancialsTab::on_computed() {
    const FinBundlePtr b = watcher_->result();
    if (!b || b->symbol != current_symbol_)
        return;
    remember(b);
    view_->set_bundle(b);
    if (!pending_failure_.isEmpty()) {
        view_->show_refresh_failed(pending_failure_);
        pending_failure_.clear();
        pending_failure_code_.clear();
    }
}

void EquityFinancialsTab::remember(const FinBundlePtr& bundle) {
    memo_.insert(bundle->symbol, bundle);
    memo_order_.removeAll(bundle->symbol);
    memo_order_.append(bundle->symbol);
    while (memo_order_.size() > kMemoSize)
        memo_.remove(memo_order_.takeFirst());
}

void EquityFinancialsTab::on_load_failed(const services::equity::LoadFailure& f) {
    if (f.symbol == other_symbol_ && other_symbol_ != current_symbol_ && f.leg == QLatin1String("Financials")) {
        view_->set_compare_status(
            f.code == QLatin1String("no_data")
                ? tr("%1 files no financial statements that the source has.").arg(f.symbol)
                : tr("The statements of %1 could not be loaded: %2").arg(f.symbol, f.message.left(200)),
            true);
        return;
    }
    if (f.symbol != current_symbol_)
        return;
    if (f.leg == QLatin1String("Peers")) {
        if (peers_pending_) {
            peers_pending_ = false;
            view_->set_peers_state(2, f.message.left(200));
        }
        return;
    }
    if (f.leg != QLatin1String("Financials"))
        return;
    if (view_->bundle()) {
        view_->show_refresh_failed(f.message);
    } else if (watcher_->isRunning()) {
        // The saved copy replayed with this failure is still being computed: say it once it shows.
        pending_failure_ = f.message;
        pending_failure_code_ = f.code;
    } else {
        view_->show_error(current_symbol_, f.message, f.code);
    }
}

// ── The second company ───────────────────────────────────────────────────────

void EquityFinancialsTab::load_other(const QString& text) {
    const quint64 lookup = ++other_lookup_;
    const QString typed = text.trimmed().toUpper();
    if (typed == current_symbol_.toUpper()) {
        view_->set_compare_status(tr("That is the company itself: name another one."), true);
        return;
    }
    if (memo_.contains(typed)) {
        fetch_other(typed);
        return;
    }
    view_->set_compare_status(tr("Looking for %1…").arg(text.trimmed()), false);
    QPointer<EquityFinancialsTab> self = this;
    services::equity::EquityResearchService::instance().resolve_symbol(
        text, [self, lookup](bool ok, const services::equity::SymbolResolution& found, const QString& error) {
            if (!self || self->other_lookup_ != lookup)
                return;
            if (!ok) {
                self->view_->set_compare_status(tr("The company could not be looked up: %1").arg(error.left(200)),
                                                true);
            } else if (!found.found) {
                QStringList similar;
                for (const auto& c : found.candidates)
                    similar << c.symbol;
                self->view_->set_compare_status(similar.isEmpty()
                                                    ? tr("No company matches \"%1\".").arg(found.query)
                                                    : tr("No company matches \"%1\". Did you mean %2?")
                                                          .arg(found.query, similar.join(QStringLiteral(", "))),
                                                true);
            } else if (found.resolved_symbol == self->current_symbol_) {
                self->view_->set_compare_status(tr("That is the company itself: name another one."), true);
            } else {
                self->fetch_other(found.resolved_symbol);
            }
        });
}

void EquityFinancialsTab::fetch_other(const QString& symbol) {
    other_symbol_ = symbol;
    other_raw_ = {};
    other_info_ = {};
    if (const FinBundlePtr b = memo_.value(symbol)) {
        view_->set_other(b);
        if (b->fetched_at > 0 && !b->stale && QDateTime::currentSecsSinceEpoch() - b->fetched_at < kQuietRefreshSec)
            return;
    } else {
        view_->set_compare_status(tr("Loading the statements of %1…").arg(symbol), false);
    }
    auto& svc = services::equity::EquityResearchService::instance();
    svc.load_info_only(symbol); // sector and currency
    svc.fetch_financials(symbol);
}

void EquityFinancialsTab::compute_other() {
    const services::equity::FinancialsData data = other_raw_;
    const services::equity::StockInfo info = other_info_;
    const fin_an::Context ctx = fin_score_context(data, info);
    other_watcher_->setFuture(QtConcurrent::run([data, info, ctx]() { return fin_bundle(data, info, ctx); }));
}

void EquityFinancialsTab::request_peers() {
    if (current_symbol_.isEmpty())
        return;
    peers_pending_ = true;
    view_->set_peers_state(1);
    // Same count as the Peers tab, so its later request is served from the shared cache.
    services::equity::EquityResearchService::instance().fetch_suggested_peers(current_symbol_, 7);
}

} // namespace fincept::screens
