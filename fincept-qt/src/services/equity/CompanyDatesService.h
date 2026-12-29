// src/services/equity/CompanyDatesService.h
//
// Producer of `calendar:company:<symbol>`: the next earnings, ex-dividend and dividend payment day
// of a company (payload CompanyDates).
//
// The companies asked for are fetched together (equity_research_data.py dates). Earnings days come
// for all of them in one answer. Dividend days are given one company at a time, so a run asks for
// a few and publishes what it has ("pending"); the rest follow in further runs, spaced out so that
// a long watchlist does not use up what Yahoo lets the whole terminal ask for.
#pragma once

#include "datahub/Producer.h"
#include "services/equity/CompanyDates.h"

#include <QObject>
#include <QSet>
#include <QStringList>

class QTimer;

namespace fincept::services::equity {

class CompanyDatesService : public QObject, public fincept::datahub::Producer {
    Q_OBJECT
  public:
    static CompanyDatesService& instance();

    /// Register the producer and its topic policy. Idempotent.
    void ensure_registered_with_hub();

    QStringList topic_patterns() const override;
    void refresh(const QStringList& topics) override;
    int max_requests_per_sec() const override { return 5; }

  private:
    CompanyDatesService();
    void run_next();
    void on_answer(const QStringList& asked, bool ok, const QString& output, const QString& error);

    QTimer* gather_ = nullptr; ///< a list is subscribed one symbol at a time: wait for all of it
    QTimer* pause_ = nullptr;  ///< before the next run that asks for dividend days
    QStringList queue_;        ///< asked for by the hub
    QStringList pending_;      ///< published without their dividend days
    bool running_ = false;
    bool registered_ = false;
};

} // namespace fincept::services::equity
