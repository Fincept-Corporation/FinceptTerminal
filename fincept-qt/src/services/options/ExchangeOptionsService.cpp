#include "services/options/ExchangeOptionsService.h"

#include "core/config/AppPaths.h"
#include "core/logging/Logger.h"
#include "core/market/Countries.h"
#include "core/market/MarketProfile.h"
#include "python/PythonRunner.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

namespace fincept::services::options {

namespace {

constexpr int kExoUnderlyingsMaxAgeS = 24 * 3600;
constexpr int kExoFuturesMaxAgeS = 10 * 60;
constexpr int kExoTimeoutMs = 60 * 1000;
constexpr qint64 kExoMaxBytes = 4LL * 1024 * 1024;
const char* const kExoScript = "derivatives/exchange_options.py";

QString exo_path(const QString& country) {
    return AppPaths::cache() + QStringLiteral("/derivatives/underlyings_") + country + QStringLiteral(".json");
}

bool exo_fresh(const QDateTime& at, int max_age_s) {
    return at.isValid() && at.secsTo(QDateTime::currentDateTimeUtc()) < max_age_s;
}

} // namespace

ExchangeOptionsService& ExchangeOptionsService::instance() {
    static ExchangeOptionsService s;
    return s;
}

ExchangeOptionsService::ExchangeOptionsService() : QObject(nullptr) {}

QString ExchangeOptionsService::home_country() {
    if (core::market::uncovered_option_market().isEmpty())
        return {};
    const QString home = core::market::MarketProfileStore::instance().home_country();
    return exchange::is_served(home) ? home : QString();
}

QString ExchangeOptionsService::country_of(const QString& symbol) {
    const QString home = home_country();
    if (!home.isEmpty()) {
        // Roots without a market suffix ("TEO") are the home exchange's before they are a US ticker.
        if (const UnderlyingsPtr list = underlyings_now(home)) {
            const QString s = symbol.trimmed();
            for (const exchange::Underlying& u : list->rows)
                if (u.symbol.compare(s, Qt::CaseInsensitive) == 0)
                    return home;
        }
    }
    return exchange::listing_country(symbol, home);
}

ExchangeOptionsService::UnderlyingsPtr ExchangeOptionsService::underlyings_now(const QString& country) {
    if (const auto held = underlyings_.constFind(country); held != underlyings_.constEnd())
        return held->list;
    UnderlyingsPtr list;
    QFile f(exo_path(country));
    if (f.size() < 512LL * 1024 && f.open(QIODevice::ReadOnly)) { // ~10-30 KB: a synchronous read is fine
        auto saved = std::make_shared<exchange::UnderlyingList>(exchange::parse_underlyings(f.readAll()));
        if (saved->ok())
            list = saved;
    }
    underlyings_.insert(country, {list, QDateTime()}); // null too: the file is read once
    return list;
}

quint64 ExchangeOptionsService::underlyings(const QString& country, QObject* ctx, UnderlyingsCallback cb) {
    if (const UnderlyingsPtr list = underlyings_now(country);
        list && exo_fresh(underlyings_.value(country).at, kExoUnderlyingsMaxAgeS))
        return later(ctx, [cb, list] { cb(list); });
    return ask(QStringLiteral("underlyings"), country, ctx, [this, country, cb](const Answer& a) {
        auto list = std::make_shared<exchange::UnderlyingList>(exchange::parse_underlyings(a.json));
        if (list->ok()) {
            underlyings_.insert(country, {list, QDateTime::currentDateTimeUtc()});
            QDir().mkpath(QFileInfo(exo_path(country)).absolutePath());
            QSaveFile f(exo_path(country));
            if (f.open(QIODevice::WriteOnly)) {
                f.write(a.json);
                f.commit();
            }
        } else if (const UnderlyingsPtr old = underlyings_now(country);
                   old && list->status != QLatin1String("not_available")) {
            cb(old); // what is listed changes little; the chain itself carries its own date
            return;
        } else if (list->message.isEmpty()) {
            list->message = a.failure.isEmpty() ? tr("The list of options could not be loaded.") : a.failure;
        }
        cb(list);
    });
}

quint64 ExchangeOptionsService::futures(const QString& country, bool force, QObject* ctx, FuturesCallback cb) {
    if (const auto held = futures_.constFind(country);
        !force && held != futures_.constEnd() && exo_fresh(held->at, kExoFuturesMaxAgeS))
        return later(ctx, [cb, list = held->list] { cb(list); });
    return ask(QStringLiteral("futures"), country, ctx, [this, country, cb](const Answer& a) {
        auto list = std::make_shared<exchange::FuturesList>(exchange::parse_futures(a.json));
        if (list->ok())
            futures_.insert(country, {list, QDateTime::currentDateTimeUtc()});
        else if (list->message.isEmpty())
            list->message = a.failure.isEmpty() ? tr("The futures could not be loaded.") : a.failure;
        cb(list);
    });
}

QString ExchangeOptionsService::delay_text(const market::FreeChain& chain) {
    return chain.foreign() ? delay_text(chain.delay) : tr("delayed");
}

QString ExchangeOptionsService::delay_text(const QString& delay) {
    const QLatin1String day("end of day of ");
    const QLatin1String minutes(" min");
    if (delay.startsWith(day))
        return tr("end of day of %1").arg(delay.mid(day.size()));
    if (delay.endsWith(minutes))
        return tr("%1 min", "how late the prices are").arg(delay.chopped(minutes.size()));
    return delay == QLatin1String("end of day") ? tr("end of day") : delay;
}

QString ExchangeOptionsService::price_text(const market::FreeChain& chain) {
    if (chain.basis == market::PriceBasis::Settlement)
        return tr("settlement prices");
    return chain.basis == market::PriceBasis::Last ? tr("last trades") : tr("bid/ask mids");
}

quint64 ExchangeOptionsService::later(QObject* ctx, std::function<void()> done) {
    // Under a key of its own, so that cancel() finds it like a running request.
    const quint64 id = ++next_id_;
    const QString key = QString::number(id);
    waiting_[key].append({id, ctx, [done](const Answer&) { done(); }});
    QMetaObject::invokeMethod(
        this,
        [this, key] {
            for (const Waiter& w : waiting_.take(key))
                if (w.ctx)
                    w.done({});
        },
        Qt::QueuedConnection);
    return id;
}

quint64 ExchangeOptionsService::ask(const QString& command, const QString& country, QObject* ctx,
                                    std::function<void(const Answer&)> done) {
    const quint64 id = ++next_id_;
    const QString key = command + QLatin1Char(' ') + country;
    const bool running = waiting_.contains(key);
    waiting_[key].append({id, ctx, std::move(done)});
    if (running)
        return id;
    python::PythonRunner::RunOptions opts;
    opts.timeout_ms = kExoTimeoutMs;
    opts.max_output_bytes = kExoMaxBytes;
    LOG_INFO("Derivatives", QStringLiteral("Asking the exchange of %1 for its %2").arg(country, command));
    python::PythonRunner::instance().run_with_options(
        QString::fromLatin1(kExoScript), {command, country}, opts, [this, key](python::PythonResult res) {
            Answer a;
            if (res.success)
                a.json = res.output.toUtf8();
            else
                a.failure = res.error;
            if (!res.success)
                LOG_WARN("Derivatives", QStringLiteral("exchange_options.py %1 failed: %2").arg(key, res.error));
            for (const Waiter& w : waiting_.take(key))
                if (w.ctx)
                    w.done(a);
        });
    return id;
}

void ExchangeOptionsService::cancel(quint64 request_id) {
    // The key stays while the script runs: the next one to ask joins that run.
    for (QVector<Waiter>& list : waiting_)
        list.removeIf([request_id](const Waiter& w) { return w.id == request_id; });
}

} // namespace fincept::services::options
