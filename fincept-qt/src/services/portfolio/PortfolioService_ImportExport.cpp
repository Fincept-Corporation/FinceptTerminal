// src/services/portfolio/PortfolioService_ImportExport.cpp
//
// CSV / JSON export, JSON import (with the various ImportMode resolutions) and the import of
// a list of holdings. What an import adds to a ledger that has rows already is decided in
// PortfolioLedgerRules.h.
//
// Part of the partial-class split of PortfolioService.cpp.

#include "core/logging/Logger.h"
#include "core/market/InstrumentCurrency.h"
#include "services/portfolio/PortfolioService.h"
#include "services/portfolio/PortfolioValuation.h"
#include "storage/repositories/PortfolioRepository.h"
#include "ui/formatting/NumberFormat.h"

#include <QDate>
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <optional>

namespace fincept::services {

void PortfolioService::export_csv(const QString& portfolio_id, const QString& file_path) {
    auto assets_r = PortfolioRepository::instance().get_assets(portfolio_id);
    auto portfolio_r = PortfolioRepository::instance().get_portfolio(portfolio_id);
    auto txns_r = PortfolioRepository::instance().get_transactions(portfolio_id, 1000000);

    if (assets_r.is_err() || portfolio_r.is_err()) {
        LOG_ERROR("PortfolioSvc",
                  logf("Export CSV failed: cannot load data",
                       {{"portfolio", portfolio_id}, {"path", log_path(file_path)},
                        {"error", QString::fromStdString(assets_r.is_err() ? assets_r.error() : portfolio_r.error())}}));
        emit export_failed(file_path, tr("Could not read the portfolio from the database."));
        return;
    }

    QFile file(file_path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        LOG_ERROR("PortfolioSvc", "Cannot open file for writing: " + file_path);
        emit export_failed(file_path, file.errorString());
        return;
    }

    QTextStream out(&file);
    // Numbers are machine-readable (C locale, no grouping, never an exponent: a
    // stream's 'g' notation wrote 0.00001 BTC as "1e-05"), each money column
    // with its ISO code beside it.
    namespace fmt = ui::formatting;
    const auto num = [](double v) { return fmt::export_number(v); };
    auto& p = portfolio_r.value();
    out << "# Portfolio: " << p.name << "\n";
    out << "# Owner: " << p.owner << "\n";
    out << "# Currency: " << p.currency << "\n";
    out << "# Exported: " << QDateTime::currentDateTimeUtc().toString(Qt::ISODate) << "\n\n";

    // Holdings section. AvgBuyPrice / CostBasis are in the instrument's quoted
    // currency (Currency, minor units kept: "GBp"), not the base currency; for one
    // that was paid for in another currency, in that one.
    out << "## HOLDINGS\n";
    out << "Symbol,Quantity,AvgBuyPrice,CostBasis,Currency\n";
    const portfolio::LedgerResult ledger = replay_ledger(portfolio_id);
    for (const auto& a : assets_r.value()) {
        QString qccy = core::market::currency_for_symbol(a.symbol, a.exchange);
        if (qccy.isEmpty())
            qccy = p.currency;
        double average = a.avg_buy_price;
        const portfolio::LedgerPosition bought = ledger.positions.value(a.symbol.toUpper());
        if (!bought.mixed_currency && bought.quantity > 0 && portfolio::same_amount(bought.quantity, a.quantity) &&
            bought.currency != core::market::major_currency(qccy)) {
            average = bought.cost_local / bought.quantity;
            qccy = bought.currency;
        }
        out << a.symbol << "," << num(a.quantity) << "," << num(average) << "," << num(a.quantity * average) << ","
            << qccy << "\n";
    }

    // Transactions section
    if (txns_r.is_ok() && !txns_r.value().isEmpty()) {
        out << "\n## TRANSACTIONS\n";
        out << "Date,Symbol,Type,Quantity,Price,TotalValue,Fees,Taxes,Currency,FxRate,Notes\n";
        for (const auto& t : txns_r.value()) {
            out << t.transaction_date << "," << t.symbol << "," << t.transaction_type << "," << num(t.quantity) << ","
                << num(t.price) << "," << num(t.total_value) << "," << num(t.fees) << "," << num(t.taxes) << ","
                << t.currency << "," << num(t.fx_rate) << ",\""
                << QString(t.notes).replace(QLatin1Char('"'), QStringLiteral("\"\"")) << "\"\n";
        }
    }

    file.close();
    LOG_INFO("PortfolioSvc", "Exported CSV to " + file_path);
    emit export_complete(file_path);
}

void PortfolioService::export_json(const QString& portfolio_id, const QString& file_path) {
    auto portfolio_r = PortfolioRepository::instance().get_portfolio(portfolio_id);
    auto txns_r = PortfolioRepository::instance().get_transactions(portfolio_id, 1000000);

    if (portfolio_r.is_err()) {
        LOG_ERROR("PortfolioSvc", logf("Export JSON failed: cannot load portfolio",
                                       {{"portfolio", portfolio_id}, {"path", log_path(file_path)},
                                        {"error", QString::fromStdString(portfolio_r.error())}}));
        emit export_failed(file_path, tr("Could not read the portfolio from the database."));
        return;
    }

    auto& p = portfolio_r.value();
    QJsonObject root;
    // 1.1: fees / taxes / currency / fx_rate / lot_id per row, cash row types. 1.2: the row's id, so
    // that importing it again finds the row, and in_kind. Rows are listed newest first.
    root["format_version"] = "1.2";
    root["portfolio_name"] = p.name;
    root["owner"] = p.owner;
    root["currency"] = p.currency;
    root["export_date"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);

    QJsonArray txn_arr;
    if (txns_r.is_ok()) {
        const QStringList in_kind = history_state(portfolio_id).in_kind;
        for (const auto& t : txns_r.value()) {
            QJsonObject obj;
            obj["id"] = t.id;
            if (in_kind.contains(t.id))
                obj["in_kind"] = true;
            obj["date"] = t.transaction_date;
            obj["symbol"] = t.symbol;
            obj["type"] = t.transaction_type;
            obj["quantity"] = t.quantity;
            obj["price"] = t.price;
            obj["total_value"] = t.total_value;
            obj["notes"] = t.notes;
            obj["fees"] = t.fees;
            obj["taxes"] = t.taxes;
            obj["currency"] = t.currency;
            obj["fx_rate"] = t.fx_rate;
            if (!t.lot_id.isEmpty())
                obj["lot_id"] = t.lot_id;
            txn_arr.append(obj);
        }
    }
    root["transactions"] = txn_arr;

    QFile file(file_path);
    if (!file.open(QIODevice::WriteOnly)) {
        LOG_ERROR("PortfolioSvc", "Cannot open file for writing: " + file_path);
        emit export_failed(file_path, file.errorString());
        return;
    }
    if (file.write(QJsonDocument(root).toJson(QJsonDocument::Indented)) < 0) {
        LOG_ERROR("PortfolioSvc", "Write failed for " + file_path + ": " + file.errorString());
        emit export_failed(file_path, file.errorString());
        return;
    }
    file.close();

    LOG_INFO("PortfolioSvc", "Exported JSON to " + file_path);
    emit export_complete(file_path);
}

namespace portfolio_import_detail {

/// First present key among @p keys, as a JSON value.
QJsonValue first_of(const QJsonObject& o, std::initializer_list<const char*> keys) {
    for (const char* k : keys) {
        const QString key = QString::fromLatin1(k);
        if (o.contains(key) && !o.value(key).isNull())
            return o.value(key);
    }
    return QJsonValue(QJsonValue::Undefined);
}

/// Numbers may arrive as JSON numbers or as strings ("1,234.50").
std::optional<double> to_number(const QJsonValue& v) {
    if (v.isDouble())
        return std::isfinite(v.toDouble()) ? std::optional<double>(v.toDouble()) : std::nullopt;
    if (v.isString()) {
        QString s = v.toString().trimmed();
        s.remove(QLatin1Char(','));
        bool ok = false;
        const double d = s.toDouble(&ok);
        if (ok && std::isfinite(d))
            return d;
    }
    return std::nullopt;
}

/// Short rendering of an offending value for an error message.
QString describe(const QJsonValue& v) {
    if (v.isUndefined())
        return QStringLiteral("missing");
    if (v.isString())
        return QStringLiteral("\"%1\"").arg(v.toString().left(30));
    if (v.isDouble())
        return QString::number(v.toDouble(), 'g', 12);
    if (v.isBool())
        return v.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    if (v.isArray())
        return QStringLiteral("an array");
    if (v.isObject())
        return QStringLiteral("an object");
    return QStringLiteral("null");
}

/// Whether the trades of `symbol` in `rows` (oldest first), on top of `held` units, never sell
/// more than there are.
bool covered_from(const QVector<portfolio::Transaction>& rows, const QString& symbol, double held) {
    for (const auto& t : rows) {
        if (t.symbol != symbol)
            continue;
        if (t.transaction_type == portfolio::txn::kBuy)
            held += t.quantity;
        else if (t.transaction_type == portfolio::txn::kSplit)
            held *= t.quantity;
        else if (t.transaction_type == portfolio::txn::kSell)
            held -= t.quantity;
        if (held < -1e-9 * std::max(1.0, t.quantity))
            return false;
    }
    return true;
}

QString amount_text(double v) {
    return QString::number(v, 'g', 12);
}

} // namespace portfolio_import_detail

namespace pimp = portfolio_import_detail;

PortfolioService::LedgerBatch PortfolioService::holdings_batch(const QString& portfolio_id,
                                                               const QVector<portfolio::Transaction>& listed,
                                                               const QVector<portfolio::PortfolioAsset>& assets,
                                                               const QVector<portfolio::Transaction>& ledger,
                                                               portfolio::HoldingsSource source,
                                                               portfolio::HoldingsImport& out) {
    using Kind = portfolio::HoldingFinding::Kind;
    LedgerBatch batch;
    const portfolio::HoldingsPlan plan = portfolio::plan_holdings(listed, assets, ledger, source);
    for (const auto& f : plan.findings) {
        const QString held = pimp::amount_text(f.held), stated = pimp::amount_text(f.stated);
        switch (f.kind) {
            case Kind::AlreadyHeld:
                out.overlap << tr("%1: %2 held here, %3 in the list").arg(f.symbol, held, stated);
                break;
            case Kind::Fewer:
                out.notes
                    << tr("%1 was not changed: the list shows %2, this portfolio %3. Record the sale with its date "
                          "and price.")
                           .arg(f.symbol, stated, held);
                break;
            case Kind::Split:
                out.notes
                    << tr("%1 was not changed: the list shows %2 at the same total cost, this portfolio %3. That "
                          "looks like a split or a bonus issue with %4 new units for each old one: record it as a "
                          "split.")
                           .arg(f.symbol, stated, held, QString::number(f.stated / f.held, 'g', 6));
                break;
            case Kind::Unclear:
                out.notes
                    << tr("%1 was not changed: the list shows %2, this portfolio %3, and the average prices do not "
                          "tell what was paid for the difference. Record the trades themselves.")
                           .arg(f.symbol, stated, held);
                break;
        }
    }
    if (!out.overlap.isEmpty())
        return batch;
    out.unchanged = plan.unchanged;
    const QString today = QDate::currentDate().toString(Qt::ISODate);
    QSet<QString> added;
    for (const auto& b : plan.buys) {
        portfolio::Transaction t = b.row;
        t.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        t.portfolio_id = portfolio_id;
        if (t.transaction_date.isEmpty()) {
            t.transaction_date = today;
            batch.in_kind << t.id;
            if (t.notes.isEmpty())
                t.notes = tr("From a list of holdings: the purchase date is not known");
        }
        if (b.derived) {
            ++out.increased;
            out.notes
                << tr("%1: %2 more were recorded as bought at %3, worked out from the two average prices. Correct "
                      "the price and the date if you know the trade.")
                       .arg(t.symbol, pimp::amount_text(t.quantity), QString::number(t.price, 'g', 8));
        } else {
            added.insert(t.symbol);
        }
        batch.rows.append(t);
    }
    out.added = static_cast<int>(added.size());
    if (!batch.in_kind.isEmpty())
        out.notes << tr(
            "The list does not say when %n position(s) were bought. They are recorded as of today, so holding "
            "periods and returns count from today until you enter the real dates.",
            "", static_cast<int>(batch.in_kind.size()));
    portfolio::stamp_entry_order(batch.rows, portfolio::history_stamp(QDateTime::currentDateTimeUtc()));
    return batch;
}

portfolio::HoldingsImport PortfolioService::import_holdings(const QString& portfolio_id,
                                                            const QVector<portfolio::HoldingRow>& rows,
                                                            portfolio::HoldingsSource source) {
    portfolio::HoldingsImport out;
    auto& repo = PortfolioRepository::instance();
    const auto assets = repo.get_assets(portfolio_id);
    const auto ledger = repo.get_transactions(portfolio_id, /*limit=*/1000000);
    if (assets.is_err() || ledger.is_err()) {
        out.details = QString::fromStdString(assets.is_err() ? assets.error() : ledger.error());
        out.error = storage_failure_text(tr("The holdings could not be recorded."), out.details);
        return out;
    }
    QVector<portfolio::Transaction> listed;
    QHash<QString, AssetHint> hints;
    for (const auto& r : rows) {
        portfolio::Transaction t;
        t.symbol = r.symbol.trimmed().toUpper();
        if (t.symbol.isEmpty())
            continue;
        if (!std::isfinite(r.quantity) || r.quantity <= 0 || !std::isfinite(r.avg_price) || r.avg_price <= 0) {
            out.notes << tr("%1 was left out: the list has no quantity or no average price for it.").arg(t.symbol);
            continue;
        }
        const QDate d = QDate::fromString(r.date.trimmed().left(10), Qt::ISODate);
        t.transaction_type = portfolio::txn::kBuy;
        t.quantity = r.quantity;
        t.price = r.avg_price;
        t.transaction_date = d.isValid() && d <= QDate::currentDate() ? d.toString(Qt::ISODate) : QString();
        t.currency = r.currency.trimmed();
        listed.append(t);
        if (!r.broker_symbol.isEmpty())
            hints.insert(t.symbol, AssetHint{r.broker_symbol, r.exchange, {}});
    }
    LedgerBatch batch = holdings_batch(portfolio_id, listed, assets.value(), ledger.value(), source, out);
    if (!out.overlap.isEmpty())
        return out;
    batch.hints = hints;
    const auto stored = repo.atomically([&]() -> Result<void> {
        auto r = store_rows(portfolio_id, batch, ledger.value());
        // Positions that were as listed may still lack the broker's own ticker, which its quotes need.
        for (const auto& a : assets.value()) {
            const AssetHint hint = hints.value(a.symbol);
            if (r.is_ok() && a.broker_symbol.isEmpty() && !hint.broker_symbol.isEmpty())
                r = repo.set_asset_broker(portfolio_id, a.symbol, hint.broker_symbol, hint.exchange);
        }
        return r;
    });
    if (stored.is_err()) {
        out = {};
        out.details = QString::fromStdString(stored.error());
        out.error = storage_failure_text(tr("The holdings could not be recorded."), out.details);
        return out;
    }
    LOG_INFO("PortfolioSvc", QString("Holdings list into %1: %2 new, %3 increased, %4 unchanged, %5 note(s)")
                                 .arg(portfolio_id)
                                 .arg(out.added)
                                 .arg(out.increased)
                                 .arg(out.unchanged)
                                 .arg(out.notes.size()));
    if (!batch.rows.isEmpty()) {
        rows_stored(portfolio_id, batch);
        if (const QString note = cash_shortfall_note(portfolio_id); !note.isEmpty())
            out.notes << note;
        emit asset_added(portfolio_id);
        emit ledger_changed(portfolio_id);
    }
    return out;
}

void PortfolioService::import_json(const QString& file_path, portfolio::ImportMode mode, const QString& merge_target_id,
                                   portfolio::HoldingsSource source) {
    auto refuse = [this](const QString& name, const QStringList& errors, const QString& details = {}) {
        portfolio::ImportResult r;
        r.portfolio_name = name;
        r.errors = errors;
        r.details = details;
        emit import_complete(r);
    };
    QFile file(file_path);
    if (!file.open(QIODevice::ReadOnly))
        return refuse({}, {tr("Cannot open file: %1").arg(file_path)});
    QJsonParseError parse_err;
    const auto doc = QJsonDocument::fromJson(file.readAll(), &parse_err);
    file.close();
    if (doc.isNull())
        return refuse({}, {tr("Not valid JSON: %1 (at byte %2)").arg(parse_err.errorString()).arg(parse_err.offset)});
    if (!doc.isObject())
        return refuse({}, {tr("The file must contain a JSON object at the top level, not an array.")});
    const auto root = doc.object();

    // ── Shape detection ─────────────────────────────────────────────────────
    // Two shapes are accepted:
    //   export   : {"portfolio_name", "currency", "transactions": [{date,symbol,type,quantity,price,notes?}]}
    //   holdings : {"name", "currency", "holdings": [{symbol, quantity, avg_cost, date?, sector?}]}
    // Keys are interchangeable (portfolio_name|name; quantity|qty|shares;
    // price|avg_cost|avg_buy_price|cost). Each holding the portfolio does not have becomes a BUY.
    const bool merge = mode == portfolio::ImportMode::Merge;
    QStringList problems;
    const QString name = pimp::first_of(root, {"portfolio_name", "name"}).toString().trimmed();
    if (!merge && name.isEmpty())
        problems << tr("'portfolio_name' (or 'name') is missing or empty.");
    const QString owner = root.value("owner").toString();
    // A file that names no currency creates the portfolio in the user's display currency (what
    // the New Portfolio dialog preselects); a non-string value is refused below.
    const QJsonValue currency_json = root.value("currency");
    const QString currency =
        (currency_json.isUndefined() ? ui::formatting::display_currency() : currency_json.toString()).trimmed().toUpper();
    if (currency.size() != 3 || !std::all_of(currency.begin(), currency.end(), [](QChar c) { return c.isLetter(); }))
        problems << tr("'currency' must be a 3-letter ISO code (got %1).").arg(pimp::describe(root.value("currency")));

    const bool has_txns = root.value("transactions").isArray();
    const bool has_holdings = root.value("holdings").isArray();
    if (!has_txns && !has_holdings)
        problems << tr("No 'transactions' array and no 'holdings' array found.");
    const QJsonArray rows_json = has_txns ? root.value("transactions").toArray() : root.value("holdings").toArray();
    const QString arr_name = has_txns ? QStringLiteral("transactions") : QStringLiteral("holdings");
    if ((has_txns || has_holdings) && rows_json.isEmpty())
        problems << tr("'%1' is empty — nothing to import.").arg(arr_name);

    // Sector hints: holdings[] (also when transactions[] carries the trades) and per-row "sector".
    QHash<QString, QString> sector_hints;
    if (has_holdings) {
        for (const auto& v : root.value("holdings").toArray()) {
            const auto obj = v.toObject();
            const QString sym = obj.value("symbol").toString().trimmed().toUpper();
            const QString sec = obj.value("sector").toString().trimmed();
            if (!sym.isEmpty() && !sec.isEmpty())
                sector_hints.insert(sym, sec);
        }
    }

    // ── Row validation (nothing is written until the whole file passes) ─────
    const QDate today = QDate::currentDate();
    QVector<portfolio::Transaction> rows;
    QStringList in_kind; // the file's ids of rows that stand for a position taken over
    rows.reserve(rows_json.size());
    for (int i = 0; i < rows_json.size(); ++i) {
        const QJsonValue rv = rows_json.at(i);
        if (!rv.isObject()) {
            problems << tr("%1[%2]: not an object.").arg(arr_name).arg(i);
            continue;
        }
        const auto o = rv.toObject();
        portfolio::Transaction row;
        row.symbol = o.value("symbol").toString().trimmed().toUpper();
        const QString where = QStringLiteral("%1[%2]%3")
                                  .arg(arr_name)
                                  .arg(i)
                                  .arg(row.symbol.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(row.symbol));

        row.transaction_type = has_txns ? o.value("type").toString().trimmed().toUpper() : portfolio::txn::kBuy;
        const bool split_row = row.transaction_type == portfolio::txn::kSplit;
        if (!portfolio::txn::is_valid_type(row.transaction_type)) {
            problems << tr("%1: 'type' must be one of %2 (got %3).")
                            .arg(where, portfolio::txn::all_types().join(QStringLiteral(", ")),
                                 pimp::describe(o.value("type")));
            continue;
        }
        const bool cash_row = portfolio::txn::is_cash_only(row.transaction_type);
        if (row.symbol.isEmpty() && !cash_row)
            problems << tr("%1: 'symbol' is missing.").arg(where);

        // Cash rows carry an amount; SPLIT a factor (new units per old unit).
        const QJsonValue qv = cash_row    ? pimp::first_of(o, {"amount", "quantity", "total_value", "value"})
                              : split_row ? pimp::first_of(o, {"ratio", "factor", "split_ratio", "quantity"})
                                          : pimp::first_of(o, {"quantity", "qty", "shares", "units"});
        const auto qty = pimp::to_number(qv);
        if (!qty || *qty <= 0)
            problems << tr("%1: %2 must be a number > 0 (got %3).")
                            .arg(where,
                                 cash_row    ? QStringLiteral("amount")
                                 : split_row ? QStringLiteral("ratio")
                                             : QStringLiteral("quantity"),
                                 pimp::describe(qv));
        else
            row.quantity = *qty;

        if (cash_row) {
            row.price = 1.0;
        } else if (split_row) {
            row.price = 0.0;
        } else {
            const QJsonValue pv = has_txns ? pimp::first_of(o, {"price", "amount_per_share"})
                                           : pimp::first_of(o, {"avg_cost", "avg_buy_price", "average_cost", "cost",
                                                                "price"});
            const auto price = pimp::to_number(pv);
            if (!price || *price <= 0)
                problems << tr("%1: %2 must be a number > 0 (got %3).")
                                .arg(where, has_txns ? QStringLiteral("price") : QStringLiteral("avg_cost"),
                                     pimp::describe(pv));
            else
                row.price = *price;
        }
        for (const auto& [key, target] : {std::pair<const char*, double*>{"fees", &row.fees},
                                          std::pair<const char*, double*>{"taxes", &row.taxes},
                                          std::pair<const char*, double*>{"fx_rate", &row.fx_rate}}) {
            const QJsonValue v = o.value(QLatin1String(key));
            if (v.isUndefined() || v.isNull())
                continue;
            const auto n = pimp::to_number(v);
            if (!n || *n < 0)
                problems << tr("%1: '%2' must be a number ≥ 0 (got %3).").arg(where, QLatin1String(key), pimp::describe(v));
            else
                *target = *n;
        }
        row.currency = o.value("currency").toString().trimmed();
        if (!row.currency.isEmpty() &&
            (core::market::major_currency(row.currency).size() != 3 ||
             !std::all_of(row.currency.begin(), row.currency.end(), [](QChar c) { return c.isLetter(); })))
            problems << tr("%1: '%2' is not a currency code.").arg(where, row.currency.left(20));

        const QJsonValue dv = pimp::first_of(o, {"date", "purchase_date", "first_purchase_date", "trade_date"});
        if (dv.isUndefined() || dv.toString().trimmed().isEmpty()) {
            if (has_txns)
                problems << tr("%1: 'date' (YYYY-MM-DD) is missing.").arg(where);
            // A holding without a date stays without one: see holdings_batch().
        } else {
            const QDate d = QDate::fromString(dv.toString().trimmed().left(10), Qt::ISODate);
            if (!d.isValid())
                problems << tr("%1: date %2 is not YYYY-MM-DD.").arg(where, pimp::describe(dv));
            else if (d > today)
                problems << tr("%1: date %2 is in the future.").arg(where, d.toString(Qt::ISODate));
            else
                row.transaction_date = d.toString(Qt::ISODate);
        }
        row.notes = o.value("notes").toString();
        row.id = o.value("id").toString().trimmed();
        row.lot_id = o.value("lot_id").toString().trimmed();
        if (o.value("in_kind").toBool() && !row.id.isEmpty())
            in_kind << row.id;
        const QString sector = o.value("sector").toString().trimmed();
        if (!row.symbol.isEmpty() && !sector.isEmpty() && !sector_hints.contains(row.symbol))
            sector_hints.insert(row.symbol, sector);
        rows.append(row);
    }

    // ── The portfolio it goes into ──────────────────────────────────────────
    auto& repo = PortfolioRepository::instance();
    const QString target_id = merge ? merge_target_id : QUuid::createUuid().toString(QUuid::WithoutBraces);
    QString base = currency;
    QVector<portfolio::Transaction> ledger;
    QVector<portfolio::PortfolioAsset> assets;
    if (merge && target_id.isEmpty()) {
        problems << tr("No portfolio selected to merge into.");
    } else if (merge) {
        const auto port = repo.get_portfolio(target_id);
        const auto assets_r = repo.get_assets(target_id);
        const auto ledger_r = repo.get_transactions(target_id, /*limit=*/1000000);
        if (port.is_err() || assets_r.is_err() || ledger_r.is_err()) {
            const QString raw = QString::fromStdString(port.is_err()       ? port.error()
                                                       : assets_r.is_err() ? assets_r.error()
                                                                           : ledger_r.error());
            LOG_ERROR("PortfolioSvc", "Import: the portfolio could not be read: " + raw);
            return refuse(name, {storage_failure_text(tr("The portfolio to merge into could not be read."), raw)}, raw);
        }
        base = portfolio::base_currency_of(port.value());
        assets = assets_r.value();
        ledger = ledger_r.value();
    }

    // ── What the file adds to it ────────────────────────────────────────────
    LedgerBatch batch;
    int already_there = 0;
    QStringList notes;
    // The file's own base currency: what its cash rows are in, and what its FX rates convert into.
    const QString file_base = currency_json.isUndefined() ? base : currency;
    if (problems.isEmpty() && file_base != base) {
        bool rates = false;
        for (auto& r : rows) {
            if (r.currency.isEmpty() && portfolio::txn::is_cash_only(r.transaction_type))
                r.currency = file_base;
            rates = rates || r.fx_rate > 0;
            r.fx_rate = 0;
        }
        if (rates)
            notes
                << tr("The exchange rates in the file convert into %1, this portfolio is in %2: the daily rates of the "
                      "trade dates are used instead.")
                       .arg(file_base, base);
    }
    if (problems.isEmpty() && !has_txns) {
        portfolio::HoldingsImport holdings;
        batch = holdings_batch(target_id, rows, assets, ledger, source, holdings);
        if (!holdings.overlap.isEmpty()) {
            portfolio::ImportResult r;
            r.portfolio_id = target_id;
            r.portfolio_name = name;
            r.overlap = holdings.overlap;
            emit import_complete(r);
            return;
        }
        already_there = holdings.unchanged;
        notes << holdings.notes;
    } else if (problems.isEmpty()) {
        // Oldest first, rows of one day as they were entered: exports list the newest first, also
        // where all rows are of one day and the dates do not show it.
        const QDate first = portfolio::ledger_row_date(rows.first()), last = portfolio::ledger_row_date(rows.last());
        if (first > last || (first == last && root.contains("format_version")))
            std::reverse(rows.begin(), rows.end());
        std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
            return portfolio::ledger_row_date(a) < portfolio::ledger_row_date(b);
        });

        portfolio::ImportPlan plan = portfolio::plan_import(rows, ledger, target_id, base);
        const QString stamp = portfolio::history_stamp(QDateTime::currentDateTimeUtc());
        const auto uncovered = portfolio::order_for_ledger(plan.add, ledger, stamp);
        const auto held_now = portfolio::replay_ledger(ledger, {}).positions;
        QHash<QString, double> stored;
        for (const auto& a : assets)
            stored[a.symbol] += a.quantity;
        // Positions that are not in the ledger with all of their units: it cannot tell what was
        // held on a date, only today's quantity can.
        auto outside_ledger = [&](const QString& symbol) {
            const double in_ledger = held_now.value(symbol).quantity, held = stored.value(symbol);
            return std::abs(in_ledger - held) > 1e-6 * std::max({1e-3, in_ledger, held});
        };
        for (const auto& s : uncovered)
            if (!outside_ledger(s.symbol) || !pimp::covered_from(plan.add, s.symbol, stored.value(s.symbol)))
                problems << tr("SELL %1 %2 on %3 exceeds the %4 held at that date.")
                                .arg(pimp::amount_text(s.quantity), s.symbol, s.date.toString(Qt::ISODate),
                                     pimp::amount_text(s.held));
        for (const auto& t : std::as_const(plan.add)) {
            if (t.transaction_type != portfolio::txn::kSplit || outside_ledger(t.symbol))
                continue;
            const QDate d = portfolio::ledger_row_date(t);
            const double here = portfolio::quantity_held_before(ledger, t.symbol, d);
            if (here > 0)
                notes << tr("The split of %1 on %2 also applies to the %3 units this portfolio held then: they become "
                            "%4. "
                            "Delete it if they already were in new units.")
                             .arg(t.symbol, d.toString(Qt::ISODate), pimp::amount_text(here),
                                  pimp::amount_text(here * t.quantity));
            else if (!(portfolio::quantity_held_before(plan.add + ledger, t.symbol, d) > 0))
                problems << tr("SPLIT %1 on %2: nothing held at that date.").arg(t.symbol, d.toString(Qt::ISODate));
        }
        already_there = plan.already_there;
        if (plan.edited > 0)
            notes << tr("%n row(s) of the file read differently in the portfolio: the portfolio's version was kept.",
                        "", plan.edited);
        if (plan.lost_lots > 0)
            notes << tr("%n sale(s) name a purchase that is neither in the file nor in the portfolio: they are matched "
                        "first in, first out.",
                        "", plan.lost_lots);
        for (const QString& id : std::as_const(in_kind))
            if (const QString own = plan.ids.value(id); !own.isEmpty())
                batch.in_kind << own;
        batch.rows = plan.add;
    }
    for (auto it = sector_hints.constBegin(); it != sector_hints.constEnd(); ++it)
        batch.hints.insert(it.key(), AssetHint{{}, {}, it.value()});

    if (!problems.isEmpty()) {
        constexpr int kMaxShown = 15;
        QStringList shown = problems.mid(0, kMaxShown);
        if (problems.size() > kMaxShown)
            shown << tr("… and %1 more problem(s).").arg(problems.size() - kMaxShown);
        shown.prepend(tr("Nothing was imported — %n problem(s) found:", "", static_cast<int>(problems.size())));
        LOG_ERROR("PortfolioSvc",
                  QString("Import rejected: %1 problem(s), first: %2").arg(problems.size()).arg(problems.first()));
        return refuse(name, shown);
    }

    // ── Store it, all or nothing ────────────────────────────────────────────
    if (!merge || !batch.rows.isEmpty()) {
        const auto stored = repo.atomically([&]() -> Result<void> {
            if (!merge) {
                auto created = repo.create_portfolio(name, owner, currency, {}, {}, target_id);
                if (created.is_err())
                    return Result<void>::err(created.error());
            }
            return store_rows(target_id, batch, ledger);
        });
        if (stored.is_err()) {
            const QString raw = QString::fromStdString(stored.error());
            const QString action =
                merge ? tr("The file could not be imported.") : tr("Could not create the portfolio \"%1\".").arg(name);
            LOG_ERROR("PortfolioSvc", "Import failed: " + raw);
            return refuse(name, {storage_failure_text(action, raw)}, raw);
        }
        rows_stored(target_id, batch); // also has the NAV history rebuilt, so the realised figures have data
        if (const QString note = cash_shortfall_note(target_id); !note.isEmpty())
            notes << note;
        load_portfolios();
    }

    LOG_INFO("PortfolioSvc", QString("Imported %1 rows (%2) into %3, %4 already there, %5 note(s)")
                                 .arg(batch.rows.size())
                                 .arg(has_txns ? "transactions" : "holdings")
                                 .arg(target_id)
                                 .arg(already_there)
                                 .arg(notes.size()));
    portfolio::ImportResult r;
    r.portfolio_id = target_id;
    r.portfolio_name = name;
    r.transactions_replayed = static_cast<int>(batch.rows.size());
    r.already_there = already_there;
    r.notes = notes;
    emit import_complete(r);
    if (merge && !batch.rows.isEmpty())
        emit ledger_changed(target_id);
}

} // namespace fincept::services
