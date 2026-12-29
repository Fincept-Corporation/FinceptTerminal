// Unit tests for the portfolio cloud sync.
//   src/services/cloud/PortfolioCloudMerge.h — which rows of a ledger go where.
//   src/services/cloud/PortfolioCloudAdapter.cpp — end to end against a cloud API in memory, on a
//     loopback server (no outside network), with the real CloudClient, repository, sync map and
//     outbox. Every "device" has a database file of its own. The portfolio service and the sign-in
//     are stand-ins (tests/portfolio_cloud_stubs).

#include "auth/AuthManager.h"
#include "core/telemetry/ClientInfo.h"
#include "network/cloud/CloudClient.h"
#include "services/cloud/PortfolioCloudAdapter.h"
#include "services/cloud/PortfolioCloudMerge.h"
#include "services/portfolio/PortfolioService.h"
#include "storage/repositories/PortfolioRepository.h"
#include "storage/sqlite/Database.h"
#include "storage/sync/CloudSyncSettings.h"
#include "storage/sync/SyncMap.h"
#include "storage/sync/SyncOutbox.h"

#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QNetworkRequest>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QUrlQuery>
#include <QtTest>

#include <functional>
#include <memory>

namespace fincept {
void register_migration_v006();
void register_migration_v019();
void register_migration_v022();
void register_migration_v037();
void register_migration_v055();
namespace telemetry {
void ClientInfo::apply_headers(QNetworkRequest&) {}
} // namespace telemetry
} // namespace fincept

using namespace fincept;
using namespace fincept::portfolio;
using namespace fincept::services::cloud;
using fincept::services::PortfolioService;

namespace {

// ── A cloud API in memory ────────────────────────────────────────────────────

struct TpcAnswer {
    int status = 200;
    QJsonValue data;
    QString error;     ///< code in the envelope
    QByteArray raw;    ///< sent instead of the envelope
    bool lost = false; ///< the request was carried out, but the connection breaks off
};

class TpcCloud : public QObject {
  public:
    struct Book {
        QJsonObject fields;
        QVector<QJsonObject> rows, assets;
        QMap<QString, QJsonObject> days;
    };
    QMap<QString, Book> books; ///< by id
    QStringList log;           ///< "POST /portfolios/pf0001/transactions"
    QStringList drops;         ///< fields this server does not keep
    bool pages = true;         ///< false: always answers with the first page
    /// Answers instead of the API (true: the request is not carried out), or changes its answer.
    std::function<bool(const QString& request, TpcAnswer& a)> instead;
    std::function<void(const QString& request, TpcAnswer& a)> afterwards;

    bool start() {
        connect(&server_, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket* s = server_.nextPendingConnection())
                serve(s);
        });
        return server_.listen(QHostAddress::LocalHost, 0);
    }
    QString url() const { return QStringLiteral("http://127.0.0.1:%1/v1").arg(server_.serverPort()); }
    void reset() {
        books.clear();
        log.clear();
        drops.clear();
        pages = true;
        instead = nullptr;
        afterwards = nullptr;
    }
    int count(const char* start) const {
        return static_cast<int>(std::count_if(
            log.cbegin(), log.cend(), [start](const QString& line) { return line.startsWith(QLatin1String(start)); }));
    }
    int writes() const { return static_cast<int>(log.size()) - count("GET "); }
    QStringList symbols(const QString& book) const {
        QStringList out;
        for (const auto& a : books.value(book).assets)
            out.append(a["symbol"].toString() + QLatin1Char(' ') + QString::number(a["quantity"].toDouble()));
        out.sort();
        return out;
    }

  private:
    QTcpServer server_;
    int next_ = 0;

    QString new_id(const char* kind) {
        return QString::fromLatin1(kind) + QStringLiteral("%1").arg(++next_, 4, 10, QLatin1Char('0'));
    }
    QJsonObject kept(QJsonObject o) const {
        for (const auto& k : drops)
            o.remove(k);
        return o;
    }

    TpcAnswer api(const QByteArray& method, const QStringList& path, const QUrlQuery& query, const QJsonObject& body) {
        const TpcAnswer none{404, {}, QStringLiteral("not_found"), {}, false};
        if (path.value(0) != QLatin1String("portfolios"))
            return {404, {}, {}, "404 page not found", false};
        if (path.size() == 1 && method == "GET") {
            QJsonArray all;
            for (auto it = books.constBegin(); it != books.constEnd(); ++it) {
                QJsonObject o = it->fields;
                o["id"] = it.key();
                all.append(o);
            }
            return {200, all, {}, {}, false};
        }
        if (path.size() == 1) {
            const QString id = new_id("pf");
            books[id].fields = kept(body);
            QJsonObject o = books[id].fields;
            o["id"] = id;
            return {201, o, {}, {}, false};
        }
        const QString id = path.at(1);
        if (!books.contains(id))
            return none;
        Book& b = books[id];
        if (path.size() == 2 && method == "GET") {
            QJsonObject o = b.fields;
            o["id"] = id;
            QJsonArray assets;
            for (const auto& a : b.assets)
                assets.append(a);
            o["assets"] = assets;
            return {200, o, {}, {}, false};
        }
        if (path.size() == 2 && method == "PUT") {
            const QJsonObject changes = kept(body);
            for (auto it = changes.constBegin(); it != changes.constEnd(); ++it)
                b.fields[it.key()] = it.value();
            return {200, b.fields, {}, {}, false};
        }
        if (path.size() == 2) {
            books.remove(id);
            return {};
        }
        if (path.at(2) == QLatin1String("snapshots")) {
            if (method != "GET") {
                b.days[body["snapshot_date"].toString()] = kept(body);
                return {};
            }
            QJsonArray days;
            for (const auto& d : b.days)
                days.append(d);
            return {200, days, {}, {}, false};
        }
        auto& list = path.at(2) == QLatin1String("assets") ? b.assets : b.rows;
        const auto at = std::find_if(list.begin(), list.end(),
                                     [&path](const QJsonObject& o) { return o["id"].toString() == path.value(3); });
        if (method == "GET") {
            const int size = query.queryItemValue(QStringLiteral("page_size")).toInt();
            const int page = pages ? query.queryItemValue(QStringLiteral("page")).toInt() : 1;
            QJsonArray rows;
            for (int i = size * (page - 1); i < std::min(size * page, static_cast<int>(list.size())); ++i)
                rows.append(list.at(i));
            return {200, QJsonObject{{"transactions", rows}}, {}, {}, false};
        }
        if (method == "POST") {
            QJsonObject o = kept(body);
            const bool position = path.at(2) == QLatin1String("assets");
            const auto held = std::find_if(list.begin(), list.end(), [&](const QJsonObject& x) {
                return position && x["symbol"] == body["symbol"];
            });
            if (held != list.end()) {
                (*held)["quantity"] = (*held)["quantity"].toDouble() + body["quantity"].toDouble();
                return {200, *held, {}, {}, false};
            }
            o["id"] = new_id(position ? "as" : "tx");
            list.append(o);
            return {201, o, {}, {}, false};
        }
        if (at == list.end())
            return none;
        if (method == "DELETE") {
            list.erase(at);
            return {};
        }
        for (auto it = body.constBegin(); it != body.constEnd(); ++it)
            (*at)[it.key()] = it.value();
        return {200, *at, {}, {}, false};
    }

    void serve(QTcpSocket* s) {
        auto buf = std::make_shared<QByteArray>();
        connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
        connect(s, &QTcpSocket::readyRead, this, [this, s, buf]() {
            *buf += s->readAll();
            const qsizetype end = buf->indexOf("\r\n\r\n");
            if (end < 0)
                return;
            const QList<QByteArray> lines = buf->left(end).split('\n');
            qsizetype length = 0;
            for (const QByteArray& line : lines)
                if (line.toLower().startsWith("content-length:"))
                    length = line.mid(15).trimmed().toLongLong();
            if (buf->size() < end + 4 + length)
                return; // the body is still coming
            const QList<QByteArray> start = lines.first().trimmed().split(' ');
            const QUrl url(QString::fromLatin1(start.value(1)));
            const QJsonObject body = QJsonDocument::fromJson(buf->mid(end + 4, length)).object();
            buf->clear();
            const QString path = url.path().mid(3); // without /v1
            const QString request = QString::fromLatin1(start.value(0)) + QLatin1Char(' ') + path;
            log.append(request);
            TpcAnswer a;
            if (!instead || !instead(request, a)) {
                a = api(start.value(0), path.split(QLatin1Char('/'), Qt::SkipEmptyParts), QUrlQuery(url), body);
                if (afterwards)
                    afterwards(request, a);
            }
            if (a.lost) {
                s->abort();
                return;
            }
            const bool ok = a.status < 300;
            QJsonObject envelope{{"success", ok}, {"data", a.data}};
            if (!ok)
                envelope["error"] = a.error;
            const QByteArray text = a.raw.isEmpty() ? QJsonDocument(envelope).toJson(QJsonDocument::Compact) : a.raw;
            s->write("HTTP/1.1 " + QByteArray::number(a.status) +
                     " X\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(text.size()) +
                     "\r\nConnection: close\r\n\r\n" + text);
            s->disconnectFromHost();
        });
    }
};

// ── Rows of the merge tests ──────────────────────────────────────────────────

Transaction tpc_txn(const char* id, double quantity, double price, const char* type = "BUY",
                    const char* symbol = "ABC") {
    Transaction t;
    t.id = QString::fromLatin1(id);
    t.symbol = QString::fromLatin1(symbol);
    t.transaction_type = QString::fromLatin1(type);
    t.quantity = quantity;
    t.price = price;
    t.transaction_date = QStringLiteral("2025-03-03");
    t.created_at = QStringLiteral("2025-03-03 10:00:00.000001");
    return t;
}

/// `t` as a server returns it under `cloud_id`, sent by the device on which it is `client`.
CloudRow tpc_there(const char* cloud_id, const char* client, const Transaction& t, qint64 revision = 1) {
    QJsonObject o = cloud_row_body(t, QString::fromLatin1(client), t.lot_id, false, revision);
    o["id"] = QString::fromLatin1(cloud_id);
    return *cloud_row_from(o);
}
CloudLink tpc_link(const CloudRow& c, const Transaction& here) {
    return CloudLink{c.id, row_print(here), c.print, 0, c.client_id};
}

/// What a merge asks for, in words.
QString tpc_words(const LedgerMerge& m) {
    QStringList out;
    auto tasks = [&out](const char* what, const QVector<CloudTask>& list) {
        for (const auto& t : list)
            out.append(QString::fromLatin1(what) + t.id + QLatin1Char('[') + t.versions.join(QLatin1Char(' ')) +
                       QLatin1Char(']'));
    };
    tasks("send ", m.send);
    tasks("drop ", m.drop);
    for (const auto& c : m.add)
        out.append(QStringLiteral("add ") + c.id);
    for (auto it = m.replace.constBegin(); it != m.replace.constEnd(); ++it)
        out.append(QStringLiteral("replace %1 by %2").arg(it.key(), it->id));
    for (const auto& id : m.remove)
        out.append(QStringLiteral("remove ") + id);
    for (const auto& id : m.unlink)
        out.append(QStringLiteral("unlink ") + id);
    for (auto it = m.links.constBegin(); it != m.links.constEnd(); ++it)
        out.append(QStringLiteral("link %1 to %2").arg(it.key(), it->cloud_id) +
                   (it->missing_since != 0 ? QStringLiteral(" missing") : QString()));
    for (const auto& id : m.surplus)
        out.append(QStringLiteral("surplus ") + id);
    if (m.distorted)
        out.append(QStringLiteral("distorted"));
    out.sort();
    return out.join(QStringLiteral(", "));
}
QString tpc_merge(const QVector<Transaction>& here, const QVector<CloudRow>& cloud, bool complete,
                  const QHash<QString, CloudLink>& links, qint64 now, const QSet<QString>& in_kind = {}) {
    return tpc_words(merge_ledgers(here, cloud, complete, links, in_kind, now));
}

} // namespace

class TstPortfolioCloud : public QObject {
    Q_OBJECT

  private slots:
    void initTestCase();
    void init();
    void cleanup();

    // PortfolioCloudMerge.h
    void rows_of_one_side();
    void changes_on_one_side();
    void changes_on_both_sides();
    void deletions();
    void rows_the_cloud_does_not_mention();
    void versions_of_one_row();
    void answers_that_got_lost();
    void servers_that_change_rows();
    void reading_rows();
    void ledgers_of_daily_values();

    // PortfolioCloudAdapter
    void two_devices_have_one_ledger();
    void edits_replace_rows();
    void deletions_need_two_answers();
    void bad_answers_change_nothing_data();
    void bad_answers_change_nothing();
    void an_empty_account_deletes_nothing();
    void a_portfolio_deleted_elsewhere();
    void lost_answers_double_nothing();
    void an_interrupted_push_goes_on();
    void a_purchase_that_arrives_after_its_sale();
    void unexplained_holdings_are_refused();
    void servers_that_drop_fields_data();
    void servers_that_drop_fields();
    void other_accounts_are_left_alone();
    void rows_this_version_cannot_read();
    void holdings_of_other_clients();
    void daily_values_follow_the_ledger();
    void requests_at_the_same_time();

  private:
    /// Goes on as another device.
    void use(const char* device) {
        Database::instance().close();
        const auto r = Database::instance().open(dir_->filePath(QLatin1String(device) + QStringLiteral(".db")));
        QVERIFY2(r.is_ok(), r.is_err() ? r.error().c_str() : "");
    }
    static bool wait(const bool& finished) {
        QElapsedTimer t;
        t.start();
        while (!finished && t.elapsed() < 15000)
            QCoreApplication::processEvents(QEventLoop::AllEvents | QEventLoop::WaitForMoreEvents, 50);
        QCoreApplication::processEvents(); // the next job starts from the event loop
        return finished;
    }
    /// The error of a push; empty: it went through.
    static QString push(const QString& pid, const char* op = "sync") {
        OutboxRow row;
        row.entity = QStringLiteral("portfolio");
        row.local_id = pid;
        row.op = QString::fromLatin1(op);
        bool finished = false;
        AdapterResult res;
        PortfolioCloudAdapter::instance().push(row, [&](AdapterResult r) {
            res = std::move(r);
            finished = true;
        });
        if (!wait(finished))
            return QStringLiteral("no answer");
        return res.ok ? QString() : res.error.isEmpty() ? QStringLiteral("failed") : res.error;
    }
    static QString pull() {
        bool finished = false, good = false;
        QString error;
        PortfolioCloudAdapter::instance().pull([&](bool ok, QString e) {
            good = ok;
            error = std::move(e);
            finished = true;
        });
        if (!wait(finished))
            return QStringLiteral("no answer");
        return good ? QString() : error.isEmpty() ? QStringLiteral("failed") : error;
    }
    /// As if the answers so far had come an hour ago.
    static void let_an_hour_pass() {
        for (const char* entity : {"portfolio@1", "portfolio_txn@1"}) {
            const auto all = SyncMap::all(QString::fromLatin1(entity));
            QVERIFY(all.is_ok());
            for (const auto& m : all.value()) {
                CloudLink l = cloud_link_from(m.remote_id, m.remote_updated_at);
                if (l.missing_since == 0)
                    continue;
                l.missing_since -= 3600;
                QVERIFY(SyncMap::put(QString::fromLatin1(entity), m.local_id, l.cloud_id, cloud_link_text(l)).is_ok());
            }
        }
    }

    static PortfolioRepository& repo() { return PortfolioRepository::instance(); }
    static QString portfolio_named(const QString& name) {
        const auto all = repo().list_portfolios();
        for (const auto& p : all.value())
            if (p.name == name)
                return p.id;
        return {};
    }
    static QString create(const char* name = "Main", const char* currency = "EUR") {
        return repo()
            .create_portfolio(QString::fromLatin1(name), QStringLiteral("me"), QString::fromLatin1(currency))
            .value();
    }
    /// Applies a change of the ledger as the portfolio service does.
    static void change(const QString& pid, const PortfolioService::SyncedRows& rows) {
        const auto before = repo().get_transactions(pid, 1000).value();
        QStringList symbols;
        QVERIFY(repo()
                    .atomically([&]() -> Result<void> {
                        for (const auto& t : rows.removed) {
                            (void)repo().delete_transaction(t.id);
                            symbols << t.symbol;
                        }
                        for (const auto& c : rows.changed) {
                            (void)repo().update_transaction(c.second.id, c.second.quantity, c.second.price,
                                                            c.second.transaction_date, c.second.notes);
                            symbols << c.second.symbol;
                        }
                        for (const auto& t : rows.added)
                            symbols << t.symbol;
                        if (!rows.added.isEmpty())
                            (void)repo().insert_transactions(rows.added);
                        symbols.removeDuplicates();
                        symbols.removeAll(QString());
                        return PortfolioService::instance().positions_from_ledger(pid, symbols, before, {});
                    })
                    .is_ok());
        PortfolioService::instance().ledger_synced(pid, rows);
    }
    static QString record(const QString& pid, const char* type, const char* symbol, double quantity, double price,
                          const char* date = "2025-03-03", double fees = 0, const QString& lot = {}) {
        static int entered = 0;
        Transaction t = tpc_txn("", quantity, price, type, symbol);
        t.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        t.portfolio_id = pid;
        t.transaction_date = QString::fromLatin1(date);
        t.fees = fees;
        t.currency = QStringLiteral("USD");
        t.fx_rate = 0.9;
        t.lot_id = lot;
        t.created_at = QStringLiteral("2025-06-01 10:00:00.%1").arg(++entered, 6, 10, QLatin1Char('0'));
        PortfolioService::SyncedRows rows;
        rows.added.append(t);
        change(pid, rows);
        return t.id;
    }
    static Transaction row(const QString& pid, const char* type, const char* symbol) {
        const auto rows = repo().get_transactions(pid, 1000).value();
        for (const auto& t : rows)
            if (t.transaction_type == QLatin1String(type) && t.symbol == QLatin1String(symbol))
                return t;
        return {};
    }
    static void edit(const QString& pid, const Transaction& was, double quantity, const QString& notes = {}) {
        Transaction is = was;
        is.quantity = quantity;
        is.notes = notes;
        PortfolioService::SyncedRows rows;
        rows.changed.append({was, is});
        change(pid, rows);
    }
    static void remove(const QString& pid, const Transaction& t) {
        PortfolioService::SyncedRows rows;
        rows.removed.append(t);
        change(pid, rows);
    }
    /// The ledger and the positions, in words that do not depend on the device.
    static QStringList book(const QString& pid) {
        QStringList out;
        const auto rows = repo().get_transactions(pid, 1000).value();
        QHash<QString, QString> purchase;
        for (const auto& t : rows)
            purchase.insert(t.id, t.transaction_date + QLatin1Char('@') + QString::number(t.price));
        for (const auto& t : rows)
            out.append(QStringList{t.transaction_date, t.transaction_type, t.symbol, QString::number(t.quantity),
                                   QString::number(t.price), QString::number(t.fees), QString::number(t.fx_rate),
                                   t.currency, t.notes, purchase.value(t.lot_id, t.lot_id), t.created_at}
                           .join(QLatin1Char(' ')));
        const auto assets = repo().get_assets(pid).value();
        for (const auto& a : assets)
            out.append(QStringLiteral("held %1 %2 at %3").arg(a.symbol).arg(a.quantity).arg(a.avg_buy_price));
        out.sort();
        return out;
    }
    static double held(const QString& pid, const char* symbol) {
        const auto assets = repo().get_assets(pid).value();
        for (const auto& a : assets)
            if (a.symbol == QLatin1String(symbol))
                return a.quantity;
        return 0;
    }
    /// The first device's portfolio: two purchases, a sale of the first one's lot, a dividend.
    static QString first_book() {
        const QString pid = create();
        const QString lot = record(pid, "BUY", "AAPL", 10, 100, "2025-03-03", 1.5);
        record(pid, "BUY", "MSFT", 5, 200, "2025-03-04");
        record(pid, "DIVIDEND", "AAPL", 10, 0.25, "2025-05-12");
        record(pid, "SELL", "AAPL", 4, 120, "2025-06-02", 1.1, lot);
        (void)repo().set_asset_sector(pid, QStringLiteral("AAPL"), QStringLiteral("Technology"));
        return pid;
    }

    TpcCloud cloud_;
    std::unique_ptr<QTemporaryDir> dir_;
};

void TstPortfolioCloud::initTestCase() {
    register_migration_v006();
    register_migration_v019();
    register_migration_v022();
    register_migration_v037();
    register_migration_v055();
    QVERIFY(cloud_.start());
    fincept::cloud::CloudClient::instance().set_base_url(cloud_.url());
}

void TstPortfolioCloud::init() {
    dir_ = std::make_unique<QTemporaryDir>();
    QVERIFY(dir_->isValid());
    cloud_.reset();
    auth::AuthManager::instance().current = {};
    use("a");
    CloudSyncSettings::set_master_enabled(true);
}

void TstPortfolioCloud::cleanup() {
    Database::instance().close();
}

// ── The merge ────────────────────────────────────────────────────────────────

void TstPortfolioCloud::rows_of_one_side() {
    const auto mine = tpc_txn("h1", 10, 100), other = tpc_txn("x1", 10, 100);
    const auto theirs = tpc_there("c2", "x1", other);
    // Equal figures: still two purchases.
    QCOMPARE(tpc_merge({mine}, {theirs}, true, {}, 1000), QStringLiteral("add c2, send h1[]"));
    const auto there = tpc_there("c1", "h1", mine);
    const auto theirs_here = tpc_txn("h2", 10, 100);
    const QHash<QString, CloudLink> links{{"h1", tpc_link(there, mine)}, {"h2", tpc_link(theirs, theirs_here)}};
    QCOMPARE(tpc_merge({theirs_here, mine}, {there, theirs}, true, links, 1000), QString());
}

void TstPortfolioCloud::changes_on_one_side() {
    const auto was = tpc_txn("h1", 10, 100);
    auto now = was;
    now.quantity = 12;
    auto noted = was;
    noted.notes = QStringLiteral("limit order");
    const auto old_there = tpc_there("c1", "h1", was);
    const QHash<QString, CloudLink> links{{"h1", tpc_link(old_there, was)}};
    QCOMPARE(tpc_merge({now}, {old_there}, true, links, 1000), QStringLiteral("send h1[c1]"));
    QCOMPARE(tpc_merge({noted}, {old_there}, true, links, 1000), QStringLiteral("send h1[c1]"));
    // Edited by a terminal (another cloud id), and in place by another client.
    QCOMPARE(tpc_merge({was}, {tpc_there("c9", "h1", now)}, true, links, 1000), QStringLiteral("replace h1 by c9"));
    QCOMPARE(tpc_merge({was}, {tpc_there("c1", "h1", now)}, true, links, 1000), QStringLiteral("replace h1 by c1"));
    QCOMPARE(tpc_merge({was}, {tpc_there("c1", "h1", noted)}, true, links, 1000), QStringLiteral("replace h1 by c1"));
    // Sent again as it was: only the address is another one.
    QCOMPARE(tpc_merge({was}, {tpc_there("c9", "h1", was)}, true, links, 1000), QStringLiteral("link h1 to c9"));
}

void TstPortfolioCloud::changes_on_both_sides() {
    const auto was = tpc_txn("h1", 10, 100);
    auto here = was, there = was;
    here.quantity = 12;
    there.quantity = 15;
    const QHash<QString, CloudLink> links{{"h1", tpc_link(tpc_there("c1", "h1", was), was)}};
    QCOMPARE(tpc_merge({here}, {tpc_there("c9", "h1", there)}, true, links, 1000), QStringLiteral("send h1[c9]"));
    QCOMPARE(tpc_merge({here}, {tpc_there("c9", "h1", here)}, true, links, 1000), QStringLiteral("link h1 to c9"));
}

void TstPortfolioCloud::deletions() {
    const auto t = tpc_txn("h1", 10, 100), other = tpc_txn("h2", 1, 1);
    auto changed = t;
    changed.price = 90;
    const auto there = tpc_there("c1", "h1", t), other_there = tpc_there("c2", "h2", other);
    QHash<QString, CloudLink> links{{"h1", tpc_link(there, t)}, {"h2", tpc_link(other_there, other)}};
    QCOMPARE(tpc_merge({other}, {there, other_there}, true, links, 1000), QStringLiteral("drop h1[c1]"));
    // Changed there since: it comes back.
    QCOMPARE(tpc_merge({other}, {tpc_there("c9", "h1", changed), other_there}, true, links, 1000),
             QStringLiteral("add c9, unlink h1"));
    QCOMPARE(tpc_merge({other}, {other_there}, true, links, 1000), QStringLiteral("unlink h1"));
    // The list was cut off: it may still be there.
    QCOMPARE(tpc_merge({other}, {other_there}, false, links, 1000), QStringLiteral("drop h1[c1]"));
}

void TstPortfolioCloud::rows_the_cloud_does_not_mention() {
    const auto t = tpc_txn("h1", 10, 100), other = tpc_txn("h2", 1, 1);
    const auto other_there = tpc_there("c2", "h2", other);
    QHash<QString, CloudLink> links{{"h1", tpc_link(tpc_there("c1", "h1", t), t)},
                                    {"h2", tpc_link(other_there, other)}};
    const auto m = merge_ledgers({other, t}, {other_there}, true, links, {}, 5000);
    QCOMPARE(tpc_words(m), QStringLiteral("link h1 to c1 missing"));
    links["h1"] = m.links.value("h1");
    QCOMPARE(links["h1"].missing_since, qint64(5000));
    QCOMPARE(tpc_merge({other, t}, {other_there}, true, links, 5000 + kCloudMissingSecs - 1), QString());
    QCOMPARE(tpc_merge({other, t}, {other_there}, true, links, 5000 + kCloudMissingSecs), QStringLiteral("remove h1"));
    // Never because of a list that is empty or was cut off, nor when it was changed here.
    QCOMPARE(tpc_merge({other, t}, {}, true, links, 99999), QString());
    QCOMPARE(tpc_merge({other, t}, {other_there}, false, links, 99999), QString());
    auto changed = t;
    changed.price = 90;
    QCOMPARE(tpc_merge({other, changed}, {other_there}, true, links, 99999), QStringLiteral("send h1[c1]"));
    // It is there again.
    QCOMPARE(tpc_merge({other, t}, {tpc_there("c1", "h1", t), other_there}, true, links, 99999),
             QStringLiteral("link h1 to c1"));
    // Sent, but never seen there: that is no deletion.
    links["h1"].cloud = cloud_echoed();
    QCOMPARE(tpc_merge({other, t}, {other_there}, true, links, 99999), QStringLiteral("send h1[c1]"));
}

void TstPortfolioCloud::versions_of_one_row() {
    const auto was = tpc_txn("h1", 10, 100);
    auto on_a = was, on_b = was;
    on_a.quantity = 11;
    on_b.quantity = 12;
    // The last edit counts, whatever the ids; two of the same second: the same one on every device.
    const auto first = tpc_there("c9", "h1", was, 5), from_a = tpc_there("c4", "h1", on_a, 6),
               from_b = tpc_there("c3", "h1", on_b, 7);
    const auto once = cloud_rows_once({from_b, first, from_a});
    QCOMPARE(once.size(), qsizetype(1));
    QCOMPARE(once.first().id, QStringLiteral("c3"));
    QCOMPARE(cloud_rows_once({from_a, from_b}).first().id, QStringLiteral("c3"));
    const auto tie = tpc_there("c5", "h1", on_a, 7);
    QCOMPARE(cloud_rows_once({tie, from_b}).first().id, QStringLiteral("c5"));
    QCOMPARE(cloud_rows_once({from_b, tie}).first().id, QStringLiteral("c5"));

    // Both devices end up with it, and the others go.
    QHash<QString, CloudLink> links{{"h1", tpc_link(from_a, on_a)}};
    const auto both = cloud_rows_once({from_a, from_b});
    QCOMPARE(tpc_merge({on_a}, both, true, links, 1), QStringLiteral("replace h1 by c3, surplus c4"));
    links["h1"] = tpc_link(from_b, on_b);
    QCOMPARE(tpc_merge({on_b}, both, true, links, 1), QStringLiteral("surplus c4"));
    // An edit and a deletion mean all of them, and an edit comes after what it is based on.
    QCOMPARE(tpc_merge({was}, both, true, links, 1), QStringLiteral("send h1[c3 c4]"));
    QCOMPARE(merge_ledgers({was}, both, true, links, {}, 1).send.first().revision, qint64(8));
    QCOMPARE(merge_ledgers({was}, both, true, links, {}, 1000).send.first().revision, qint64(1000));
    QCOMPARE(tpc_merge({}, both, true, links, 1), QStringLiteral("drop h1[c3 c4]"));
    QCOMPARE(tpc_merge({}, both, true, {}, 1), QStringLiteral("add c3"));
}

void TstPortfolioCloud::answers_that_got_lost() {
    const auto t = tpc_txn("h1", 10, 100);
    const auto there = tpc_there("c1", "h1", t);
    QCOMPARE(tpc_merge({t}, {there}, true, {}, 1), QStringLiteral("link h1 to c1"));
    auto edited = t;
    edited.quantity = 11;
    QCOMPARE(tpc_merge({edited}, {there}, true, {}, 1), QStringLiteral("send h1[c1]"));
    // An edit of a row that another device entered: the new version arrived, the old one is still there.
    auto here = edited, before = t;
    here.id = before.id = QStringLiteral("h7");
    const QHash<QString, CloudLink> links{{"h7", tpc_link(there, before)}};
    QCOMPARE(tpc_merge({here}, cloud_rows_once({there, tpc_there("c5", "h1", edited, 2)}), true, links, 1),
             QStringLiteral("link h7 to c5, surplus c1"));
}

void TstPortfolioCloud::servers_that_change_rows() {
    auto t = tpc_txn("h1", 10, 100.123456);
    t.fees = 1.5;
    auto rounded = t, without_fees = t;
    rounded.price = 100.12;
    without_fees.fees = 0;
    QHash<QString, CloudLink> links{{"h1", CloudLink{"c1", row_print(t), {}, 0, "h1"}}};
    QCOMPARE(tpc_merge({t}, {tpc_there("c1", "h1", t)}, true, links, 1), QStringLiteral("link h1 to c1"));
    QCOMPARE(tpc_merge({t}, {tpc_there("c1", "h1", rounded)}, true, links, 1), QStringLiteral("distorted"));
    QCOMPARE(tpc_merge({t}, {tpc_there("c1", "h1", without_fees)}, true, links, 1), QStringLiteral("distorted"));
    QCOMPARE(tpc_merge({t}, {tpc_there("c1", "", t)}, true, links, 1),
             QStringLiteral("add c1, distorted")); // its client id
    QCOMPARE(tpc_merge({t}, {tpc_there("c1", "h1", t, 0)}, true, links, 1),
             QStringLiteral("distorted")); // its revision
    QCOMPARE(tpc_merge({t}, {tpc_there("c1", "h1", t)}, true, links, 1, {"h1"}),
             QStringLiteral("distorted")); // that it was taken over
    // A note that the server cuts does not matter.
    auto noted = t, cut = t;
    noted.notes = QStringLiteral("a long note");
    cut.notes = QStringLiteral("a long");
    links["h1"].here = row_print(noted);
    QCOMPARE(tpc_merge({noted}, {tpc_there("c1", "h1", cut)}, true, links, 1), QStringLiteral("link h1 to c1"));
    // The answer had shown the row as it was sent: this is a later edit.
    links["h1"] = CloudLink{"c1", row_print(t), cloud_echoed(), 0, "h1"};
    QCOMPARE(tpc_merge({t}, {tpc_there("c1", "h1", rounded)}, true, links, 1), QStringLiteral("replace h1 by c1"));
}

void TstPortfolioCloud::reading_rows() {
    QJsonObject o = cloud_row_body(tpc_txn("h1", 10, 100), QStringLiteral("h1"), {});
    QVERIFY(!cloud_row_from(o)); // no id
    o["id"] = "c1";
    o["quantity"] = "10.500000"; // decimals often come as text
    o["entered_at"] = "2025-03-03T10:00:00.000123Z";
    o["transaction_date"] = "2025-03-03T00:00:00Z";
    o.remove("fees");
    auto c = cloud_row_from(o);
    QVERIFY(c.has_value());
    QCOMPARE(c->row.quantity, 10.5);
    QCOMPARE(c->row.fees, 0.0);
    QCOMPARE(c->row.created_at, QStringLiteral("2025-03-03 10:00:00.000123"));
    QCOMPARE(c->row.transaction_date, QStringLiteral("2025-03-03"));
    o.remove("client_id");
    QCOMPARE(cloud_row_from(o)->client_id, QStringLiteral("c1"));
    for (const auto& [key, value] : QList<QPair<QString, QJsonValue>>{{"quantity", -1},
                                                                      {"price", "n/a"},
                                                                      {"fees", "?"},
                                                                      {"transaction_type", "BONUS"},
                                                                      {"transaction_date", "soon"},
                                                                      {"symbol", ""}}) {
        QJsonObject bad = o;
        bad[key] = value;
        QVERIFY2(!cloud_row_from(bad), qPrintable(key));
    }
    const CloudLink link{"c1", "aa", "bb", 17, "x:y"};
    const CloudLink back = cloud_link_from("c1", cloud_link_text(link));
    QVERIFY(back.here == link.here && back.cloud == link.cloud && back.missing_since == 17 &&
            back.client == link.client);
    QVERIFY(cloud_link_from("c1", {}).here.isEmpty());
}

void TstPortfolioCloud::ledgers_of_daily_values() {
    auto buy = tpc_txn("h1", 10, 100), later = tpc_txn("h2", 5, 110), dividend = tpc_txn("h3", 10, 0.5, "DIVIDEND");
    later.transaction_date = QStringLiteral("2025-03-05");
    dividend.transaction_date = QStringLiteral("2025-03-04");
    const QStringList days{"2025-03-05", "2025-03-03", "2025-03-04", "2025-03-02"};
    const auto prints = cloud_ledger_prints({later, buy}, false, "EUR||FIFO", days);
    QCOMPARE(prints.size(), qsizetype(4));
    QCOMPARE(prints["2025-03-03"], prints["2025-03-04"]);
    QVERIFY(prints["2025-03-02"] != prints["2025-03-03"] && prints["2025-03-04"] != prints["2025-03-05"]);
    QCOMPARE(cloud_ledger_prints({buy, later}, false, "EUR||FIFO", days), prints);
    // Another purchase from its day on, another currency for all, a dividend only where cash is tracked.
    later.quantity = 6;
    auto other = cloud_ledger_prints({later, buy}, false, "EUR||FIFO", days);
    QVERIFY(other["2025-03-04"] == prints["2025-03-04"] && other["2025-03-05"] != prints["2025-03-05"]);
    later.quantity = 5;
    QVERIFY(cloud_ledger_prints({later, buy}, false, "USD||FIFO", days)["2025-03-02"] != prints["2025-03-02"]);
    QCOMPARE(cloud_ledger_prints({later, dividend, buy}, false, "EUR||FIFO", days), prints);
    other = cloud_ledger_prints({later, dividend, buy}, true, "EUR||FIFO", days);
    QVERIFY(other["2025-03-03"] == prints["2025-03-03"] && other["2025-03-04"] != prints["2025-03-04"]);
}

// ── The adapter ──────────────────────────────────────────────────────────────

void TstPortfolioCloud::two_devices_have_one_ledger() {
    const QString on_a = first_book();
    const QStringList text = book(on_a);
    PortfolioService::instance().history[on_a].in_kind.append(row(on_a, "BUY", "MSFT").id);
    QCOMPARE(push(on_a), QString());
    QCOMPARE(cloud_.books.size(), qsizetype(1));
    const QString there = cloud_.books.firstKey();
    QCOMPARE(cloud_.books[there].rows.size(), qsizetype(4));
    QCOMPARE(cloud_.symbols(there), QStringList({"AAPL 6", "MSFT 5"}));
    QCOMPARE(book(on_a), text);
    // Nothing more to send.
    cloud_.log.clear();
    QCOMPARE(push(on_a), QString());
    QCOMPARE(pull(), QString());
    QCOMPARE(cloud_.writes(), 0);

    use("b");
    QCOMPARE(pull(), QString());
    const QString on_b = portfolio_named("Main");
    QVERIFY(!on_b.isEmpty() && on_b != on_a);
    QCOMPARE(repo().get_portfolio(on_b).value().currency, QStringLiteral("EUR"));
    QCOMPARE(book(on_b), text);
    QCOMPARE(row(on_b, "SELL", "AAPL").lot_id, row(on_b, "BUY", "AAPL").id);
    QCOMPARE(PortfolioService::instance().undated_purchases(on_b), QSet<QString>({row(on_b, "BUY", "MSFT").id}));
    QCOMPARE(repo().get_assets(on_b).value().first().sector, QStringLiteral("Technology"));
    const int synced = PortfolioService::instance().synced;
    QCOMPARE(pull(), QString());
    QCOMPARE(push(on_b), QString());
    QCOMPARE(PortfolioService::instance().synced, synced);
    QCOMPARE(cloud_.writes(), 0);
    QCOMPARE(repo().list_portfolios().value().size(), qsizetype(1));

    // What b enters arrives at a, in its place.
    record(on_b, "BUY", "NVDA", 3, 90, "2025-04-01");
    const QStringList more = book(on_b);
    QCOMPARE(push(on_b), QString());
    use("a");
    QCOMPARE(pull(), QString());
    QCOMPARE(book(on_a), more);
    QCOMPARE(held(on_a, "NVDA"), 3.0);
}

void TstPortfolioCloud::edits_replace_rows() {
    const QString on_a = first_book();
    QCOMPARE(push(on_a), QString());
    use("b");
    QCOMPARE(pull(), QString());
    const QString on_b = portfolio_named("Main");
    edit(on_b, row(on_b, "BUY", "MSFT"), 7, QStringLiteral("two fills"));
    QCOMPARE(repo().update_portfolio(on_b, "Main 2", "me", "EUR", "").is_ok(), true);
    const QStringList text = book(on_b);
    QCOMPARE(push(on_b), QString());
    QCOMPARE(cloud_.books.first().rows.size(), qsizetype(4));
    QCOMPARE(cloud_.symbols(cloud_.books.firstKey()), QStringList({"AAPL 6", "MSFT 7"}));

    use("a");
    QCOMPARE(pull(), QString());
    QCOMPARE(book(on_a), text);
    QCOMPARE(repo().get_portfolio(on_a).value().name, QStringLiteral("Main 2"));

    // On both at once: the one that syncs last sees both and keeps its own.
    edit(on_a, row(on_a, "BUY", "MSFT"), 8);
    QCOMPARE(push(on_a), QString());
    use("b");
    edit(on_b, row(on_b, "BUY", "MSFT"), 9);
    QCOMPARE(push(on_b), QString());
    QCOMPARE(held(on_b, "MSFT"), 9.0);
    use("a");
    QCOMPARE(pull(), QString());
    QCOMPARE(held(on_a, "MSFT"), 9.0);
    QCOMPARE(repo().get_transactions(on_a, 100).value().size(), qsizetype(4));
    QCOMPARE(cloud_.books.first().rows.size(), qsizetype(4));
}

void TstPortfolioCloud::deletions_need_two_answers() {
    const QString on_a = first_book();
    QCOMPARE(push(on_a), QString());
    use("b");
    QCOMPARE(pull(), QString());
    const QString on_b = portfolio_named("Main");
    use("a");
    remove(on_a, row(on_a, "SELL", "AAPL"));
    remove(on_a, row(on_a, "BUY", "MSFT"));
    const QStringList text = book(on_a);
    QCOMPARE(push(on_a), QString());
    QCOMPARE(cloud_.books.first().rows.size(), qsizetype(2));
    QCOMPARE(cloud_.symbols(cloud_.books.firstKey()), QStringList({"AAPL 10"}));

    use("b");
    QCOMPARE(pull(), QString());
    QCOMPARE(pull(), QString()); // the same answer again, at once
    QCOMPARE(held(on_b, "MSFT"), 5.0);
    let_an_hour_pass();
    QCOMPARE(pull(), QString());
    QCOMPARE(book(on_b), text);
    cloud_.log.clear();
    QCOMPARE(push(on_b), QString()); // and the position does not come back
    QCOMPARE(cloud_.writes(), 0);
}

void TstPortfolioCloud::bad_answers_change_nothing_data() {
    QTest::addColumn<QString>("request"); // how it starts
    QTest::addColumn<int>("nth");         // of these
    QTest::addColumn<int>("status");
    QTest::addColumn<QByteArray>("raw");
    const char* book_url = "GET /portfolios/pf";
    QTest::newRow("list: server error") << "GET /portfolios" << 1 << 500 << QByteArray("{}");
    QTest::newRow("list: no route") << "GET /portfolios" << 1 << 404 << QByteArray("404 page not found");
    QTest::newRow("list: null") << "GET /portfolios" << 1 << 200 << QByteArray(R"({"success":true,"data":null})");
    QTest::newRow("list: an object") << "GET /portfolios" << 1 << 200 << QByteArray(R"({"success":true,"data":{}})");
    QTest::newRow("list: a web page") << "GET /portfolios" << 1 << 200 << QByteArray("<html>Sign in</html>");
    QTest::newRow("portfolio: server error") << book_url << 1 << 503 << QByteArray("{}");
    QTest::newRow("portfolio: empty") << book_url << 1 << 200 << QByteArray(R"({"success":true,"data":{}})");
    QTest::newRow("portfolio: without a name")
        << book_url << 1 << 200 << QByteArray(R"({"success":true,"data":{"id":"x","currency":"EUR","assets":[]}})");
    QTest::newRow("rows: server error") << book_url << 2 << 500 << QByteArray("{}");
    QTest::newRow("rows: no list") << book_url << 2 << 200 << QByteArray(R"({"success":true,"data":{}})");
    QTest::newRow("rows: later page fails") << book_url << 3 << 500 << QByteArray("{}");
    QTest::newRow("rows: a row without an id")
        << book_url << 2 << 200 << QByteArray(R"({"success":true,"data":{"transactions":[{"symbol":"AAPL"}]}})");
    QTest::newRow("daily values: server error") << book_url << 4 << 500 << QByteArray("{}");
    QTest::newRow("daily values: no list") << book_url << 4 << 200 << QByteArray(R"({"success":true,"data":{}})");
}

void TstPortfolioCloud::bad_answers_change_nothing() {
    QFETCH(QString, request);
    QFETCH(int, nth);
    QFETCH(int, status);
    QFETCH(QByteArray, raw);
    const QString pid = first_book();
    QCOMPARE(push(pid), QString());
    // Something the cloud has changed meanwhile, so that there would be something to do.
    auto& rows = cloud_.books.first().rows;
    rows[1]["price"] = 210;
    rows.removeLast();
    const QStringList text = book(pid);
    int seen = 0;
    cloud_.instead = [&](const QString& r, TpcAnswer& a) {
        if (!r.startsWith(request) || (request == QLatin1String("GET /portfolios") && r != request) || ++seen != nth)
            return false;
        a.status = status;
        a.raw = raw;
        return true;
    };
    for (int round = 0; round < 3; ++round) {
        seen = 0;
        QVERIFY(!pull().isEmpty());
        QCOMPARE(book(pid), text);
        let_an_hour_pass();
    }
    seen = 0;
    if (request != QLatin1String("GET /portfolios"))
        QVERIFY(!push(pid).isEmpty());
    QCOMPARE(book(pid), text);
    QCOMPARE(cloud_.writes(), cloud_.count("POST ")); // nothing was deleted or overwritten there either
}

void TstPortfolioCloud::an_empty_account_deletes_nothing() {
    const QString pid = first_book();
    QCOMPARE(push(pid), QString());
    const QStringList text = book(pid);
    // Its rows are gone.
    const auto stored = cloud_.books;
    cloud_.books.first().rows.clear();
    for (int round = 0; round < 3; ++round) {
        QCOMPARE(pull(), QString());
        let_an_hour_pass();
    }
    QCOMPARE(book(pid), text);
    // Everything is gone.
    cloud_.books.clear();
    for (int round = 0; round < 3; ++round) {
        QCOMPARE(pull(), QString());
        QCOMPARE(push(pid), QString());
        let_an_hour_pass();
    }
    QCOMPARE(book(pid), text);
    QVERIFY(cloud_.books.isEmpty());
    // A list without pages cannot say that a row is gone.
    cloud_.books = stored;
    cloud_.books.first().rows.removeLast();
    cloud_.pages = false;
    for (int round = 0; round < 3; ++round) {
        QCOMPARE(pull(), QString());
        let_an_hour_pass();
    }
    QCOMPARE(book(pid), text);
}

void TstPortfolioCloud::a_portfolio_deleted_elsewhere() {
    const QString gone = first_book(), other = create("Other");
    record(other, "BUY", "SAP.DE", 1, 150);
    QCOMPARE(push(gone), QString());
    QCOMPARE(push(other), QString());
    QCOMPARE(pull(), QString()); // reads both back
    cloud_.books.remove(cloud_.books.firstKey());
    QCOMPARE(pull(), QString());
    QCOMPARE(repo().list_portfolios().value().size(), qsizetype(2));
    let_an_hour_pass();
    QCOMPARE(pull(), QString());
    QCOMPARE(portfolio_named("Main"), QString());
    QCOMPARE(portfolio_named("Other"), other);
    QCOMPARE(cloud_.count("DELETE /portfolios/pf"), 0); // it is not told what it has said itself

    // One that was changed here since is sent again.
    const QString third = first_book();
    QCOMPARE(push(third), QString());
    QCOMPARE(pull(), QString());
    record(third, "BUY", "NVDA", 1, 100);
    const QStringList text = book(third);
    cloud_.books.remove(cloud_.books.lastKey());
    QCOMPARE(pull(), QString());
    let_an_hour_pass();
    QCOMPARE(pull(), QString());
    QCOMPARE(book(third), text);
    QCOMPARE(push(third), QString());
    QCOMPARE(cloud_.books.last().rows.size(), qsizetype(5));

    // And one deleted here is deleted there.
    QVERIFY(repo().delete_portfolio(third).is_ok());
    QCOMPARE(pull(), QString()); // the cloud has not been told yet
    QCOMPARE(repo().list_portfolios().value().size(), qsizetype(1));
    QCOMPARE(push(third, "delete"), QString());
    QCOMPARE(cloud_.books.size(), qsizetype(1));
}

void TstPortfolioCloud::lost_answers_double_nothing() {
    const QString pid = first_book();
    const QStringList text = book(pid);
    // The first answer to every kind of request that creates something gets lost.
    QSet<QString> lost;
    cloud_.afterwards = [&](const QString& r, TpcAnswer& a) {
        const QString kind = r.section(QLatin1Char('/'), 0, 1) + r.section(QLatin1Char('/'), 3, 3);
        if (r.startsWith(QLatin1String("POST ")) && !lost.contains(kind)) {
            lost.insert(kind);
            a.lost = true;
        }
    };
    QCOMPARE(push(pid), QString()); // Qt has sent them again
    QCOMPARE(lost, QSet<QString>({"POST /portfolios", "POST /portfoliostransactions", "POST /portfoliosassets"}));
    QCOMPARE(cloud_.count("POST /portfolios/"), 4 + 2 + 2);
    QCOMPARE(cloud_.books.size(), qsizetype(1));
    const QString there = cloud_.books.firstKey();
    QCOMPARE(SyncMap::remote_id(QStringLiteral("portfolio@1"), pid).value_or(QString()), there);
    QCOMPARE(cloud_.symbols(there), QStringList({"AAPL 6", "MSFT 5"}));
    QCOMPARE(cloud_.books[there].rows.size(), qsizetype(5));
    QCOMPARE(pull(), QString()); // sees the second copy of a row
    QCOMPARE(SyncOutbox::pending_all(10).value().size(), qsizetype(1));
    QCOMPARE(push(pid), QString());
    QCOMPARE(cloud_.books[there].rows.size(), qsizetype(4));
    QCOMPARE(book(pid), text);

    use("b");
    QCOMPARE(pull(), QString());
    QCOMPARE(repo().list_portfolios().value().size(), qsizetype(1));
    QCOMPARE(book(portfolio_named("Main")), text);

    // Deleted here before the cloud could say that it has it.
    cloud_.afterwards = [](const QString& r, TpcAnswer& a) { a.lost = r == QLatin1String("POST /portfolios"); };
    const QString other = create("Other");
    QVERIFY(!push(other).isEmpty());
    QVERIFY(cloud_.books.size() > 1);
    QVERIFY(repo().delete_portfolio(other).is_ok());
    QCOMPARE(push(other, "delete"), QString());
    QCOMPARE(cloud_.books.size(), qsizetype(1));
    QCOMPARE(push(other, "delete"), QString());

    // Or sent again, now with an answer.
    const QString third = create("Third");
    QVERIFY(!push(third).isEmpty());
    cloud_.afterwards = nullptr;
    record(third, "BUY", "NVDA", 1, 100);
    QCOMPARE(push(third), QString());
    use("c");
    QCOMPARE(pull(), QString());
    QCOMPARE(repo().list_portfolios().value().size(), qsizetype(2));
    QCOMPARE(held(portfolio_named("Third"), "NVDA"), 1.0);
}

void TstPortfolioCloud::an_interrupted_push_goes_on() {
    const QString pid = first_book();
    QCOMPARE(push(pid), QString());
    use("b");
    QCOMPARE(pull(), QString());
    const QString on_b = portfolio_named("Main");
    const QStringList was = book(on_b);
    // The cloud refuses the new version of a purchase: the old one stays, there and on every device.
    edit(on_b, row(on_b, "BUY", "AAPL"), 12);
    cloud_.instead = [](const QString& r, TpcAnswer& a) {
        a.status = 500;
        return r.startsWith(QLatin1String("POST "));
    };
    QVERIFY(!push(on_b).isEmpty());
    QCOMPARE(cloud_.books.first().rows.size(), qsizetype(4));
    use("a");
    for (int round = 0; round < 3; ++round) {
        QCOMPARE(pull(), QString());
        let_an_hour_pass();
    }
    QCOMPARE(book(pid), was);
    // It is accepted, but the old one cannot be deleted yet: the row counts once, everywhere.
    use("b");
    cloud_.instead = [](const QString& r, TpcAnswer& a) {
        a.status = 500;
        return r.startsWith(QLatin1String("DELETE "));
    };
    QVERIFY(!push(on_b).isEmpty());
    QCOMPARE(cloud_.books.first().rows.size(), qsizetype(5));
    const QStringList now = book(on_b);
    QVERIFY(now != was);
    use("a");
    QCOMPARE(pull(), QString());
    QCOMPARE(book(pid), now);
    use("c");
    QCOMPARE(pull(), QString());
    QCOMPARE(book(portfolio_named("Main")), now);
    // The next push clears it away.
    cloud_.instead = nullptr;
    use("b");
    QCOMPARE(push(on_b), QString());
    QCOMPARE(cloud_.books.first().rows.size(), qsizetype(4));
    QCOMPARE(book(on_b), now);
}

void TstPortfolioCloud::a_purchase_that_arrives_after_its_sale() {
    const QString pid = first_book();
    QCOMPARE(push(pid), QString());
    auto& rows = cloud_.books.first().rows;
    const QJsonObject purchase = rows.takeFirst();
    QCOMPARE(purchase["symbol"].toString(), QStringLiteral("AAPL"));
    use("b");
    QCOMPARE(pull(), QString());
    const QString on_b = portfolio_named("Main");
    QCOMPARE(held(on_b, "AAPL"), 0.0);
    rows.append(purchase);
    QCOMPARE(pull(), QString());
    QCOMPARE(held(on_b, "AAPL"), 6.0);
    QCOMPARE(row(on_b, "SELL", "AAPL").lot_id, row(on_b, "BUY", "AAPL").id);
    use("a");
    const QStringList text = book(pid);
    use("b");
    QCOMPARE(book(on_b), text);
}

void TstPortfolioCloud::unexplained_holdings_are_refused() {
    const QString pid = first_book();
    QVERIFY(repo().add_asset(pid, "OLD", 3, 50).is_ok()); // held before transactions were recorded
    const QString why = push(pid);
    QVERIFY2(why.contains(QLatin1String("OLD")) && why.contains(QLatin1String("Main")), qPrintable(why));
    QVERIFY(cloud_.log.isEmpty());
}

void TstPortfolioCloud::servers_that_drop_fields_data() {
    QTest::addColumn<QString>("field");
    for (const char* field : {"client_id", "revision", "fees", "currency", "fx_rate", "lot_id", "in_kind"})
        QTest::newRow(field) << QString::fromLatin1(field);
}

void TstPortfolioCloud::servers_that_drop_fields() {
    QFETCH(QString, field);
    const QString pid = first_book();
    PortfolioService::instance().history[pid].in_kind.append(row(pid, "BUY", "MSFT").id);
    const QStringList text = book(pid);
    cloud_.drops = QStringList{field};
    for (int round = 0; round < 2; ++round) {
        QVERIFY(!push(pid).isEmpty());
        QCOMPARE(book(pid), text);
        // Nothing is published for a ledger that is wrong there; without ids not even its rows.
        QCOMPARE(cloud_.symbols(cloud_.books.firstKey()), QStringList());
        if (field == QLatin1String("client_id"))
            QCOMPARE(cloud_.count("POST /portfolios/"), 0);
        let_an_hour_pass();
    }
    QCOMPARE(cloud_.books.size(), qsizetype(1));
}

void TstPortfolioCloud::other_accounts_are_left_alone() {
    const QString pid = first_book();
    QCOMPARE(push(pid), QString());
    const auto links = SyncMap::all(QStringLiteral("portfolio_txn@1")).value().size();
    auth::AuthManager::instance().current.user_info.id = 2;
    record(pid, "BUY", "NVDA", 1, 100);
    cloud_.log.clear();
    QCOMPARE(push(pid), QString());
    QVERIFY(cloud_.log.isEmpty());
    QCOMPARE(SyncMap::all(QStringLiteral("portfolio_txn@1")).value().size(), links);
    // Not signed in, or the account is not known yet.
    auth::AuthManager::instance().current.user_info.id = 0;
    QCOMPARE(push(pid), QStringLiteral("unauthenticated"));
    QCOMPARE(pull(), QStringLiteral("unauthenticated"));
    // The first account again: the purchase goes there.
    auth::AuthManager::instance().current.user_info.id = 1;
    QCOMPARE(push(pid), QString());
    QCOMPARE(cloud_.books.first().rows.size(), qsizetype(5));
}

void TstPortfolioCloud::rows_this_version_cannot_read() {
    const QString pid = first_book();
    QCOMPARE(push(pid), QString());
    QJsonObject strange = cloud_.books.first().rows.first();
    strange["id"] = "tx9000";
    strange["client_id"] = "x";
    strange["transaction_type"] = "BONUS";
    cloud_.books.first().rows.append(strange);
    const QStringList text = book(pid);
    QVERIFY(pull().contains(QLatin1String("Main")));
    QVERIFY(push(pid).contains(QLatin1String("Main")));
    QCOMPARE(book(pid), text);
    use("b");
    QVERIFY(!pull().isEmpty());
    QCOMPARE(repo().list_portfolios().value().size(), qsizetype(0)); // no ledger with a hole in it
}

void TstPortfolioCloud::holdings_of_other_clients() {
    const QString pid = first_book();
    QCOMPARE(push(pid), QString());
    cloud_.books.first().assets.append(
        QJsonObject{{"id", "as9000"}, {"symbol", "TSLA"}, {"quantity", 2}, {"avg_buy_price", 300}});
    const QStringList text = book(pid);
    const QString why = pull();
    QVERIFY2(why.contains(QLatin1String("TSLA")) && !why.contains(QLatin1String("AAPL")), qPrintable(why));
    QCOMPARE(book(pid), text);
    QCOMPARE(push(pid), QString());
    QVERIFY(cloud_.symbols(cloud_.books.firstKey()).contains(QStringLiteral("TSLA 2")));
}

void TstPortfolioCloud::daily_values_follow_the_ledger() {
    auto values = [](const QString& pid) {
        QStringList out;
        for (const auto& s : PortfolioService::instance().daily_values(pid))
            out.append(s.snapshot_date + QLatin1Char(' ') + QString::number(s.total_value));
        return out;
    };
    auto a_second_later = []() { QTest::qSleep(1100); }; // what is older than a change is told by the second
    const QString on_a = first_book();
    const QString today = QDate::currentDate().toString(Qt::ISODate);
    for (const auto& [day, value] :
         QList<QPair<QString, double>>{{"2025-06-02", 1000}, {"2025-06-03", 1010}, {today, 1020}})
        QVERIFY(repo().save_snapshot(on_a, value, 900, value - 900, 1, day).is_ok());
    QCOMPARE(push(on_a), QString());
    QCOMPARE(cloud_.books.first().days.keys(), QStringList({"2025-06-02", "2025-06-03"})); // today is not over
    cloud_.log.clear();
    QCOMPARE(push(on_a), QString());
    QCOMPARE(cloud_.writes(), 0);

    use("b");
    QCOMPARE(pull(), QString());
    const QString on_b = portfolio_named("Main");
    QCOMPARE(values(on_b), QStringList({"2025-06-02 1000", "2025-06-03 1010"}));
    // A purchase that was forgotten: what is stored from its day on describes another book, everywhere.
    a_second_later();
    record(on_b, "BUY", "NVDA", 1, 100, "2025-06-03");
    QCOMPARE(values(on_b), QStringList({"2025-06-02 1000"}));
    QCOMPARE(push(on_b), QString());
    use("a");
    QCOMPARE(pull(), QString());
    QCOMPARE(values(on_a), QStringList({"2025-06-02 1000"}));
    // Until one of them has computed it again.
    use("b");
    QVERIFY(repo().save_snapshot(on_b, 1110, 1000, 110, 11, "2025-06-03").is_ok());
    QCOMPARE(push(on_b), QString());
    use("a");
    QCOMPARE(pull(), QString());
    QCOMPARE(values(on_a), QStringList({"2025-06-02 1000", "2025-06-03 1110"}));
    cloud_.log.clear();
    QCOMPARE(push(on_a), QString());
    QCOMPARE(cloud_.writes(), 0);
}

void TstPortfolioCloud::requests_at_the_same_time() {
    const QString pid = first_book();
    int open = 3;
    bool finished = false;
    auto one = [&]() { finished = --open == 0; };
    OutboxRow marker;
    marker.entity = QStringLiteral("portfolio");
    marker.local_id = pid;
    marker.op = QStringLiteral("sync");
    auto& adapter = PortfolioCloudAdapter::instance();
    adapter.push(marker, [&](AdapterResult) { one(); });
    adapter.pull([&](bool, QString) { one(); });
    adapter.push(marker, [&](AdapterResult) { one(); });
    QVERIFY(wait(finished));
    QCOMPARE(cloud_.books.size(), qsizetype(1));
    QCOMPARE(cloud_.books.first().rows.size(), qsizetype(4));
    QCOMPARE(repo().list_portfolios().value().size(), qsizetype(1));
}

QTEST_GUILESS_MAIN(TstPortfolioCloud)
#include "tst_portfolio_cloud.moc"
