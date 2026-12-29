#include "services/cloud/PortfolioCloudAdapter.h"

#include "auth/AuthManager.h"
#include "core/logging/Logger.h"
#include "services/portfolio/PortfolioHistory.h"
#include "services/portfolio/PortfolioLedgerRules.h"
#include "services/portfolio/PortfolioLots.h"
#include "services/portfolio/PortfolioService.h"
#include "services/portfolio/PortfolioValuation.h"
#include "storage/repositories/PortfolioRepository.h"
#include "storage/sync/SyncMap.h"
#include "storage/sync/SyncOutbox.h"

#include <QDateTime>
#include <QHash>
#include <QMetaObject>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::services::cloud {

using fincept::cloud::CloudClient;
using fincept::cloud::CloudResponse;

namespace {

constexpr int kPfPageSize = 500;
constexpr int kPfMaxPages = 1000;
constexpr int kPfParallel = 4;       ///< requests of a push under way at once
constexpr int kPfDailyValues = 3650; ///< days of history kept in the cloud
constexpr int kPfWholeLedger = 1000000;

QString pf_entity() {
    return QStringLiteral("portfolio");
}
/// sync_map entities. Ids of one account mean nothing to another, so each has its own.
QString pf_map(const QString& account) {
    return QStringLiteral("portfolio@") + account;
}
QString pf_row_map(const QString& account) {
    return QStringLiteral("portfolio_txn@") + account;
}
/// The account a portfolio here belongs to: portfolio id -> "<portfolio id>@<account>".
QString pf_account_map() {
    return QStringLiteral("portfolio_account");
}
QString pf_account_mark(const QString& portfolio_id, const QString& account) {
    return portfolio_id + QLatin1Char('@') + account;
}
QString pf_row_key(const QString& portfolio_id, const QString& row_id) {
    return portfolio_id + QLatin1Char('/') + row_id;
}
QString pf_path(const QString& cloud_id) {
    return QStringLiteral("/portfolios/") + cloud_id;
}
QString pf_client_key() {
    return QStringLiteral("client_id");
}

/// The signed-in account. Empty until its profile has been read: without it nothing can be linked.
QString pf_account() {
    const auto& s = fincept::auth::AuthManager::instance().session();
    return s.authenticated && s.user_info.id > 0 ? QString::number(s.user_info.id) : QString();
}

AdapterResult pf_ok() {
    AdapterResult r;
    r.ok = true;
    return r;
}
AdapterResult pf_retry(const QString& why) {
    AdapterResult r;
    r.retry = true;
    r.error = why;
    return r;
}
AdapterResult pf_failed(const CloudResponse& resp) {
    AdapterResult r = pf_retry(resp.error.isEmpty() ? QStringLiteral("request_failed") : resp.error);
    if (resp.is_insufficient_credits()) {
        r.retry = false;
        r.credits_exhausted = true;
    }
    return r;
}
/// The API itself says that there is no such thing. A bare 404 means that the route is missing.
bool pf_gone(const CloudResponse& r) {
    return r.status == 404 && !r.error.startsWith(QLatin1String("http_"));
}
/// An answer that arrived but cannot be what was asked for.
CloudResponse pf_unusable(CloudResponse r, const QString& why = QStringLiteral("unexpected_answer")) {
    if (r.ok) {
        r.ok = false;
        r.error = why;
    }
    return r;
}

// ── Links (sync_map) ─────────────────────────────────────────────────────────

using PfLinks = QHash<QString, CloudLink>;

/// The links of `entity` whose id here starts with `prefix`, by the rest of that id.
Result<PfLinks> pf_links(const QString& entity, const QString& prefix = {}) {
    auto all = SyncMap::all(entity);
    if (all.is_err())
        return Result<PfLinks>::err(all.error());
    PfLinks out;
    for (const SyncMapping& m : all.value())
        if (m.local_id.startsWith(prefix))
            out.insert(m.local_id.mid(prefix.size()), cloud_link_from(m.remote_id, m.remote_updated_at));
    return Result<PfLinks>::ok(std::move(out));
}
Result<PfLinks> pf_row_links(const QString& account, const QString& portfolio_id) {
    return pf_links(pf_row_map(account), pf_row_key(portfolio_id, {}));
}
Result<void> pf_put_link(const QString& entity, const QString& local_id, const CloudLink& link) {
    return SyncMap::put(entity, local_id, link.cloud_id, cloud_link_text(link));
}

/// Forgets every link of a portfolio to the account. Its own goes last: an interrupted run is repeated.
Result<void> pf_forget(const QString& account, const QString& portfolio_id) {
    auto rows = pf_row_links(account, portfolio_id);
    if (rows.is_err())
        return Result<void>::err(rows.error());
    for (auto it = rows.value().constBegin(); it != rows.value().constEnd(); ++it)
        if (auto r = SyncMap::remove_by_local(pf_row_map(account), pf_row_key(portfolio_id, it.key())); r.is_err())
            return r;
    if (auto r = SyncMap::remove_by_local(pf_account_map(), portfolio_id); r.is_err())
        return r;
    return SyncMap::remove_by_local(pf_map(account), portfolio_id);
}

/// It was deleted here and the cloud has not been told yet. Unknown counts as yes.
bool pf_delete_pending(const QString& portfolio_id) {
    const auto rows = SyncOutbox::pending_all(kPfWholeLedger);
    return rows.is_err() || std::any_of(rows.value().cbegin(), rows.value().cend(), [&](const OutboxRow& r) {
               return r.entity == pf_entity() && r.op == QLatin1String("delete") && r.local_id == portfolio_id;
           });
}

/// Which portfolios of the cloud's list were created from the one with this id on its device. When a
/// connection breaks off, Qt sends the request again: the first may have been carried out as well.
/// Every device takes the first of them.
QStringList pf_created_from(const QJsonArray& list, const QString& client) {
    QStringList ids;
    for (const QJsonValue& v : list) {
        const QJsonObject o = v.toObject();
        if (const QString id = o.value(QLatin1String("id")).toString();
            o.value(pf_client_key()).toString() == client && !id.isEmpty())
            ids.append(id);
    }
    ids.sort();
    return ids;
}

/// The portfolio here is what the last sync left. Unknown counts as no.
bool pf_unchanged(const QString& account, const QString& portfolio_id) {
    auto& repo = PortfolioRepository::instance();
    const auto port = repo.get_portfolio(portfolio_id);
    const auto rows = repo.get_transactions(portfolio_id, kPfWholeLedger);
    const auto portfolios = pf_links(pf_map(account));
    const auto links = pf_row_links(account, portfolio_id);
    if (port.is_err() || rows.is_err() || portfolios.is_err() || links.is_err())
        return false;
    return portfolios.value().value(portfolio_id).here == fields_print(port.value()) &&
           rows.value().size() == links.value().size() &&
           std::all_of(rows.value().cbegin(), rows.value().cend(), [&links](const portfolio::Transaction& t) {
               return links.value().value(t.id).here == row_print(t);
           });
}

// ── Positions and daily values ───────────────────────────────────────────────

struct PfPosition {
    QString cloud_id;
    portfolio::PortfolioAsset asset;
};

/// The cloud's positions by symbol, without any that make no sense.
QHash<QString, PfPosition> pf_positions(const QJsonObject& detail) {
    QHash<QString, PfPosition> out;
    for (const QJsonValue& v : detail.value(QLatin1String("assets")).toArray()) {
        const QJsonObject o = v.toObject();
        PfPosition p;
        p.cloud_id = o.value(QLatin1String("id")).toString();
        p.asset.symbol = o.value(QLatin1String("symbol")).toString().trimmed().toUpper();
        p.asset.quantity = cloud_number(o.value(QLatin1String("quantity")));
        p.asset.avg_buy_price = cloud_number(o.value(QLatin1String("avg_buy_price")));
        p.asset.sector = o.value(QLatin1String("sector")).toString();
        p.asset.broker_symbol = o.value(QLatin1String("broker_symbol")).toString();
        p.asset.exchange = o.value(QLatin1String("exchange")).toString();
        if (!p.cloud_id.isEmpty() && !p.asset.symbol.isEmpty())
            out.insert(p.asset.symbol, p);
    }
    return out;
}

QJsonObject pf_position_body(const portfolio::PortfolioAsset& a) {
    return {{"quantity", a.quantity},
            {"avg_buy_price", a.avg_buy_price},
            {"sector", a.sector},
            {"broker_symbol", a.broker_symbol},
            {"exchange", a.exchange}};
}

/// Held units that do not follow from the ledger. No other device could arrive at them.
QStringList pf_unexplained(const QVector<portfolio::Transaction>& rows,
                           const QVector<portfolio::PortfolioAsset>& assets) {
    QStringList out;
    for (const auto& gap : portfolio::ledger_gaps(portfolio::replay_ledger(rows, {}), assets))
        if (std::abs(gap.ledger_quantity - gap.held_quantity) >
            std::max(1e-9, 1e-6 * std::max(std::abs(gap.ledger_quantity), std::abs(gap.held_quantity))))
            out.append(gap.symbol);
    return out;
}

/// What a daily value depends on besides the ledger's rows.
QString pf_daily_basis(const portfolio::Portfolio& p) {
    return QStringLiteral("%1|%2|%3")
        .arg(portfolio::base_currency_of(p), p.track_cash ? "cash" : "",
             portfolio::lot_method_key(portfolio::lot_method_from_key(p.lot_method)));
}

struct PfDay {
    portfolio::PortfolioSnapshot value; ///< `created_at`: when it was computed
    QString ledger;                     ///< print of the ledger it was computed from; empty: another client's
};

/// The cloud's daily values in `currency`, by day.
QHash<QString, PfDay> pf_days(const QJsonArray& rows, const QString& currency) {
    QHash<QString, PfDay> out;
    for (const QJsonValue& v : rows) {
        const QJsonObject o = v.toObject();
        PfDay d;
        portfolio::PortfolioSnapshot& s = d.value;
        s.snapshot_date = o.value(QLatin1String("snapshot_date")).toString().left(10);
        s.total_value = cloud_number(o.value(QLatin1String("total_value")));
        s.total_cost_basis = cloud_number(o.value(QLatin1String("total_cost_basis")));
        s.total_pnl = cloud_number(o.value(QLatin1String("total_pnl")));
        s.total_pnl_percent = cloud_number(o.value(QLatin1String("total_pnl_percent")));
        s.created_at = cloud_entry_time(o.value(QLatin1String("recorded_at")).toString());
        d.ledger = o.value(QLatin1String("ledger")).toString();
        const QString ccy = o.value(QLatin1String("currency")).toString();
        if (QDate::fromString(s.snapshot_date, Qt::ISODate).isValid() && std::isfinite(s.total_value) &&
            std::isfinite(s.total_cost_basis) && std::isfinite(s.total_pnl) && std::isfinite(s.total_pnl_percent) &&
            (ccy.isEmpty() || ccy == currency))
            out.insert(s.snapshot_date, d);
    }
    return out;
}

bool pf_moves_position(const portfolio::Transaction& t) {
    return portfolio::row_moves_nav(t.transaction_type, /*track_cash=*/false);
}

// ── Requests of a push ───────────────────────────────────────────────────────

/// Sends one request, keeps what its answer says, and hands the answer on.
using PfRequest = std::function<void(CloudClient::Callback)>;

/// Sends requests a few at a time, those of a stage when everything before it has arrived. The first
/// failure ends it: what is missing then is found again by the next push.
class PfBatch : public std::enable_shared_from_this<PfBatch> {
  public:
    PfBatch(QVector<QVector<PfRequest>> stages, PushDone done) : stages_(std::move(stages)), done_(std::move(done)) {}

    void step() {
        while (!failed_ && open_ < kPfParallel && !stages_.isEmpty()) {
            if (stages_.first().isEmpty()) {
                if (open_ > 0)
                    return;
                stages_.removeFirst();
                continue;
            }
            const PfRequest request = stages_.first().takeFirst();
            ++open_;
            request([self = shared_from_this()](const CloudResponse& r) {
                --self->open_;
                if (!r.ok && !self->failed_) {
                    self->failed_ = true;
                    self->result_ = pf_failed(r);
                }
                self->step();
            });
        }
        if (open_ == 0 && done_)
            std::exchange(done_, nullptr)(result_);
    }

  private:
    QVector<QVector<PfRequest>> stages_;
    PushDone done_;
    AdapterResult result_ = pf_ok();
    int open_ = 0;
    bool failed_ = false;
};

} // namespace

PortfolioCloudAdapter& PortfolioCloudAdapter::instance() {
    static PortfolioCloudAdapter s;
    return s;
}

// A push and a pull that overlap would each decide from an answer the other has made outdated.
void PortfolioCloudAdapter::run_alone(std::function<void()> job) {
    waiting_.append(std::move(job));
    if (!busy_)
        next_job();
}

void PortfolioCloudAdapter::next_job() {
    busy_ = !waiting_.isEmpty();
    if (busy_)
        waiting_.takeFirst()();
}

void PortfolioCloudAdapter::job_done() {
    // From the event loop: many jobs that end at once would nest otherwise.
    QMetaObject::invokeMethod(this, [this]() { next_job(); }, Qt::QueuedConnection);
}

// ── push ─────────────────────────────────────────────────────────────────────

void PortfolioCloudAdapter::push(const OutboxRow& row, PushDone done) {
    run_alone([this, row, done = std::move(done)]() {
        const PushDone end = [this, done](AdapterResult r) {
            done(std::move(r));
            job_done();
        };
        const QString account = pf_account();
        if (account.isEmpty())
            end(pf_retry(QStringLiteral("unauthenticated")));
        else if (row.op == QLatin1String("delete"))
            push_delete(account, row.local_id, end);
        else
            push_sync(account, row.local_id, end); // "sync" (and any default)
    });
}

void PortfolioCloudAdapter::push_delete(const QString& account, const QString& portfolio_id, PushDone done) {
    const auto links = pf_links(pf_map(account));
    if (links.is_err()) {
        done(pf_retry(QStringLiteral("local_read_failed")));
        return;
    }
    const auto remove = [this, account, portfolio_id, done](const QStringList& cloud_ids) {
        delete_each(pf_path({}), cloud_ids, [account, portfolio_id, done](CloudResponse r) {
            if (!r.ok)
                done(pf_failed(r));
            else if (pf_forget(account, portfolio_id).is_err())
                done(pf_retry(QStringLiteral("local_write_failed")));
            else
                done(pf_ok());
        });
    };
    if (const QString cloud_id = links.value().value(portfolio_id).cloud_id; !cloud_id.isEmpty()) {
        remove({cloud_id});
        return;
    }
    // It was never sent, or the answer to that got lost: the next pull would bring it back then.
    CloudClient::instance().get(
        QStringLiteral("/portfolios"),
        [account, portfolio_id, remove, done](CloudResponse list) {
            if (!list.ok || !list.data.isArray()) {
                done(pf_failed(pf_unusable(list)));
                return;
            }
            QStringList there = pf_created_from(list.data.toArray(), portfolio_id);
            there.removeIf(
                [&account](const QString& id) { return SyncMap::local_id(pf_map(account), id).has_value(); });
            remove(there);
        },
        this);
}

void PortfolioCloudAdapter::push_sync(const QString& account, const QString& portfolio_id, PushDone done) {
    auto& repo = PortfolioRepository::instance();
    const auto port = repo.get_portfolio(portfolio_id);
    if (port.is_err()) {
        const bool deleted = port.error() == "Not found"; // that has its own row in the outbox
        if (!deleted)
            LOG_WARN("CloudSync", logf("Portfolio not sent, it could not be read",
                                       {{"id", portfolio_id}, {"error", QString::fromStdString(port.error())}}));
        done(deleted ? pf_ok() : pf_retry(QStringLiteral("local_read_failed")));
        return;
    }
    const auto owner = SyncMap::remote_id(pf_account_map(), portfolio_id);
    if (owner && *owner != pf_account_mark(portfolio_id, account)) {
        LOG_INFO("CloudSync", logf("Portfolio not sent, it belongs to another account", {{"id", portfolio_id}}));
        done(pf_ok());
        return;
    }
    const auto rows = repo.get_transactions(portfolio_id, kPfWholeLedger);
    const auto assets = repo.get_assets(portfolio_id);
    const auto links = pf_links(pf_map(account));
    if (rows.is_err() || assets.is_err() || links.is_err()) {
        done(pf_retry(QStringLiteral("local_read_failed")));
        return;
    }
    if (const QStringList unexplained = pf_unexplained(rows.value(), assets.value()); !unexplained.isEmpty()) {
        done(pf_retry(tr("\"%1\" is not synced: it holds units of %2 that none of its transactions explains, so "
                         "another device could not arrive at the same position.")
                          .arg(port.value().name, unexplained.join(QStringLiteral(", ")))));
        return;
    }
    const QString cloud_id = links.value().value(portfolio_id).cloud_id;
    if (cloud_id.isEmpty()) {
        create_in_cloud(account, port.value(), std::move(done));
        return;
    }
    fetch_book(cloud_id, [this, account, portfolio_id, cloud_id, done](std::shared_ptr<CloudBook> book,
                                                                       const CloudResponse& why) {
        if (!book && !pf_gone(why)) {
            done(pf_failed(why));
            return;
        }
        if (!book) {
            // Deleted on another device, which the next pull settles, or not visible yet.
            cloud_copy_gone(account, cloud_id, /*others_there=*/false);
            done(pf_unchanged(account, portfolio_id) ? pf_ok() : pf_failed(why));
            return;
        }
        const auto stored = store_book(account, *book);
        if (stored.is_err())
            done(pf_retry(QString::fromStdString(stored.error())));
        else if (stored.value().portfolio_id.isEmpty())
            done(pf_ok());
        else
            send_changes(account, *book, stored.value(), done);
    });
}

void PortfolioCloudAdapter::create_in_cloud(const QString& account, const portfolio::Portfolio& p, PushDone done) {
    // `print`: of the fields the cloud has got; empty: they may have changed here since.
    const auto link_to = [this, account, id = p.id, done](const QString& cloud_id, const QString& print) {
        auto kept = SyncMap::put(pf_account_map(), id, pf_account_mark(id, account));
        if (kept.is_ok())
            kept = pf_put_link(pf_map(account), id, CloudLink{cloud_id, print, {}, 0, id});
        if (kept.is_err())
            done(pf_retry(QStringLiteral("local_write_failed")));
        else
            push_sync(account, id, done);
    };
    CloudClient::instance().get(
        QStringLiteral("/portfolios"),
        [this, p, link_to, done](CloudResponse list) {
            if (!list.ok || !list.data.isArray()) {
                done(pf_failed(pf_unusable(list)));
                return;
            }
            // It is there already when the answer to an earlier attempt got lost.
            if (const QStringList there = pf_created_from(list.data.toArray(), p.id); !there.isEmpty()) {
                link_to(there.first(), {});
                return;
            }
            QJsonObject body = cloud_fields_body(p);
            body.insert(pf_client_key(), p.id);
            CloudClient::instance().post(
                QStringLiteral("/portfolios"), body,
                [this, id = p.id, print = fields_print(p), link_to, done](CloudResponse r) {
                    const QString cloud_id = r.data.toObject().value(QLatin1String("id")).toString();
                    if (!r.ok || cloud_id.isEmpty()) {
                        done(pf_failed(pf_unusable(r)));
                        return;
                    }
                    CloudClient::instance().get(
                        QStringLiteral("/portfolios"),
                        [this, id, print, link_to, cloud_id](CloudResponse now) {
                            QStringList copies = pf_created_from(now.data.toArray(), id);
                            if (copies.isEmpty())
                                copies.append(cloud_id);
                            const QString first = copies.takeFirst();
                            // There were none a moment ago, so these are empty.
                            delete_each(pf_path({}), copies,
                                        [link_to, first, print](const CloudResponse&) { link_to(first, print); });
                        },
                        this);
                },
                this);
        },
        this);
}

void PortfolioCloudAdapter::delete_each(const QString& path, QStringList cloud_ids, CloudClient::Callback done) {
    if (cloud_ids.isEmpty()) {
        CloudResponse nothing;
        nothing.ok = true;
        done(nothing);
        return;
    }
    const QString id = cloud_ids.takeFirst();
    CloudClient::instance().del(
        path + id,
        [this, path, cloud_ids, done](CloudResponse r) {
            if (r.ok || pf_gone(r))
                delete_each(path, cloud_ids, done);
            else
                done(r);
        },
        this);
}

void PortfolioCloudAdapter::send_changes(const QString& account, const CloudBook& book, const Stored& stored,
                                         PushDone done) {
    const QString pid = stored.portfolio_id;
    auto& repo = PortfolioRepository::instance();
    auto& service = PortfolioService::instance();
    const auto port = repo.get_portfolio(pid);
    const auto rows = repo.get_transactions(pid, kPfWholeLedger);
    const auto assets = repo.get_assets(pid);
    const auto portfolios = pf_links(pf_map(account));
    const auto links = pf_row_links(account, pid);
    if (port.is_err() || rows.is_err() || assets.is_err() || portfolios.is_err() || links.is_err()) {
        done(pf_retry(QStringLiteral("local_read_failed")));
        return;
    }
    const QString path = pf_path(book.id), rows_path = path + QStringLiteral("/transactions/");
    // A sale names its purchase, so that has to be there first; positions follow from the rows.
    QVector<PfRequest> first, purchases, sales, last;

    if (stored.fields_changed) {
        QJsonObject body = cloud_fields_body(port.value());
        const QString client = portfolios.value().value(pid).client;
        if (!client.isEmpty())
            body.insert(pf_client_key(), client);
        first.append([this, account, pid, id = book.id, path, body, client,
                      print = fields_print(port.value())](CloudClient::Callback answer) {
            CloudClient::instance().put(
                path, body,
                [account, pid, id, client, print, answer](CloudResponse r) {
                    if (r.ok && pf_put_link(pf_map(account), pid, CloudLink{id, print, {}, 0, client}).is_err())
                        r = pf_unusable(r, QStringLiteral("local_write_failed"));
                    answer(r);
                },
                this);
        });
    }

    // ── Rows ──
    for (const CloudTask& task : stored.ledger.drop)
        purchases.append([this, account, pid, rows_path, task](CloudClient::Callback answer) {
            delete_each(rows_path, task.versions, [account, pid, id = task.id, answer](CloudResponse r) {
                if (r.ok && SyncMap::remove_by_local(pf_row_map(account), pf_row_key(pid, id)).is_err())
                    r = pf_unusable(r, QStringLiteral("local_write_failed"));
                answer(r);
            });
        });
    if (!stored.ledger.surplus.isEmpty())
        purchases.append([this, rows_path, ids = stored.ledger.surplus](CloudClient::Callback answer) {
            delete_each(rows_path, ids, answer);
        });

    QHash<QString, portfolio::Transaction> row_of;
    for (const auto& t : rows.value())
        row_of.insert(t.id, t);
    const QSet<QString> in_kind = service.undated_purchases(pid);
    for (const CloudTask& task : stored.ledger.send) {
        const auto row = row_of.constFind(task.id);
        if (row == row_of.constEnd())
            continue;
        const QString client = cloud_client_of(links.value(), task.id);
        const QString lot = cloud_client_of(links.value(), row->lot_id);
        const bool taken_over = in_kind.contains(task.id);
        const QJsonObject body = cloud_row_body(*row, client, lot, taken_over, task.revision);
        const PfRequest post = [this, account, pid, path, rows_path, body, client, lot, taken_over, task,
                                t = *row](CloudClient::Callback answer) {
            CloudClient::instance().post(
                path + QStringLiteral("/transactions"), body,
                [this, account, pid, rows_path, client, lot, taken_over, task, t, answer](CloudResponse r) {
                    const QJsonObject got = r.data.toObject();
                    const QString cloud_id = got.value(QLatin1String("id")).toString();
                    if (!r.ok || cloud_id.isEmpty()) {
                        answer(pf_unusable(r));
                        return;
                    }
                    const bool shown = got.contains(QLatin1String("quantity"));
                    const auto back = cloud_row_from(got);
                    const bool as_sent = shown && back && cloud_as_sent(*back, t, client, lot, taken_over);
                    const CloudLink link{cloud_id, row_print(t), as_sent ? cloud_echoed() : QString(), 0, client};
                    if (pf_put_link(pf_row_map(account), pf_row_key(pid, t.id), link).is_err()) {
                        answer(pf_unusable(r, QStringLiteral("local_write_failed")));
                    } else if (shown && !as_sent) {
                        answer(pf_unusable(r, tr("The cloud does not store transactions as they are sent. Nothing was "
                                                 "changed on this device.")));
                    } else {
                        QStringList outdated = task.versions;
                        outdated.removeAll(cloud_id);
                        delete_each(rows_path, outdated, answer);
                    }
                },
                this);
        };
        (lot.isEmpty() ? purchases : sales).append(post);
    }

    // ── Positions ──
    const auto send = [this](const QString& endpoint, const QJsonObject& body, bool exists) -> PfRequest {
        return [this, endpoint, body, exists](CloudClient::Callback answer) {
            if (exists)
                CloudClient::instance().put(endpoint, body, answer, this);
            else
                CloudClient::instance().post(endpoint, body, answer, this);
        };
    };
    const QHash<QString, PfPosition> there = pf_positions(book.detail);
    QSet<QString> held;
    for (const portfolio::PortfolioAsset& a : assets.value()) {
        const QString symbol = a.symbol.toUpper();
        held.insert(symbol);
        const QJsonObject body = pf_position_body(a);
        const auto c = there.constFind(symbol);
        if (c == there.constEnd()) {
            QJsonObject added = body;
            added.insert(QStringLiteral("symbol"), a.symbol);
            added.insert(QStringLiteral("purchase_date"), a.first_purchase_date);
            last.append([path = path + QStringLiteral("/assets"), added, send, body,
                         quantity = a.quantity](CloudClient::Callback answer) {
                send(path, added, false)([path, send, body, quantity, answer](CloudResponse r) {
                    const QJsonObject got = r.data.toObject();
                    const QString id = got.value(QLatin1String("id")).toString();
                    // Sent twice because the connection broke off: then it holds twice the units.
                    if (r.ok && !id.isEmpty() &&
                        !cloud_same_number(cloud_number(got.value(QLatin1String("quantity"))), quantity))
                        send(path + QLatin1Char('/') + id, body, true)(answer);
                    else
                        answer(r);
                });
            });
        } else if (!cloud_same_number(a.quantity, c->asset.quantity) ||
                   !cloud_same_number(a.avg_buy_price, c->asset.avg_buy_price) ||
                   (!a.sector.isEmpty() && a.sector != c->asset.sector) ||
                   (!a.broker_symbol.isEmpty() &&
                    (a.broker_symbol != c->asset.broker_symbol || a.exchange != c->asset.exchange))) {
            last.append(send(path + QStringLiteral("/assets/") + c->cloud_id, body, true));
        }
    }
    // Sold, or its rows were deleted. Before those are: they show that the position was a terminal's.
    // One that no row mentions belongs to another client.
    QSet<QString> mentioned;
    for (const auto& t : rows.value())
        mentioned.insert(t.symbol.toUpper());
    for (const CloudRow& c : book.rows)
        mentioned.insert(c.row.symbol);
    for (auto it = there.constBegin(); it != there.constEnd(); ++it)
        if (!held.contains(it.key()) && mentioned.contains(it.key()))
            first.append(
                [this, endpoint = path + QStringLiteral("/assets/") + it->cloud_id](CloudClient::Callback answer) {
                    CloudClient::instance().del(
                        endpoint,
                        [answer](CloudResponse r) {
                            r.ok = r.ok || pf_gone(r);
                            answer(r);
                        },
                        this);
                });

    // ── Daily values ──
    // Of the days that are over, everywhere: today's still changes with every price.
    const QString base = portfolio::base_currency_of(port.value());
    const QString today = std::min(QDate::currentDate(), QDateTime::currentDateTimeUtc().date()).toString(Qt::ISODate);
    const QVector<portfolio::PortfolioSnapshot> values = service.daily_values(pid, kPfDailyValues);
    QStringList dates;
    for (const auto& s : values)
        dates.append(s.snapshot_date.left(10));
    const auto prints = cloud_ledger_prints(rows.value(), port.value().track_cash, pf_daily_basis(port.value()), dates);
    const auto days = pf_days(book.days, base);
    for (const portfolio::PortfolioSnapshot& s : values) {
        const QString day = s.snapshot_date.left(10);
        if (day >= today)
            continue;
        if (const auto c = days.constFind(day); c != days.constEnd()) {
            // Without the ledger it was computed from it is another client's, or the server drops that.
            const bool current =
                c->ledger == prints.value(day) && ((cloud_same_number(c->value.total_value, s.total_value) &&
                                                    cloud_same_number(c->value.total_cost_basis, s.total_cost_basis)) ||
                                                   c->value.created_at >= s.created_at);
            if (c->ledger.isEmpty() || current)
                continue;
        }
        last.append(send(path + QStringLiteral("/snapshots"),
                         {{"snapshot_date", day},
                          {"currency", base},
                          {"total_value", s.total_value},
                          {"total_cost_basis", s.total_cost_basis},
                          {"total_pnl", s.total_pnl},
                          {"total_pnl_percent", s.total_pnl_percent},
                          {"ledger", prints.value(day)},
                          {"recorded_at", s.created_at}},
                         false));
    }

    std::make_shared<PfBatch>(QVector<QVector<PfRequest>>{first, purchases, sales, last}, std::move(done))->step();
}

// ── Reading a portfolio ──────────────────────────────────────────────────────

void PortfolioCloudAdapter::fetch_book(const QString& cloud_id, BookDone done) {
    CloudClient::instance().get(
        pf_path(cloud_id),
        [this, cloud_id, done = std::move(done)](CloudResponse r) {
            const QJsonObject o = r.data.toObject();
            const QJsonValue assets = o.value(QLatin1String("assets"));
            const bool usable = r.ok && (assets.isArray() || assets.isNull()) &&
                                !o.value(QLatin1String("name")).toString().trimmed().isEmpty() &&
                                o.value(QLatin1String("currency")).toString().trimmed().size() == 3;
            if (!usable) {
                done(nullptr, pf_unusable(r));
                return;
            }
            auto book = std::make_shared<CloudBook>();
            book->id = cloud_id;
            book->detail = o;
            fetch_rows(1, book, done);
        },
        this);
}

void PortfolioCloudAdapter::fetch_rows(int page, std::shared_ptr<CloudBook> book, BookDone done) {
    CloudClient::instance().get(
        pf_path(book->id) + QStringLiteral("/transactions?page_size=%1&page=%2").arg(kPfPageSize).arg(page),
        [this, page, book, done = std::move(done)](CloudResponse r) {
            const QJsonValue list = r.data.toObject().value(QLatin1String("transactions"));
            if (!r.ok || !(list.isArray() || list.isNull())) {
                done(nullptr, pf_unusable(r));
                return;
            }
            // A server may give fewer rows than asked for, or not know pages at all: only an empty
            // page shows that the rows have ended.
            const QJsonArray rows = list.toArray();
            const qsizetype known = book->row_ids.size();
            for (const QJsonValue& v : rows) {
                const QJsonObject o = v.toObject();
                const QString id = o.value(QLatin1String("id")).toString();
                if (id.isEmpty()) {
                    done(nullptr, pf_unusable(r));
                    return;
                }
                if (book->row_ids.contains(id))
                    continue;
                book->row_ids.insert(id);
                const auto row = cloud_row_from(o);
                if (!row) {
                    // Without it every position that follows would be another one than on the device it came from.
                    LOG_WARN("CloudSync", logf("Unreadable transaction in the cloud", {{"remote_id", id}}));
                    done(nullptr, pf_unusable(r, tr("\"%1\" is not synced: it has a transaction in the cloud that this "
                                                    "version of the terminal cannot read.")
                                                     .arg(book->detail.value(QLatin1String("name")).toString())));
                    return;
                }
                book->rows.append(*row);
            }
            if (book->row_ids.size() > known && page < kPfMaxPages) {
                fetch_rows(page + 1, book, done);
                return;
            }
            book->all_rows = rows.isEmpty();
            book->rows = cloud_rows_once(book->rows);
            CloudClient::instance().get(
                pf_path(book->id) + QStringLiteral("/snapshots?days=%1").arg(kPfDailyValues),
                [book, done](CloudResponse days) {
                    if (!days.ok || !(days.data.isArray() || days.data.isNull())) {
                        done(nullptr, pf_unusable(days));
                        return;
                    }
                    book->days = days.data.toArray();
                    done(book, days);
                },
                this);
        },
        this);
}

// ── Storing it ───────────────────────────────────────────────────────────────

Result<PortfolioCloudAdapter::Stored> PortfolioCloudAdapter::store_book(const QString& account, const CloudBook& book) {
    auto& repo = PortfolioRepository::instance();
    auto& service = PortfolioService::instance();
    const QDateTime now = QDateTime::currentDateTimeUtc();
    auto failed = [&book](const QString& shown, const std::string& why) {
        LOG_ERROR("CloudSync", logf("Portfolio from the cloud not stored",
                                    {{"remote_id", book.id}, {"error", QString::fromStdString(why)}}));
        return Result<Stored>::err(shown.toStdString());
    };
    const QString read_failed = QStringLiteral("local_read_failed"),
                  write_failed = QStringLiteral("local_write_failed");
    if (pf_account() != account)
        return Result<Stored>::err("unauthenticated"); // signed out while the answers were on the way

    // ── What is here ──
    const auto portfolios = pf_links(pf_map(account));
    if (portfolios.is_err())
        return failed(read_failed, portfolios.error());
    Stored out;
    CloudLink link;
    for (auto it = portfolios.value().constBegin(); it != portfolios.value().constEnd(); ++it)
        if (it->cloud_id == book.id) {
            out.portfolio_id = it.key();
            link = *it;
        }
    const QString client = book.detail.value(pf_client_key()).toString();
    // Created from here, and the answer never arrived?
    const bool adopt = out.portfolio_id.isEmpty() && !client.isEmpty() && !portfolios.value().contains(client);
    if (adopt) {
        out.portfolio_id = client;
        link = CloudLink{book.id, {}, {}, 0, client};
    }
    portfolio::Portfolio port;
    if (!out.portfolio_id.isEmpty()) {
        const auto p = repo.get_portfolio(out.portfolio_id);
        if (p.is_ok()) {
            port = p.value();
        } else if (p.error() != "Not found") {
            return failed(read_failed, p.error());
        } else if (pf_delete_pending(out.portfolio_id)) {
            return Result<Stored>::ok(Stored{});
        } else {
            // Another device's; or deleted while sync was off, and the cloud never heard of it.
            if (const auto r = pf_forget(account, out.portfolio_id); r.is_err())
                return failed(write_failed, r.error());
            out.portfolio_id.clear();
            link = {};
        }
    }
    const bool is_new = out.portfolio_id.isEmpty();
    QVector<portfolio::Transaction> before;
    QVector<portfolio::PortfolioAsset> assets;
    PfLinks links;
    if (is_new) {
        out.portfolio_id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    } else {
        const auto rows = repo.get_transactions(out.portfolio_id, kPfWholeLedger);
        const auto positions = repo.get_assets(out.portfolio_id);
        const auto row_links = pf_row_links(account, out.portfolio_id);
        if (rows.is_err() || positions.is_err() || row_links.is_err())
            return failed(read_failed, rows.is_err()        ? rows.error()
                                       : positions.is_err() ? positions.error()
                                                            : row_links.error());
        before = rows.value();
        assets = positions.value();
        links = row_links.value();
    }
    const QString pid = out.portfolio_id;
    port.id = pid;
    const QSet<QString> in_kind = service.undated_purchases(pid);

    // ── The portfolio's own fields ──
    out.fields_changed = !is_new && link.here != fields_print(port);
    const QString cloud_fields = cloud_json_print(book.detail, cloud_field_keys());
    portfolio::Portfolio theirs = port;
    auto take = [&book](const char* key, QString& into) {
        if (const QJsonValue v = book.detail.value(QLatin1String(key)); v.isString())
            into = v.toString();
    };
    take("name", theirs.name);
    take("owner", theirs.owner);
    take("description", theirs.description);
    theirs.currency = book.detail.value(QLatin1String("currency")).toString().trimmed().toUpper();
    const bool first_look = !is_new && !link.read_back();
    // The base currency gives every figure its meaning: one that comes back as another was not changed.
    bool distorted = first_look && (client != link.client ||
                                    (!out.fields_changed && theirs.currency != port.currency.trimmed().toUpper()));
    const bool take_fields =
        is_new || (!out.fields_changed && link.cloud != cloud_fields && fields_print(theirs) != fields_print(port));
    if (take_fields)
        port = theirs;
    const CloudLink agreed = out.fields_changed ? CloudLink{book.id, link.here, link.cloud, 0, link.client}
                                                : CloudLink{book.id, fields_print(port), cloud_fields, 0, client};

    // ── Its rows ──
    out.ledger = merge_ledgers(before, book.rows, book.all_rows, links, in_kind, now.toSecsSinceEpoch());
    distorted = distorted || out.ledger.distorted;
    if (distorted)
        return failed(
            tr("The cloud does not store \"%1\" as it was sent. Nothing was changed on this device.").arg(port.name),
            "figures or ids do not come back as sent");

    QHash<QString, portfolio::Transaction> before_by_id;
    QHash<QString, QString> id_here; // by client id
    for (const auto& t : before) {
        before_by_id.insert(t.id, t);
        if (!out.ledger.remove.contains(t.id))
            id_here.insert(cloud_client_of(links, t.id), t.id);
    }
    PortfolioService::SyncedRows done;
    done.fields_changed = take_fields;
    QHash<QString, CloudRow> source; // of every row written: by id here
    for (const CloudRow& c : std::as_const(out.ledger.add)) {
        // It keeps the id it was entered with, so that a sale finds its purchase also when that comes later.
        const auto taken = repo.has_transaction(c.client_id);
        if (taken.is_err())
            return failed(read_failed, taken.error());
        portfolio::Transaction t = c.row;
        t.id = taken.value() ? QUuid::createUuid().toString(QUuid::WithoutBraces) : c.client_id;
        id_here.insert(c.client_id, t.id);
        source.insert(t.id, c);
        done.added.append(t);
        if (c.in_kind)
            done.in_kind.append(t.id);
    }
    auto settle = [&](portfolio::Transaction& t) {
        t.portfolio_id = pid;
        t.lot_id = id_here.value(t.lot_id, t.lot_id);
    };
    for (auto& t : done.added)
        settle(t);
    const QString stamp = portfolio::history_stamp(now);
    if (std::any_of(done.added.cbegin(), done.added.cend(), [](const auto& t) { return t.created_at.isEmpty(); }))
        portfolio::order_for_ledger(done.added, before, stamp);
    for (auto it = out.ledger.replace.constBegin(); it != out.ledger.replace.constEnd(); ++it) {
        const portfolio::Transaction was = before_by_id.value(it.key());
        portfolio::Transaction t = it->row;
        t.id = was.id;
        t.created_at = was.created_at.isEmpty() ? stamp : was.created_at;
        settle(t);
        source.insert(t.id, *it);
        done.changed.append({was, t});
    }
    for (const QString& id : std::as_const(out.ledger.remove))
        done.removed.append(before_by_id.value(id));

    QVector<portfolio::Transaction> written = done.added;
    QVector<portfolio::Transaction> touched = done.added + done.removed;
    for (const auto& c : std::as_const(done.changed)) {
        written.append(c.second);
        touched << c.first << c.second;
    }
    QStringList moved;
    for (const auto& t : std::as_const(touched))
        if (const QString symbol = t.symbol.toUpper(); pf_moves_position(t) && !moved.contains(symbol))
            moved.append(symbol);

    // ── What only its positions tell ──
    QHash<QString, PfPosition> unmentioned = pf_positions(book.detail);
    QHash<QString, PortfolioService::AssetHint> hints;
    for (auto it = unmentioned.constBegin(); it != unmentioned.constEnd(); ++it)
        hints.insert(it.key(), {it->asset.broker_symbol, it->asset.exchange, it->asset.sector});
    for (const auto& a : std::as_const(assets)) // what is known here stays
        if (!a.broker_symbol.isEmpty())
            hints[a.symbol.toUpper()].broker_symbol.clear();
    for (const auto* rows : {&before, &written})
        for (const auto& t : *rows)
            unmentioned.remove(t.symbol.toUpper());
    if (book.all_rows && !unmentioned.isEmpty()) {
        QStringList symbols = unmentioned.keys();
        symbols.sort();
        out.left_out = tr("\"%1\" has holdings in the cloud that no transaction explains. They are left out here: %2")
                           .arg(port.name, symbols.join(QStringLiteral(", ")));
    }

    const auto result = [&]() -> Result<void> {
        SyncOutbox::ApplyGuard from_the_cloud; // is not sent back to it
        return repo.atomically([&]() -> Result<void> {
            auto r = Result<void>::ok();
            if (is_new) {
                const auto c = repo.create_portfolio(port.name, port.owner, port.currency, port.description, {}, pid);
                if (c.is_err())
                    return Result<void>::err(c.error());
            } else if (take_fields) {
                r = repo.update_portfolio(pid, port.name, port.owner, port.currency, port.description);
            }
            if (r.is_ok() && (is_new || adopt))
                r = SyncMap::put(pf_account_map(), pid, pf_account_mark(pid, account));
            if (r.is_ok() && (is_new || adopt || cloud_link_text(agreed) != cloud_link_text(link)))
                r = pf_put_link(pf_map(account), pid, agreed);
            if (r.is_err())
                return r;

            // Links to forget before new ones: a row deleted here may come back as another.
            for (const QString& id : std::as_const(out.ledger.unlink) + out.ledger.remove)
                if (r = SyncMap::remove_by_local(pf_row_map(account), pf_row_key(pid, id)); r.is_err())
                    return r;
            PfLinks put = out.ledger.links;
            for (const auto& t : std::as_const(written)) {
                const CloudRow& c = source[t.id];
                put.insert(t.id, CloudLink{c.id, row_print(t), c.print, 0, c.client_id});
            }
            for (auto it = put.constBegin(); it != put.constEnd(); ++it)
                if (r = pf_put_link(pf_row_map(account), pf_row_key(pid, it.key()), *it); r.is_err())
                    return r;

            for (const auto& c : std::as_const(done.changed))
                if (r = repo.delete_transaction(c.first.id); r.is_err())
                    return r;
            for (const auto& t : std::as_const(done.removed))
                if (r = repo.delete_transaction(t.id); r.is_err())
                    return r;
            if (!written.isEmpty())
                if (r = repo.insert_transactions(written); r.is_err())
                    return r;
            if (!moved.isEmpty())
                if (r = service.positions_from_ledger(pid, moved, before, hints); r.is_err())
                    return r;
            for (const auto& a : std::as_const(assets))
                if (const QString sector = hints.value(a.symbol.toUpper()).sector;
                    a.sector.isEmpty() && !sector.isEmpty() && !moved.contains(a.symbol.toUpper()))
                    if (r = repo.set_asset_sector(pid, a.symbol, sector); r.is_err())
                        return r;
            return r;
        });
    }();
    if (result.is_err())
        return failed(write_failed, result.error());
    if (take_fields || !touched.isEmpty())
        service.ledger_synced(pid, done);

    // ── Daily values ──
    // After ledger_synced(): what is stored here for a day may not describe the book any more.
    const auto days = pf_days(book.days, portfolio::base_currency_of(port));
    const auto rows = repo.get_transactions(pid, kPfWholeLedger);
    if (rows.is_err())
        return failed(read_failed, rows.error());
    const auto prints = cloud_ledger_prints(rows.value(), port.track_cash, pf_daily_basis(port), days.keys());
    QSet<QString> have;
    for (const auto& s : service.daily_values(pid))
        have.insert(s.snapshot_date.left(10));
    QVector<portfolio::PortfolioSnapshot> missing;
    for (auto it = days.constBegin(); it != days.constEnd(); ++it)
        if (!have.contains(it.key()) && it->ledger == prints.value(it.key()))
            missing.append(it->value);
    if (!missing.isEmpty()) {
        SyncOutbox::ApplyGuard from_the_cloud;
        if (const auto r = service.add_daily_values(pid, missing); r.is_err())
            return failed(write_failed, r.error());
    }
    return Result<Stored>::ok(std::move(out));
}

void PortfolioCloudAdapter::cloud_copy_gone(const QString& account, const QString& cloud_id, bool others_there) {
    const auto portfolios = pf_links(pf_map(account));
    const QString pid = SyncMap::local_id(pf_map(account), cloud_id).value_or(QString());
    if (portfolios.is_err() || pid.isEmpty() || pf_delete_pending(pid))
        return; // unreadable, never here, or the outbox tells the cloud
    CloudLink link = portfolios.value().value(pid);
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    if (link.missing_since == 0) {
        link.missing_since = now;
        if (const auto r = pf_put_link(pf_map(account), pid, link); r.is_err())
            LOG_WARN("CloudSync", "Portfolio link not updated: " + QString::fromStdString(r.error()));
        return;
    }
    if (now - link.missing_since < kCloudMissingSecs)
        return;
    const bool deleted_there = link.read_back() && pf_unchanged(account, pid);
    if ((deleted_there && !others_there) || pf_forget(account, pid).is_err())
        return; // an account that has lost everything deletes nothing here
    if (deleted_there) {
        LOG_INFO("CloudSync", logf("Portfolio was deleted in the cloud, deleting it here", {{"id", pid}}));
        SyncOutbox::ApplyGuard from_the_cloud;
        PortfolioService::instance().delete_portfolio(pid);
    } else {
        // Changed here since then, or it never arrived there: it is sent as a new one.
        SyncOutbox::record_unique(pf_entity(), pid, QStringLiteral("sync"));
    }
}

// ── pull ─────────────────────────────────────────────────────────────────────

void PortfolioCloudAdapter::pull(PullDone done) {
    run_alone([this, done = std::move(done)]() {
        const PullDone end = [this, done](bool ok, QString error) {
            done(ok, std::move(error));
            job_done();
        };
        auto run = std::make_shared<PullRun>();
        run->account = pf_account();
        if (run->account.isEmpty()) {
            end(false, QStringLiteral("unauthenticated"));
            return;
        }
        CloudClient::instance().get(
            QStringLiteral("/portfolios"),
            [this, run, end](CloudResponse r) {
                if (!r.ok || !r.data.isArray()) {
                    end(false, pf_unusable(r).error);
                    return;
                }
                const QJsonArray list = r.data.toArray();
                for (const QJsonValue& v : list) {
                    const QString id = v.toObject().value(QLatin1String("id")).toString();
                    const QString client = v.toObject().value(pf_client_key()).toString();
                    if (!id.isEmpty() && !run->todo.contains(id) &&
                        (client.isEmpty() || pf_created_from(list, client).first() == id))
                        run->todo.append(id);
                }
                // The list may be cut off, so those it does not name are asked for by id. An empty one
                // says nothing about the portfolios here.
                const auto links = pf_links(pf_map(run->account));
                if (!run->todo.isEmpty() && links.is_ok())
                    for (const CloudLink& l : links.value())
                        if (!run->todo.contains(l.cloud_id))
                            run->todo.append(l.cloud_id);
                pull_next(run, end);
            },
            this);
    });
}

void PortfolioCloudAdapter::pull_next(std::shared_ptr<PullRun> run, PullDone done) {
    if (run->todo.isEmpty()) {
        done(run->error.isEmpty(), run->error);
        return;
    }
    const QString cloud_id = run->todo.takeFirst();
    fetch_book(cloud_id, [this, run, cloud_id, done](std::shared_ptr<CloudBook> book, const CloudResponse& why) {
        QString error;
        if (book) {
            const auto stored = store_book(run->account, *book);
            error = stored.is_err() ? QString::fromStdString(stored.error()) : stored.value().left_out;
            if (stored.is_ok() && stored.value().unsent()) // its marker may be gone: edited during a push, say
                SyncOutbox::record_unique(pf_entity(), stored.value().portfolio_id, QStringLiteral("sync"));
        } else if (pf_gone(why) && pf_account() == run->account) {
            cloud_copy_gone(run->account, cloud_id, /*others_there=*/true); // they were not asked for otherwise
        } else {
            error = pf_failed(why).error;
        }
        if (run->error.isEmpty())
            run->error = error;
        // Without a connection or a valid sign-in the others would fail the same way.
        if (!book && (why.status == 0 || why.is_auth_error() || why.is_rate_limited()))
            done(false, run->error);
        else
            pull_next(run, done);
    });
}

// ── counts / first-enable ────────────────────────────────────────────────────

int PortfolioCloudAdapter::local_count() const {
    auto r = PortfolioRepository::instance().list_portfolios();
    return r.is_ok() ? static_cast<int>(r.value().size()) : 0;
}

void PortfolioCloudAdapter::remote_count(CountDone done) {
    CloudClient::instance().get(
        QStringLiteral("/portfolios"),
        [done](CloudResponse resp) {
            const bool counted = resp.ok && resp.data.isArray();
            done(counted, counted ? static_cast<int>(resp.data.toArray().size()) : 0);
        },
        this);
}

void PortfolioCloudAdapter::enqueue_all_local() {
    auto ps = PortfolioRepository::instance().list_portfolios();
    if (ps.is_err())
        return;
    for (const portfolio::Portfolio& p : ps.value()) {
        // The user has asked to upload what is here, also what another account had been using.
        SyncMap::remove_by_local(pf_account_map(), p.id);
        SyncOutbox::record_unique(pf_entity(), p.id, QStringLiteral("sync"));
    }
}

} // namespace fincept::services::cloud
