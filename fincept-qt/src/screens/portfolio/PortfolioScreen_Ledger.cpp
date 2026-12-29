// src/screens/portfolio/PortfolioScreen_Ledger.cpp
//
// Ledger input flows of the portfolio screen (BUY / SELL with costs, dividends on
// the ex-date entitlement, cash movements, splits, portfolio settings, file imports),
// the metric requests (whole history + the ribbon's period) and the market-info refresh
// that feeds the blotter's descriptive columns.
//
// Part of the partial-class split of PortfolioScreen.cpp.

#include "core/market/InstrumentCurrency.h"
#include "screens/portfolio/PortfolioBlotter.h"
#include "screens/portfolio/PortfolioDetailWrapper.h"
#include "screens/portfolio/PortfolioDialogs.h"
#include "screens/portfolio/PortfolioFormat.h"
#include "screens/portfolio/PortfolioLedgerDialogs.h"
#include "screens/portfolio/PortfolioScreen.h"
#include "screens/portfolio/PortfolioSectorPanel.h"
#include "screens/portfolio/PortfolioStatsRibbon.h"
#include "screens/portfolio/PortfolioTxnPanel.h"
#include "services/portfolio/PortfolioService.h"

#include <QMessageBox>
#include <QPushButton>

#include <optional>

namespace fincept::screens {

namespace {

QHash<QString, QString> pfs_quote_ccy(const portfolio::PortfolioSummary& s) {
    QHash<QString, QString> out;
    for (const auto& h : s.holdings)
        out.insert(h.symbol, h.price_currency.isEmpty() ? core::market::currency_for_symbol(h.symbol, h.exchange)
                                                        : h.price_currency);
    return out;
}

} // namespace

void PortfolioScreen::request_metrics() {
    if (!summary_loaded_)
        return;
    auto& svc = services::PortfolioService::instance();
    svc.compute_metrics(current_summary_, portfolio::PerfWindow::All);
    if (stats_ribbon_ && stats_ribbon_->window() != portfolio::PerfWindow::All)
        svc.compute_metrics(current_summary_, stats_ribbon_->window());
}

void PortfolioScreen::reload_transactions() {
    if (!txn_panel_ || selected_id_.isEmpty())
        return;
    txn_panel_->set_base_currency(pfmt::base_ccy(current_summary_));
    txn_panel_->set_transactions(services::PortfolioService::instance().ledger(selected_id_));
}

void PortfolioScreen::refresh_allocation() {
    if (!summary_loaded_ || !blotter_)
        return;
    auto& svc = services::PortfolioService::instance();
    const auto report = svc.allocation(current_summary_);
    blotter_->set_allocation(report);
    if (sector_panel_)
        sector_panel_->set_allocation(report);
    QHash<QString, services::InfoData> info;
    for (const auto& h : current_summary_.holdings)
        if (const auto i = svc.cached_info(h.symbol))
            info.insert(h.symbol, *i);
    blotter_->set_market_info(info);
    if (detail_wrapper_)
        detail_wrapper_->update_info(info);
}

void PortfolioScreen::open_buy_dialog(const QString& preset_symbol) {
    if (selected_id_.isEmpty())
        return;
    const QString base = pfmt::base_ccy(current_summary_);
    AddAssetDialog dlg(this);
    dlg.set_base_currency(base);
    if (const auto* h = find_holding(preset_symbol))
        dlg.preset(h->symbol, h->current_price);
    else if (!preset_symbol.isEmpty())
        dlg.preset(preset_symbol);
    if (dlg.exec() != QDialog::Accepted)
        return;
    portfolio::Transaction t;
    t.portfolio_id = selected_id_;
    t.symbol = dlg.symbol();
    t.transaction_type = portfolio::txn::kBuy;
    t.quantity = dlg.quantity();
    t.price = dlg.price();
    t.total_value = t.quantity * t.price;
    t.transaction_date = dlg.date();
    if (auto* c = dlg.costs()) {
        t.fees = c->fees();
        t.taxes = c->taxes();
        t.currency = c->currency();
        t.fx_rate = c->fx_rate();
    }
    services::PortfolioService::instance().record_transaction(t);
}

void PortfolioScreen::open_sell_dialog(const QString& symbol) {
    const auto* h = find_holding(symbol);
    if (!h)
        return;
    // Copy before exec(): a refresh during the modal loop replaces current_summary_.
    const QString sym = h->symbol;
    const double held = h->quantity;
    const double last = h->current_price;
    const QString qccy = h->price_currency;
    const QString base = pfmt::base_ccy(current_summary_);
    SellAssetDialog dlg(sym, held, this);
    dlg.set_currency_context(base, qccy);
    dlg.preset_price(last);
    if (dlg.exec() != QDialog::Accepted)
        return;
    portfolio::Transaction t;
    t.portfolio_id = selected_id_;
    t.symbol = sym;
    t.transaction_type = portfolio::txn::kSell;
    t.quantity = dlg.quantity();
    t.price = dlg.price();
    t.total_value = t.quantity * t.price;
    t.transaction_date = dlg.date();
    if (auto* c = dlg.costs()) {
        t.fees = c->fees();
        t.taxes = c->taxes();
        t.currency = c->currency();
        t.fx_rate = c->fx_rate();
    }
    services::PortfolioService::instance().record_transaction(t);
}

void PortfolioScreen::open_dividend_dialog() {
    if (selected_id_.isEmpty() || current_summary_.holdings.isEmpty())
        return;
    QStringList syms;
    QHash<QString, double> held_now;
    for (const auto& h : current_summary_.holdings) {
        syms.append(h.symbol);
        held_now.insert(h.symbol, h.quantity);
    }
    AddDividendDialog dlg(syms, this);
    if (!selected_symbol_.isEmpty() && syms.contains(selected_symbol_))
        dlg.set_symbol(selected_symbol_);
    dlg.set_context(pfmt::base_ccy(current_summary_), services::PortfolioService::instance().ledger(selected_id_),
                    held_now, pfs_quote_ccy(current_summary_));
    if (dlg.exec() != QDialog::Accepted)
        return;
    portfolio::Transaction t;
    t.portfolio_id = selected_id_;
    t.symbol = dlg.symbol();
    t.transaction_type = portfolio::txn::kDividend;
    t.quantity = dlg.quantity();
    t.price = dlg.amount_per_share();
    t.total_value = t.quantity * t.price;
    t.transaction_date = dlg.date();
    t.notes = dlg.notes();
    if (auto* c = dlg.costs()) {
        t.fees = c->fees();
        t.taxes = c->taxes();
        t.currency = c->currency();
        t.fx_rate = c->fx_rate();
    }
    services::PortfolioService::instance().record_transaction(t);
}

void PortfolioScreen::open_cash_dialog() {
    if (selected_id_.isEmpty())
        return;
    QStringList syms;
    for (const auto& h : current_summary_.holdings)
        syms.append(h.symbol);
    CashMovementDialog dlg(pfmt::base_ccy(current_summary_), current_summary_.portfolio.track_cash, syms, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    portfolio::Transaction t = dlg.transaction();
    t.portfolio_id = selected_id_;
    services::PortfolioService::instance().record_transaction(t);
}

void PortfolioScreen::open_split_dialog() {
    if (selected_id_.isEmpty() || current_summary_.holdings.isEmpty())
        return;
    SplitDialog dlg(current_summary_.holdings, selected_symbol_, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const QString sym = dlg.symbol();
    const double f = dlg.factor();
    // A split rewrites the position's quantity and every later lot: confirm it.
    const auto answer = QMessageBox::question(
        this, tr("Record Split"),
        tr("Record a split of %1 with factor %2 effective %3?\n\nThe position and its tax lots are re-derived from the "
           "ledger; the cost basis is unchanged. You can delete the SPLIT row later to undo it.")
            .arg(sym, pfmt::qty(f), pfmt::date(dlg.date())),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes)
        return;
    services::PortfolioService::instance().record_split(selected_id_, sym, f, dlg.date(), dlg.notes());
}

void PortfolioScreen::update_split_notice() {
    if (!split_notice_)
        return;
    const auto found = selected_id_.isEmpty() || !summary_loaded_
                           ? QVector<portfolio::SplitFinding>{}
                           : services::PortfolioService::instance().split_findings(selected_id_);
    if (found.isEmpty()) {
        split_notice_->clear();
        return;
    }
    auto ratio = [](double f) {
        return f >= 1 ? tr("%1-for-1").arg(pfmt::qty(f)) : tr("1-for-%1").arg(pfmt::qty(1.0 / f));
    };
    const auto& s = found.first();
    const bool missing = s.kind == QLatin1String("missing");
    QString text;
    if (missing)
        text = tr("%1 split %2 on %3, and your ledger does not have it: the units shown are those from before the "
                  "split, so their value is wrong. No history is stored until you record it or confirm the units.")
                   .arg(s.symbol, ratio(s.factor), pfmt::date(s.date));
    else if (s.kind == QLatin1String("factor"))
        text = tr("%1: your ledger has a %2 split, the market data a %3 one on %4. Check its row in the transaction "
                  "list.")
                   .arg(s.symbol, ratio(s.recorded), ratio(s.factor), pfmt::date(s.date));
    else
        text =
            tr("%1 split %2 on %3. Judging by their prices, some of your earlier purchases are in old units and some "
               "in new ones. Check them in the transaction list.")
                .arg(s.symbol, ratio(s.factor), pfmt::date(s.date));
    if (found.size() > 1)
        text += QLatin1Char(' ') + tr("(%n more after this one)", "", static_cast<int>(found.size() - 1));
    record_split_btn_->setVisible(missing);
    split_notice_->set_notice(pfmt::PortfolioNoticeBar::Kind::Warning, text);
}

void PortfolioScreen::run_import(const QString& file_path, portfolio::ImportMode mode, const QString& target_id,
                                 portfolio::HoldingsSource source) {
    // import_json() answers before it returns. Listening for this call only: another window's
    // import is not this one's to report.
    auto& svc = services::PortfolioService::instance();
    std::optional<portfolio::ImportResult> answer;
    const auto listening = connect(&svc, &services::PortfolioService::import_complete, this,
                                   [&answer](const portfolio::ImportResult& r) { answer = r; });
    svc.import_json(file_path, mode, target_id, source);
    disconnect(listening);
    if (!answer)
        return;
    const portfolio::ImportResult& result = *answer;
    constexpr qsizetype kShown = 12;
    auto lines = [](const QStringList& all) {
        QStringList shown = all.mid(0, kShown);
        if (all.size() > kShown)
            shown << tr("… and %1 more").arg(all.size() - kShown);
        return shown.join(QLatin1Char('\n'));
    };

    if (!result.overlap.isEmpty()) {
        QMessageBox box(
            QMessageBox::Question, tr("Import Holdings"),
            tr("The portfolio holds some of the listed positions already, with other figures:\n\n%1\n\nIs the "
               "file a newer list of the same account, or does it show another account?")
                .arg(lines(result.overlap)),
            QMessageBox::NoButton, this);
        box.setInformativeText(tr("Same account: only the differences are recorded. Another account: its holdings are "
                                  "added to what is there. Nothing has been imported yet."));
        const auto* same = box.addButton(tr("Same account"), QMessageBox::AcceptRole);
        const auto* other = box.addButton(tr("Another account"), QMessageBox::AcceptRole);
        box.addButton(QMessageBox::Cancel);
        box.exec();
        if (box.clickedButton() == same)
            run_import(file_path, mode, target_id, portfolio::HoldingsSource::SameAccount);
        else if (box.clickedButton() == other)
            run_import(file_path, mode, target_id, portfolio::HoldingsSource::OtherAccount);
        return;
    }
    if (result.portfolio_id.isEmpty() && !result.details.isEmpty()) {
        // The database refused the import: the file format is not the problem.
        show_failure(tr("Portfolio Import Failed"), result.errors.join("\n"), result.details);
        return;
    }
    if (result.portfolio_id.isEmpty()) {
        QString detail = result.errors.isEmpty() ? tr("Import failed with no details.") : result.errors.join("\n");
        QMessageBox::warning(
            this, tr("Portfolio Import Failed"),
            tr("Could not import the portfolio.\n\n") + detail +
                tr("\n\nAccepted formats (either one):\n"
                   "1) Terminal export — a ledger of trades:\n"
                   "{ \"portfolio_name\": \"My Portfolio\", \"currency\": \"USD\",\n"
                   "  \"transactions\": [ {\"date\": \"YYYY-MM-DD\", \"symbol\": \"AAPL\",\n"
                   "     \"type\": \"BUY\" | \"SELL\" | \"DIVIDEND\", \"quantity\": 10, \"price\": 150.0} ] }\n\n"
                   "2) Holdings snapshot — each holding becomes a BUY:\n"
                   "{ \"name\": \"My Portfolio\", \"currency\": \"USD\",\n"
                   "  \"holdings\": [ {\"symbol\": \"AAPL\", \"quantity\": 10, \"avg_cost\": 150.0,\n"
                   "     \"date\": \"YYYY-MM-DD\" (optional), \"sector\": \"Technology\" (optional)} ] }"));
        return;
    }
    on_portfolio_selected(result.portfolio_id);
    if (mode == portfolio::ImportMode::New && result.notes.isEmpty() && result.already_there == 0)
        return; // the new portfolio on screen says it all
    QString text = result.transactions_replayed > 0
                       ? tr("%n transaction(s) were added.", "", result.transactions_replayed)
                       : tr("Nothing was added.");
    if (result.already_there > 0)
        text += QLatin1Char('\n') +
                tr("%n entry(ies) of the file were in the portfolio already.", "", result.already_there);
    if (!result.notes.isEmpty())
        text += QStringLiteral("\n\n") + result.notes.mid(0, kShown).join(QStringLiteral("\n\n"));
    if (result.notes.size() > kShown)
        text += QStringLiteral("\n\n") + tr("… and %1 more").arg(result.notes.size() - kShown);
    QMessageBox::information(this, tr("Portfolio Import"), text);
}

void PortfolioScreen::open_settings_dialog() {
    if (selected_id_.isEmpty())
        return;
    portfolio::Portfolio p = current_summary_.portfolio;
    for (const auto& x : portfolios_)
        if (x.id == selected_id_)
            p = x;
    PortfolioSettingsDialog dlg(p, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    auto& svc = services::PortfolioService::instance();
    const QString id = selected_id_;
    if (const auto basis = dlg.cost_fx_change())
        svc.set_cost_fx_basis(id, *basis);
    if (svc.update_portfolio_settings(id, dlg.benchmark(), dlg.risk_free_override(), dlg.track_cash(), dlg.lot_method(),
                                      dlg.long_term()) &&
        dlg.add_missing_deposits())
        svc.record_missing_deposits(id);
}

} // namespace fincept::screens
