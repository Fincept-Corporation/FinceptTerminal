#include "services/prediction/PredictionExchangeAdapter.h"

#include "services/prediction/PendingOrderText.h"

#include <QCryptographicHash>
#include <QLocale>
#include <QTimer>
#include <QUuid>

namespace fincept::services::prediction {

QString PredictionExchangeAdapter::new_client_order_id(const OrderRequest& /*req*/) const {
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

void PredictionExchangeAdapter::place_order(const OrderRequest& req) {
    if (pending_) {
        OrderResult refused;
        refused.error_message = tr("Not sent: it is not known yet what became of the order before it.");
        emit order_placed(refused);
        return;
    }
    PendingOrder order;
    order.request = req;
    if (order.request.client_order_id.isEmpty())
        order.request.client_order_id = new_client_order_id(req);
    order.sent_at = QDateTime::currentDateTimeUtc();
    pending_ = order;
    pending_account_ = account_hash();
    remember(); // before it leaves: from now on its fate can be unknown
    emit pending_order_changed();
    send_order(order.request);
}

void PredictionExchangeAdapter::use_memory(OrderMemory memory) {
    memory_ = std::move(memory);
    QString account;
    std::optional<PendingOrder> kept = pending_order_from_text(memory_.load(), &account);
    if (!kept || pending_)
        return;
    kept->phase = PendingOrder::Phase::Unconfirmed;
    kept->from_last_run = true;
    kept->reason = tr("the terminal was closed before the answer came");
    pending_ = kept;
    pending_account_ = account;
    emit pending_order_changed();
}

void PredictionExchangeAdapter::remember() {
    if (memory_.save)
        memory_.save(pending_ ? pending_order_to_text(*pending_, pending_account_) : QString());
}

QString PredictionExchangeAdapter::account_hash() const {
    return QString::fromLatin1(QCryptographicHash::hash(account_key().toUtf8(), QCryptographicHash::Sha256).toHex());
}

void PredictionExchangeAdapter::finish_order(OrderResult result) {
    if (!pending_ || pending_->phase != PendingOrder::Phase::Sending)
        return;
    if (result.outcome != OrderOutcome::Unknown) {
        settle(result);
        return;
    }
    pending_->phase = PendingOrder::Phase::LookingUp;
    pending_->order_id = result.order_id;
    pending_->reason = result.error_message;
    result.client_order_id = pending_->request.client_order_id;
    result.size = pending_->request.size;
    remember(); // the exchange's id came with the failure
    emit pending_order_changed();
    emit order_placed(result);
    look_up(0);
}

void PredictionExchangeAdapter::settle(OrderResult result) {
    if (!pending_)
        return;
    result.client_order_id = pending_->request.client_order_id;
    result.size = pending_->request.size;
    pending_.reset();
    ++lookup_seq_;
    remember();
    emit pending_order_changed();
    emit order_placed(result);
}

void PredictionExchangeAdapter::set_unconfirmed(const QString& reason) {
    if (!pending_)
        return;
    pending_->phase = PendingOrder::Phase::Unconfirmed;
    pending_->reason = reason;
    emit pending_order_changed();
}

void PredictionExchangeAdapter::look_up(int attempt) {
    const quint64 seq = ++lookup_seq_;
    QTimer::singleShot(lookup_delays_ms_.value(attempt), this, [this, seq, attempt]() {
        if (seq != lookup_seq_ || !pending_)
            return;
        if (account_hash() != pending_account_) {
            set_unconfirmed(account_key().isEmpty()
                                ? tr("no account is connected")
                                : tr("it was sent from another account than the one connected now"));
            return;
        }
        find_order(*pending_, [this, seq, attempt](const OrderLookup& got) {
            if (seq != lookup_seq_ || !pending_)
                return;
            OrderResult result;
            result.looked_up = true;
            if (got.state == OrderLookup::State::Found) {
                result.outcome = OrderOutcome::Accepted;
                result.order_id = got.order_id;
                result.status = got.status;
                result.filled = got.filled;
                result.remaining = got.remaining;
                settle(result);
                return;
            }
            // Not there yet, or not asked: once more, later.
            if (attempt + 1 < lookup_delays_ms_.size()) {
                look_up(attempt + 1);
                return;
            }
            if (got.state == OrderLookup::State::Failed) {
                set_unconfirmed(got.error.isEmpty() ? tr("the exchange could not be asked") : got.error);
                return;
            }
            result.error_message =
                tr("%1 did not answer, and at %2 it knew no such order: most likely it was not "
                   "placed. Look at your orders and positions before you send it again.")
                    .arg(display_name(), QLocale().toString(QTime::currentTime(), QLocale::ShortFormat));
            settle(result);
        });
    });
}

void PredictionExchangeAdapter::check_pending_order() {
    if (!pending_ || pending_->phase != PendingOrder::Phase::Unconfirmed)
        return;
    pending_->phase = PendingOrder::Phase::LookingUp;
    pending_->from_last_run = false;
    emit pending_order_changed();
    look_up(lookup_delays_ms_.size()); // now, and only once
}

void PredictionExchangeAdapter::dismiss_pending_order() {
    if (!pending_ || pending_->phase != PendingOrder::Phase::Unconfirmed)
        return;
    pending_.reset();
    ++lookup_seq_;
    remember();
    emit pending_order_changed();
}

} // namespace fincept::services::prediction
