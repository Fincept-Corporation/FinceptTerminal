// src/services/equity/CompanyDatesService.cpp
#include "services/equity/CompanyDatesService.h"

#include "core/logging/Logger.h"
#include "datahub/DataHub.h"
#include "datahub/TopicPolicy.h"
#include "python/PythonRunner.h"

#include <QJsonDocument>
#include <QPointer>
#include <QTimer>

#include <chrono>
#include <utility>

namespace fincept::services::equity {

namespace {

constexpr const char* kCompanyDatesTag = "CompanyDates";
constexpr int kCompanyDatesGatherMs = 400;
constexpr int kCompanyDatesPauseMs = 20 * 1000;
constexpr int kCompanyDatesBatch = 100;  ///< companies per run
constexpr int kCompanyDatesLookups = 20; ///< of which this many are asked for their dividend days
constexpr std::chrono::hours kCompanyDatesFailedTtl{1};
constexpr std::chrono::hours kCompanyDatesUnknownRetry{12};

} // namespace

CompanyDatesService& CompanyDatesService::instance() {
    static CompanyDatesService s;
    return s;
}

CompanyDatesService::CompanyDatesService() {
    qRegisterMetaType<CompanyDates>();
    gather_ = new QTimer(this);
    gather_->setSingleShot(true);
    gather_->setInterval(kCompanyDatesGatherMs);
    connect(gather_, &QTimer::timeout, this, &CompanyDatesService::run_next);
    pause_ = new QTimer(this);
    pause_->setSingleShot(true);
    pause_->setInterval(kCompanyDatesPauseMs);
    connect(pause_, &QTimer::timeout, this, &CompanyDatesService::run_next);
}

void CompanyDatesService::ensure_registered_with_hub() {
    if (registered_)
        return;
    registered_ = true;
    auto& hub = fincept::datahub::DataHub::instance();
    hub.register_producer(this);
    fincept::datahub::TopicPolicy policy;
    policy.ttl_ms = 12 * 60 * 60 * 1000;
    policy.min_interval_ms = 10 * 60 * 1000;
    policy.refresh_timeout_ms = 5 * 60 * 1000; // long lists are fetched one hundred at a time
    hub.set_policy_pattern(company_dates_topic(QStringLiteral("*")), policy);
}

QStringList CompanyDatesService::topic_patterns() const {
    return {company_dates_topic(QStringLiteral("*"))};
}

void CompanyDatesService::refresh(const QStringList& topics) {
    const qsizetype prefix = company_dates_topic({}).size();
    for (const QString& topic : topics)
        if (const QString symbol = topic.mid(prefix); !symbol.isEmpty() && !queue_.contains(symbol))
            queue_.append(symbol);
    gather_->start();
}

void CompanyDatesService::run_next() {
    if (running_)
        return; // on_answer() goes on
    QStringList batch = queue_.mid(0, kCompanyDatesBatch);
    if (batch.isEmpty() && !pause_->isActive())
        batch = pending_.mid(0, kCompanyDatesBatch);
    if (batch.isEmpty())
        return;
    for (const QString& s : std::as_const(batch)) {
        queue_.removeAll(s);
        pending_.removeAll(s);
    }
    running_ = true;
    QPointer<CompanyDatesService> self = this;
    python::PythonRunner::instance().run(
        QStringLiteral("equity_research_data.py"),
        {QStringLiteral("dates"), batch.join(QLatin1Char(',')), QString::number(kCompanyDatesLookups)},
        [self, batch](python::PythonResult r) {
            if (self)
                self->on_answer(batch, r.success, r.output, r.error);
        });
}

void CompanyDatesService::on_answer(const QStringList& asked, bool ok, const QString& output, const QString& error) {
    running_ = false;
    auto& hub = fincept::datahub::DataHub::instance();
    const QJsonObject answer =
        ok ? QJsonDocument::fromJson(python::extract_json(output).toUtf8()).object() : QJsonObject{};
    if (!answer.contains(QLatin1String("rows"))) {
        QString why = ok ? answer.value(QLatin1String("error")).toString() : error;
        if (why.isEmpty())
            why = tr("The company dates could not be loaded.");
        LOG_WARN(kCompanyDatesTag, QStringLiteral("%1 companies: %2").arg(asked.size()).arg(why.left(200)));
        for (const QString& s : asked)
            hub.publish_error(company_dates_topic(s), why);
        pending_.clear(); // the hub asks again in its own time
        if (!queue_.isEmpty())
            gather_->start();
        return;
    }
    const CompanyDatesAnswer dates = parse_company_dates(answer);
    for (const CompanyDates& d : dates.rows) {
        const QString topic = company_dates_topic(d.symbol);
        if (d.dividends == CompanyDates::Dividends::Failed)
            hub.publish(topic, QVariant::fromValue(d), kCompanyDatesFailedTtl);
        else
            hub.publish(topic, QVariant::fromValue(d));
        if (d.dividends == CompanyDates::Dividends::Pending && !pending_.contains(d.symbol))
            pending_.append(d.symbol);
    }
    for (const QString& s : dates.unknown)
        hub.publish_error(company_dates_topic(s), tr("Yahoo Finance does not know %1.").arg(s),
                          kCompanyDatesUnknownRetry);
    LOG_DEBUG(kCompanyDatesTag, QStringLiteral("%1 companies, %2 unknown, %3 waiting for dividend days")
                                    .arg(dates.rows.size())
                                    .arg(dates.unknown.size())
                                    .arg(pending_.size()));
    if (!queue_.isEmpty())
        gather_->start();
    if (!pending_.isEmpty())
        pause_->start();
}

} // namespace fincept::services::equity
