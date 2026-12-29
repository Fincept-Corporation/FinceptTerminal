#pragma once
// Stand-in for the order hub: writes down what is asked of it, answers what the test says.
// Called from the service's worker thread, so everything is behind one lock.
#include "trading/TradingTypes.h"

#include <QJsonObject>
#include <QMutex>
#include <QStringList>
#include <QThread>

#include <atomic>

namespace fincept::trading {

class UnifiedTrading {
  public:
    static UnifiedTrading& instance() {
        static UnifiedTrading trading;
        return trading;
    }
    bool uses_native_paper(const QString&) const { return false; }
    static double largest_order(const QString&, const QString&) { return instance().most; }

    UnifiedOrderResponse place_order(const QString&, const UnifiedOrder& order) {
        while (held_up) // the broker takes its time
            QThread::msleep(5);
        QMutexLocker lock(&mutex);
        note(QStringLiteral("place %1 %2 %3 @%4 trigger %5")
                 .arg(order_side_str(order.side), order_type_str(order.order_type))
                 .arg(order.quantity)
                 .arg(order.price)
                 .arg(order.stop_price));
        if (!orders_refused.isEmpty())
            return {false, {}, orders_refused, "live"};
        const QString id = next("S");
        if (!unanswered.isEmpty()) { // it is there, but nobody says so
            BrokerOrderInfo there;
            there.order_id = id;
            there.symbol = order.symbol;
            there.side = QString::fromLatin1(order_side_str(order.side));
            there.order_type = QString::fromLatin1(order_type_str(order.order_type));
            there.quantity = order.quantity;
            there.trigger_price = order.stop_price;
            there.price = order.price;
            there.status = "trigger_pending";
            book << there;
            return {false, {}, std::exchange(unanswered, {}), "live"};
        }
        return {true, id, {}, "live"};
    }
    UnifiedOrderResponse change_order(const QString&, const QString& id, const OrderEdit& edit) {
        QMutexLocker lock(&mutex);
        note(QStringLiteral("change %1 to %2 %3 @%4")
                 .arg(id, edit.type ? order_type_str(*edit.type) : "same")
                 .arg(edit.quantity.value_or(-1))
                 .arg(edit.price.value_or(-1)));
        return changes_refused.isEmpty() ? UnifiedOrderResponse{true, id, {}, "live"}
                                         : UnifiedOrderResponse{false, id, changes_refused, "live"};
    }
    UnifiedOrderResponse cancel_order(const QString&, const QString& id) {
        QMutexLocker lock(&mutex);
        note("cancel " + id);
        return {cancels_refused.isEmpty(), id, cancels_refused, "live"};
    }
    GttPlaceResponse place_gtt(const QString&, const GttOrder& order, const QString&) {
        QMutexLocker lock(&mutex);
        note("gtt " + legs(order));
        const bool refused = !gtts_refused.isEmpty() || order.triggers.first().trigger_price == refuse_gtt_at;
        if (refused)
            return {false, {}, gtts_refused};
        const QString id = next("G");
        if (!unanswered.isEmpty()) {
            GttOrder there = order;
            there.gtt_id = id;
            there.status = "active";
            gtts << there;
            return {false, {}, std::exchange(unanswered, {})};
        }
        if (!lost.isEmpty()) // it never arrived
            return {false, {}, std::exchange(lost, {})};
        return {true, id, {}};
    }
    ApiResponse<GttOrder> modify_gtt(const QString&, const QString& id, const GttOrder& order, const QString&) {
        QMutexLocker lock(&mutex);
        note(QStringLiteral("move %1: %2").arg(id, legs(order)));
        return {changes_refused.isEmpty(), order, changes_refused};
    }
    ApiResponse<QJsonObject> cancel_gtt(const QString&, const QString& id) {
        QMutexLocker lock(&mutex);
        note("cancel " + id);
        return {cancels_refused.isEmpty(), QJsonObject{}, cancels_refused};
    }
    ApiResponse<QVector<BrokerOrderInfo>> order_book(const QString&) {
        QMutexLocker lock(&mutex);
        return {book_unreadable.isEmpty(), book, book_unreadable};
    }
    ApiResponse<QVector<GttOrder>> list_gtts(const QString&) {
        QMutexLocker lock(&mutex);
        return {book_unreadable.isEmpty(), gtts, book_unreadable};
    }

    ApiResponse<double> quantity_held(const QString&, const QString&, const QString&, const QString&) {
        QMutexLocker lock(&mutex);
        return {position_unreadable.isEmpty(), held, position_unreadable};
    }
    ApiResponse<QVector<BrokerQuote>> get_multi_quotes(const QString&, const QVector<QPair<QString, QString>>&) {
        QMutexLocker lock(&mutex);
        BrokerQuote quote;
        quote.ltp = last;
        return {true, QVector<BrokerQuote>{quote}, {}};
    }

    void reset() {
        QMutexLocker lock(&mutex);
        held = most = 0;
        last = 100;
        asked_.clear();
        gtts.clear();
        orders_refused.clear();
        changes_refused.clear();
        gtts_refused.clear();
        cancels_refused.clear();
        book.clear();
        book_unreadable.clear();
        position_unreadable.clear();
        unanswered.clear();
        lost.clear();
        held_up = false;
        refuse_gtt_at = 0;
        count_ = 0;
    }
    /// Everything asked since the last look.
    QStringList asked() {
        QMutexLocker lock(&mutex);
        return std::exchange(asked_, {});
    }
    int waiting() {
        QMutexLocker lock(&mutex);
        return int(asked_.size());
    }

    QVector<GttOrder> gtts;        // at the broker right now, as are:
    QVector<BrokerOrderInfo> book; // orders
    double held = 0, last = 100;   // shares, the price
    std::atomic<bool> held_up = false;
    QString unanswered, lost; // the error of the next request that arrives, or that does not
    QString book_unreadable, position_unreadable;
    double most = 0;             // the exchange takes in one order
    QString orders_refused, changes_refused, cancels_refused, gtts_refused;
    double refuse_gtt_at = 0; // a trigger price it does not take
    QMutex mutex;

  private:
    static QString legs(const GttOrder& order) {
        QStringList out;
        for (const GttTrigger& leg : order.triggers)
            out << QStringLiteral("%1 %2 at %3").arg(order_side_str(leg.side)).arg(leg.quantity).arg(leg.trigger_price);
        return out.join(QStringLiteral(" or "));
    }
    void note(const QString& what) { asked_ << what; }
    QString next(const char* kind) { return QString::fromLatin1(kind) + QString::number(++count_); }
    QStringList asked_;
    int count_ = 0;
};

} // namespace fincept::trading
