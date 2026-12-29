#include "services/options/OptionHistory.h"

#include "core/logging/Logger.h"
#include "core/market/MarketSessions.h"
#include "python/PythonRunner.h"
#include "services/options/OptionChainService.h"
#include "services/options/OptionExpiry.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QPointer>
#include <QtConcurrent/QtConcurrent>

#include <algorithm>
#include <utility>

namespace fincept::services::options {

namespace {

const QString kOhScript = QStringLiteral("derivatives/option_history.py");
constexpr int kOhBatchDays = 8; // per run of the script
constexpr int kOhTimeoutMs = 180'000;
constexpr int kOhCatchUpDays = 20; // more than that is for the user to decide

QString oh_since(int months = 12) {
    return QDate::currentDate().addMonths(-months).toString(Qt::ISODate);
}

std::function<bool(QDate)> oh_trading_days(const QString& exchange) {
    const auto* venue =
        core::market::venue_by_code(exchange == QLatin1String("US") ? QStringLiteral("NYSE") : exchange);
    return [venue](QDate d) { return venue ? core::market::is_trading_day(*venue, d) : d.dayOfWeek() <= 5; };
}

/// The last day whose file an Indian exchange has published: it follows some hours after the close.
QDate oh_last_published() {
    const QDateTime now = QDateTime::currentDateTimeUtc().toTimeZone(india_time_zone());
    return now.time() >= QTime(20, 30) ? now.date() : now.date().addDays(-1);
}

/// The JSON object a run printed; `problem` says why there is none.
QJsonObject oh_reply(const QString& output, QString* problem) {
    const QJsonObject j = QJsonDocument::fromJson(output.toUtf8()).object();
    if (!j.value(QLatin1String("ok")).toBool())
        *problem = j.value(QLatin1String("message")).toString(OptionHistory::tr("The reply could not be read."));
    return j;
}

} // namespace

OptionHistory& OptionHistory::instance() {
    static OptionHistory s;
    return s;
}

QVector<OptionDay> OptionHistory::year_of(const QString& exchange, const QString& underlying) const {
    auto r = IvHistoryRepository::instance().get_days(exchange, underlying, oh_since());
    if (r.is_err())
        return {};
    QVector<OptionDay> days = r.value();
    history::add_realised(days);
    return days;
}

// ── US: one symbol ──────────────────────────────────────────────────────────

void OptionHistory::load_us(const QString& symbol, bool again) {
    if (symbol.isEmpty() || asked_.contains(symbol) || (!again && tried_.value(symbol) == QDate::currentDate()))
        return;
    const auto open = oh_trading_days(QStringLiteral("US"));
    QString last;
    const auto stored = IvHistoryRepository::instance().get_days(QStringLiteral("US"), symbol, oh_since());
    for (const OptionDay& d : stored.is_ok() ? stored.value() : QVector<OptionDay>{})
        if (std::isfinite(d.iv))
            last = d.date_iso;
    const QDate from = last.isEmpty() ? QDate::currentDate().addMonths(-12) : QDate::fromString(last, Qt::ISODate);
    if (history::missing_days(from, QDate::currentDate().addDays(-1), {last}, open).size() <= 1)
        return; // the dataset is a day behind anyway

    tried_[symbol] = QDate::currentDate();
    asked_.insert(symbol);
    python::PythonRunner::RunOptions opts;
    opts.timeout_ms = kOhTimeoutMs;
    QPointer<OptionHistory> self = this;
    python::PythonRunner::instance().run_with_options(
        kOhScript, {QStringLiteral("us"), symbol, from.toString(Qt::ISODate)}, opts,
        [self, symbol, open](python::PythonResult res) {
            if (!self)
                return;
            QString problem = res.success ? QString() : res.error;
            if (problem.isEmpty()) {
                const QJsonObject reply = oh_reply(res.output, &problem);
                if (problem.isEmpty()) {
                    const auto saved = IvHistoryRepository::instance().save_days(history::read_us(reply, open));
                    if (saved.is_err())
                        problem = QString::fromStdString(saved.error());
                }
            }
            if (!problem.isEmpty())
                LOG_WARN("OptionHistory",
                         logf("Volatility history not loaded", {{"symbol", symbol}, {"error", problem}}));
            self->problems_[symbol] = problem;
            self->asked_.remove(symbol);
            emit self->changed(QStringLiteral("US"), symbol);
        });
    emit changed(QStringLiteral("US"), symbol);
}

// ── NSE and BSE: whole sessions ─────────────────────────────────────────────

OptionHistory::Missing OptionHistory::missing(const QString& exchange, int months) const {
    const auto stored = IvHistoryRepository::instance().stored_days(exchange, oh_since(months));
    const auto days = history::missing_days(QDate::currentDate().addMonths(-months), oh_last_published(),
                                            stored.is_ok() ? stored.value() : QStringList(), oh_trading_days(exchange));
    const double file_mb = exchange == QLatin1String("BSE") ? 0.2 : 1.4;
    return {int(days.size()), days.size() * file_mb};
}

void OptionHistory::load_sessions(const QString& exchange, int months) {
    const auto stored = IvHistoryRepository::instance().stored_days(exchange, oh_since(months));
    if (stored.is_err()) {
        problems_[exchange] = QString::fromStdString(stored.error());
        emit progress_changed();
        return;
    }
    load_days(exchange, history::missing_days(QDate::currentDate().addMonths(-months), oh_last_published(),
                                              stored.value(), oh_trading_days(exchange)));
}

void OptionHistory::keep_current(const QString& exchange) {
    if (progress_.total > 0 || tried_.value(exchange) == oh_last_published())
        return;
    const auto r = IvHistoryRepository::instance().stored_days(exchange, oh_since());
    const QStringList stored = r.is_ok() ? r.value() : QStringList();
    if (stored.isEmpty())
        return;
    const QDate last = QDate::fromString(*std::max_element(stored.cbegin(), stored.cend()), Qt::ISODate);
    const auto days = history::missing_days(last.addDays(1), oh_last_published(), {}, oh_trading_days(exchange));
    if (days.size() > kOhCatchUpDays)
        return;
    tried_[exchange] = oh_last_published();
    load_days(exchange, days);
}

void OptionHistory::load_days(const QString& exchange, const QVector<QDate>& days) {
    if (progress_.total > 0 || days.isEmpty())
        return;
    problems_.remove(exchange);
    queue_ = days;
    progress_ = {exchange, 0, int(days.size())};
    cancel_ = std::make_shared<std::atomic<bool>>(false);
    LOG_INFO("OptionHistory",
             logf("Loading closing prices", {{"exchange", exchange}, {"days", QString::number(days.size())}}));
    emit progress_changed();
    next_batch();
}

void OptionHistory::stop() {
    if (progress_.total == 0)
        return;
    cancel_->store(true);
    queue_.clear();
}

void OptionHistory::next_batch() {
    if (queue_.isEmpty()) {
        finish({});
        return;
    }
    const int count = int(std::min<qsizetype>(kOhBatchDays, queue_.size()));
    QStringList args{QStringLiteral("sessions"), progress_.exchange};
    for (int i = 0; i < count; ++i)
        args << queue_[i].toString(Qt::ISODate);
    queue_.remove(0, count);

    python::PythonRunner::RunOptions opts;
    opts.timeout_ms = kOhTimeoutMs * 2; // a slow line: 8 files of 1.4 MB
    opts.cancel_token = cancel_;
    opts.max_output_bytes = 16LL * 1024 * 1024;
    const double rate = OptionChainService::instance().risk_free_rate_for({});
    QPointer<OptionHistory> self = this;
    python::PythonRunner::instance().run_with_options(
        kOhScript, args, opts, [self, rate, count](python::PythonResult res) {
            if (!self)
                return;
            if (!res.success) {
                self->finish(self->cancel_->load() ? QString() : res.error);
                return;
            }
            (void)QtConcurrent::run([self, rate, count, out = res.output]() {
                QString problem;
                const QJsonObject reply = oh_reply(out, &problem);
                if (problem.isEmpty()) {
                    const history::Sessions read = history::read_sessions(reply, rate);
                    const auto saved = IvHistoryRepository::instance().save_days(read.days, read.by_expiry);
                    problem = saved.is_err() ? QString::fromStdString(saved.error())
                                             : reply.value(QLatin1String("message")).toString();
                }
                if (!self)
                    return;
                QMetaObject::invokeMethod(
                    self,
                    [self, problem, count]() {
                        if (!self)
                            return;
                        self->progress_.done += count;
                        if (!problem.isEmpty()) {
                            self->finish(problem);
                            return;
                        }
                        emit self->progress_changed();
                        self->next_batch();
                    },
                    Qt::QueuedConnection);
            });
        });
}

void OptionHistory::finish(const QString& problem) {
    const QString exchange = progress_.exchange;
    progress_ = {};
    queue_.clear();
    if (!problem.isEmpty()) {
        problems_[exchange] = problem;
        LOG_WARN("OptionHistory", logf("Closing prices not loaded", {{"exchange", exchange}, {"error", problem}}));
    }
    emit progress_changed();
    emit changed(exchange, {});
}

} // namespace fincept::services::options
