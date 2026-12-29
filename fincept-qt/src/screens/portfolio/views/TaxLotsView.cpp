// src/screens/portfolio/views/TaxLotsView.cpp
#include "screens/portfolio/views/TaxLotsView.h"

#include "core/i18n/MessageTexts.h"
#include "screens/portfolio/PortfolioFormat.h"
#include "screens/portfolio/TaxRulePickers.h"
#include "services/portfolio/PortfolioService.h"
#include "ui/charts/BarChart.h"
#include "ui/charts/ChartExport.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/tables/NumericTableWidgetItem.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/KpiStrip.h"
#include "ui/widgets/StatTile.h"
#include "ui/widgets/ThemeHelpers.h"

#include <QComboBox>
#include <QDate>
#include <QEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMap>
#include <QMessageBox>
#include <QPushButton>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>

#include <cmath>

namespace fincept::screens {

namespace {

QTableWidgetItem* tl_num(const QString& text, double v, const QColor& fg = {}) {
    auto* it = new ui::NumericTableWidgetItem(text, std::isfinite(v) ? v : -1e300);
    it->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    if (fg.isValid())
        it->setForeground(fg);
    return it;
}

QTableWidgetItem* tl_text(const QString& text, const QColor& fg = {}) {
    auto* it = new QTableWidgetItem(text);
    if (fg.isValid())
        it->setForeground(fg);
    return it;
}

QTableWidgetItem* tl_date(const QDate& d) {
    auto* it = new ui::NumericTableWidgetItem(pfmt::date(d, ui::formatting::DateStyle::Short),
                                              d.isValid() ? double(d.toJulianDay()) : -1e300);
    return it;
}

QTableWidget* tl_table(const QStringList& headers, QWidget* parent) {
    auto* t = new QTableWidget(0, headers.size(), parent);
    t->setHorizontalHeaderLabels(headers);
    t->verticalHeader()->setVisible(false);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setShowGrid(false);
    t->setSortingEnabled(true);
    t->setWordWrap(false);
    t->horizontalHeader()->setStretchLastSection(true);
    ui::metrics::follow_row_height(t, 24);
    return t;
}

QString tl_csv(double v, int dp = 4) {
    return ui::formatting::export_number(v, dp); // NaN -> ""
}

void tl_apply_qss(QWidget* w) {
    // Set only when the text changed (each set re-polishes the whole view).
    const QString css = QString("#tlBar { background:%1; border-bottom:1px solid %2; }"
                             "#tlBar QLabel { color:%3; font-size:%4px; }"
                             "QComboBox, QSpinBox { background:%5; color:%6; border:1px solid %2; padding:2px 6px; }"
                             "QPushButton { background:transparent; color:%7; border:1px solid %7; padding:3px 10px;"
                             "  font-size:%4px; font-weight:700; }"
                             "QPushButton:disabled { color:%10; border-color:%2; }"
                             "QTableWidget { background:%8; color:%6; border:none; font-size:%9px; }")
                         .arg(ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM(), ui::colors::TEXT_SECONDARY(),
                              ui::fonts::px(-3), ui::colors::BG_RAISED(), ui::colors::TEXT_PRIMARY(),
                              ui::colors::AMBER(), ui::colors::BG_BASE(), ui::fonts::px(-2))
                         .arg(ui::colors::TEXT_TERTIARY());
    if (w->styleSheet() != css)
        w->setStyleSheet(css);
}

} // namespace

TaxLotsView::TaxLotsView(QWidget* parent) : QWidget(parent) {
    build_ui();
    // Restyle and re-render once an appearance change has settled (never inside theme_changed).
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this, [this]() {
        tl_apply_qss(this);
        if (has_data_)
            render();
    });
    // A ledger edit changes lots and gains; so do exchange rates that arrive late.
    auto& svc = services::PortfolioService::instance();
    auto replay = [this]() {
        ledger_for_.clear();
        recompute();
    };
    connect(&svc, &services::PortfolioService::ledger_changed, this, [this, replay](const QString& pid) {
        if (has_data_ && pid == summary_.portfolio.id)
            replay();
    });
    connect(&svc, &services::PortfolioService::fx_history_loaded, this, [this, replay]() {
        if (has_data_)
            replay();
    });
    connect(&svc, &services::PortfolioService::portfolio_settings_changed, this, [this, replay](const QString& pid) {
        if (!has_data_ || pid != summary_.portfolio.id)
            return;
        load_choices();
        replay();
    });
    // Currency / number format changed: re-format the replayed lots already held.
    ui::formatting::on_format_changed(this, [this]() {
        if (has_data_)
            render();
    });
}

void TaxLotsView::build_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    notice_ = new pfmt::PortfolioNoticeBar(this);
    root->addWidget(notice_);

    auto* bar = new QWidget(this);
    bar->setObjectName("tlBar");
    auto* rows = new QVBoxLayout(bar);
    rows->setContentsMargins(10, 6, 10, 6);
    rows->setSpacing(6);
    auto* h = new QHBoxLayout;
    h->setSpacing(8);
    rows->addLayout(h);
    h->addWidget(new QLabel(tr("Relief method:"), bar));
    method_cb_ = new QComboBox(bar);
    method_cb_->setAccessibleName(tr("Relief method"));
    method_cb_->addItem(tr("FIFO"), static_cast<int>(portfolio::LotMethod::Fifo));
    method_cb_->addItem(tr("LIFO"), static_cast<int>(portfolio::LotMethod::Lifo));
    method_cb_->addItem(tr("HIFO"), static_cast<int>(portfolio::LotMethod::Hifo));
    method_cb_->addItem(tr("Average cost"), static_cast<int>(portfolio::LotMethod::AverageCost));
    method_cb_->addItem(tr("Specific lot"), static_cast<int>(portfolio::LotMethod::SpecificLot));
    method_cb_->setToolTip(tr("Replays the ledger with this method — a comparison, nothing is saved"));
    h->addWidget(method_cb_);
    h->addWidget(new QLabel(tr("Long-term after more than:"), bar));
    rule_ = new pfmt::HoldingRulePicker(bar);
    h->addWidget(rule_);
    apply_btn_ = new QPushButton(tr("USE FOR THIS PORTFOLIO"), bar);
    apply_btn_->setToolTip(tr("Save this method and this rule in the portfolio's settings"));
    h->addWidget(apply_btn_);
    h->addStretch(1);
    h = new QHBoxLayout;
    h->setSpacing(8);
    rows->addLayout(h);
    h->addWidget(new QLabel(tr("Tax year starts on:"), bar));
    year_start_ = new pfmt::TaxYearPicker(bar);
    h->addWidget(year_start_);
    h->addWidget(new QLabel(tr("Show:"), bar));
    year_cb_ = new QComboBox(bar);
    year_cb_->setAccessibleName(tr("Tax year"));
    h->addWidget(year_cb_);
    h->addStretch(1);
    export_btn_ = new QPushButton(tr("EXPORT CSV"), bar);
    export_btn_->setToolTip(tr("The sales of the selected tax year, or everything with all years selected"));
    h->addWidget(export_btn_);
    root->addWidget(bar);

    kpis_ = new ui::KpiStrip(this);
    kpis_->set_min_tile_width(ui::metrics::width(150));
    for (const auto& [key, label] : {std::pair{"realised", tr("REALISED")}, std::pair{"st", tr("SHORT-TERM")},
                                     std::pair{"lt", tr("LONG-TERM")}, std::pair{"unreal_st", tr("UNREALISED ST")},
                                     std::pair{"unreal_lt", tr("UNREALISED LT")}, std::pair{"lots", tr("OPEN LOTS")}}) {
        auto* t = kpis_->add_tile(QString::fromLatin1(key), label);
        t->set_compact(true);
    }
    auto* kpi_wrap = new QWidget(this);
    auto* kv = new QVBoxLayout(kpi_wrap);
    kv->setContentsMargins(10, 6, 10, 6);
    kv->addWidget(kpis_);
    root->addWidget(kpi_wrap);

    tabs_ = new QTabWidget(this);
    open_table_ = tl_table({tr("SYMBOL"), tr("OPENED"), tr("QTY"), tr("UNIT COST"), tr("CCY"), tr("COST"), tr("VALUE"),
                            tr("UNREALISED"), tr("DAYS"), tr("TERM"), tr("FX AT PURCHASE")},
                           this);
    open_table_->setAccessibleName(tr("Open lots"));
    tabs_->addTab(open_table_, tr("OPEN LOTS"));

    auto* realised_page = new QSplitter(Qt::Vertical, this);
    year_chart_ = new ui::BarChart(realised_page);
    year_chart_->set_mode(ui::BarChart::Mode::Stacked);
    year_chart_->set_show_legend(true);
    year_chart_->setMinimumHeight(ui::metrics::height(160));
    realised_page->addWidget(year_chart_);
    realised_table_ = tl_table({tr("SOLD"), tr("SYMBOL"), tr("OPENED"), tr("QTY"), tr("PROCEEDS"), tr("COST"),
                                tr("GAIN"), tr("GAIN (LOCAL)"), tr("CCY"), tr("DAYS"), tr("TERM")},
                               realised_page);
    realised_table_->setAccessibleName(tr("Realised gains"));
    realised_page->addWidget(realised_table_);
    realised_page->setStretchFactor(1, 2);
    tabs_->addTab(realised_page, tr("REALISED GAINS"));
    root->addWidget(tabs_, 1);

    connect(method_cb_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { recompute(); });
    rule_->changed = [this]() { recompute(); };
    year_start_->changed = [this]() {
        if (!has_data_)
            return;
        const QDate d = year_start_->start();
        services::PortfolioService::instance().set_tax_year_start(summary_.portfolio.id, d.month(), d.day());
        rules_ = services::PortfolioService::instance().tax_rules(summary_.portfolio.id);
        fill_years();
        render();
    };
    connect(year_cb_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int) { render_realised(); });
    connect(export_btn_, &QPushButton::clicked, this, &TaxLotsView::export_csv);
    connect(apply_btn_, &QPushButton::clicked, this, [this]() {
        const portfolio::Portfolio p = summary_.portfolio;
        const QString method = portfolio::lot_method_key(selected_method());
        const auto answer = QMessageBox::question(
            this, tr("Tax-lot Method"),
            tr("Use %1 and this rule for long-term gains for %2?\n\nRealised gains and lots are recomputed from the "
               "ledger; no transaction is changed.")
                .arg(method, p.name),
            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
        if (answer != QMessageBox::Yes)
            return;
        services::PortfolioService::instance().update_portfolio_settings(p.id, p.benchmark, p.risk_free_override,
                                                                         p.track_cash, method, rule_->rule());
    });

    tl_apply_qss(this);
}

portfolio::LotMethod TaxLotsView::selected_method() const {
    return static_cast<portfolio::LotMethod>(method_cb_->currentData().toInt());
}

std::optional<int> TaxLotsView::selected_year() const {
    const QVariant v = year_cb_->currentData();
    return v.isValid() ? std::optional<int>(v.toInt()) : std::nullopt;
}

void TaxLotsView::load_choices() {
    auto& svc = services::PortfolioService::instance();
    rules_ = svc.tax_rules(summary_.portfolio.id);
    const QSignalBlocker block(method_cb_);
    const int idx =
        method_cb_->findData(static_cast<int>(portfolio::lot_method_from_key(summary_.portfolio.lot_method)));
    method_cb_->setCurrentIndex(idx >= 0 ? idx : 0);
    rule_->set_rule(rules_.long_term);
    year_start_->set_start(rules_.start_month, rules_.start_day);
}

void TaxLotsView::set_data(const portfolio::PortfolioSummary& summary, const QString&) {
    const bool new_book = summary.portfolio.id != summary_.portfolio.id;
    const bool other_method = summary.portfolio.lot_method != summary_.portfolio.lot_method;
    summary_ = summary;
    has_data_ = true;
    if (new_book || other_method) {
        load_choices();
        ledger_for_.clear();
    }
    recompute();
}

void TaxLotsView::fill_years() {
    const QSignalBlocker block(year_cb_);
    const auto keep = selected_year();
    year_cb_->clear();
    year_cb_->addItem(tr("All years"));
    QMap<int, bool> years;
    for (const auto& r : ledger_.realized)
        if (r.close_date.isValid())
            years.insert(portfolio::tax_year_of(rules_, r.close_date), true);
    for (auto it = years.constEnd(); it != years.constBegin();) {
        --it;
        year_cb_->addItem(tr("Tax year %1").arg(portfolio::tax_year_label(rules_, it.key())), it.key());
    }
    const int k = keep ? year_cb_->findData(*keep) : 0;
    year_cb_->setCurrentIndex(k >= 0 ? k : 0);
}

void TaxLotsView::recompute() {
    if (!has_data_ || summary_.portfolio.id.isEmpty())
        return;
    const QString key = QStringLiteral("%1|%2|%3")
                            .arg(summary_.portfolio.id)
                            .arg(static_cast<int>(selected_method()))
                            .arg(portfolio::holding_rule_text(rule_->rule()));
    if (key != ledger_for_) {
        ledger_ = services::PortfolioService::instance().replay_ledger(summary_.portfolio.id, selected_method(),
                                                                       rule_->rule());
        ledger_for_ = key;
        fill_years();
    }
    const bool is_setting =
        portfolio::lot_method_key(selected_method()) ==
            portfolio::lot_method_key(portfolio::lot_method_from_key(summary_.portfolio.lot_method)) &&
        rule_->rule() == rules_.long_term && rules_.long_term_chosen;
    apply_btn_->setEnabled(!is_setting);
    render();
}

void TaxLotsView::render() {
    QStringList notes;
    notes << tr("An estimate from your ledger, not tax advice. It does not know exemptions, rates, wash-sale or "
                "share-pooling rules, nor how a loss may be used.");
    if (!rules_.year_chosen || !rules_.long_term_chosen) {
        QStringList assumed;
        if (!rules_.year_chosen)
            assumed << (rules_.start_month == 1 && rules_.start_day == 1
                            ? tr("a tax year that starts on 1 January")
                            : tr("a tax year that starts on %1")
                                  .arg(QLocale().toString(QDate(2027, rules_.start_month, rules_.start_day),
                                                          QStringLiteral("d MMMM"))));
        if (!rules_.long_term_chosen) {
            if (rules_.long_term.unit == portfolio::HoldingRule::Unit::None)
                assumed << tr("no difference between short and long holdings");
            else
                assumed << (rules_.long_term.count == 12
                                ? tr("long-term after more than 12 months")
                                : tr("long-term after more than %1 months").arg(rules_.long_term.count));
        }
        notes << tr("Assumed so far: %1. Pick what applies to you above; it is kept for this portfolio.")
                     .arg(assumed.join(QStringLiteral(", ")));
    }
    if (!ledger_.realized_base_complete)
        notes << tr("Some sales have no FX rate for the purchase or sale date: their base-currency gain is unknown "
                    "and left out of the totals.");
    for (const QString& w : ledger_.warnings.mid(0, 4))
        notes << i18n::message_text(w);
    if (ledger_.warnings.size() > 4)
        notes << tr("… and %1 more ledger notes").arg(ledger_.warnings.size() - 4);
    const bool gaps = !ledger_.realized_base_complete || !ledger_.warnings.isEmpty();
    notice_->set_notice(gaps ? pfmt::PortfolioNoticeBar::Kind::Warning : pfmt::PortfolioNoticeBar::Kind::Info,
                        notes.join(QLatin1Char('\n')));
    render_open_lots();
    render_realised();
}

QTableWidgetItem* TaxLotsView::term_item(bool long_term, bool known) const {
    if (known && rule_->rule().unit != portfolio::HoldingRule::Unit::None)
        return tl_text(long_term ? tr("LONG") : tr("SHORT"),
                       QColor(long_term ? ui::colors::INFO() : ui::colors::TEXT_SECONDARY()));
    auto* it = tl_text(pfmt::dash(), QColor(ui::colors::TEXT_SECONDARY()));
    it->setToolTip(tr("The rule in use knows no long-term gains."));
    return if_dated(known, it);
}

QTableWidgetItem* TaxLotsView::if_dated(bool known, QTableWidgetItem* item) {
    if (known)
        return item;
    delete item;
    auto* it = tl_num(pfmt::dash(), portfolio::kAbsent, QColor(ui::colors::TEXT_SECONDARY()));
    it->setToolTip(
        tr("The purchase date is not known: this position came from a list of holdings. Edit the purchase in "
           "the transaction list to give it its real date."));
    return it;
}

void TaxLotsView::render_open_lots() {
    const QString base = pfmt::base_ccy(summary_);
    QHash<QString, const portfolio::HoldingWithQuote*> by_sym;
    for (const auto& h : summary_.holdings)
        by_sym.insert(h.symbol, &h);

    open_table_->setSortingEnabled(false);
    open_table_->setRowCount(0);
    const portfolio::HoldingRule rule = rule_->rule();
    double unreal_st = 0, unreal_lt = 0;
    bool unreal_partial = false;
    int lots = 0;
    for (auto it = ledger_.positions.constBegin(); it != ledger_.positions.constEnd(); ++it) {
        const auto& pos = it.value();
        const auto* h = by_sym.value(pos.symbol, nullptr);
        const double unit_value = h && h->valued() && h->quantity > 0 ? h->market_value / h->quantity : portfolio::kAbsent;
        for (const auto& lot : pos.lots) {
            if (!(lot.quantity > 0))
                continue;
            ++lots;
            const int r = open_table_->rowCount();
            open_table_->insertRow(r);
            const double value = std::isfinite(unit_value) ? lot.quantity * unit_value : portfolio::kAbsent;
            const double unreal = std::isfinite(value) && std::isfinite(lot.cost_base) ? value - lot.cost_base
                                                                                       : portfolio::kAbsent;
            if (std::isfinite(unreal) && lot.term_known)
                (lot.long_term ? unreal_lt : unreal_st) += unreal;
            else
                unreal_partial = true;
            open_table_->setItem(r, 0, tl_text(lot.symbol, QColor(ui::colors::CYAN())));
            open_table_->setItem(r, 1, if_dated(lot.term_known, tl_date(lot.open_date)));
            open_table_->setItem(r, 2, tl_num(pfmt::qty(lot.quantity), lot.quantity));
            // Cost per unit is a price: in the holding's quote unit (pence stay pence), at price precision.
            const QString qccy = h && !h->price_currency.isEmpty() &&
                                         ui::formatting::major_currency(h->price_currency) == lot.currency
                                     ? h->price_currency
                                     : lot.currency;
            const double unit_cost = lot.unit_cost_local() * ui::formatting::minor_unit_divisor(qccy);
            open_table_->setItem(r, 3, tl_num(pfmt::price_sym(unit_cost, qccy, lot.symbol), lot.unit_cost_local()));
            open_table_->setItem(r, 4, tl_text(lot.currency, QColor(ui::colors::TEXT_SECONDARY())));
            open_table_->setItem(r, 5, tl_num(pfmt::money(lot.cost_base, base), lot.cost_base));
            open_table_->setItem(r, 6, tl_num(pfmt::money(value, base), value));
            open_table_->setItem(r, 7, tl_num(pfmt::smoney(unreal, base), unreal, pfmt::dir_color(unreal)));
            open_table_->setItem(r, 8,
                                 if_dated(lot.term_known, tl_num(QString::number(lot.holding_days), lot.holding_days)));
            auto* term = term_item(lot.long_term, lot.term_known);
            if (const QDate first = portfolio::first_long_term_day(rule, lot.open_date);
                lot.term_known && !lot.long_term && first.isValid())
                term->setToolTip(tr("Long-term from %1 on.").arg(pfmt::date(first)));
            open_table_->setItem(r, 9, term);
            QString fx_text = pfmt::dash();
            if (std::isfinite(lot.fx_rate)) {
                ui::formatting::InstrumentFmt f;
                f.fx = true;
                fx_text = ui::formatting::price(lot.fx_rate, f);
            }
            open_table_->setItem(r, 10, tl_num(fx_text, lot.fx_rate));
        }
    }
    open_table_->setSortingEnabled(true);
    open_table_->resizeColumnsToContents();

    auto* t_lots = kpis_->tile("lots");
    t_lots->set_value(QString::number(lots));
    t_lots->set_sub_label(tr("%1 relief").arg(portfolio::lot_method_key(selected_method())));
    auto set_money = [&](const char* key, double v, bool partial) {
        auto* t = kpis_->tile(QString::fromLatin1(key));
        t->set_value(pfmt::smoney(v, base));
        t->set_tone(v > 0 ? ui::StatTile::Tone::Positive : v < 0 ? ui::StatTile::Tone::Negative : ui::StatTile::Tone::Neutral);
        t->set_sub_label(partial ? tr("partial — some values or dates unknown") : QString());
    };
    if (rule.unit == portfolio::HoldingRule::Unit::None) {
        no_term_split({"unreal_st", "unreal_lt"});
        return;
    }
    set_money("unreal_st", unreal_st, unreal_partial);
    set_money("unreal_lt", unreal_lt, unreal_partial);
}

void TaxLotsView::no_term_split(const QStringList& tiles) {
    for (const QString& key : tiles) {
        auto* t = kpis_->tile(key);
        t->set_value(pfmt::dash());
        t->set_tone(ui::StatTile::Tone::Neutral);
        t->set_sub_label(tr("no such rule"));
    }
}

void TaxLotsView::render_realised() {
    const QString base = pfmt::base_ccy(summary_);
    const auto year = selected_year();
    const bool split = rule_->rule().unit != portfolio::HoldingRule::Unit::None;
    realised_table_->setSortingEnabled(false);
    realised_table_->setRowCount(0);
    double total = 0, st = 0, lt = 0, undated = 0;
    struct YearGain {
        double st = 0, lt = 0, undated = 0;
    };
    QMap<int, YearGain> by_year;
    bool any_undated = false;
    for (const auto& r : ledger_.realized) {
        const int tax_year = portfolio::tax_year_of(rules_, r.close_date);
        if (std::isfinite(r.gain_base)) {
            auto& y = by_year[tax_year];
            (!r.term_known ? y.undated : r.long_term ? y.lt : y.st) += r.gain_base;
            any_undated = any_undated || !r.term_known;
        }
        if (year && tax_year != *year)
            continue;
        if (std::isfinite(r.gain_base)) {
            total += r.gain_base;
            (!r.term_known ? undated : r.long_term ? lt : st) += r.gain_base;
        }
        const int row = realised_table_->rowCount();
        realised_table_->insertRow(row);
        realised_table_->setItem(row, 0, tl_date(r.close_date));
        realised_table_->setItem(row, 1, tl_text(r.symbol, QColor(ui::colors::CYAN())));
        realised_table_->setItem(row, 2, if_dated(r.term_known, tl_date(r.open_date)));
        realised_table_->setItem(row, 3, tl_num(pfmt::qty(r.quantity), r.quantity));
        realised_table_->setItem(row, 4, tl_num(pfmt::money(r.proceeds_base, base), r.proceeds_base));
        realised_table_->setItem(row, 5, tl_num(pfmt::money(r.cost_base, base), r.cost_base));
        realised_table_->setItem(row, 6, tl_num(pfmt::smoney(r.gain_base, base), r.gain_base, pfmt::dir_color(r.gain_base)));
        realised_table_->setItem(row, 7, tl_num(pfmt::smoney(r.gain_local, r.currency), r.gain_local,
                                                pfmt::dir_color(r.gain_local)));
        realised_table_->setItem(row, 8, tl_text(r.currency, QColor(ui::colors::TEXT_SECONDARY())));
        realised_table_->setItem(row, 9,
                                 if_dated(r.term_known, tl_num(QString::number(r.holding_days), r.holding_days)));
        realised_table_->setItem(row, 10, term_item(r.long_term, r.term_known));
    }
    realised_table_->setSortingEnabled(true);
    realised_table_->sortByColumn(0, Qt::DescendingOrder);
    realised_table_->resizeColumnsToContents();

    // Realised by tax year, short vs long term (all years, whatever the filter).
    QStringList cats;
    QVector<double> sv, lv, uv;
    for (auto it = by_year.constBegin(); it != by_year.constEnd(); ++it) {
        cats << portfolio::tax_year_label(rules_, it.key());
        sv << (split ? it->st : it->st + it->lt + it->undated);
        lv << it->lt;
        uv << it->undated;
    }
    year_chart_->set_categories(cats);
    QVector<ui::BarSeries> series{
        ui::BarSeries{split ? tr("Short-term") : tr("Realised"), sv, ui::colors::chart_color(0)}};
    if (split) {
        series.append(ui::BarSeries{tr("Long-term"), lv, ui::colors::chart_color(1)});
        if (any_undated)
            series.append(ui::BarSeries{tr("Purchase date unknown"), uv, ui::colors::chart_color(2)});
    }
    year_chart_->set_series(series);
    year_chart_->set_value_formatter([base](double v) { return pfmt::money_c(v, base); });
    year_chart_->set_state(cats.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                           tr("No sales recorded yet."));

    const QString span = year ? tr("tax year %1").arg(portfolio::tax_year_label(rules_, *year)) : tr("all years");
    auto set_money = [&](const char* key, double v) {
        auto* t = kpis_->tile(QString::fromLatin1(key));
        t->set_value(pfmt::smoney(v, base));
        t->set_tone(v > 0 ? ui::StatTile::Tone::Positive : v < 0 ? ui::StatTile::Tone::Negative : ui::StatTile::Tone::Neutral);
        t->set_sub_label(span);
    };
    set_money("realised", total);
    if (!split) {
        no_term_split({"st", "lt"});
        return;
    }
    set_money("st", st);
    set_money("lt", lt);
    if (undated != 0)
        kpis_->tile("realised")
            ->set_sub_label(tr("%1, %2 without a purchase date").arg(span, pfmt::smoney(undated, base)));
}

void TaxLotsView::export_csv() {
    const QString base = pfmt::base_ccy(summary_);
    QStringList headers = {"record",       "symbol",       "open_date",        "close_date",
                           "quantity",     "currency",     "cost_local",       "proceeds_local",
                           "gain_local",   "cost_" + base, "proceeds_" + base, "gain_" + base,
                           "holding_days", "term",         "method",           "tax_year"};
    const QString method = portfolio::lot_method_key(selected_method());
    const auto year = selected_year();
    // Without a purchase date the days held are not known either.
    auto days = [](int held, bool known) { return known ? QString::number(held) : QString(); };
    auto term = [none = rule_->rule().unit == portfolio::HoldingRule::Unit::None](bool long_term, bool known) {
        return none        ? QString()
               : !known    ? QStringLiteral("unknown")
               : long_term ? QStringLiteral("long")
                           : QStringLiteral("short");
    };
    QVector<QStringList> rows;
    if (!year)
        for (auto it = ledger_.positions.constBegin(); it != ledger_.positions.constEnd(); ++it)
            for (const auto& lot : it->lots)
                if (lot.quantity > 0)
                    rows.append({"open_lot", lot.symbol,
                                 lot.term_known ? lot.open_date.toString(Qt::ISODate) : QString(), QString(),
                                 tl_csv(lot.quantity, 8), lot.currency, tl_csv(lot.cost_local), QString(), QString(),
                                 tl_csv(lot.cost_base), QString(), QString(), days(lot.holding_days, lot.term_known),
                                 term(lot.long_term, lot.term_known), method, QString()});
    for (const auto& r : ledger_.realized) {
        const int tax_year = portfolio::tax_year_of(rules_, r.close_date);
        if (year && tax_year != *year)
            continue;
        rows.append({"realised", r.symbol, r.term_known ? r.open_date.toString(Qt::ISODate) : QString(),
                     r.close_date.toString(Qt::ISODate), tl_csv(r.quantity, 8), r.currency, tl_csv(r.cost_local),
                     tl_csv(r.proceeds_local), tl_csv(r.gain_local), tl_csv(r.cost_base), tl_csv(r.proceeds_base),
                     tl_csv(r.gain_base), days(r.holding_days, r.term_known), term(r.long_term, r.term_known), method,
                     portfolio::tax_year_label(rules_, tax_year)});
    }
    if (rows.isEmpty()) {
        QMessageBox::information(this, tr("Export"), tr("No lots or realised gains to export."));
        return;
    }
    const QString span = year ? portfolio::tax_year_label(rules_, *year).replace(QLatin1Char('/'), QLatin1Char('-'))
                              : QStringLiteral("all");
    ui::ChartExport::save_csv(
        headers, rows,
        QStringLiteral("tax_lots_%1_%2_%3").arg(method, span, QDate::currentDate().toString(Qt::ISODate)), this);
}

void TaxLotsView::changeEvent(QEvent* event) {
    if (event->type() == QEvent::LanguageChange && has_data_)
        render();
    QWidget::changeEvent(event);
}

} // namespace fincept::screens
