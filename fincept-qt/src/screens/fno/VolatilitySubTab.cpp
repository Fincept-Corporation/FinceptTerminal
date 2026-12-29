#include "screens/fno/VolatilitySubTab.h"

#include "datahub/DataHub.h"
#include "datahub/DataHubMetaTypes.h"
#include "screens/fno/FnoFormat.h"
#include "services/markets/MarketDataTypes.h"
#include "services/options/DerivMarketData.h"
#include "services/options/FreeOptionChainService.h"
#include "services/options/OptionChainService.h"
#include "services/options/OptionHistory.h"
#include "ui/charts/TimeSeriesChart.h"
#include "ui/formatting/DateFormat.h"
#include "ui/widgets/EmptyState.h"
#include "ui/widgets/KpiStrip.h"
#include "ui/widgets/LoadingSkeleton.h"
#include "ui/widgets/StatTile.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QSplitter>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace fincept::screens::fno {

namespace fmt = fincept::ui::formatting;
namespace opt = fincept::services::options;
namespace vol = fincept::services::options::volatility;
using fincept::ui::ChartState;
using fincept::ui::StatTile;
using fincept::ui::TimeSeriesChart;
using opt::OptionChain;

namespace {

constexpr double kSharesPerUsContract = 100;
constexpr int kHistoryMonths = 12;

QString vst_percent(double v) {
    return fmt::pct(v, 1, false);
}

TimeSeriesChart* vst_strike_chart(QWidget* parent) {
    auto* c = new TimeSeriesChart(parent);
    c->set_x_is_time(false);
    c->set_show_mode_buttons(false);
    c->set_time_formatter([](double strike) { return opt::format_strike(strike); });
    c->set_tick_time_formatter([](double strike) { return opt::format_strike(strike); });
    return c;
}

QVector<QPair<qint64, double>> vst_closes(const QVariant& v) {
    QVector<QPair<qint64, double>> out;
    for (const services::HistoryPoint& bar : v.value<QVector<services::HistoryPoint>>())
        out.append({bar.timestamp, bar.close});
    return out;
}

/// The open contracts of the chain on screen: this expiry.
QVector<vol::OpenOptions> vst_open(const OptionChain& chain, double years, double rate) {
    QVector<vol::OpenOptions> out;
    const double shares = fno_is_us_source(chain.broker_id) ? kSharesPerUsContract : 1; // Indian brokers count shares
    for (const opt::OptionChainRow& r : chain.rows) {
        // Both sides of a strike have one volatility; where one is not quoted the other stands in.
        const double call = r.ce_iv > 0 ? r.ce_iv : r.pe_iv, put = r.pe_iv > 0 ? r.pe_iv : r.ce_iv;
        out.append({true, r.strike, years, call, rate, chain.carry, double(r.ce_quote.oi) * shares});
        out.append({false, r.strike, years, put, rate, chain.carry, double(r.pe_quote.oi) * shares});
    }
    return out;
}

/// The open contracts of every loaded expiry of a free chain.
QVector<vol::OpenOptions> vst_open(const opt::market::FreeChain& chain) {
    QVector<vol::OpenOptions> out;
    for (int e = 0; e < chain.expiries.size(); ++e) {
        const opt::market::FreeExpiry& x = chain.expiries[e];
        const opt::market::SmileCurve smile(chain, e);
        for (int i = x.begin; i < x.end; ++i) {
            const opt::market::FreeOptionQuote& q = chain.quotes[i];
            const double iv = q.iv > 0 ? q.iv : smile.nearest(std::log(q.strike / x.forward));
            out.append(
                {q.is_call, q.strike, x.years, iv, x.rate, x.carry_q, double(q.open_interest) * kSharesPerUsContract});
        }
    }
    return out;
}

} // namespace

VolatilitySubTab::VolatilitySubTab(QWidget* parent) : QWidget(parent) {
    setObjectName("fnoVolTab");
    setup_ui();
    retranslate();
    auto& history = opt::OptionHistory::instance();
    connect(&history, &opt::OptionHistory::changed, this, [this](const QString& exch, const QString& name) {
        if (isVisible() && exch == exchange() && (name.isEmpty() || name == chain_.underlying))
            read_history();
    });
    connect(&history, &opt::OptionHistory::progress_changed, this, [this]() {
        if (isVisible())
            render_history_bar();
    });
    const OptionChain& cached = opt::OptionChainService::instance().last_chain();
    if (!cached.rows.isEmpty() && opt::OptionChainService::instance().is_focus_chain(cached))
        apply_chain(cached);
    update_body();
}

VolatilitySubTab::~VolatilitySubTab() {
    fincept::datahub::DataHub::instance().unsubscribe(this);
}

void VolatilitySubTab::setup_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    body_ = new QStackedWidget(this);
    root->addWidget(body_);

    content_ = new QWidget(body_);
    auto* lay = new QVBoxLayout(content_);
    lay->setContentsMargins(8, 8, 8, 4);
    lay->setSpacing(6);
    tiles_ = new fincept::ui::KpiStrip(content_);
    lay->addWidget(tiles_);

    auto* rows = new QSplitter(Qt::Vertical, content_);
    rows->setChildrenCollapsible(false);
    auto* top = new QSplitter(Qt::Horizontal, rows);
    top->setChildrenCollapsible(false);
    smile_ = vst_strike_chart(top);
    smile_->set_value_formatter(TimeSeriesChart::Axis::Left, vst_percent);
    by_expiry_ = new TimeSeriesChart(top);
    by_expiry_->set_x_is_time(false);
    by_expiry_->set_show_mode_buttons(false);
    by_expiry_->set_value_formatter(TimeSeriesChart::Axis::Left, vst_percent);
    top->addWidget(smile_);
    top->addWidget(by_expiry_);

    auto* bottom = new QSplitter(Qt::Horizontal, rows);
    bottom->setChildrenCollapsible(false);
    const auto with_note = [bottom](QWidget** box, QLabel** note) {
        *box = new QWidget(bottom);
        auto* column = new QVBoxLayout(*box);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(4);
        *note = new QLabel(*box);
        (*note)->setObjectName("fnoVolNote");
        (*note)->setWordWrap(true);
        return column;
    };
    QWidget* gamma_box = nullptr;
    auto* gamma_column = with_note(&gamma_box, &gamma_note_);
    gamma_chart_ = vst_strike_chart(gamma_box);
    gamma_pane_ = gamma_chart_->add_pane(0.6);
    gamma_column->addWidget(gamma_chart_, 1);
    gamma_column->addWidget(gamma_note_);

    QWidget* year_box = nullptr;
    auto* year_column = with_note(&year_box, &history_note_);
    year_ = new TimeSeriesChart(year_box);
    year_->set_show_mode_buttons(false);
    year_->set_utc(true); // the dates are calendar days
    year_->set_range_presets({QStringLiteral("1M"), QStringLiteral("3M"), QStringLiteral("6M"), QStringLiteral("ALL")});
    year_->set_value_formatter(TimeSeriesChart::Axis::Left, vst_percent);
    year_column->addWidget(year_, 1);
    auto* bar = new QHBoxLayout;
    bar->setSpacing(8);
    bar->addWidget(history_note_, 1);
    history_btn_ = new QPushButton(year_box);
    history_btn_->setObjectName("fnoSourceStripBtn");
    history_btn_->setCursor(Qt::PointingHandCursor);
    connect(history_btn_, &QPushButton::clicked, this, &VolatilitySubTab::on_history_button);
    bar->addWidget(history_btn_);
    year_column->addLayout(bar);

    bottom->addWidget(gamma_box);
    bottom->addWidget(year_box);
    rows->addWidget(top);
    rows->addWidget(bottom);
    rows->setStretchFactor(0, 2);
    rows->setStretchFactor(1, 3);
    lay->addWidget(rows, 1);
    body_->addWidget(content_);

    skeleton_ = new fincept::ui::LoadingSkeleton(fincept::ui::LoadingSkeleton::Shape::Chart, body_);
    skeleton_->set_message(fno_chain_loading_caption());
    body_->addWidget(skeleton_);
    no_chain_ = new fincept::ui::EmptyState(body_);
    connect(no_chain_, &fincept::ui::EmptyState::primary_clicked, this, &VolatilitySubTab::open_chain_requested);
    body_->addWidget(no_chain_);
}

void VolatilitySubTab::retranslate() {
    tiles_->clear();
    const auto tile = [this](const char* key, const QString& label, const QString& tip) {
        StatTile* t = tiles_->add_tile(QLatin1String(key), label);
        t->set_compact(true);
        t->set_tooltip_text(tip);
    };
    tile("iv", tr("IMPLIED VOLATILITY"), tr("At the money, of the expiry on the Chain tab, per year"));
    tile("rank", tr("IV RANK"),
         tr("Where the volatility 30 days ahead stands between the lowest (0) and the highest (100) of the past year"));
    tile("percentile", tr("IV PERCENTILE"), tr("The share of the days of the past year on which it was lower"));
    tile("move", tr("EXPECTED MOVE"),
         tr("The price of the call and the put at the money together: what the market pays for the move until expiry, "
            "up or down"));
    tile("sigma", tr("ONE STANDARD DEVIATION"),
         tr("Until expiry, at this implied volatility: if moves are normally distributed, about two in three end "
            "inside"));
    tile("day", tr("ONE DAY"), tr("One standard deviation over one trading day: implied volatility / √252"));
    tile(
        "skew", tr("25-DELTA SKEW"),
        tr("Implied volatility of the 25-delta call less that of the 25-delta put. Negative: protection against a fall "
           "costs more than the chance of a rise"));
    tile("gamma", tr("NET GAMMA PER 1%"),
         tr("What dealers have to trade for every 1% the underlying moves, if they are long the calls and short the "
            "puts. Positive: against the move, which calms it. Negative: with the move, which adds to it"));
    tile("flip", tr("GAMMA FLIP"), tr("The level at which that figure changes its sign"));

    smile_->set_title(tr("SKEW · OUT-OF-THE-MONEY OPTIONS BY STRIKE"));
    by_expiry_->set_title(tr("TERM STRUCTURE · AT THE MONEY BY EXPIRY"));
    gamma_chart_->set_title(tr("GAMMA EXPOSURE BY STRIKE, PER 1% MOVE"));
    gamma_chart_->set_pane_title(gamma_pane_, tr("Net, if the underlying stood there"));
    year_->set_title(tr("IMPLIED VOLATILITY, 30 DAYS AHEAD"));
    for (TimeSeriesChart* c : {smile_, by_expiry_, gamma_chart_, year_})
        c->set_export_name(QStringLiteral("fno_volatility"));
    smile_->setAccessibleName(tr("Implied volatility by strike"));
    by_expiry_->setAccessibleName(tr("Implied volatility by expiry"));
    gamma_chart_->setAccessibleName(tr("Gamma exposure by strike"));
    year_->setAccessibleName(tr("Implied and realised volatility of the past year"));
    const auto days = [](double d) { return VolatilitySubTab::tr("%1 days").arg(fmt::number(d, 0)); };
    by_expiry_->set_time_formatter(days);
    by_expiry_->set_tick_time_formatter([](double d) { return fmt::number(d, 0); });
    if (!chain_.rows.isEmpty())
        render();
}

void VolatilitySubTab::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    subscribe();
    const OptionChain& cached = opt::OptionChainService::instance().last_chain();
    if (!is_us() && !cached.rows.isEmpty() && opt::OptionChainService::instance().is_focus_chain(cached))
        apply_chain(cached);
    else if (!chain_.rows.isEmpty())
        apply_chain(OptionChain(chain_)); // a copy: it is assigned to chain_
}

void VolatilitySubTab::hideEvent(QHideEvent* e) {
    QWidget::hideEvent(e);
    fincept::datahub::DataHub::instance().unsubscribe(this);
    underlying_.clear(); // looked up again when shown
}

void VolatilitySubTab::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void VolatilitySubTab::set_chain_status(FnoChainStatus status, const QString& reason) {
    chain_status_ = status;
    chain_reason_ = reason;
    update_body();
}

void VolatilitySubTab::set_external_chain(const OptionChain& chain) {
    apply_chain(chain);
}

void VolatilitySubTab::update_body() {
    if (!chain_.rows.isEmpty()) {
        body_->setCurrentWidget(content_);
    } else if (chain_status_ != FnoChainStatus::Unavailable) {
        body_->setCurrentWidget(skeleton_);
    } else {
        no_chain_->apply(fno_no_chain_spec(tr("Volatility"),
                                           tr("The expected move, the skew, the volatility by expiry and over the past "
                                              "year, and the gamma of the open "
                                              "contracts of the chain on the Chain tab."),
                                           chain_reason_, fincept::ui::LoadingSkeleton::Shape::Chart));
        body_->setCurrentWidget(no_chain_);
    }
}

bool VolatilitySubTab::is_us() const {
    return fno_is_us_source(chain_.broker_id);
}

QString VolatilitySubTab::exchange() const {
    if (is_us())
        return QStringLiteral("US");
    return chain_.exchange == QLatin1String("BFO") ? QStringLiteral("BSE") : QStringLiteral("NSE");
}

double VolatilitySubTab::years_left() const {
    const QDateTime at = QDateTime::fromMSecsSinceEpoch(chain_.timestamp_ms, QTimeZone::UTC);
    return opt::option_years_left(chain_.expiry, fno_expiry_venue(chain_.broker_id), at).value_or(0);
}

// ── Data ────────────────────────────────────────────────────────────────────

void VolatilitySubTab::subscribe() {
    auto& hub = fincept::datahub::DataHub::instance();
    hub.unsubscribe(this);
    QPointer<VolatilitySubTab> self = this;
    hub.subscribe_pattern(this, QStringLiteral("option:chain:*"), [self](const QString&, const QVariant& v) {
        if (!self || !v.canConvert<OptionChain>())
            return;
        const OptionChain chain = v.value<OptionChain>();
        if (opt::OptionChainService::instance().is_focus_chain(chain))
            self->apply_chain(chain);
    });
    if (chain_.underlying.isEmpty())
        return;
    if (!is_us()) {
        const QString topic = opt::OptionChainService::term_topic(chain_.broker_id, chain_.underlying);
        hub.subscribe(this, topic, [self](const QVariant& v) {
            if (!self || !v.canConvert<opt::VolatilityTerm>())
                return;
            self->term_ = v.value<opt::VolatilityTerm>();
            self->term_problem_.clear();
            self->render_term();
            self->render_tiles();
        });
        hub.subscribe_errors(this, topic, [self](const QString& error) {
            if (!self || !self->term_.points.isEmpty())
                return;
            self->term_problem_ = error;
            self->render_term();
        });
    }
    if (!published_.gauge.isEmpty()) {
        const auto follow = [&hub, this, self](const QString& symbol,
                                               QVector<QPair<qint64, double>> VolatilitySubTab::*to) {
            hub.subscribe(this, QStringLiteral("market:history:%1:1y:1d").arg(symbol), [self, to](const QVariant& v) {
                if (!self)
                    return;
                self.data()->*to = vst_closes(v);
                self->read_gauge();
            });
        };
        follow(published_.gauge, &VolatilitySubTab::gauge_);
        follow(published_.index, &VolatilitySubTab::index_);
    }
}

void VolatilitySubTab::open_underlying() {
    const QString series = chain_.broker_id + QLatin1Char(':') + chain_.underlying;
    if (!isVisible() || series == underlying_)
        return;
    underlying_ = series;
    term_ = {};
    term_problem_.clear();
    days_.clear();
    gauge_.clear();
    index_.clear();
    published_ = opt::history::published_volatility(chain_.underlying);
    subscribe();
    if (published_.gauge.isEmpty()) {
        read_history();
        if (is_us())
            opt::OptionHistory::instance().load_us(chain_.underlying);
        else
            opt::OptionHistory::instance().keep_current(exchange());
    } else {
        render_history();
        render_history_bar();
    }
}

void VolatilitySubTab::read_history() {
    if (!published_.gauge.isEmpty())
        return;
    days_ = opt::OptionHistory::instance().year_of(exchange(), chain_.underlying);
    days_.removeIf([](const fincept::OptionDay& d) { return !(d.iv > 0); });
    render_history();
    render_history_bar();
    render_tiles();
}

void VolatilitySubTab::read_gauge() {
    days_ = opt::history::read_gauge(gauge_, index_);
    opt::history::add_realised(days_);
    render_history();
    render_history_bar();
    render_tiles();
}

void VolatilitySubTab::apply_chain(const OptionChain& chain) {
    chain_ = chain;
    update_body();
    if (chain.rows.isEmpty())
        return;
    open_underlying();

    double reach = 0.15;
    gamma_expiries_ = 1;
    QVector<vol::OpenOptions> open;
    if (chain.broker_id == fno_free_source()) {
        const auto free = opt::FreeOptionChainService::instance().cached(chain.underlying);
        if (free) {
            open = vst_open(*free);
            gamma_expiries_ = int(free->expiries.size());
            term_ = {};
            term_.spot = free->spot;
            for (const opt::market::FreeExpiry& x : free->expiries)
                if (x.smile.atm_iv > 0)
                    term_.points.append({x.date, x.years * 365, x.atm_strike, x.smile.atm_iv});
        }
    }
    if (open.isEmpty()) {
        const double years = years_left();
        const double rate =
            chain.rate > 0 ? chain.rate : opt::OptionChainService::instance().risk_free_rate_for(chain.broker_id);
        open = vst_open(chain, years, rate);
        // One expiry: strikes further than four standard deviations away do not matter.
        const double move = vol::expected_move(chain, years).to_expiry;
        reach = move > 0 ? std::clamp(4 * move / chain.spot, 0.03, 0.15) : reach;
    }
    gamma_ = vol::gamma_profile(open, chain.spot, reach);
    render();
}

double VolatilitySubTab::volatility_now(QVector<double>* earlier) const {
    earlier->clear();
    for (const fincept::OptionDay& d : days_)
        earlier->append(d.iv);
    if (!is_us() && published_.gauge.isEmpty()) {
        // Live, from the expiries on both sides of 30 days; stored days end before today.
        QVector<vol::TermPoint> points;
        for (const auto& p : term_.points)
            points.append({p.days, p.atm_iv});
        const double now = vol::constant_maturity_iv(points);
        if (now > 0)
            return now;
    }
    return earlier->isEmpty() ? vol::kNone : earlier->takeLast();
}

// ── Pictures ────────────────────────────────────────────────────────────────

void VolatilitySubTab::render() {
    render_tiles();
    render_smile();
    render_term();
    render_gamma();
}

void VolatilitySubTab::render_tiles() {
    const QString ccy = fno_chain_ccy(chain_.broker_id);
    const QString dash = fmt::placeholder();
    const auto set = [this](const char* key, const QString& value, const QString& sub) {
        StatTile* t = tiles_->tile(QLatin1String(key));
        t->set_value(value);
        t->set_sub_label(sub);
    };
    const auto points = [&](double move) {
        return std::isfinite(move) ? QStringLiteral("± ") + fno_price(move, ccy) : dash;
    };
    const auto share = [&](double move) {
        return std::isfinite(move) && chain_.spot > 0 ? tr("%1 of the price").arg(vst_percent(100 * move / chain_.spot))
                                                      : QString();
    };
    const double iv = opt::chain_math::atm_iv(chain_);
    const vol::ExpectedMove move = vol::expected_move(chain_, years_left());
    const QDate expiry = opt::parse_option_expiry(chain_.expiry);
    set("iv", iv > 0 ? fmt::fraction_pct(iv, 1, false) : dash, tr("expiry %1").arg(fmt::calendar_date(expiry)));
    set("move", points(move.straddle), share(move.straddle));
    set("sigma", points(move.to_expiry), share(move.to_expiry));
    set("day", points(move.one_day), share(move.one_day));

    QVector<double> earlier;
    const double now = volatility_now(&earlier);
    const vol::Standing s = vol::standing(earlier, now);
    const bool enough = s.days >= opt::kIvPercentileMinDays;
    const QString range = enough ? tr("now %1 · %2 to %3")
                                       .arg(fmt::fraction_pct(now, 1, false), fmt::fraction_pct(s.low, 1, false),
                                            fmt::fraction_pct(s.high, 1, false))
                                 : tr("needs %1 days, there are %2").arg(opt::kIvPercentileMinDays).arg(s.days);
    set("rank", enough && std::isfinite(s.rank) ? fmt::number(s.rank, 0) : dash, range);
    set("percentile", enough ? vst_percent(s.percentile) : dash, enough ? tr("of %1 days").arg(s.days) : QString());

    const vol::Skew skew = vol::skew(chain_);
    set("skew", std::isfinite(skew.risk_reversal) ? fmt::pp(100 * skew.risk_reversal, 1) : dash,
        std::isfinite(skew.risk_reversal)
            ? tr("put %1 · call %2").arg(fmt::fraction_pct(skew.put, 1, false), fmt::fraction_pct(skew.call, 1, false))
            : tr("not quoted that far"));
    const bool open = !gamma_.strikes.isEmpty();
    set("gamma", open ? fmt::signed_money(gamma_.net, ccy, fmt::Compact::FromSettings) : dash,
        !open             ? tr("no open interest")
        : gamma_.net >= 0 ? tr("hedging calms moves")
                          : tr("hedging adds to moves"));
    set("flip", std::isfinite(gamma_.flip) ? fno_price(gamma_.flip, ccy) : dash,
        std::isfinite(gamma_.flip) ? tr("%1 from the price").arg(fmt::pct(100 * (gamma_.flip / chain_.spot - 1), 1))
        : open                     ? tr("none near the price")
                                   : QString());
}

void VolatilitySubTab::render_smile() {
    TimeSeriesChart::SeriesSpec s;
    s.name = tr("Implied volatility");
    s.rebase = false;
    for (const opt::OptionChainRow& r : chain_.rows) {
        const double iv = r.strike < chain_.spot ? r.pe_iv : r.ce_iv;
        if (iv > 0)
            s.points.append({r.strike, 100 * iv});
    }
    smile_->clear();
    const bool drawn = s.points.size() >= 2;
    if (drawn) {
        smile_->add_series(s);
        const vol::ExpectedMove move = vol::expected_move(chain_, years_left());
        if (move.to_expiry > 0)
            smile_->add_band(chain_.spot - move.to_expiry, chain_.spot + move.to_expiry, ui::ChartColorRole::Muted,
                             tr("one standard deviation"));
        if (const double atm = opt::chain_math::atm_iv(chain_); atm > 0)
            smile_->add_price_marker(chain_.spot, 100 * atm, ui::ChartMarkerKind::Custom, tr("Spot"));
    }
    smile_->set_state(drawn ? ChartState::Ready : ChartState::Empty, tr("No prices to work a volatility out from."));
}

void VolatilitySubTab::render_term() {
    TimeSeriesChart::SeriesSpec s;
    s.name = tr("At the money");
    s.rebase = false;
    for (const auto& p : term_.points)
        s.points.append({p.days, 100 * p.atm_iv});
    by_expiry_->clear();
    const bool drawn = s.points.size() >= 2;
    if (drawn)
        by_expiry_->add_series(s);
    const QString why = !term_problem_.isEmpty()  ? term_problem_
                        : !term_.points.isEmpty() ? tr("Only one expiry has a volatility.")
                        : chain_.broker_id == QLatin1String("databento")
                            ? tr("Databento is asked for one expiry at a time.")
                            : QString();
    by_expiry_->set_state(drawn ? ChartState::Ready : why.isEmpty() ? ChartState::Loading : ChartState::Empty, why);
}

void VolatilitySubTab::render_gamma() {
    const QString ccy = fno_chain_ccy(chain_.broker_id);
    const auto money = [ccy](double v) { return fmt::signed_money(v, ccy, fmt::Compact::FromSettings); };
    gamma_chart_->clear();
    gamma_chart_->set_value_formatter(TimeSeriesChart::Axis::Left, money);
    gamma_chart_->set_value_formatter(TimeSeriesChart::Axis::Left, money, gamma_pane_);
    const bool drawn = !gamma_.strikes.isEmpty();
    if (drawn) {
        const auto bars = [&](const QString& name, bool calls, ui::ChartColorRole color) {
            TimeSeriesChart::SeriesSpec s;
            s.name = name;
            s.style = TimeSeriesChart::Style::Bars;
            s.color = color;
            s.baseline = 0.0;
            s.rebase = false;
            for (const auto& k : gamma_.strikes)
                s.points.append({k.strike, calls ? k.calls : k.puts});
            gamma_chart_->add_series(s);
        };
        bars(tr("Calls"), true, ui::ChartColorRole::Positive);
        bars(tr("Puts"), false, ui::ChartColorRole::Negative);
        TimeSeriesChart::SeriesSpec net;
        net.name = tr("Net");
        net.style = TimeSeriesChart::Style::Baseline;
        net.baseline = 0.0;
        net.pane = gamma_pane_;
        net.rebase = false;
        net.points = gamma_.by_spot;
        gamma_chart_->add_series(net);
        gamma_chart_->add_price_marker(chain_.spot, 0, ui::ChartMarkerKind::Custom, tr("Spot"));
        if (std::isfinite(gamma_.flip))
            gamma_chart_->add_price_marker(gamma_.flip, 0, ui::ChartMarkerKind::Custom, tr("Flip"));
        gamma_chart_->set_x_range(gamma_.by_spot.first().x(), gamma_.by_spot.last().x());
    }
    gamma_chart_->set_state(drawn ? ChartState::Ready : ChartState::Empty,
                            tr("This chain carries no open interest or no volatility."));
    QStringList note{
        tr("Assumed: dealers are long the calls and short the puts. Nobody publishes who holds what, so read "
           "it as a tendency, not as a fact.")};
    note
        << (gamma_expiries_ > 1
                ? tr("Covers the %1 expiries loaded.").arg(gamma_expiries_)
                : tr("Covers the expiry of %1 only.").arg(fmt::calendar_date(opt::parse_option_expiry(chain_.expiry))));
    if (is_us())
        note << tr("Open interest is that of the previous close.");
    gamma_note_->setText(note.join(QLatin1Char(' ')));
}

void VolatilitySubTab::render_history() {
    TimeSeriesChart::SeriesSpec implied, realised;
    implied.name = published_.name.isEmpty() ? tr("Implied") : published_.name;
    implied.rebase = realised.rebase = false;
    realised.name = tr("Realised, one month");
    realised.dashed = true;
    realised.color = ui::ChartColorRole::Muted;
    for (const fincept::OptionDay& d : days_) {
        const double at = double(
            QDateTime(QDate::fromString(d.date_iso, Qt::ISODate), QTime(0, 0), QTimeZone::UTC).toMSecsSinceEpoch());
        implied.points.append({at, 100 * d.iv});
        realised.points.append({at, 100 * d.hv}); // NaN: a gap
    }
    year_->clear();
    const bool drawn = implied.points.size() >= 2;
    if (drawn) {
        year_->add_series(implied);
        if (std::any_of(days_.cbegin(), days_.cend(), [](const fincept::OptionDay& d) { return d.hv > 0; }))
            year_->add_series(realised);
        QVector<double> earlier;
        if (const double now = volatility_now(&earlier); now > 0)
            year_->add_hline(100 * now, tr("now"), ui::ChartColorRole::Accent);
    }
    const auto& history = opt::OptionHistory::instance();
    const bool loading = !published_.gauge.isEmpty() || history.loading_us(chain_.underlying) ||
                         history.progress().exchange == exchange();
    year_->set_state(drawn     ? ChartState::Ready
                     : loading ? ChartState::Loading
                               : ChartState::Empty,
                     loading ? QString()
                             : tr("No volatility of earlier days is stored for %1.").arg(chain_.underlying));
}

void VolatilitySubTab::render_history_bar() {
    const auto& history = opt::OptionHistory::instance();
    const QString exch = exchange();
    QString note, button;
    const QString until = days_.isEmpty()
                              ? QString()
                              : tr("%1 days, to %2")
                                    .arg(days_.size())
                                    .arg(fmt::calendar_date(QDate::fromString(days_.last().date_iso, Qt::ISODate)));
    if (!published_.name.isEmpty()) {
        note = tr("%1, the volatility index of the exchange, from Yahoo Finance.").arg(published_.name);
    } else if (is_us()) {
        if (history.loading_us(chain_.underlying))
            note = tr("Loading a year of %1 from the public options dataset on DoltHub: up to a minute.")
                       .arg(chain_.underlying);
        else if (const QString problem = history.problem(chain_.underlying); !problem.isEmpty()) {
            note = problem;
            button = tr("RETRY");
        } else if (!days_.isEmpty())
            note = tr("All options of %1 together, from the public dataset post-no-preference/options on DoltHub: %2.")
                       .arg(chain_.underlying, until);
    } else if (history.progress().total > 0) {
        note = tr("Loading closing prices of the %1: %2 of %3 days. You can go on working.")
                   .arg(history.progress().exchange)
                   .arg(history.progress().done)
                   .arg(history.progress().total);
        button = tr("STOP");
    } else {
        const auto missing = history.missing(exch, kHistoryMonths);
        note = days_.isEmpty()
                   ? tr("A year of closing prices from the archive of the %1 gives every underlying its rank and "
                        "its history.")
                         .arg(exch)
                   : tr("At the money, worked out from the closing prices of the %1: %2.").arg(exch, until);
        if (const QString problem = history.problem(exch); !problem.isEmpty())
            note = problem;
        if (missing.days > 5)
            button = tr("LOAD ONE YEAR · %1 MB").arg(fmt::number(missing.megabytes, 0));
    }
    history_note_->setText(note);
    history_btn_->setText(button);
    history_btn_->setVisible(!button.isEmpty());
}

void VolatilitySubTab::on_history_button() {
    auto& history = opt::OptionHistory::instance();
    if (is_us())
        history.load_us(chain_.underlying, true);
    else if (history.progress().total > 0)
        history.stop();
    else
        history.load_sessions(exchange(), kHistoryMonths);
    render_history();
}

} // namespace fincept::screens::fno
