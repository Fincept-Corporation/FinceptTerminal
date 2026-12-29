#pragma once
// AnswerMemory — what a broker has answered lately, by account. Reading takes time and may cost
// something, so an answer is used for as long as it can be trusted: until an order goes out, or
// until it is too old for its purpose. Safe to use from several threads.
//
// Qt Core only; covered by the tests of the adapters that use it (tests/tst_broker_metaapi.cpp).

#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <QSet>
#include <QString>

#include <optional>

namespace fincept::trading {

class AnswerMemory {
  public:
    AnswerMemory() { clock_.start(); }

    std::optional<QJsonDocument> recall(const QString& account, const QString& what, qint64 max_age_ms) {
        QMutexLocker lock(&mutex_);
        const Account& known = accounts_[account];
        const auto it = known.answers.constFind(what);
        if (it == known.answers.cend() || clock_.elapsed() - it->at_ms > max_age_ms)
            return std::nullopt;
        return it->json;
    }

    /// The same for an answer about the past of the day: good until the account does something. Its
    /// books need a moment for that, so what was read right after does not count.
    std::optional<QJsonDocument> recall_past(const QString& account, const QString& what) {
        QMutexLocker lock(&mutex_);
        const Account& known = accounts_[account];
        const auto it = known.answers.constFind(what);
        if (it == known.answers.cend() || clock_.elapsed() - it->at_ms > 600'000 ||
            (known.changed_ms > 0 && it->at_ms < known.changed_ms + 4'000))
            return std::nullopt;
        return it->json;
    }

    int orders_sent(const QString& account) {
        QMutexLocker lock(&mutex_);
        return accounts_[account].orders_sent;
    }

    /// `sent` is orders_sent() from before the question: with an order sent meanwhile the answer is
    /// out of date. `holdings`: it tells what is held or resting, which an order changes.
    void keep(const QString& account, const QString& what, const QJsonDocument& json, int sent, bool holdings = false) {
        QMutexLocker lock(&mutex_);
        Account& known = accounts_[account];
        if (known.orders_sent != sent)
            return;
        const qint64 now = clock_.elapsed();
        if (holdings) {
            const auto before = known.answers.constFind(what);
            if (before != known.answers.cend() && contents(before->json) != contents(json))
                known.changed_ms = now; // a stop was hit, an order filled, or it was another device
        }
        known.answers.insert(what, {json, now, holdings});
    }

    void order_sent(const QString& account) {
        QMutexLocker lock(&mutex_);
        Account& known = accounts_[account];
        ++known.orders_sent;
        known.changed_ms = clock_.elapsed();
        known.answers.removeIf([](const auto& it) { return it.value().holdings; });
    }

  private:
    struct Answer {
        QJsonDocument json;
        qint64 at_ms = 0;
        bool holdings = false;
    };
    struct Account {
        QHash<QString, Answer> answers;
        int orders_sent = 0;
        qint64 changed_ms = 0;
    };

    // The tickets in an answer, with their sizes: a list, or an object with one of positions and one
    // of orders.
    static QSet<QString> contents(const QJsonDocument& json) {
        QSet<QString> rows;
        const QJsonObject both = json.object();
        for (const QJsonArray& list :
             {json.array(), both.value("positions").toArray(), both.value("orders").toArray()}) {
            for (const QJsonValue& value : list) {
                const QJsonObject row = value.toObject();
                rows.insert(row.value("id").toVariant().toString() + row.value("ticket").toVariant().toString() + ' ' +
                            QString::number(row.value("volume").toDouble()));
            }
        }
        return rows;
    }

    QMutex mutex_;
    QElapsedTimer clock_;
    QHash<QString, Account> accounts_;
};

} // namespace fincept::trading
