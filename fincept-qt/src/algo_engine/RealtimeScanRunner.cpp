// src/algo_engine/RealtimeScanRunner.cpp
#include "algo_engine/RealtimeScanRunner.h"

#include "core/logging/Logger.h"
#include "trading/DataStreamManager.h"
#include "trading/TradingTypes.h" // BrokerQuote

#include <QDateTime>
#include <QTimer>

namespace fincept::algo {

namespace {
constexpr qint64 kScanCoverageEveryMs = 2000;
} // namespace

RealtimeScanRunner::RealtimeScanRunner(const ScanWatch& watch, const QVector<ScanListing>& listings, int elsewhere,
                                       QObject* parent)
    : QObject(parent),
      watch_id_(watch.id),
      listings_(listings),
      elsewhere_(elsewhere),
      rules_(watch.conditions, watch.logic, watch.timeframe, qMax(0, watch.cooldown_min) * 60000LL),
      timeframe_(watch.timeframe),
      account_id_(watch.account_id),
      sweep_ms_(watch.actions.value(QStringLiteral("sweep_ms")).toInt(500)) {}

RealtimeScanRunner::~RealtimeScanRunner() = default;

QString RealtimeScanRunner::consumer_id(const QString& symbol) const {
    return QStringLiteral("uscan:") + watch_id_ + QLatin1Char(':') + symbol;
}

void RealtimeScanRunner::start() {
    const int bars = scan::history_bars(rules_.conditions);
    // Live feed. open_quote_feed is thread-safe (mutates streams/DataHub on the main
    // thread internally) and delivers the callback on this (the scan) thread because
    // `this` is the owner.
    auto& dsm = fincept::trading::DataStreamManager::instance();
    for (const ScanListing& listing : listings_) {
        auto& state = scans_[listing.symbol];
        state = std::make_unique<SymbolScan>(listing.symbol, timeframe_, bars, listing.venue);
        dsm.open_quote_feed(
            this, consumer_id(listing.symbol), account_id_, listing.at_broker.name,
            [state = state.get()](const fincept::trading::BrokerQuote& q) {
                state->quote(q.ltp, q.volume, q.timestamp, QDateTime::currentMSecsSinceEpoch());
            },
            listing.at_broker.exchange);
    }

    sweep_timer_ = new QTimer(this);
    sweep_timer_->setInterval(qMax(100, sweep_ms_));
    connect(sweep_timer_, &QTimer::timeout, this, &RealtimeScanRunner::on_sweep);
    sweep_timer_->start();

    emit status_changed(watch_id_, QStringLiteral("running"));
    LOG_INFO("RealtimeScanRunner", QString("watch=%1 started: %2 symbols, sweep=%3ms, bars=%4")
                                       .arg(watch_id_)
                                       .arg(scans_.size())
                                       .arg(sweep_ms_)
                                       .arg(bars));
}

void RealtimeScanRunner::stop() {
    if (sweep_timer_) {
        sweep_timer_->stop();
        sweep_timer_->deleteLater();
        sweep_timer_ = nullptr;
    }
    auto& dsm = fincept::trading::DataStreamManager::instance();
    for (const auto& entry : scans_)
        dsm.close_quote_feed(consumer_id(entry.first), account_id_);
    LOG_INFO("RealtimeScanRunner", QString("watch=%1 stopped").arg(watch_id_));
}

void RealtimeScanRunner::warm(const QString& symbol, const QVector<OhlcvCandle>& candles, const QString& error) {
    if (const auto it = scans_.find(symbol); it != scans_.end())
        it->second->warm(candles, error, QDateTime::currentMSecsSinceEpoch());
}

void RealtimeScanRunner::on_sweep() {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    scan::Coverage coverage;
    coverage.elsewhere = elsewhere_;
    for (const auto& [symbol, state] : scans_) {
        if (const auto detail = state->new_match(rules_, now))
            emit match_found(watch_id_, symbol, state->price(), *detail);
        switch (state->state()) {
            case SymbolScan::State::Loading:
                ++coverage.loading;
                break;
            case SymbolScan::State::Unpriced:
                ++coverage.unpriced;
                break;
            case SymbolScan::State::Undecided:
                if (++coverage.undecided == 1)
                    coverage.why = QStringLiteral("%1: %2").arg(symbol, state->why());
                break;
            case SymbolScan::State::Decided:
                ++coverage.decided;
                break;
        }
    }
    if (coverage != coverage_ && now - coverage_ms_ >= kScanCoverageEveryMs) {
        coverage_ = coverage;
        coverage_ms_ = now;
        emit coverage_changed(watch_id_, coverage);
    }
}

} // namespace fincept::algo
