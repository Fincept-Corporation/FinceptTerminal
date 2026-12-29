#include "screens/crypto_trading/CryptoFlowPanel.h"

#include "screens/crypto_trading/CryptoTypes.h"
#include "ui/charts/PriceProfileChart.h"
#include "ui/charts/RangeRows.h"
#include "ui/charts/TimeSeriesChart.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/tables/BarCellDelegate.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/KpiStrip.h"
#include "ui/widgets/PanelHeader.h"
#include "ui/widgets/StatTile.h"
#include "ui/widgets/ThemeHelpers.h"

#include <QDateTime>
#include <QEvent>
#include <QFrame>
#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMetaObject>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens::crypto {

namespace fmt = fincept::ui::formatting;
namespace fl = fincept::services::analytics::flow;
namespace mm = fincept::services::analytics::micro;

namespace {

constexpr int kCfpBookPaceMs = 500;   // the cost of an order follows the book
constexpr int kCfpRestPaceMs = 2'000; // the session's figures change slowly
constexpr int kCfpMostLooks = 4 * 3'600;
constexpr int kCfpWide = 1'200; // three cards in a row from this width on, else two
constexpr int kCfpOrders = 14;
constexpr int kCfpMarkedOrders = 8; // of them, on the price line
constexpr double kCfpNone = std::numeric_limits<double>::quiet_NaN();

QString cfp_sheet() {
    return QStringLiteral(
               "#cfpRoot{background:%1;}#cfpCard{background:%2;border:1px solid %3;}"
               "QScrollArea#cfpScroll{background:transparent;border:none;}"
               "QWidget#cfpBody{background:transparent;}"
               "QLabel#cfpNote{background:transparent;color:%4;font-size:%5px;}"
               "QLineEdit#cfpSize{background:%1;color:%6;border:1px solid %7;padding:1px 6px;font-size:%5px;}"
               "QLineEdit#cfpSize:focus{border:1px solid %8;}"
               "QTableWidget#cfpOrders{background:transparent;border:none;color:%6;font-size:%5px;}"
               "QTableWidget#cfpOrders::item{padding:0 6px;border:none;}"
               "QTableWidget#cfpOrders QHeaderView{background:transparent;border:none;}"
               "QTableWidget#cfpOrders QHeaderView::section{background:transparent;color:%4;border:none;"
               "border-bottom:1px solid %3;padding:3px 6px;font-size:%9px;}")
        .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM(), ui::colors::TEXT_SECONDARY())
        .arg(ui::fonts::px(-3))
        .arg(ui::colors::TEXT_PRIMARY(), ui::colors::BORDER_MED(), ui::colors::AMBER())
        .arg(ui::fonts::px(-4));
}

QString cfp_time(qint64 ms, bool seconds = false) {
    return fmt::time(QDateTime::fromMSecsSinceEpoch(ms), seconds);
}

/// A cost in percent of the order; small ones keep a digit that says something.
QString cfp_cost(double bps) {
    const double percent = bps / 100;
    return fmt::pct(percent, std::abs(percent) >= 0.01 ? 3 : 4, false);
}

QString cfp_share(double fraction) {
    return fmt::pct(fraction * 100, 0, false);
}

/// "25000", "25,000", "25k", "1.5m".
double cfp_parse(QString text) {
    text = text.trimmed().toLower();
    text.remove(QLatin1Char(' '));
    double times = 1;
    if (text.endsWith(QLatin1Char('k')))
        times = 1e3;
    else if (text.endsWith(QLatin1Char('m')))
        times = 1e6;
    if (times > 1)
        text.chop(1);
    bool ok = false;
    double v = fmt::FormatSettings::instance().locale().toDouble(text, &ok);
    if (!ok)
        v = QLocale::c().toDouble(text.remove(QLatin1Char(',')), &ok);
    v *= times;
    return ok && std::isfinite(v) && v > 0 ? v : kCfpNone;
}

double cfp_depth(const mm::Levels& side) {
    double sum = 0;
    for (const mm::Level& l : side)
        sum += l.first * l.second;
    return sum;
}

/// A size to start from that the book takes easily: the largest round one within a twentieth of
/// the thinner side.
double cfp_usual_size(const mm::Book& book) {
    const double room = std::min(cfp_depth(book.bids), cfp_depth(book.asks)) / 20;
    return fl::ladder_value(std::floor(fl::ladder_position(room) + 1e-9));
}

/// 1, 2, 5, 10 … need no decimals when they are abbreviated.
int cfp_size_decimals(double value) {
    const double p = fl::ladder_position(value);
    return value >= 1'000 && std::abs(p - std::round(p)) < 1e-6 ? 0 : -1;
}

} // namespace

CryptoFlowPanel::CryptoFlowPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("cfpRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(cfp_sheet()); // the only sheet, before any child exists
    build();
    fmt::on_format_changed(this, [this]() { render(true); });
    retranslate();
}

void CryptoFlowPanel::build() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    // For content that asks for the height of all it holds: it scrolls inside its card.
    const auto scrolling = [this](QWidget* content) {
        auto* area = new QScrollArea(this);
        area->setObjectName(QStringLiteral("cfpScroll"));
        area->setWidgetResizable(true);
        area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        area->setWidget(content);
        content->setAutoFillBackground(false); // the colour of the card shows
        return area;
    };
    auto* body = new QWidget;
    body->setObjectName(QStringLiteral("cfpBody"));
    auto* column = new QVBoxLayout(body);
    column->setContentsMargins(4, 4, 4, 4);
    column->setSpacing(4);

    tiles_ = new ui::KpiStrip(body);
    for (const char* key : {"buy", "sell", "bought", "area", "funding", "gap"})
        tiles_->add_tile(QString::fromLatin1(key), QString())->set_compact(true);
    tiles_->set_min_tile_width(ui::metrics::width(128)); // six in one row of the tab
    column->addWidget(tiles_);

    grid_ = new QGridLayout;
    grid_->setSpacing(4);
    column->addLayout(grid_, 1);
    // Cards take their size from the grid alone: the tab is narrow and short, and what a chart
    // would like to have must not make the panel wider than it.
    const auto card = [this, body](ui::PanelHeader** header) {
        auto* frame = new QFrame(body);
        frame->setObjectName(QStringLiteral("cfpCard"));
        frame->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), frame);
        (*header)->setMinimumWidth(1);
        v->addWidget(*header);
        cards_.append(frame);
        return v;
    };
    const auto shrinkable = [](QWidget* w) {
        w->setMinimumSize(80, 80);
        return w;
    };

    using Chart = ui::TimeSeriesChart;
    using Role = ui::ChartColorRole;

    // Cost of an order by its size. The x axis is the 1-2-5 ladder of order values.
    QVBoxLayout* inner = card(&cost_header_);
    size_label_ = new QLabel(cost_header_);
    size_label_->setObjectName(QStringLiteral("cfpNote"));
    size_edit_ = new QLineEdit(cost_header_);
    size_edit_->setObjectName(QStringLiteral("cfpSize"));
    size_edit_->setAlignment(Qt::AlignRight);
    size_edit_->setFixedWidth(ui::metrics::width(74));
    connect(size_edit_, &QLineEdit::editingFinished, this, &CryptoFlowPanel::order_size_entered);
    cost_header_->add_control(size_label_);
    cost_header_->add_control(size_edit_);
    cost_ = new Chart(this);
    cost_->set_x_is_time(false);
    cost_->set_zoom_enabled(false);
    cost_->set_transparent_background(true);
    const auto percent = [](double v) { return fmt::pct(v, std::abs(v) >= 0.01 || v == 0 ? 2 : 3, false); };
    cost_->set_value_formatter(Chart::Axis::Left, percent);
    cost_->set_tick_time_formatter([this](double p) {
        const double v = fl::ladder_value(p);
        if (std::abs(p - std::round(p)) > 1e-6)
            return QString();
        return v >= 1'000 ? fmt::compact(v, fmt::Compact::FromSettings, quote_, 0) : fmt::quantity(v, 8);
    });
    cost_->set_time_formatter([this](double p) { return size_text(fl::ladder_value(p)); });
    const auto exact = [](double v) { return cfp_cost(v * 100); };
    cost_buy_ = cost_->add_series({.color = Role::Positive, .formatter = exact});
    cost_sell_ = cost_->add_series({.color = Role::Negative, .formatter = exact});
    cost_beyond_ = cost_->add_series({.color = Role::Muted, .show_in_tooltip = false}); // names the shaded part
    inner->addWidget(shrinkable(cost_), 1);

    // The price, and under it what was bought at the market minus what was sold.
    inner = card(&push_header_);
    push_ = new Chart(this);
    push_->set_transparent_background(true);
    push_->set_show_legend(false);
    push_total_pane_ = push_->add_pane(0.8);
    push_price_ = push_->add_series({.color = Role::Accent});
    push_total_ = push_->add_series({.style = Chart::Style::Baseline, .pane = push_total_pane_, .baseline = 0.0});
    push_->set_value_formatter(Chart::Axis::Left, [this](double v) { return price(v); });
    push_->set_value_formatter(Chart::Axis::Left, [this](double v) { return amount(v); }, push_total_pane_);
    inner->addWidget(shrinkable(push_), 1);

    inner = card(&readings_header_);
    readings_ = new ui::InsightList(this);
    inner->addWidget(shrinkable(scrolling(readings_)), 1);

    inner = card(&orders_header_);
    orders_ = new QTableWidget(0, 6, this);
    orders_->setObjectName(QStringLiteral("cfpOrders"));
    orders_->setFocusPolicy(Qt::NoFocus);
    orders_->setSelectionMode(QAbstractItemView::NoSelection);
    orders_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    orders_->setShowGrid(false);
    orders_->setWordWrap(false);
    orders_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    orders_->verticalHeader()->hide();
    orders_->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    ui::metrics::follow_row_height(orders_, 20);
    auto* head = orders_->horizontalHeader();
    head->setMinimumSectionSize(36);
    for (const int c : {0, 1, 2, 4, 5})
        head->setSectionResizeMode(c, QHeaderView::ResizeToContents);
    head->setSectionResizeMode(3, QHeaderView::Stretch);
    order_bar_ = new ui::BarCellDelegate(ui::BarCellDelegate::Mode::SignedBar, orders_);
    order_bar_->set_value_role(Qt::UserRole);
    order_bar_->set_show_text(false);
    orders_->setItemDelegateForColumn(3, order_bar_);
    orders_wait_ = new QLabel(this);
    orders_wait_->setObjectName(QStringLiteral("cfpNote"));
    orders_wait_->setAlignment(Qt::AlignCenter);
    orders_wait_->setWordWrap(true);
    orders_stack_ = new QStackedWidget(this);
    orders_stack_->addWidget(orders_);
    orders_stack_->addWidget(orders_wait_);
    inner->addWidget(shrinkable(orders_stack_), 1);

    inner = card(&profile_header_);
    profile_ = new ui::PriceProfileChart(this);
    profile_->set_value_formatter([this](double v) { return price(v); });
    inner->addWidget(shrinkable(profile_), 1);

    inner = card(&signal_header_);
    signal_ = new ui::RangeRows(this);
    signal_->set_scale(ui::RangeRows::Scale::Shared);
    signal_->set_axis_range(0, 100);
    signal_->set_value_formatter([](double v) { return fmt::pct(v, 0, false); });
    inner->addWidget(shrinkable(scrolling(signal_)), 1);

    root->addWidget(scrolling(body));
    place_cards();
}

void CryptoFlowPanel::place_cards() {
    const int columns = width() >= kCfpWide ? 3 : 2;
    if (columns == columns_)
        return;
    columns_ = columns;
    // cards_: 0 cost, 1 push, 2 readings, 3 orders, 4 profile, 5 signal. In the narrow tab only one
    // row is on screen; the cost of an order is in the tiles already, so the push comes first.
    static constexpr int kCfpThree[] = {0, 1, 2, 3, 4, 5};
    static constexpr int kCfpTwo[] = {1, 2, 0, 3, 4, 5};
    const int* order = columns == 3 ? kCfpThree : kCfpTwo;
    const int row_height = QFontMetrics(ui::fonts::font()).height() * 12;
    for (int i = 0; i < 3; ++i) {
        const bool used = i < 6 / columns;
        grid_->setRowMinimumHeight(i, used ? row_height : 0);
        grid_->setRowStretch(i, used ? 1 : 0);
        grid_->setColumnStretch(i, columns == 2 ? (i < 2 ? 1 : 0) : i == 1 ? 4 : 3);
    }
    for (int i = 0; i < 6; ++i) {
        QFrame* f = cards_.at(order[i]);
        grid_->removeWidget(f);
        grid_->addWidget(f, i / columns, i % columns);
    }
}

// ── Data ─────────────────────────────────────────────────────────────────────

void CryptoFlowPanel::set_market(const QString& symbol, bool contract) {
    if (symbol == symbol_ && contract == contract_market_)
        return;
    const QString old_quote = quote_;
    symbol_ = symbol;
    contract_market_ = contract;
    base_ = symbol.section(QLatin1Char('/'), 0, 0).toUpper();
    quote_ = pair_quote_ccy(symbol);
    if (quote_ != old_quote)
        order_value_typed_ = false; // 10,000 of another asset is another size
    drop_feed();
    retranslate();
}

void CryptoFlowPanel::drop_feed() {
    book_ = {};
    tape_.clear();
    looks_.clear();
    if (!order_value_typed_)
        order_value_ = kCfpNone;
}

void CryptoFlowPanel::reset() {
    drop_feed();
    candles_.clear();
    fee_ = kCfpNone;
    contract_ = {};
    if (isVisible())
        render(true);
}

void CryptoFlowPanel::set_notice(const QString& text) {
    if (notice_ == text)
        return;
    notice_ = text;
    if (isVisible())
        render(true);
}

void CryptoFlowPanel::set_book(const mm::Levels& bids, const mm::Levels& asks, qint64 now_ms) {
    const mm::Book book = mm::clean_book(bids, asks);
    if (!book.two_sided())
        return; // caught between two updates: the last whole one stays
    book_ = book;
    if (!looks_.isEmpty() && now_ms < looks_.last().ms)
        looks_.clear(); // the clock was set back
    if (looks_.isEmpty() || now_ms - looks_.last().ms >= OB_TICK_CAPTURE_MS) {
        if (looks_.size() >= kCfpMostLooks)
            looks_.remove(0, kCfpMostLooks / 10);
        looks_.append({now_ms, mm::mid_price(book_), fl::top_imbalance(book_)});
    }
    if (!std::isfinite(order_value_))
        order_value_ = cfp_usual_size(book_);
    data_changed();
}

void CryptoFlowPanel::add_print(const mm::Print& print, const QString& id) {
    if (tape_.add(print, id))
        data_changed();
}

void CryptoFlowPanel::set_candles(const QVector<FlowCandle>& candles) {
    candles_ = candles;
    data_changed();
}

void CryptoFlowPanel::add_candles(const QVector<FlowCandle>& candles) {
    for (const FlowCandle& c : candles) {
        if (!candles_.isEmpty() && candles_.last().ms == c.ms)
            candles_.last() = c;
        else if (candles_.isEmpty() || c.ms > candles_.last().ms)
            candles_.append(c);
    }
    if (candles_.size() > MAX_CANDLE_BUFFER)
        candles_.remove(0, candles_.size() - MAX_CANDLE_BUFFER);
    data_changed();
}

void CryptoFlowPanel::set_taker_fee(double fee) {
    fee_ = std::isfinite(fee) && fee >= 0 ? fee : kCfpNone;
    if (isVisible())
        render(true);
}

void CryptoFlowPanel::set_contract(const FlowContract& contract) {
    contract_ = contract;
    data_changed();
}

void CryptoFlowPanel::order_size_entered() {
    const double v = cfp_parse(size_edit_->text());
    if (std::isfinite(v)) {
        order_value_ = v;
        order_value_typed_ = true;
    } else {
        order_value_typed_ = false; // empty or unreadable: back to the size the book suggests
        order_value_ = book_.two_sided() ? cfp_usual_size(book_) : kCfpNone;
    }
    render(true);
}

// ── Drawing ──────────────────────────────────────────────────────────────────

void CryptoFlowPanel::data_changed() {
    if (queued_ || !isVisible())
        return; // showEvent() draws what came in meanwhile
    queued_ = true;
    // One batch hands over a book, bars and many prints: draw once, after all of them.
    QMetaObject::invokeMethod(
        this,
        [this]() {
            queued_ = false;
            if (!isVisible())
                return;
            if (!rest_drawn_.isValid() || rest_drawn_.elapsed() >= kCfpRestPaceMs)
                render(true);
            else if (book_drawn_.elapsed() >= kCfpBookPaceMs)
                render(false);
        },
        Qt::QueuedConnection);
}

void CryptoFlowPanel::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    render(true);
}

void CryptoFlowPanel::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    place_cards();
}

void CryptoFlowPanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void CryptoFlowPanel::render(bool everything) {
    const auto cost = [this](bool buy) {
        const mm::Fill f = mm::walk_value(book_, buy, order_value_);
        return f.complete ? f.cost_bps : kCfpNone;
    };
    reading_.cost = {order_value_, cost(true), cost(false)};
    reading_.fee_bps = fee_bps();
    reading_.beats_fee =
        std::fmin(fl::value_at_cost(book_, true, fee_bps()), fl::value_at_cost(book_, false, fee_bps()));
    if (everything) {
        reading_.flow = mm::flow_summary(tape_.prints());
        bucket_ms_ = fl::bucket_for(reading_.flow.span_ms);
        bars_ = mm::flow_bars(tape_.prints(), bucket_ms_);
        reading_.response = fl::price_response(bars_);
        sweeps_ = fl::largest_sweeps(tape_.prints(), kCfpOrders);
        QVector<mm::ProfileBar> bars;
        bars.reserve(candles_.size());
        for (const FlowCandle& c : std::as_const(candles_))
            bars.append({c.open, c.high, c.low, c.close, c.volume});
        profile_data_ = mm::volume_profile(bars);
        reading_.value_low = profile_data_.value_low();
        reading_.value_high = profile_data_.value_high();
        reading_.last = candles_.isEmpty() ? reading_.flow.last : candles_.last().close;
        reading_.funding_day = contract_market_ && contract_.funding_hours > 0
                                   ? contract_.funding * 100 * 24 / contract_.funding_hours
                                   : kCfpNone; // not reported: only the rate per payment is known
        const fl::SignalRule rule{.threshold = OB_IMBALANCE_BUY_THRESHOLD};
        reading_.scores = fl::score_signals(looks_, rule, false, {10, 30, 60});
        render_push();
        render_orders();
        render_profile();
        render_signal();
        rest_drawn_.start();
    }
    render_tiles();
    render_cost();
    if (everything)
        render_readings();
    book_drawn_.start();
}

QString CryptoFlowPanel::money(double value) const {
    return fmt::money(value, quote_, std::abs(value) >= 1'000 ? fmt::Compact::FromSettings : fmt::Compact::None);
}

QString CryptoFlowPanel::size_text(double value) const {
    return fmt::money(value, quote_, value >= 1'000 ? fmt::Compact::FromSettings : fmt::Compact::None,
                      cfp_size_decimals(value));
}

QString CryptoFlowPanel::amount(double base_units) const {
    const double size = std::abs(base_units);
    return size >= 10'000 ? fmt::compact(base_units) : fmt::quantity(base_units, size >= 100 ? 0 : size >= 1 ? 2 : 4);
}

QString CryptoFlowPanel::price(double value) const {
    return pair_price(value, symbol_);
}

void CryptoFlowPanel::render_tiles() {
    using Tone = ui::StatTile::Tone;
    const auto put = [this](const char* key, const QString& value, const QString& sub, Tone tone = Tone::Neutral) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_value(value);
        t->set_sub_label(sub);
        t->set_tone(tone);
    };
    const bool sized = std::isfinite(order_value_);
    // Without the currency: the tile's name has it.
    const auto plain = [](double v) { return v >= 10'000 ? fmt::compact(v) : fmt::number(v, v >= 1 ? 2 : 6); };
    const auto side = [&](const char* key, const QString& label, double book_bps) {
        tiles_->tile(QString::fromLatin1(key))->set_label(label);
        if (!sized || !book_.two_sided()) {
            put(key, fmt::placeholder(), QString());
        } else if (!std::isfinite(book_bps)) {
            put(key, fmt::placeholder(), tr("beyond the book"));
        } else if (std::isfinite(fee_)) {
            const double all = book_bps + fee_bps();
            put(key, cfp_cost(all),
                tr("= %1, fee %2").arg(plain(order_value_ * all / 10'000), cfp_share(fee_bps() / all)));
        } else {
            put(key, cfp_cost(book_bps), tr("= %1 before fees").arg(plain(order_value_ * book_bps / 10'000)));
        }
    };
    side("buy", sized ? tr("BUY %1").arg(size_text(order_value_)) : tr("COST TO BUY"), reading_.cost.buy_bps);
    side("sell", sized ? tr("SELL %1").arg(size_text(order_value_)) : tr("COST TO SELL"), reading_.cost.sell_bps);

    const mm::FlowSummary& flow = reading_.flow;
    if (flow.prints >= 40) {
        const double change = (flow.last / flow.first - 1) * 100;
        const double share = flow.buy_share();
        put("bought", cfp_share(share), tr("price %1").arg(fmt::pct(change)),
            share >= 0.55   ? Tone::Positive
            : share <= 0.45 ? Tone::Negative
                            : Tone::Neutral);
    } else {
        put("bought", fmt::placeholder(), tr("%1 of 40 trades").arg(flow.prints));
    }
    const double last = reading_.last;
    if (profile_data_.busiest >= 0 && last > 0) {
        const bool above = last > reading_.value_high;
        const bool below = last < reading_.value_low;
        // As many digits as tell the two ends apart.
        const double span = reading_.value_high - reading_.value_low;
        const int digits = std::max(0, 2 - static_cast<int>(std::floor(std::log10(span))));
        const auto from_here = [last](double level) { return fmt::pct((level / last - 1) * 100, 1); };
        put("area",
            above   ? tr("above")
            : below ? tr("below")
                    : tr("inside"),
            digits <= 4 ? QStringLiteral("%1 – %2").arg(fmt::number(reading_.value_low, digits),
                                                        fmt::number(reading_.value_high, digits))
                        // A price with eight decimals does not fit twice: say how far the ends are.
                        : tr("%1 to %2").arg(from_here(reading_.value_low), from_here(reading_.value_high)));
    } else {
        put("area", fmt::placeholder(), QString());
    }

    for (const char* key : {"funding", "gap"})
        tiles_->tile(QString::fromLatin1(key))->setVisible(contract_market_);
    if (!contract_market_)
        return;
    const double rate = contract_.funding;
    const bool per_day = std::isfinite(reading_.funding_day);
    tiles_->tile(QStringLiteral("funding"))->set_label(per_day ? tr("FUNDING A DAY") : tr("NEXT FUNDING"));
    if (per_day) {
        put("funding", fmt::pct(reading_.funding_day, 3),
            tr("%1 per %2 h").arg(fmt::pct(rate * 100, 4), QString::number(contract_.funding_hours)));
    } else {
        // How often it is paid is not reported, so there is no honest figure per day yet.
        put("funding", fmt::pct(rate * 100, 4),
            contract_.next_funding_ms > 0 ? tr("at %1").arg(cfp_time(contract_.next_funding_ms)) : tr("per payment"));
    }
    const double gap =
        contract_.mark > 0 && contract_.index > 0 ? (contract_.mark / contract_.index - 1) * 100 : kCfpNone;
    put("gap", fmt::pct(gap, 3), std::isfinite(gap) ? tr("index %1").arg(price(contract_.index)) : QString());
}

void CryptoFlowPanel::render_cost() {
    using Role = ui::ChartColorRole;
    if (!size_edit_->hasFocus()) {
        const QSignalBlocker quiet(size_edit_);
        size_edit_->setText(std::isfinite(order_value_) ? fmt::quantity(order_value_, 8) : QString());
    }
    cost_->clear_annotations();
    if (!book_.two_sided() || !std::isfinite(order_value_)) {
        cost_->set_series_data(cost_buy_, QVector<QPointF>{});
        cost_->set_series_data(cost_sell_, QVector<QPointF>{});
        cost_->set_state(ui::ChartState::Empty, notice_.isEmpty() ? tr("Waiting for the order book.") : notice_);
        return;
    }
    const double fee = std::isfinite(fee_) ? fee_bps() : 0;
    const double to_buy = cfp_depth(book_.asks);
    const double to_sell = cfp_depth(book_.bids);
    const double at = fl::ladder_position(order_value_);
    const double end = fl::ladder_position(std::max(to_buy, to_sell));
    const double left = std::min(end - 8, std::floor(at) - 1);
    const double right = std::max(end + (end - left) / 6, at + 0.5);
    double most = fee / 100;
    const auto line = [&](bool buy, double depth) {
        QVector<QPointF> out;
        constexpr int kCfpSamples = 120;
        out.reserve(kCfpSamples + 2);
        const auto add = [&](double position) {
            const mm::Fill f = mm::walk_value(book_, buy, std::min(fl::ladder_value(position), depth));
            const bool held = fl::ladder_value(position) <= depth * (1 + 1e-9);
            const double percent = held ? (f.cost_bps + fee) / 100 : kCfpNone;
            out.append({position, percent});
            most = std::fmax(most, percent);
        };
        for (int i = 0; i <= kCfpSamples; ++i)
            add(left + (right - left) * i / kCfpSamples);
        add(fl::ladder_position(depth));
        return out;
    };
    cost_->set_series_data(cost_buy_, line(true, to_buy));
    cost_->set_series_data(cost_sell_, line(false, to_sell));
    cost_->set_y_range(0, ui::TimeSeriesChart::Axis::Left, 0, most > 0 ? most * 1.12 : 1);
    if (std::isfinite(fee_))
        cost_->add_hline(fee / 100, tr("fee %1").arg(cfp_cost(fee)), Role::Muted);
    cost_->add_band(end, right, Role::Muted);
    const auto mark = [&](int series, double bps) {
        if (std::isfinite(bps))
            cost_->add_marker({.x = at,
                               .series = series,
                               .kind = ui::ChartMarkerKind::Custom,
                               .tooltip = tr("%1 costs %2").arg(size_text(order_value_), cfp_cost(bps + fee)),
                               .color = Role::Accent});
    };
    mark(cost_buy_, reading_.cost.buy_bps);
    mark(cost_sell_, reading_.cost.sell_bps);
    cost_->set_state(ui::ChartState::Ready);
}

void CryptoFlowPanel::render_push() {
    push_->clear_annotations();
    if (bars_.size() < 2) {
        push_->set_series_data(push_price_, QVector<QPointF>{});
        push_->set_series_data(push_total_, QVector<QPointF>{});
        push_->set_state(ui::ChartState::Empty, notice_.isEmpty() ? tr("Waiting for trades.") : notice_);
        push_header_->set_badge(QString());
        return;
    }
    QVector<QPointF> price_line;
    QVector<QPointF> total;
    price_line.reserve(bars_.size());
    total.reserve(bars_.size());
    double sum = 0;
    for (const mm::FlowBar& b : std::as_const(bars_)) {
        sum += b.delta();
        price_line.append({double(b.from_ms), b.last});
        total.append({double(b.from_ms), sum});
    }
    push_->set_series_data(push_price_, price_line);
    push_->set_series_data(push_total_, total);
    for (const fl::Sweep& s : sweeps_.mid(0, kCfpMarkedOrders)) {
        push_->add_marker({.x = double(s.ms - s.ms % bucket_ms_),
                           .series = push_price_,
                           .kind = ui::ChartMarkerKind::Custom,
                           .tooltip = (s.buy ? tr("%1 bought at %2, %3") : tr("%1 sold at %2, %3"))
                                          .arg(money(s.value), price(s.average), cfp_time(s.ms, true)),
                           .color = s.buy ? ui::ChartColorRole::Positive : ui::ChartColorRole::Negative});
    }
    push_->set_state(ui::ChartState::Ready);
    push_header_->set_badge(
        tr("since %1, trades: %2").arg(cfp_time(bars_.first().from_ms), fmt::number(reading_.flow.prints, 0)));
}

void CryptoFlowPanel::render_orders() {
    orders_wait_->setText(notice_.isEmpty() ? tr("Waiting for trades.") : notice_);
    orders_stack_->setCurrentWidget(sweeps_.isEmpty() ? static_cast<QWidget*>(orders_wait_) : orders_);
    orders_header_->set_badge(sweeps_.isEmpty() ? QString() : tr("in %1").arg(quote_));
    const int rows = static_cast<int>(sweeps_.size());
    if (orders_->rowCount() != rows)
        orders_->setRowCount(rows);
    const double largest = sweeps_.isEmpty() ? 0 : sweeps_.first().value;
    order_bar_->set_range(-largest, largest); // sold to the left, bought to the right, on one scale
    const auto cell = [this](int r, int c, const QString& text, Qt::Alignment side) {
        QTableWidgetItem* it = orders_->item(r, c);
        if (!it) {
            it = new QTableWidgetItem;
            orders_->setItem(r, c, it);
        }
        it->setText(text);
        it->setTextAlignment(side | Qt::AlignVCenter);
        return it;
    };
    for (int r = 0; r < rows; ++r) {
        const fl::Sweep& s = sweeps_.at(r);
        cell(r, 0, cfp_time(s.ms, true), Qt::AlignLeft);
        cell(r, 1, s.buy ? tr("Buy") : tr("Sell"), Qt::AlignLeft)
            ->setForeground(QColor(s.buy ? ui::colors::POSITIVE() : ui::colors::NEGATIVE()));
        const QString tip = (s.buy ? tr("Bought %1 %2 from %3 resting orders") : tr("Sold %1 %2 to %3 resting orders"))
                                .arg(amount(s.amount), base_, QString::number(s.prints));
        cell(r, 2,
             s.value >= 1'000 ? fmt::compact(s.value, fmt::Compact::FromSettings, quote_) : fmt::quantity(s.value, 4),
             Qt::AlignRight)
            ->setToolTip(tip);
        QTableWidgetItem* size = cell(r, 3, QString(), Qt::AlignHCenter);
        size->setData(Qt::UserRole, s.buy ? s.value : -s.value);
        size->setToolTip(tip);
        cell(r, 4, price(s.average), Qt::AlignRight);
        const double then = s.buy ? s.after_bps : -s.after_bps; // the price itself, not the order's point of view
        QTableWidgetItem* after = cell(r, 5, fmt::pct(then / 100, 3), Qt::AlignRight);
        after->setForeground(QColor(then > 0   ? ui::colors::POSITIVE()
                                    : then < 0 ? ui::colors::NEGATIVE()
                                               : ui::colors::TEXT_SECONDARY()));
    }
}

void CryptoFlowPanel::render_profile() {
    if (profile_data_.busiest < 0) {
        profile_->clear();
        profile_->set_state(ui::PaintedChart::Empty,
                            notice_.isEmpty() ? tr("Needs ten candles with volume.") : notice_);
        profile_header_->set_badge(QString());
        return;
    }
    QVector<double> closes;
    closes.reserve(candles_.size());
    for (const FlowCandle& c : std::as_const(candles_))
        closes.append(c.close);
    const qint64 from = candles_.first().ms;
    const qint64 to = candles_.last().ms;
    const auto when = [&](qint64 ms) { return fmt::axis_label(ms / 1'000, (to - from) / 1'000); };
    profile_->set_prices(closes, when(from), when(to));
    QVector<ui::ProfileRow> rows;
    rows.reserve(profile_data_.bins.size());
    for (const mm::ProfileBin& b : std::as_const(profile_data_.bins))
        rows.append({b.low, b.high, b.up, b.down});
    profile_->set_profile(rows, profile_data_.busiest, profile_data_.value_first, profile_data_.value_last);
    const double total = profile_data_.total;
    profile_->set_volume_formatter([total](double v) { return fmt::pct(total > 0 ? v / total * 100 : 0, 1, false); });
    profile_->clear_levels();
    profile_->add_level(reading_.last, tr("Last"), ui::ChartColorRole::Text);
    profile_->set_state(ui::PaintedChart::Ready);
    profile_header_->set_badge(tr("candles: %1").arg(candles_.size()));
}

void CryptoFlowPanel::render_signal() {
    using Tone = ui::RangeRow::Tone;
    const fl::SignalRule rule{.threshold = OB_IMBALANCE_BUY_THRESHOLD};
    QVector<ui::RangeRow> rows;
    const auto add = [&](const QVector<fl::SignalScore>& scores, bool strong) {
        for (const fl::SignalScore& s : scores) {
            ui::RangeRow r;
            r.label = (strong ? tr("Strong, %1 s") : tr("All, %1 s")).arg(s.horizon_s);
            r.id = r.label;
            if (s.enough()) {
                r.low = r.box_low = s.low * 100;
                r.high = r.box_high = s.high * 100;
                r.mid = s.base * 100;
                r.current = s.hit() * 100;
                r.tone = s.better() ? Tone::Accent : s.worse() ? Tone::Caution : Tone::Neutral;
                r.value_text = cfp_share(s.hit());
                r.note = QString::number(s.separate);
                r.details = {{tr("Right"), tr("%1 of %2").arg(s.right).arg(s.given)},
                             {tr("Luck alone"), cfp_share(s.base)},
                             {tr("Average move its way"), fmt::pct(s.move_bps / 100, 3)}};
            } else {
                r.value_text = fmt::placeholder();
                r.note = tr("%1 of 20").arg(s.separate);
            }
            rows.append(r);
        }
    };
    if (!looks_.isEmpty()) {
        add(reading_.scores, false);
        add(fl::score_signals(looks_, rule, true, {10, 30, 60}), true);
    }
    signal_->set_rows(rows);
    signal_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                       notice_.isEmpty() ? tr("Waiting for the order book.") : notice_);
    signal_header_->set_badge(looks_.isEmpty() ? QString() : tr("since %1").arg(cfp_time(looks_.first().ms)));
}

QString CryptoFlowPanel::sentence(const fl::FlowFact& f, QString* basis) const {
    using Kind = fl::FlowFact::Kind;
    const mm::FlowSummary& flow = reading_.flow;
    const auto bought = [&]() {
        return tr("%1 of the volume was bought at the market.").arg(cfp_share(flow.buy_share()));
    };
    const auto stretch = [this]() {
        return bucket_ms_ < 60'000 ? tr("%1 s").arg(bucket_ms_ / 1'000) : tr("%1 min").arg(bucket_ms_ / 60'000);
    };
    switch (f.kind) {
        case Kind::PushWorks:
            *basis = bought();
            return (f.n > 0 ? tr("Buyers push and the price follows: %1.")
                            : tr("Sellers push and the price follows: %1."))
                .arg(fmt::pct(f.a));
        case Kind::PushAbsorbed:
            *basis = f.n > 0 ? tr("Resting sell orders take the buying. %1").arg(bought())
                             : tr("Resting buy orders take the selling. %1").arg(bought());
            return (f.n > 0 ? tr("Buyers push, but the price does not follow: %1.")
                            : tr("Sellers push, but the price does not follow: %1."))
                .arg(fmt::pct(f.a));
        case Kind::NoPush:
            *basis = bought();
            return tr("Neither side pushes; the price moved %1.").arg(fmt::pct(f.a));
        case Kind::LargeAgainst:
            *basis = tr("Trades of %1 %2 and more, the largest twentieth of all.").arg(amount(f.b), base_);
            return (f.n > 0 ? tr("The largest trades lean the other way: %1 of their volume was bought.")
                            : tr("The largest trades lean the other way: %1 of their volume was sold."))
                .arg(cfp_share(f.a));
        case Kind::FlowDrives:
            *basis = tr("Fitted over %1 stretches of %2; it explains %3 of the movement.")
                         .arg(QString::number(f.n), stretch(), cfp_share(f.b));
            return tr("It takes about %1 %2 more bought than sold to move the price by 0.01%.")
                .arg(amount(1 / f.a), base_);
        case Kind::FlowIrrelevant:
            *basis = tr("Fitted over %1 stretches of %2.").arg(QString::number(f.n), stretch());
            return tr("Trades on this venue explain only %1 of the price movement.").arg(cfp_share(f.b));
        case Kind::ThinSide:
            *basis = tr("In the book alone: %1 to buy, %2 to sell.")
                         .arg(cfp_cost(reading_.cost.buy_bps), cfp_cost(reading_.cost.sell_bps));
            return (f.n > 0 ? tr("The sell side of the book is thin: buying costs %1 times as much as selling.")
                            : tr("The buy side of the book is thin: selling costs %1 times as much as buying."))
                .arg(fmt::number(f.a, 1));
        case Kind::BookBeatsFee:
            *basis = tr("On the thinner side of the book, at this moment.");
            return tr("From about %1 on, the book costs more than the fee.").arg(money(f.a));
        case Kind::OutsideValue:
            *basis = tr("That range holds 70% of the volume of the loaded candles.");
            return f.n > 0 ? tr("The price is above the range where most volume was traded.")
                           : tr("The price is below the range where most volume was traded.");
        case Kind::FundingHeavy:
            *basis = tr("At the present rate, which changes with every payment.");
            return (f.n > 0 ? tr("Holding a long costs %1 a day in funding.")
                            : tr("Holding a short costs %1 a day in funding."))
                .arg(fmt::pct(f.a, 2, false));
        case Kind::SignalNoBetter:
        case Kind::SignalBetter:
        case Kind::SignalWorse: {
            const fl::SignalScore& s = reading_.scores.at(f.n);
            const QString record = tr("%1 s later it was right %2 of the time; luck alone gives %3.")
                                       .arg(QString::number(s.horizon_s), cfp_share(f.a), cfp_share(f.b));
            if (f.kind == Kind::SignalNoBetter) {
                *basis = record;
                return tr("The book's BUY / SELL signal has been no better than luck so far.");
            }
            const double round_trip = 2 * reading_.fee_bps + mm::spread_bps(book_);
            *basis = record;
            if (f.kind == Kind::SignalWorse)
                return tr("The book's BUY / SELL signal has been wrong more often than luck so far.");
            if (std::isfinite(round_trip))
                *basis += QLatin1Char(' ') + tr("The price went its way by %1; in and out costs %2.")
                                                 .arg(fmt::pct(s.move_bps / 100, 3), cfp_cost(round_trip));
            return tr("The book's BUY / SELL signal has been right more often than luck so far.");
        }
    }
    return {};
}

void CryptoFlowPanel::render_readings() {
    using Kind = fl::FlowFact::Kind;
    using Tone = ui::Insight::Tone;
    QVector<ui::Insight> out;
    const QVector<fl::FlowFact> facts = fl::flow_facts(reading_);
    for (const fl::FlowFact& f : facts) {
        ui::Insight i;
        i.weight = f.weight;
        i.headline = sentence(f, &i.detail);
        switch (f.kind) {
            case Kind::PushWorks:
                i.tone = f.n > 0 ? Tone::Up : Tone::Down;
                break;
            case Kind::PushAbsorbed:
            case Kind::ThinSide:
            case Kind::FundingHeavy:
            case Kind::SignalWorse:
                i.tone = Tone::Caution;
                break;
            case Kind::NoPush:
            case Kind::LargeAgainst:
            case Kind::FlowDrives:
            case Kind::FlowIrrelevant:
            case Kind::BookBeatsFee:
            case Kind::OutsideValue:
            case Kind::SignalBetter:
            case Kind::SignalNoBetter:
                break;
        }
        out.append(i);
    }
    readings_->set_insights(out);
    readings_->set_empty_text(!notice_.isEmpty() ? notice_ : tr("The readings follow after 40 trades."));
}

void CryptoFlowPanel::retranslate() {
    const auto tile = [this](const char* key, const QString& label, const QString& tip) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(label);
        t->set_tooltip_text(tip);
    };
    const QString cost_tip =
        tr("A market order of this size walked through the book on screen: its average price against "
           "the middle of bid and ask, plus the taker fee.");
    tile("buy", tr("COST TO BUY"), cost_tip);
    tile("sell", tr("COST TO SELL"), cost_tip);
    tile("bought", tr("BOUGHT AT MARKET"),
         tr("Share of the traded volume where the buyer took a resting offer. The rest was sold into resting bids."));
    tile("area", tr("WHERE MOST TRADED"),
         tr("Where the price stands against the range that holds 70% of the volume of the loaded candles."));
    tile("funding", tr("FUNDING A DAY"),
         tr("What longs pay to shorts (positive) or receive (negative) per day, at the present rate."));
    tile("gap", tr("MARK VS INDEX"), tr("How far the contract trades above or below the spot index it follows."));

    cost_header_->set_title(tr("Cost of an order"));
    push_header_->set_title(tr("Who pushes the price"));
    readings_header_->set_title(tr("What stands out"));
    orders_header_->set_title(tr("Largest orders"));
    profile_header_->set_title(tr("Volume by price"));
    signal_header_->set_title(tr("The book's signal"));
    size_label_->setText(tr("Order, %1").arg(quote_.isEmpty() ? tr("quote asset") : quote_));
    size_edit_->setToolTip(tr("Order value in the quote asset, for example 25,000 or 25k. Only for this estimate."));
    size_edit_->setAccessibleName(tr("Order value for the cost estimate"));

    cost_->set_series_name(cost_buy_, tr("Buy"));
    cost_->set_series_name(cost_sell_, tr("Sell"));
    cost_->set_series_name(cost_beyond_, tr("beyond the visible book"));
    cost_->setAccessibleName(tr("Cost of a market order by size"));
    push_->set_series_name(push_price_, tr("Price"));
    push_->set_series_name(push_total_, tr("Bought minus sold"));
    push_->set_pane_title(push_total_pane_, tr("Bought minus sold at the market, %1").arg(base_));
    push_->setAccessibleName(tr("Price, and the volume bought minus sold at the market"));
    readings_->setAccessibleName(tr("What stands out"));
    orders_->setHorizontalHeaderLabels({tr("Time"), tr("Side"), tr("Size"), QString(), tr("Price"), tr("1 min later")});
    for (const int c : {0, 1})
        orders_->horizontalHeaderItem(c)->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    for (const int c : {2, 4, 5})
        orders_->horizontalHeaderItem(c)->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    orders_->horizontalHeaderItem(5)->setToolTip(tr("What the price did in the minute after the order."));
    orders_->setAccessibleName(tr("Largest orders at the market and the price a minute later"));
    profile_->setAccessibleName(tr("Price and volume by price"));
    signal_->set_headings(tr("Signal, after"), tr("Luck (bar), signal (dot)"), tr("Right"), tr("Tries"));
    signal_->set_range_names(tr("Luck alone"), tr("19 of 20 lucky ones"));
    signal_->setAccessibleName(tr("Hit rate of the order book's signal against luck"));
    render(true);
}

} // namespace fincept::screens::crypto
