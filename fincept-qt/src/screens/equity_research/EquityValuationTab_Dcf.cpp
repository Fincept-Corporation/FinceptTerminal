// src/screens/equity_research/EquityValuationTab_Dcf.cpp
//
// The model run and its renderings: results with the EV → equity bridge, bear / base /
// bull scenarios, the projection table and chart, the sensitivity grid, and multiples
// against the company's own history and its peers.
#include "screens/equity_research/EquityFairValuePanel.h"
#include "screens/equity_research/EquityResearchFormat.h"
#include "screens/equity_research/EquityResearchUi.h"
#include "screens/equity_research/EquitySavedValuations.h"
#include "screens/equity_research/EquityStatementModel.h"
#include "screens/equity_research/EquityValuationTab.h"
#include "services/equity/EquityResearchService.h"
#include "services/equity/EquityTechnicalMath.h"
#include "services/equity/MultipleHistory.h"
#include "services/equity/PerShareBasis.h"
#include "ui/charts/BarChart.h"
#include "ui/charts/TimeSeriesChart.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QHeaderView>
#include <QPushButton>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QStyle>
#include <QTableWidget>
#include <QTimeZone>

#include <algorithm>
#include <cmath>

namespace fincept::screens {

namespace valuation_dcf_detail {

namespace vd_uf = fincept::ui::formatting;
namespace vd_fm = fin_model;
namespace vd_val = services::equity::valuation;

bool vd_ok(double v) {
    return std::isfinite(v);
}

void vd_tone(QLabel* l, const char* tone) {
    l->setProperty("tone", QString::fromLatin1(tone));
    l->style()->unpolish(l);
    l->style()->polish(l);
}

QTableWidgetItem* vd_item(const QString& text, Qt::Alignment align = Qt::AlignRight | Qt::AlignVCenter) {
    auto* it = new QTableWidgetItem(text);
    it->setTextAlignment(align);
    return it;
}

/// Mean, standard deviation and range of the finite values, as `Stats`.
template <typename Stats>
Stats vd_stats(const QVector<double>& v) {
    Stats s;
    QVector<double> x;
    for (double d : v)
        if (vd_ok(d))
            x << d;
    if (x.isEmpty())
        return s;
    s.last = x.last();
    s.min = *std::min_element(x.begin(), x.end());
    s.max = *std::max_element(x.begin(), x.end());
    double m = 0;
    for (double d : x)
        m += d;
    m /= x.size();
    double ss = 0;
    for (double d : x)
        ss += (d - m) * (d - m);
    s.mean = m;
    s.sd = x.size() > 1 ? std::sqrt(ss / (x.size() - 1)) : 0.0;
    return s;
}

double vd_median(QVector<double> v) {
    v.erase(std::remove_if(v.begin(), v.end(), [](double d) { return !(d > 0.0) || !std::isfinite(d); }), v.end());
    if (v.isEmpty())
        return std::nan("");
    std::sort(v.begin(), v.end());
    const qsizetype n = v.size();
    return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

} // namespace valuation_dcf_detail

using namespace valuation_dcf_detail;

// ── Inputs → model ───────────────────────────────────────────────────────────

vd_val::DcfInputs EquityValuationTab::dcf_inputs() const {
    vd_val::DcfInputs in;
    in.fcf = fcf_input_->value() * 1e6;
    in.growth = growth_input_->value() / 100.0;
    in.terminal_growth = terminal_input_->value() / 100.0;
    in.discount = discount_input_->value() / 100.0;
    in.years = static_cast<int>(years_input_->value());
    in.shares = shares_input_->value() * 1e6;
    in.fade = fade_check_ && fade_check_->isChecked();
    in.unlevered = method_ == Method::Fcff;
    in.net_debt = net_debt_;
    in.minority = minority_;
    return in;
}

double EquityValuationTab::value_at(vd_val::Assumptions a, double growth, double discount, double terminal) {
    // Growth stands in for the ROE assumption: each point of growth above the base
    // case lifts the starting ROE by two thirds of a point.
    if (a.model == Method::ResidualIncome)
        a.roe += (growth - a.growth) * (2.0 / 3.0);
    a.growth = growth;
    a.discount = discount;
    a.terminal_growth = terminal;
    return vd_val::value_per_share(a);
}

// ── Kept valuations ──────────────────────────────────────────────────────────

vd_val::Assumptions EquityValuationTab::assumptions() const {
    vd_val::Assumptions a;
    a.model = method_;
    a.currency = reporting_currency();
    a.base_source = base_source_->currentData().toString();
    a.base_fcf = fcf_input_->value() * 1e6;
    a.growth = growth_input_->value() / 100.0;
    a.terminal_growth = terminal_input_->value() / 100.0;
    a.years = static_cast<int>(years_input_->value());
    a.fade = fade_check_ && fade_check_->isChecked();
    a.shares = shares_input_->value() * 1e6;
    a.discount = discount_input_->value() / 100.0;
    a.discount_typed = discount_overridden_;
    a.risk_free = rf_input_->value() / 100.0;
    a.risk_free_source = rf_source_ == RfSource::User     ? tr("typed by hand")
                         : rf_source_ == RfSource::Saved  ? loaded_.assumptions.risk_free_source
                         : rf_source_ == RfSource::Market ? tr("US 10-year Treasury yield (^TNX)")
                                                          : rf_label_;
    a.beta = beta_input_->value();
    a.equity_premium = erp_input_->value() / 100.0;
    a.country_premium = crp_input_->value() / 100.0;
    a.cost_of_debt = kd_input_->value() / 100.0;
    a.tax_rate = tax_input_->value() / 100.0;
    a.market_cap = loaded_.id != 0 ? loaded_.assumptions.market_cap : market_cap_in_reporting();
    a.gross_debt = gross_debt_;
    a.net_debt = net_debt_;
    a.minority = minority_;
    a.dividend_ps = dps_;
    a.book_value_ps = bvps_;
    a.roe = roe_;
    a.payout = payout_;
    a.price = price_in_reporting();
    a.statements = statements_;
    return a;
}

services::equity::SavedValuation EquityValuationTab::current_valuation() const {
    services::equity::SavedValuation v;
    v.symbol = current_symbol_;
    v.company = last_info_.company_name;
    v.assumptions = assumptions();
    if (last_info_.current_price > 0.0)
        v.quote = last_info_.current_price;
    v.quote_currency = last_info_.currency;
    return v;
}

report::ReportPayload EquityValuationTab::report_payload() const {
    const auto a = assumptions();
    const double value = vd_val::value_per_share(a);
    if (!vd_ok(value))
        return {};
    report::ReportPayload p;
    p.title = tr("Valuation, %1").arg(vd_val::model_name(a.model));
    if (loaded_.id != 0)
        p.markdown = loaded_lbl_->text();
    const auto figure = [&p](const QString& label, const QString& text, const QString& tone = {}) {
        report::PayloadKpi k;
        k.label = label;
        k.value = text;
        k.tone = tone;
        p.kpis << k;
    };
    figure(tr("Value per share"), fmt_rep(value));
    if (last_info_.current_price > 0.0)
        figure(tr("Price"), fmt_quote(last_info_.current_price));
    if (vd_ok(a.price) && a.price > 0.0) {
        const double upside = value / a.price - 1.0;
        figure(tr("Upside"), equity_fmt::pct(upside, 1, true),
               upside > 0.0 ? QStringLiteral("positive") : QStringLiteral("negative"));
    }
    if (last_info_.price_time > 0)
        p.as_of = QDateTime::fromSecsSinceEpoch(last_info_.price_time);
    for (const auto& d : vd_val::differences(a, a)) // every assumption this model uses
        if (vd_ok(d.first))
            p.inputs << qMakePair(d.label, EquitySavedValuations::assumption_text(d.first, d.unit, a.currency));
    for (const QTableWidget* t : {proj_table_, sens_table_}) {
        const auto table = er_ui::report_table(t, t == sens_table_ ? sens_title_->text() : tr("Projection"));
        if (!table.rows.isEmpty() && !table.columns.isEmpty())
            p.tables << table;
    }
    p.notes = assumptions_lbl_->text();
    return p;
}

void EquityValuationTab::load_valuation(const services::equity::SavedValuation& v, double factor) {
    if (v.symbol != current_symbol_)
        return;
    const auto a = vd_val::per_todays_share(v.assumptions, factor);
    const QString now = reporting_currency();
    if (!a.currency.isEmpty() && !now.isEmpty() && a.currency != now) {
        saved_->show_note(tr("This valuation is in %1 and the company's statements are in %2 now: it can be compared "
                             "and exported, but not loaded.")
                              .arg(a.currency, now),
                          true);
        return;
    }
    const QScopedValueRollback<bool> filling(filling_, true);
    if (loaded_.id == 0) {
        erp_before_load_ = erp_input_->value();
        fade_before_load_ = fade_check_->isChecked();
    }
    loaded_ = v;
    prefilled_for_ = current_symbol_;
    refill_ = false;
    prefill_notes_.clear(); // they are about today's figures
    edited_ = {crp_input_}; // a rate typed now does not bring back the usual premium
    method_ = a.model;
    method_seg_->set_current(vd_val::model_key(a.model));
    apply_method_visibility();
    {
        // The cash flow of that day, not today's figure of the same source.
        const QSignalBlocker block(base_source_);
        const QString custom = QStringLiteral("custom");
        if (base_source_->findData(custom) < 0)
            base_source_->addItem(tr("Custom (typed)"), custom);
        base_source_->setCurrentIndex(base_source_->findData(custom));
        base_source_->setEnabled(false);
    }
    const auto put = [](QDoubleSpinBox* input, double value) {
        const QSignalBlocker block(input);
        if (vd_ok(value))
            input->setValue(value);
    };
    put(fcf_input_, a.base_fcf / 1e6);
    put(growth_input_, a.growth * 100.0);
    put(terminal_input_, a.terminal_growth * 100.0);
    put(years_input_, a.years);
    put(shares_input_, a.shares / 1e6);
    put(rf_input_, a.risk_free * 100.0);
    put(erp_input_, a.equity_premium * 100.0);
    put(crp_input_, a.country_premium * 100.0);
    put(beta_input_, a.beta);
    put(kd_input_, a.cost_of_debt * 100.0);
    put(tax_input_, a.tax_rate * 100.0);
    put(discount_input_, a.discount * 100.0);
    {
        const QSignalBlocker block(fade_check_);
        fade_check_->setChecked(a.fade);
    }
    rf_shown_pct_ = rf_input_->value();
    rf_source_ = RfSource::Saved; // a rate of that day: today's does not replace it
    rf_label_ = a.risk_free_source.isEmpty() ? tr("as saved") : tr("as saved: %1").arg(a.risk_free_source);
    discount_shown_pct_ = discount_input_->value();
    discount_overridden_ = a.discount_typed;
    net_debt_ = a.net_debt;
    gross_debt_ = a.gross_debt;
    minority_ = vd_ok(a.minority) ? a.minority : 0.0;
    dps_ = a.dividend_ps;
    bvps_ = a.book_value_ps;
    roe_ = a.roe;
    payout_ = a.payout;
    statements_ = a.statements;
    QString about = a.statements.isEmpty()
                        ? tr("Showing \"%1\", saved on %2, with the figures of that day and today's price.")
                              .arg(v.name, vd_uf::date(v.created_at))
                        : tr("Showing \"%1\", saved on %2, with the figures of that day (%3) and today's price.")
                              .arg(v.name, vd_uf::date(v.created_at), a.statements);
    if (!vd_ok(factor))
        about = tr("%1 Whether the share was split since could not be established: compare the price with care.")
                    .arg(about);
    else if (factor != 1.0)
        about = tr("%1 One share of that day is %2 shares now, so the figures per share are divided by that.")
                    .arg(about, vd_uf::number(factor, factor == std::floor(factor) ? 0 : 3));
    loaded_lbl_->setText(about);
    loaded_bar_->setVisible(true);
    on_calculate_clicked();
}

void EquityValuationTab::leave_loaded_valuation() {
    reset_inputs();
    prefilled_for_.clear();
    clear_results();
    pre_fill_inputs();
    if (prefilled_for_ != current_symbol_) // still loading
        assumptions_lbl_->setText(
            tr("The model pre-fills from %1's statements, beta and share count once they load.").arg(current_symbol_));
    render_history();
    run_multiples();
    if (financials_loaded_)
        run_scoring_models();
}

void EquityValuationTab::check_loaded_currency() {
    const QString now = reporting_currency();
    if (loaded_.id == 0 || now.isEmpty() || loaded_.assumptions.currency.isEmpty() ||
        loaded_.assumptions.currency == now)
        return;
    saved_->show_note(tr("The valuation is in %1 and the company's statements are in %2: back to today's figures.")
                          .arg(loaded_.assumptions.currency, now),
                      true);
    reset_inputs();
    prefilled_for_.clear();
}

void EquityValuationTab::on_calculate_clicked() {
    if (current_symbol_.isEmpty() || !fcf_input_)
        return;
    apply_discount();
    update_assumptions_note();
    render_results();
    update_sensitivity();
}

// ── Results ──────────────────────────────────────────────────────────────────

void EquityValuationTab::render_results() {
    const auto listing = this->listing();
    const double px_q = last_info_.current_price;
    const double px_rep = price_in_reporting();
    const double mcap_rep = market_cap_in_reporting();
    saved_->set_price(px_rep, reporting_currency());
    dcf_note_->setVisible(false);
    verdict_badge_->setVisible(false);
    vd_tone(margin_val_, "");

    // Current price: as quoted, and in the reporting currency when that differs.
    if (px_q > 0) {
        QString text = fmt_quote(px_q);
        if (!listing.same_currency() && vd_ok(px_rep))
            text += tr("  (≈ %1)").arg(fmt_rep(px_rep));
        else if (listing.minor_quote())
            text += tr("  (= %1)").arg(equity_fmt::price(listing.to_major(px_q), listing.quote_major()));
        current_price_val_->setText(text);
        current_price_val_->setToolTip(
            last_info_.price_time > 0 ? tr("Price of %1").arg(vd_uf::date_time(last_info_.price_time)) : QString());
    } else {
        current_price_val_->setText(equity_fmt::dash());
        current_price_val_->setToolTip(QString());
    }

    QStringList warnings;
    double per_share = std::nan("");
    bridge_val_->setText(equity_fmt::dash());
    terminal_share_val_->setText(equity_fmt::dash());
    implied_growth_val_->setText(equity_fmt::dash());
    vd_val::DcfResult res;
    if (method_ == Method::Fcfe || method_ == Method::Fcff) {
        const auto in = dcf_inputs();
        res = vd_val::dcf(in);
        if (!res.ok) {
            intrinsic_val_->setText(equity_fmt::dash());
            intrinsic_quote_val_->setText(equity_fmt::dash());
            margin_val_->setText(equity_fmt::dash());
            dcf_note_->setText(res.error);
            dcf_note_->setVisible(true);
            render_projection(res);
            render_scenarios();
            return;
        }
        per_share = res.per_share;
        terminal_share_val_->setText(equity_fmt::pct(res.terminal_fraction, 0));
        if (method_ == Method::Fcff)
            bridge_val_->setText(tr("EV %1 − net debt %2 − minority and preferred %3 = equity %4")
                                     .arg(fmt_amount(res.enterprise_value), fmt_amount(net_debt_),
                                          fmt_amount(minority_), fmt_amount(res.equity_value)));
        else
            bridge_val_->setText(tr("Levered cash flow → equity value %1 directly").arg(fmt_amount(res.equity_value)));
        if (res.terminal_fraction > 0.75)
            warnings << tr("%1 of the value sits in the terminal year — very sensitive to terminal growth and the "
                           "discount rate (see the grid).")
                            .arg(equity_fmt::pct(res.terminal_fraction, 0));
        if (vd_ok(px_rep) && px_rep > 0) {
            const double g = vd_val::implied_growth(in, px_rep);
            implied_growth_val_->setText(vd_ok(g) ? equity_fmt::pct(g, 1, true) : equity_fmt::dash());
            vd_tone(implied_growth_val_, !vd_ok(g) ? "" : (g > in.growth + 0.02 ? "bad" : (g < in.growth - 0.02 ? "good" : "warn")));
        }
        render_projection(res);
    } else if (method_ == Method::Ddm) {
        per_share = vd_val::value_per_share(assumptions());
        if (!vd_ok(dps_)) {
            warnings << tr("The dividend per quoted share cannot be worked out: the statements or a share count are "
                           "missing.");
        } else if (!vd_ok(per_share)) {
            warnings << (dps_ > 0.0
                             ? tr("The cost of equity must exceed terminal growth.")
                             : tr("A dividend discount model needs a dividend — none in the cash-flow statement."));
        } else {
            bridge_val_->setText(tr("Dividend %1 / share growing %2, then %3")
                                     .arg(fmt_rep(dps_), equity_fmt::pct(growth_input_->value() / 100.0, 1),
                                          equity_fmt::pct(terminal_input_->value() / 100.0, 1)));
        }
        render_projection(res);
    } else {
        per_share = vd_val::value_per_share(assumptions());
        if (!vd_ok(per_share))
            warnings << (vd_ok(bvps_) && bvps_ <= 0.0
                             ? tr("Residual income starts from book value, and the common equity of this company is "
                                  "negative.")
                             : tr("Residual income needs book value per quoted share and a return on equity: the "
                                  "statements or a share count are missing."));
        else
            bridge_val_->setText(tr("Book value %1 / share + PV of ROE %2 above the cost of equity %3")
                                     .arg(fmt_rep(bvps_), equity_fmt::pct(roe_, 1),
                                          equity_fmt::pct(discount_input_->value() / 100.0, 1)));
        render_projection(res);
    }

    intrinsic_val_->setText(vd_ok(per_share) ? fmt_rep(per_share) : equity_fmt::dash());
    // Upside: value and price of the same quoted share, both in the reporting currency — the
    // comparison the scenarios and the sensitivity grid make.
    double upside = std::nan("");
    if (vd_ok(per_share) && vd_ok(px_rep) && px_rep > 0)
        upside = per_share / px_rep - 1.0;
    intrinsic_quote_val_->setText(vd_ok(upside) && px_q > 0 ? tr("%1  (value at the quote's unit)").arg(fmt_quote(px_q * (1.0 + upside)))
                                                            : equity_fmt::dash());
    if (vd_ok(upside)) {
        margin_val_->setText(equity_fmt::pct(upside, 1, true));
        vd_tone(margin_val_, upside > 0.10 ? "good" : (upside < -0.10 ? "bad" : "warn"));
        if (upside > 0.20)
            set_badge(verdict_badge_, tr("BELOW MODEL VALUE"), "good");
        else if (upside < -0.20)
            set_badge(verdict_badge_, tr("ABOVE MODEL VALUE"), "bad");
        else
            set_badge(verdict_badge_, tr("NEAR MODEL VALUE"), "warn");
        // A result several times the price is a statement about the inputs, not the stock
        // (VOD.L: beta 0.32 → cost of equity 4.7 %, 2.2 pp above terminal growth, on a cash
        // flow that is 17 % of the market cap). Say which inputs drive it.
        if (upside > 1.0 || upside < -0.67) {
            QStringList why;
            const double r = discount_input_->value() / 100.0, tg = terminal_input_->value() / 100.0;
            if (method_ != Method::ResidualIncome && r - tg < 0.03)
                why << tr("the discount rate is only %1 pp above terminal growth")
                           .arg(QLocale().toString((r - tg) * 100.0, 'f', 1));
            if (beta_input_ && beta_input_->value() < 0.6)
                why << tr("beta %1 gives a low cost of equity").arg(QLocale().toString(beta_input_->value(), 'f', 2));
            if ((method_ == Method::Fcfe || method_ == Method::Fcff) && fcf_input_ && vd_ok(mcap_rep) && mcap_rep > 0) {
                const double yield = fcf_input_->value() * 1e6 / mcap_rep;
                if (yield > 0.10)
                    why << tr("the cash-flow base is %1 of the market cap").arg(equity_fmt::pct(yield, 0));
            }
            warnings.prepend(why.isEmpty()
                                 ? tr("An upside of %1 is outside what the model can support — check the inputs.")
                                       .arg(equity_fmt::pct(upside, 0, true))
                                 : tr("An upside of %1 is outside what the model can support: %2.")
                                       .arg(equity_fmt::pct(upside, 0, true), why.join(QStringLiteral("; "))));
            set_badge(verdict_badge_, tr("CHECK INPUTS"), "warn");
        }
    } else {
        margin_val_->setText(equity_fmt::dash());
        if (vd_ok(per_share) && !listing.same_currency())
            warnings << tr("No %1→%2 exchange rate yet — the price is compared once it loads.")
                            .arg(listing.quote_major(), listing.reporting_major());
    }
    if (const QString basis = share_basis_note(); !basis.isEmpty())
        warnings << tr("Values are per quoted share: %1.").arg(basis);
    if (!warnings.isEmpty()) {
        dcf_note_->setText(warnings.join(QLatin1Char(' ')));
        dcf_note_->setVisible(true);
    }
    render_scenarios();
}

void EquityValuationTab::render_projection(const vd_val::DcfResult& res) {
    proj_table_->clear();
    proj_table_->setRowCount(0);
    QStringList cats;
    ui::BarSeries cf, pv;
    if (method_ == Method::Fcfe || method_ == Method::Fcff) {
        proj_table_->setColumnCount(5);
        proj_table_->setHorizontalHeaderLabels({tr("YEAR"), tr("GROWTH"),
                                                method_ == Method::Fcff ? tr("FCFF") : tr("FCFE"), tr("DISCOUNT FACTOR"),
                                                tr("PRESENT VALUE")});
        if (!res.ok) {
            proj_chart_->clear();
            proj_chart_->set_state(ui::PaintedChart::Empty, tr("No projection"));
            return;
        }
        const int n = static_cast<int>(res.cash_flow.size());
        proj_table_->setRowCount(n + 2);
        for (int t = 0; t < n; ++t) {
            proj_table_->setItem(t, 0, vd_item(tr("Year %1").arg(t + 1), Qt::AlignLeft | Qt::AlignVCenter));
            proj_table_->setItem(t, 1, vd_item(equity_fmt::pct(res.growth[t], 1, true)));
            proj_table_->setItem(t, 2, vd_item(fmt_amount(res.cash_flow[t])));
            proj_table_->setItem(t, 3, vd_item(vd_uf::number(res.discount_factor[t], 3)));
            proj_table_->setItem(t, 4, vd_item(fmt_amount(res.present_value[t])));
            cats << tr("Y%1").arg(t + 1);
            cf.values << res.cash_flow[t];
            pv.values << res.present_value[t];
        }
        proj_table_->setItem(n, 0, vd_item(tr("Terminal value"), Qt::AlignLeft | Qt::AlignVCenter));
        proj_table_->setItem(n, 2, vd_item(fmt_amount(res.terminal_value)));
        proj_table_->setItem(n, 4, vd_item(fmt_amount(res.pv_terminal)));
        proj_table_->setItem(n + 1, 0,
                             vd_item(method_ == Method::Fcff ? tr("Enterprise value") : tr("Equity value"),
                                     Qt::AlignLeft | Qt::AlignVCenter));
        proj_table_->setItem(n + 1, 4, vd_item(fmt_amount(res.pv_fcf + res.pv_terminal)));
        QFont bold = proj_table_->font();
        bold.setBold(true);
        for (int c = 0; c < 5; ++c)
            if (auto* it = proj_table_->item(n + 1, c))
                it->setFont(bold);
    } else {
        // DDM: dividends per share; residual income: book value and excess return per share.
        const double ke = discount_input_->value() / 100.0, g = growth_input_->value() / 100.0;
        const int n = static_cast<int>(years_input_->value());
        proj_table_->setColumnCount(4);
        if (method_ == Method::Ddm) {
            proj_table_->setHorizontalHeaderLabels({tr("YEAR"), tr("DIVIDEND / SHARE"), tr("DISCOUNT FACTOR"),
                                                    tr("PRESENT VALUE")});
            if (vd_ok(dps_) && dps_ > 0) {
                double d = dps_;
                proj_table_->setRowCount(n);
                for (int t = 1; t <= n; ++t) {
                    d *= 1.0 + g;
                    const double df = 1.0 / std::pow(1.0 + ke, t);
                    proj_table_->setItem(t - 1, 0, vd_item(tr("Year %1").arg(t), Qt::AlignLeft | Qt::AlignVCenter));
                    proj_table_->setItem(t - 1, 1, vd_item(fmt_rep(d)));
                    proj_table_->setItem(t - 1, 2, vd_item(vd_uf::number(df, 3)));
                    proj_table_->setItem(t - 1, 3, vd_item(fmt_rep(d * df)));
                    cats << tr("Y%1").arg(t);
                    cf.values << d;
                    pv.values << d * df;
                }
            }
        } else {
            proj_table_->setHorizontalHeaderLabels({tr("YEAR"), tr("BOOK VALUE / SHARE"), tr("RESIDUAL INCOME / SHARE"),
                                                    tr("PRESENT VALUE")});
            if (vd_ok(bvps_) && bvps_ > 0 && vd_ok(roe_)) {
                double bv = bvps_;
                const double payout = vd_ok(payout_) ? payout_ : 0.4;
                const double lr = ke + std::max(0.0, terminal_input_->value() / 100.0 - 0.02);
                proj_table_->setRowCount(n);
                for (int t = 1; t <= n; ++t) {
                    const double roe = n > 1 ? roe_ + (lr - roe_) * (t - 1.0) / (n - 1.0) : roe_;
                    const double ri = (roe - ke) * bv;
                    const double df = 1.0 / std::pow(1.0 + ke, t);
                    proj_table_->setItem(t - 1, 0, vd_item(tr("Year %1").arg(t), Qt::AlignLeft | Qt::AlignVCenter));
                    proj_table_->setItem(t - 1, 1, vd_item(fmt_rep(bv)));
                    proj_table_->setItem(t - 1, 2, vd_item(fmt_rep(ri)));
                    proj_table_->setItem(t - 1, 3, vd_item(fmt_rep(ri * df)));
                    cats << tr("Y%1").arg(t);
                    cf.values << ri;
                    pv.values << ri * df;
                    bv += roe * bv * (1.0 - payout);
                }
            }
        }
    }
    const QString ccy = reporting_currency();
    const bool per_share_units = method_ == Method::Ddm || method_ == Method::ResidualIncome;
    cf.name = method_ == Method::Ddm ? tr("Dividend") : method_ == Method::ResidualIncome ? tr("Residual income")
                                                                                         : tr("Cash flow");
    pv.name = tr("Present value");
    proj_chart_->set_categories(cats);
    proj_chart_->set_series({cf, pv});
    proj_chart_->set_state(cats.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready);
    proj_chart_->set_value_formatter([ccy, per_share_units](double v) {
        return per_share_units ? equity_fmt::price(v, ccy) : equity_fmt::money(v, ccy);
    });
}

void EquityValuationTab::render_scenarios() {
    const auto base = assumptions();
    const double px_rep = price_in_reporting();
    struct Sc {
        const char* name;
        double dg, dr, dt;
        const char* color;
    };
    const Sc sc[3] = {{QT_TR_NOOP("BEAR"), -0.03, 0.01, -0.005, "danger"},
                      {QT_TR_NOOP("BASE"), 0.0, 0.0, 0.0, "warn"},
                      {QT_TR_NOOP("BULL"), 0.03, -0.01, 0.005, "success"}};
    for (int i = 0; i < 3; ++i) {
        const double v =
            value_at(base, base.growth + sc[i].dg, base.discount + sc[i].dr, base.terminal_growth + sc[i].dt);
        scenario_value_[i] = v;
        const QString color = QLatin1String(sc[i].color) == QLatin1String("danger")    ? ui::colors::DANGER()
                               : QLatin1String(sc[i].color) == QLatin1String("success") ? ui::colors::SUCCESS()
                                                                                        : ui::colors::WARNING();
        QString text = QStringLiteral("<span style='color:%1'>%2</span> %3")
                           .arg(color, tr(sc[i].name), vd_ok(v) ? fmt_rep(v) : equity_fmt::dash());
        if (vd_ok(v) && vd_ok(px_rep) && px_rep > 0)
            text += QStringLiteral(" (%1)").arg(equity_fmt::pct(v / px_rep - 1.0, 0, true));
        scenario_lbl_[i]->setText(text);
        scenario_lbl_[i]->setToolTip(tr("Growth %1 pp, discount %2 pp, terminal growth %3 pp vs the base case")
                                         .arg(vd_uf::signed_number(sc[i].dg * 100, 1), vd_uf::signed_number(sc[i].dr * 100, 1),
                                              vd_uf::signed_number(sc[i].dt * 100, 1)));
    }
    feed_fair_value();
}

void EquityValuationTab::feed_fair_value() {
    services::equity::FairValueInputs in;
    if (last_info_.symbol == current_symbol_)
        in.info = last_info_;
    in.peers = peers_;
    if (prefilled_for_ == current_symbol_) { // until then the model holds the inputs of another company
        in.model_low = scenario_value_[0];
        in.model_base = scenario_value_[1];
        in.model_high = scenario_value_[2];
        in.price_in_accounts = price_in_reporting();
    }
    in.history = past_multiples_;
    in.last_close = past_close_;
    in.year_days = services::equity::days_in_last_year(daily_);
    fair_->set_inputs(in, vd_val::model_name(method_));
}

void EquityValuationTab::update_sensitivity() {
    if (!sens_table_)
        return;
    const int n = sens_size_ && sens_size_->currentIndex() == 1 ? 7 : 5;
    const int half = n / 2;
    const bool cols_stage1 = sens_cols_ && sens_cols_->currentIndex() == 1;
    const double row_step = sens_step_rows_->value() / 100.0, col_step = sens_step_cols_->value() / 100.0;
    const auto base = assumptions();
    const double g = base.growth, r = base.discount, tg = base.terminal_growth;
    const double px_rep = price_in_reporting();
    sens_table_->setRowCount(n);
    sens_table_->setColumnCount(n);
    QStringList rows, cols;
    for (int i = 0; i < n; ++i) {
        rows << equity_fmt::pct(r + (i - half) * row_step, 1);
        cols << equity_fmt::pct((cols_stage1 ? g : tg) + (i - half) * col_step, 1);
    }
    sens_table_->setVerticalHeaderLabels(rows);
    sens_table_->setHorizontalHeaderLabels(cols);
    sens_title_->setText(tr("SENSITIVITY — VALUE PER SHARE in %1 (rows: discount rate; %2)")
                             .arg(reporting_currency().isEmpty() ? tr("the reporting currency") : reporting_currency(),
                                  cols_stage1 ? tr("columns: stage-1 growth") : tr("columns: terminal growth")));
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) {
            const double rr = r + (i - half) * row_step;
            const double gg = cols_stage1 ? g + (j - half) * col_step : g;
            const double tt = cols_stage1 ? tg : tg + (j - half) * col_step;
            const double v = value_at(base, gg, rr, tt);
            auto* item = new QTableWidgetItem(vd_ok(v) ? fmt_rep(v) : equity_fmt::dash());
            item->setTextAlignment(Qt::AlignCenter);
            // Model value vs price is a state, not a price move: status colours.
            QColor fg(ui::colors::TEXT_PRIMARY());
            if (vd_ok(v) && vd_ok(px_rep) && px_rep > 0)
                fg = QColor(v >= px_rep * 1.10   ? ui::colors::SUCCESS()
                            : v <= px_rep * 0.90 ? ui::colors::DANGER()
                                                 : ui::colors::WARNING());
            else if (!vd_ok(v))
                fg = QColor(ui::colors::TEXT_TERTIARY());
            item->setForeground(fg);
            if (i == half && j == half) {
                QFont f = item->font();
                f.setBold(true);
                item->setFont(f);
            }
            sens_table_->setItem(i, j, item);
        }
    }
    sens_table_->setToolTip(tr("Green: at least 10% above today's price · red: at least 10% below · the centre cell "
                               "is the current inputs."));
    // Exactly the grid's height: the fixed 8-row minimum left an empty band under a 5 × 5 grid.
    const int header_h = std::max(sens_table_->horizontalHeader()->sizeHint().height(),
                                  sens_table_->horizontalHeader()->height());
    sens_table_->setFixedHeight(header_h + n * sens_table_->verticalHeader()->defaultSectionSize() +
                                2 * sens_table_->frameWidth() + 2);
}

// ── Multiples vs own history and peers ───────────────────────────────────────

void EquityValuationTab::request_peer_multiples() {
    if (current_symbol_.isEmpty() || !peers_btn_)
        return;
    peers_auto_on_show_ = false;
    peers_pending_ = true;
    peers_btn_->setEnabled(false);
    hist_note_->setText(tr("Finding same-industry peers on %1's home market…").arg(current_symbol_));
    // Both legs are cached by the service (suggestions 24 h, peer figures 15 min), so a
    // revisit or the Peers tab's own pull costs nothing.
    services::equity::EquityResearchService::instance().fetch_suggested_peers(current_symbol_, 6);
}

void EquityValuationTab::render_history() {
    if (!hist_chart_ || current_symbol_.isEmpty())
        return;
    reset_hist_chart();
    hist_table_->setRowCount(0);
    hist_pe_ = hist_pb_ = hist_ev_ = {};
    past_multiples_.clear();
    history_needs_rate_ = false;
    if (!financials_loaded_ || daily_.isEmpty()) {
        hist_chart_->set_state(ui::TimeSeriesChart::State::Loading, tr("Waiting for statements and price history…"));
        return;
    }
    const auto listing = this->listing();
    // Price in the reporting currency: minor units → major, then today's FX rate when the
    // currencies differ (history converted at today's rate — said in the note).
    double fx = 1.0;
    if (!listing.same_currency()) {
        const auto r = listing.fx_reporting_to_quote();
        if (!r || !(*r > 0)) {
            history_needs_rate_ = true;
            hist_chart_->set_state(ui::TimeSeriesChart::State::Empty,
                                   tr("No %1→%2 rate yet").arg(listing.quote_major(), listing.reporting_major()));
            return;
        }
        fx = 1.0 / *r;
    }
    const int fy = vd_fm::fiscal_year_end_month(last_financials_);
    const auto inc = vd_fm::columns_for(last_financials_, vd_fm::Statement::Income, vd_fm::Period::Ttm, fy);
    const auto bal = vd_fm::columns_for(last_financials_, vd_fm::Statement::Balance, vd_fm::Period::Ttm, fy);
    // Every figure counts from the day its report came out, not from the end of its period. Earnings
    // and book value are per QUOTED share, the share the closes are for: the ordinary shares of each
    // date times today's factor. The filed diluted EPS is the better figure where it is per the same
    // share: an ordinary listing, and not a figure from before a split, which is then far from net
    // income over the (split-adjusted) share count.
    namespace mh = services::equity::multiples;
    mh::Figures figures;
    hist_periods_ = hist_dated_ = 0;
    auto shares_near = [&bal](const QDate& end) {
        double shares = std::nan("");
        qint64 best = 100; // days: the balance sheet of the same quarter
        for (const auto& c : bal) {
            const qint64 gap = qAbs(c.end.daysTo(end));
            if (gap < best && vd_fm::ordinary_shares(c.data) > 0.0) {
                best = gap;
                shares = vd_fm::ordinary_shares(c.data);
            }
        }
        return shares;
    };
    for (const auto& c : inc) {
        const auto out = mh::published(c.end, reports_);
        ++hist_periods_;
        hist_dated_ += out.on_file ? 1 : 0;
        double e =
            services::equity::per_quoted_share(vd_fm::line(c.data, {"Net Income Common Stockholders", "Net Income"}),
                                               shares_near(c.end), quoted_per_ordinary_);
        const double filed = vd_fm::line(c.data, {"Diluted EPS", "Basic EPS"});
        if (quoted_per_ordinary_ == 1.0 && vd_ok(filed) && (!vd_ok(e) || std::fabs(filed - e) <= 0.25 * std::fabs(e)))
            e = filed;
        figures.eps.add(c.end, out.day, e);
        figures.ebitda.add(c.end, out.day, vd_fm::line(c.data, {"EBITDA", "Normalized EBITDA"}));
    }
    for (const auto& c : bal) {
        const QDate out = mh::published(c.end, reports_).day;
        const double ordinary = vd_fm::ordinary_shares(c.data);
        figures.book.add(
            c.end, out,
            services::equity::per_quoted_share(vd_fm::common_equity(c.data), ordinary, quoted_per_ordinary_));
        figures.shares.add(c.end, out, ordinary * quoted_per_ordinary_);
        // As in the bridge from enterprise value to equity: what ranks before the ordinary shares.
        const double debt = vd_fm::line(c.data, {"Total Debt"});
        const double cash =
            vd_fm::line(c.data, {"Cash Cash Equivalents And Short Term Investments", "Cash And Cash Equivalents"});
        const double minority = vd_fm::line(c.data, {"Minority Interest"});
        const double preferred = vd_fm::line(c.data, {"Preferred Stock Equity", "Preferred Stock"});
        const auto or_none = [](double v) { return vd_ok(v) ? v : 0.0; };
        if (vd_ok(debt) || vd_ok(cash))
            figures.net_debt.add(c.end, out, or_none(debt) - or_none(cash) + or_none(minority) + or_none(preferred));
    }
    if (figures.eps.isEmpty() && figures.book.isEmpty()) {
        hist_chart_->set_state(ui::TimeSeriesChart::State::Empty,
                               vd_ok(quoted_per_ordinary_)
                                   ? tr("No per-share history in the statements")
                                   : tr("No share count to put the statements per quoted share"));
        return;
    }
    const auto daily = services::equity::tmath::normalize_daily(daily_);
    QVector<QPointF> pe, pb;
    QVector<double> pe_vals, pb_vals, ev_vals;
    // Weekly points are plenty for a multiple; the last day is one of them.
    for (int i = (static_cast<int>(daily.size()) - 1) % 5; i < daily.size(); i += 5) {
        const auto& c = daily[i];
        const QDate day = QDateTime::fromSecsSinceEpoch(c.timestamp, QTimeZone::UTC).date();
        const mh::Multiples m = mh::on(figures, day, listing.to_major(c.close) * fx);
        past_multiples_.append(m);
        past_close_ = c.close;
        const double x = static_cast<double>(c.timestamp) * 1000.0;
        if (vd_ok(m.pe)) {
            pe << QPointF(x, m.pe);
            pe_vals << m.pe;
        }
        if (vd_ok(m.pb)) {
            pb << QPointF(x, m.pb);
            pb_vals << m.pb;
        }
        if (vd_ok(m.ev_ebitda))
            ev_vals << m.ev_ebitda;
    }
    hist_chart_->set_state(ui::TimeSeriesChart::State::Ready);
    const HistStats spe = vd_stats<HistStats>(pe_vals), spb = vd_stats<HistStats>(pb_vals);
    hist_pe_ = spe;
    hist_pb_ = spb;
    hist_ev_ = vd_stats<HistStats>(ev_vals);
    if (!pe.isEmpty()) {
        ui::TimeSeriesChart::SeriesSpec s;
        s.name = tr("P/E (trailing)");
        s.points = pe;
        s.rebase = false;
        s.color = ui::ChartColorRole::Accent;
        s.formatter = [](double v) { return vd_uf::ratio(v, 1); };
        hist_chart_->add_series(s);
        hist_chart_->set_value_formatter(ui::TimeSeriesChart::Axis::Left, [](double v) { return vd_uf::ratio(v, 1); });
        hist_chart_->add_hline(spe.mean, tr("avg %1").arg(vd_uf::ratio(spe.mean, 1)), ui::ChartColorRole::Muted);
        hist_chart_->add_hline(spe.mean + spe.sd, tr("+1σ"), ui::ChartColorRole::Muted);
        hist_chart_->add_hline(std::max(0.0, spe.mean - spe.sd), tr("−1σ"), ui::ChartColorRole::Muted);
    }
    if (!pb.isEmpty()) {
        const int pane = hist_chart_->add_pane(0.6);
        hist_chart_->set_pane_title(pane, tr("P/B"));
        ui::TimeSeriesChart::SeriesSpec s;
        s.name = tr("P/B");
        s.points = pb;
        s.pane = pane;
        s.rebase = false;
        s.color = ui::ChartColorRole::Info;
        s.formatter = [](double v) { return vd_uf::ratio(v, 2); };
        hist_chart_->add_series(s);
        hist_chart_->set_value_formatter(ui::TimeSeriesChart::Axis::Left, [](double v) { return vd_uf::ratio(v, 2); }, pane);
        hist_chart_->add_hline(spb.mean, tr("avg %1").arg(vd_uf::ratio(spb.mean, 2)), ui::ChartColorRole::Muted, pane);
    }
    hist_chart_->set_active_preset(QStringLiteral("10Y"));
    render_history_table();
}

/// Table: current vs own history vs peer median, and the note under it.
void EquityValuationTab::render_history_table() {
    const auto listing = this->listing();
    const HistStats &spe = hist_pe_, &spb = hist_pb_;
    QVector<double> peer_pe, peer_pb, peer_ev;
    for (const auto& p : peers_) {
        if (p.symbol.compare(current_symbol_, Qt::CaseInsensitive) == 0)
            continue;
        peer_pe << p.pe_ratio;
        peer_pb << p.price_to_book;
        peer_ev << p.ev_to_ebitda;
    }
    hist_table_->setColumnCount(6);
    hist_table_->setHorizontalHeaderLabels({tr("MULTIPLE"), tr("CURRENT"), tr("HIST. AVG"), tr("HIST. LOW"),
                                            tr("HIST. HIGH"), tr("PEER MEDIAN")});
    struct RowDef {
        QString name;
        HistStats st;
        double current;
        double peer;
        int dec;
    };
    const QVector<RowDef> defs = {
        {tr("P/E (trailing)"), spe, last_info_.pe_ratio > 0 ? last_info_.pe_ratio : spe.last, vd_median(peer_pe), 1},
        {tr("P/B"), spb, last_info_.price_to_book > 0 ? last_info_.price_to_book : spb.last, vd_median(peer_pb), 2},
        {tr("EV/EBITDA"), hist_ev_, last_info_.ev_to_ebitda > 0 ? last_info_.ev_to_ebitda : hist_ev_.last,
         vd_median(peer_ev), 1},
    };
    hist_table_->setRowCount(defs.size());
    for (int i = 0; i < defs.size(); ++i) {
        const auto& d = defs[i];
        hist_table_->setItem(i, 0, vd_item(d.name, Qt::AlignLeft | Qt::AlignVCenter));
        hist_table_->setItem(i, 1, vd_item(equity_fmt::multiple(d.current, d.dec)));
        hist_table_->setItem(i, 2, vd_item(equity_fmt::multiple(d.st.mean, d.dec)));
        hist_table_->setItem(i, 3, vd_item(equity_fmt::multiple(d.st.min, d.dec)));
        hist_table_->setItem(i, 4, vd_item(equity_fmt::multiple(d.st.max, d.dec)));
        hist_table_->setItem(i, 5, vd_item(equity_fmt::multiple(d.peer, d.dec)));
        // Premium / discount vs history in the tooltip.
        if (vd_ok(d.current) && vd_ok(d.st.mean) && d.st.mean > 0)
            hist_table_->item(i, 1)->setToolTip(tr("%1 vs its own average").arg(equity_fmt::pct(d.current / d.st.mean - 1.0, 0, true)));
        if (vd_ok(d.current) && vd_ok(d.peer) && d.peer > 0)
            hist_table_->item(i, 5)->setToolTip(tr("%1 premium / discount vs peers").arg(equity_fmt::pct(d.current / d.peer - 1.0, 0, true)));
    }
    QStringList note;
    note << tr(
        "Each day's closing price (as traded, not adjusted for dividends) against the latest figures published by "
        "then: trailing earnings and common equity per quoted share; EV/EBITDA is the market value plus net debt, "
        "minority interests and preferred stock over trailing EBITDA, from the statements");
    if (hist_periods_ > 0)
        note << (hist_dated_ == hist_periods_ ? tr("report days as in the Earnings tab")
                                              : tr("report days as in the Earnings tab for %1 of %2 periods, the "
                                                   "others taken as published %3 days "
                                                   "after their end")
                                                    .arg(hist_dated_)
                                                    .arg(hist_periods_)
                                                    .arg(services::equity::multiples::kUsualReportDays));
    if (const QString basis = share_basis_note(); !basis.isEmpty())
        note << basis;
    if (!listing.same_currency())
        note << tr("prices converted %1→%2 at today's rate").arg(listing.quote_major(), listing.reporting_major());
    else if (listing.minor_quote())
        note << tr("prices taken in %1, not %2").arg(listing.quote_major(), listing.quote);
    if (!peers_.isEmpty()) {
        QStringList names;
        for (const auto& p : peers_)
            if (p.symbol.compare(current_symbol_, Qt::CaseInsensitive) != 0)
                names << p.symbol;
        note << tr("peers: %1").arg(names.join(QStringLiteral(", ")));
    } else if (peers_pending_) {
        note << tr("peer medians loading…");
    }
    hist_note_->setText(note.join(QStringLiteral(" · ")));
    feed_fair_value();
}

} // namespace fincept::screens
