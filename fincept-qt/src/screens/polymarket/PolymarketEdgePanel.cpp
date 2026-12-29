#include "screens/polymarket/PolymarketEdgePanel.h"

#include "screens/polymarket/PolymarketOfferChart.h"
#include "ui/charts/BarChart.h"
#include "ui/charts/RangeRows.h"
#include "ui/charts/ScatterChart.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/FlowLayout.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/KpiStrip.h"
#include "ui/widgets/PanelHeader.h"
#include "ui/widgets/StatTile.h"

#include <QDoubleSpinBox>
#include <QEvent>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens::polymarket {

namespace fmt = fincept::ui::formatting;
namespace pred = fincept::services::prediction;
namespace colors = fincept::ui::colors;

namespace {

constexpr int kPmepMostAnswers = 40; // rows of the event list; a longer list is cut where the chances are tiny
constexpr double kPmepTiny = 0.005;

QString pmep_sheet() {
    return QStringLiteral("#pmepRoot{background:%1;}#pmepCard{background:%2;border:1px solid %3;}"
                          "QScrollArea#pmepScroll{background:transparent;border:none;}"
                          "QWidget#pmepBody{background:transparent;}"
                          "QLabel#pmepQuestion{color:%4;background:transparent;font-size:%5px;font-weight:600;}"
                          "QLabel#pmepLabel{color:%6;background:transparent;font-size:%7px;}"
                          "QLabel#pmepNote{color:%8;background:transparent;font-size:%7px;padding:5px 10px 0 9px;}")
               .arg(colors::BG_BASE(), colors::BG_SURFACE(), colors::BORDER_DIM(), colors::TEXT_PRIMARY(),
                    ui::fonts::px(-1), colors::TEXT_SECONDARY(), ui::fonts::px(-3), colors::TEXT_TERTIARY()) +
           QStringLiteral("QPushButton#pmepSide{color:%1;background:%2;border:1px solid %3;padding:4px 14px;"
                          "font-size:%4px;font-weight:600;}"
                          "QPushButton#pmepSide:hover{color:%5;}"
                          "QPushButton#pmepSide:checked{color:%6;border-color:%6;background:%7;}")
               .arg(colors::TEXT_SECONDARY(), colors::BG_BASE(), colors::BORDER_MED(), ui::fonts::px(-3),
                    colors::TEXT_PRIMARY(), colors::AMBER(), colors::ACCENT_BG());
}

QString pmep_chance(double v) {
    return fmt::pct(v * 100, 1, false);
}

QString pmep_count(double v) {
    if (std::abs(v) >= 1e6)
        return fmt::compact(v);
    return std::abs(v) < 100 ? fmt::quantity(v, 1) : fmt::number(v, 0);
}

/// The form of ExchangePresentation ("USDC 1.23M"), in full below 100,000.
QString pmep_money(double v, const QString& currency) {
    return std::abs(v) >= 1e5 ? fmt::money(v, currency, fmt::Compact::FromSettings) : fmt::money(v, currency);
}

/// A name for a place with little room.
QString pmep_short(const QString& name, const QFont& font, int width) {
    return QFontMetrics(font).elidedText(name, Qt::ElideRight, width);
}

/// For a line with little room: "18.2K".
QString pmep_brief(double v) {
    return std::abs(v) >= 1e4 ? fmt::compact(v) : pmep_count(v);
}

/// Shortens `text` for a label that must stay on one line and keeps the whole of it in the tooltip.
void pmep_elide(QLabel* label, const QString& text, int width) {
    label->setText(QFontMetrics(label->font()).elidedText(text, Qt::ElideRight, std::max(40, width)));
    label->setToolTip(label->text() == text ? QString() : text);
}

} // namespace

PolymarketEdgePanel::PolymarketEdgePanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("pmepRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(pmep_sheet()); // the only sheet, before any child exists

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(4, 4, 4, 4);
    root->setSpacing(4);
    build_order_row(root);
    tiles_ = new ui::KpiStrip(this);
    tiles_->set_min_tile_width(190);
    for (const char* key : {"market", "even", "right", "until", "edge", "kelly"})
        tiles_->add_tile(QString::fromLatin1(key), QString());
    root->addWidget(tiles_);

    // The order and its figures stay; the rest scrolls when the page is too low for it.
    auto* scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("pmepScroll"));
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* body = new QWidget;
    body->setObjectName(QStringLiteral("pmepBody"));
    grid_ = new QGridLayout(body);
    grid_->setContentsMargins(0, 0, 0, 0);
    grid_->setSpacing(4);
    scroll->setWidget(body);
    root->addWidget(scroll, 1);

    const auto card = [body](ui::PanelHeader** header, QVBoxLayout** inner) {
        auto* frame = new QFrame(body);
        frame->setObjectName(QStringLiteral("pmepCard"));
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), frame);
        v->addWidget(*header);
        *inner = v;
        return frame;
    };
    const auto note = [](QWidget* in) {
        auto* label = new QLabel(in);
        label->setObjectName(QStringLiteral("pmepNote"));
        label->setIndent(0);
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        return label;
    };
    const auto scroller = [](QWidget* in, QWidget* content) {
        auto* area = new QScrollArea(in);
        area->setObjectName(QStringLiteral("pmepScroll"));
        area->setWidgetResizable(true);
        area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        area->setWidget(content);
        return area;
    };

    QVBoxLayout* inner = nullptr;
    event_card_ = card(&event_header_, &inner);
    event_note_ = note(event_card_);
    event_note_->setTextFormat(Qt::PlainText);
    inner->addWidget(event_note_);
    event_rows_ = new ui::RangeRows;
    event_rows_->set_scale(ui::RangeRows::Scale::Shared);
    event_rows_->set_value_formatter([](double v) { return fmt::pct(v, 0, false); });
    inner->addWidget(scroller(event_card_, event_rows_), 1);
    connect(event_rows_, &ui::RangeRows::row_clicked, this, [this](const QString& id) {
        if (id != market_.id)
            emit question_selected(id);
    });

    offers_card_ = card(&offers_header_, &inner);
    offers_ = new PolymarketOfferChart(offers_card_);
    inner->addWidget(offers_, 1);

    flow_card_ = card(&flow_header_, &inner);
    flow_legend_ = note(flow_card_);
    flow_legend_->setTextFormat(Qt::RichText);
    flow_legend_->setWordWrap(true);
    inner->addWidget(flow_legend_);
    flow_ = new ui::ScatterChart(flow_card_);
    flow_->set_color_clamp(1);
    flow_->set_max_labels(3);
    inner->addWidget(flow_, 1);

    holders_card_ = card(&holders_header_, &inner);
    holders_box_ = new QBoxLayout(QBoxLayout::TopToBottom);
    holders_box_->setContentsMargins(4, 4, 4, 0);
    holders_box_->setSpacing(4);
    inner->addLayout(holders_box_, 1);
    holder_shares_ = new ui::BarChart(holders_card_);
    holder_shares_->set_orientation(Qt::Horizontal);
    holder_shares_->set_mode(ui::BarChart::Mode::Stacked);
    holder_shares_->set_show_values(true);
    holder_shares_->set_value_formatter([](double v) { return fmt::pct(v, 0, false); });
    holders_box_->addWidget(holder_shares_, 3);
    holder_entries_ = new ui::RangeRows(holders_card_);
    holder_entries_->set_scale(ui::RangeRows::Scale::Shared);
    holder_entries_->set_axis_range(0, 100);
    holder_entries_->set_value_formatter([](double v) { return fmt::pct(v, 0, false); });
    holders_box_->addWidget(holder_entries_, 2);

    readings_card_ = card(&readings_header_, &inner);
    auto* list_body = new QWidget;
    list_body->setObjectName(QStringLiteral("pmepBody"));
    auto* lines = new QVBoxLayout(list_body);
    lines->setContentsMargins(0, 2, 0, 2);
    readings_ = new ui::InsightList(list_body);
    lines->addWidget(readings_);
    lines->addStretch(1);
    inner->addWidget(scroller(readings_card_, list_body), 1);

    fmt::on_format_changed(this, [this]() { refresh(All); });
    // Some marks carry colours of the theme that was active when they were set.
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this, [this]() { refresh(All); });
    place_cards();
    retranslate();
}

void PolymarketEdgePanel::build_order_row(QBoxLayout* into) {
    auto* frame = new QFrame(this);
    frame->setObjectName(QStringLiteral("pmepCard"));
    auto* v = new QVBoxLayout(frame);
    v->setContentsMargins(12, 8, 12, 8);
    v->setSpacing(6);
    question_ = new QLabel(frame);
    question_->setObjectName(QStringLiteral("pmepQuestion"));
    question_->setTextFormat(Qt::PlainText);
    question_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    auto* top = new QHBoxLayout;
    top->setSpacing(12);
    top->addWidget(question_, 1);
    order_note_ = new QLabel(frame);
    order_note_->setObjectName(QStringLiteral("pmepLabel"));
    order_note_->setTextFormat(Qt::PlainText);
    top->addWidget(order_note_);
    v->addLayout(top);

    // Wraps on a narrow page instead of widening it.
    auto* row = new ui::FlowLayout(nullptr, 6, 6);
    v->addLayout(row);
    const auto side = [this, frame, row](bool first) {
        auto* b = new QPushButton(frame);
        b->setObjectName(QStringLiteral("pmepSide"));
        b->setCheckable(true);
        b->setAutoExclusive(true);
        b->setChecked(first == buy_first_);
        b->setCursor(Qt::PointingHandCursor);
        row->addWidget(b);
        b->setMinimumHeight(QFontMetrics(ui::fonts::font()).height() + 12); // as tall as the fields beside it
        connect(b, &QPushButton::clicked, this, [this, first]() { set_order(first, contracts_); });
        return b;
    };
    first_button_ = side(true);
    second_button_ = side(false);
    // A field and its name stay together.
    const auto field = [frame, row](QLabel** name, QDoubleSpinBox* edit) {
        auto* pair = new QWidget(frame);
        pair->setObjectName(QStringLiteral("pmepBody"));
        auto* h = new QHBoxLayout(pair);
        h->setContentsMargins(10, 0, 0, 0);
        h->setSpacing(6);
        *name = new QLabel(pair);
        (*name)->setObjectName(QStringLiteral("pmepLabel"));
        (*name)->setTextFormat(Qt::PlainText);
        (*name)->setBuddy(edit);
        h->addWidget(*name);
        h->addWidget(edit);
        row->addWidget(pair);
    };
    contracts_edit_ = new QDoubleSpinBox(frame);
    contracts_edit_->setDecimals(0);
    contracts_edit_->setRange(1, 10'000'000);
    contracts_edit_->setStepType(QAbstractSpinBox::AdaptiveDecimalStepType);
    contracts_edit_->setGroupSeparatorShown(true);
    contracts_edit_->setValue(contracts_);
    field(&contracts_label_, contracts_edit_);
    connect(contracts_edit_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        contracts_ = v;
        refresh(Trade);
    });
    estimate_edit_ = new QDoubleSpinBox(frame);
    estimate_edit_->setDecimals(1);
    estimate_edit_->setRange(0, 99.9); // 0 = none entered
    estimate_edit_->setSuffix(QStringLiteral("%"));
    field(&estimate_label_, estimate_edit_);
    connect(estimate_edit_, &QDoubleSpinBox::valueChanged, this, [this](double v) {
        const double chance = v > 0 ? v / 100 : pred::kNoOdds;
        estimate_ = buy_first_ ? chance : 1 - chance;
        refresh(Trade);
    });
    into->addWidget(frame);
}

// ── Data in ──────────────────────────────────────────────────────────────────

void PolymarketEdgePanel::set_market(const EdgeMarket& market) {
    const bool other = market.id != market_.id;
    const bool moved = !(market.price == market_.price);
    market_ = market;
    if (other) {
        event_title_.clear();
        questions_.clear();
        exclusivity_ = pred::Exclusivity::Unknown;
        book_ = {};
        fee_ = {};
        trades_.clear();
        holders_.clear();
        open_interest_ = pred::kNoOdds;
        has_book_ = has_trades_ = has_holders_ = has_event_ = false;
        estimate_ = pred::kNoOdds;
        buy_first_ = true;
    } else if (moved) {
        for (pred::EventQuestion& q : questions_) {
            if (q.id == market_.id && std::isfinite(market_.price))
                q.chance = market_.price;
        }
    }
    place_cards();
    refresh(other ? int(All) : int(Event) | int(Trade) | int(Holders));
}

void PolymarketEdgePanel::set_event(const QString& title, const QVector<pred::EventQuestion>& questions,
                                    pred::Exclusivity exclusivity) {
    event_title_ = title;
    questions_ = questions;
    exclusivity_ = exclusivity;
    has_event_ = true;
    place_cards();
    refresh(Event);
}

void PolymarketEdgePanel::set_book(const pred::PredictionOrderBook& book) {
    book_ = book;
    has_book_ = true;
    refresh(Trade);
}

void PolymarketEdgePanel::set_fee(const pred::TradingFee& fee) {
    fee_ = fee;
    refresh(Trade);
}

void PolymarketEdgePanel::set_trades(const QVector<pred::PredictionTrade>& trades) {
    trades_ = trades;
    has_trades_ = true;
    refresh(Flow);
}

void PolymarketEdgePanel::set_holders(const QVector<pred::HolderPosition>& holders) {
    holders_ = holders;
    has_holders_ = true;
    refresh(Holders);
}

void PolymarketEdgePanel::set_open_interest(double contracts) {
    open_interest_ = contracts;
    refresh(Holders);
}

void PolymarketEdgePanel::set_order(bool first, double contracts) {
    buy_first_ = first;
    contracts_ = contracts;
    refresh(Trade);
}

void PolymarketEdgePanel::set_estimate(double chance) {
    estimate_ = chance;
    refresh(Trade);
}

// ── Working out and drawing ──────────────────────────────────────────────────

void PolymarketEdgePanel::refresh(int parts) {
    pending_ |= parts;
    if (!isVisible())
        return;
    // The trades are shown by their age, which goes on without new ones.
    if (has_trades_ && QDateTime::currentMSecsSinceEpoch() - view_.now_ms > 60'000)
        pending_ |= Flow;
    const int now = std::exchange(pending_, 0);
    work_out(now);
    render_order();
    render_tiles();
    if (now & Event)
        render_event();
    if (now & Trade)
        render_offers();
    if (now & Flow)
        render_flow();
    if (now & Holders)
        render_holders();
    render_readings();
}

void PolymarketEdgePanel::work_out(int parts) {
    view_.now_ms = QDateTime::currentMSecsSinceEpoch();
    view_.price = market_.price;
    if (parts & Trade) {
        steps_ = pred::offer_steps(book_, buy_first_, fee_);
        view_.first = buy_first_;
        view_.chance = buy_first_ ? estimate_ : 1 - estimate_;
        view_.cost = has_book_ ? pred::trade_cost(book_, buy_first_, contracts_, fee_) : pred::TradeCost{};
        view_.exit = pred::exit_value(book_, buy_first_, view_.cost.filled, fee_);
        view_.worth = pred::worth_buying(steps_, view_.chance);
        view_.days = pred::holding_return(view_.cost, QDateTime::currentDateTimeUtc(), market_.ends).days;
    }
    if (parts & Event)
        view_.board = questions_.size() > 1 ? pred::event_board(questions_, exclusivity_, QDate::currentDate())
                                            : pred::EventBoard{};
    if (parts & Flow)
        view_.flow = pred::trade_flow(trades_, market_.first, market_.second);
    if (parts & Holders)
        view_.holders = pred::holder_read(holders_, open_interest_);
}

void PolymarketEdgePanel::render_order() {
    order_note_->setText(!fee_.known     ? tr("Fee not known: not included")
                         : fee_.rate > 0 ? tr("Fee included")
                                         : tr("No fee"));
    fit_question();
    const int room = std::clamp((width() - 590) / 3, 110, 320); // for each of the three names in the row
    for (const bool first : {true, false}) {
        QPushButton* b = first ? first_button_ : second_button_;
        const QString full = tr("Buy %1").arg(side_name(first));
        b->setText(tr("Buy %1").arg(pmep_short(side_name(first), b->font(), room)));
        b->setToolTip(b->text() == full ? QString() : full);
        b->setAccessibleName(full);
    }
    (buy_first_ ? first_button_ : second_button_)->setChecked(true);
    const QString side = side_name(buy_first_);
    estimate_label_->setText(tr("My chance for %1").arg(pmep_short(side, estimate_label_->font(), room)));
    estimate_edit_->setAccessibleName(tr("My chance for %1").arg(side));
    {
        const QSignalBlocker quiet_a(contracts_edit_);
        const QSignalBlocker quiet_b(estimate_edit_);
        if (contracts_edit_->value() != contracts_)
            contracts_edit_->setValue(contracts_);
        const double own = std::isfinite(view_.chance) ? view_.chance * 100 : 0;
        if (std::abs(estimate_edit_->value() - own) >= 0.05)
            estimate_edit_->setValue(own);
    }
}

void PolymarketEdgePanel::fit_question() {
    pmep_elide(question_, market_.question, width() - 50 - order_note_->sizeHint().width());
}

void PolymarketEdgePanel::render_tiles() {
    using Tone = ui::StatTile::Tone;
    const pred::TradeCost& c = view_.cost;
    const QString none = fmt::placeholder();
    const QString no_offer = market_.closed ? tr("trading has ended")
                             : has_book_    ? tr("nothing on offer")
                                            : tr("no order book yet");
    const bool priced = c.filled > 0;
    const auto put = [this](const char* key, const QString& value, const QString& sub, Tone tone = Tone::Neutral) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_value(value);
        t->set_sub_label(sub);
        t->set_tone(tone);
    };

    // The middle of the book for the chosen side; the last known price while one side of it is empty.
    const auto offers = pred::offer_steps(book_, buy_first_, {});
    const auto counter = pred::offer_steps(book_, !buy_first_, {});
    const double offer = offers.isEmpty() ? pred::kNoOdds : offers.first().price;
    const double bid = counter.isEmpty() ? pred::kNoOdds : 1 - counter.first().price;
    const double middle = (offer + bid) / 2;
    const double known = buy_first_ ? market_.price : 1 - market_.price;
    const double says = std::isfinite(middle) ? middle : known;
    tiles_->tile(QStringLiteral("market"))->set_label(tr("CHANCE OF %1").arg(side_name(buy_first_).toUpper()));
    put("market", std::isfinite(says) ? pmep_chance(says) : none,
        std::isfinite(middle) ? tr("bid %1, offer %2").arg(pmep_chance(bid), pmep_chance(offer))
        : std::isfinite(says) ? tr("last known price")
                              : QString());

    const double even = c.break_even();
    const double fee = std::isfinite(c.fee) && priced ? c.fee / c.filled : pred::kNoOdds;
    put("even", priced ? pmep_chance(even) : none,
        !priced              ? no_offer
        : std::isfinite(fee) ? tr("price %1, fee %2").arg(pmep_chance(c.average()), fmt::pp(fee * 100, 1, false))
                             : tr("price %1, without the fee").arg(pmep_chance(c.average())),
        even >= 1 ? Tone::Danger : Tone::Neutral);
    put("right",
        !priced            ? none
        : c.if_right() > 0 ? pmep_money(c.if_right(), market_.currency)
                           : tr("nothing"),
        priced ? tr("or loses %1").arg(pmep_money(-c.if_wrong(), market_.currency)) : QString());

    const pred::HoldingReturn hold = pred::holding_return(c, QDateTime::currentDateTimeUtc(), market_.ends);
    QString until = tr("no end date given");
    if (hold.days > 0 && hold.days < 2)
        until = tr("ends in %1 h").arg(std::max(1, static_cast<int>(hold.days * 24)));
    else if (hold.days > 0)
        until = std::isfinite(hold.per_year)
                    ? tr("%1 days, %2 a year").arg(static_cast<int>(hold.days)).arg(fmt::fraction_pct(hold.per_year, 0))
                    : tr("%1 days").arg(static_cast<int>(hold.days));
    else if (hold.days <= 0)
        until = tr("the end date has passed");
    put("until", priced ? fmt::fraction_pct(hold.if_right, 1) : none, until);

    const double edge = view_.chance - even;
    const double average = c.expected(view_.chance);
    const bool judged = priced && std::isfinite(edge);
    const QString ask = std::isfinite(view_.chance) ? no_offer : tr("enter your own chance");
    put("edge", judged ? fmt::pp(edge * 100, 1) : none,
        !judged        ? ask
        : average >= 0 ? tr("wins %1 on average").arg(pmep_money(average, market_.currency))
                       : tr("loses %1 on average").arg(pmep_money(-average, market_.currency)),
        !judged || std::abs(edge) < 0.0005 ? Tone::Neutral
        : edge > 0                         ? Tone::Positive
                                           : Tone::Negative);
    const pred::KellyStake k = pred::kelly_stake(view_.chance, even);
    put("kelly", judged ? fmt::fraction_pct(k.stake, 1, false) : none,
        !judged            ? ask
        : k.full <= 0      ? tr("no edge, no stake")
        : k.half > k.stake ? tr("of capital, capped; full %1").arg(fmt::fraction_pct(k.full, 0, false))
                           : tr("of capital, half of %1").arg(fmt::fraction_pct(k.full, 1, false)));
}

void PolymarketEdgePanel::render_event() {
    if (!shows_event())
        return;
    const pred::EventBoard& b = view_.board;
    pmep_elide(event_note_, event_title_, event_card_->width() - 26);
    event_note_->setVisible(!event_title_.isEmpty());

    // Along a scale the far ends are usually near zero: they go first when the list is long.
    int from = 0;
    int to = static_cast<int>(b.open.size());
    if (b.order != pred::EventBoard::Order::ByChance && !b.ladder && to > 12) {
        while (from < to && b.open.at(from).chance < kPmepTiny)
            ++from;
        while (to > from && b.open.at(to - 1).chance < kPmepTiny)
            --to;
    }
    to = std::min(to, from + kPmepMostAnswers);
    const bool scaled = std::isfinite(b.fair(0)) && std::abs(b.surplus()) >= 0.0005;
    QVector<ui::RangeRow> rows;
    double most = 0;
    for (int i = from; i < to; ++i) {
        const pred::EventQuestion& q = b.open.at(i);
        ui::RangeRow r;
        r.id = q.id;
        r.label = q.label;
        r.box_low = 0;
        r.box_high = q.chance * 100;
        r.current = q.chance * 100;
        // A limit priced against its neighbour is marked: of the two the dearer one.
        const bool odd =
            std::any_of(b.contradictions.cbegin(), b.contradictions.cend(), [&b, i](const QPair<int, int>& p) {
                return i == (b.open.at(p.first).chance > b.open.at(p.second).chance ? p.first : p.second);
            });
        r.tone = odd                  ? ui::RangeRow::Tone::Caution
                 : q.id == market_.id ? ui::RangeRow::Tone::Accent
                                      : ui::RangeRow::Tone::Neutral;
        r.value_text = pmep_chance(q.chance);
        r.note = scaled ? pmep_chance(b.fair(i)) : QString();
        most = std::max(most, q.chance * 100);
        rows.append(r);
    }
    event_rows_->set_axis_range(0, std::min(100.0, std::ceil(most * 1.05 / 10) * 10));
    event_rows_->set_headings(tr("Answer"), QString(), tr("Price"), scaled ? tr("Scaled") : QString());
    event_rows_->set_rows(rows);
    event_rows_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                           !has_event_    ? tr("The other questions of this event follow.")
                           : b.closed > 0 ? tr("Every answer is decided.")
                                          : tr("No answer has a price yet."));

    QStringList badge;
    // A sum is only worth a figure where one answer rules out the others.
    if (b.exclusivity == pred::Exclusivity::OnlyOne && std::isfinite(b.sum))
        badge << tr("together %1").arg(pmep_chance(b.sum));
    else if (b.exclusivity == pred::Exclusivity::Several && !b.ladder && !rows.isEmpty())
        badge << tr("more than one can come true");
    else if (b.exclusivity == pred::Exclusivity::Unknown && !b.ladder && !rows.isEmpty())
        badge << tr("whether only one can win is not known");
    const int hidden = static_cast<int>(b.open.size()) - static_cast<int>(rows.size());
    if (hidden > 0)
        badge << tr("not shown: %1").arg(hidden);
    if (b.unpriced > 0)
        badge << tr("without a price: %1").arg(b.unpriced);
    if (b.closed > 0)
        badge << tr("decided: %1").arg(b.closed);
    event_header_->set_badge(badge.join(QStringLiteral("  ·  ")));
}

void PolymarketEdgePanel::render_offers() {
    const pred::TradeCost& c = view_.cost;
    offers_->set_offers(steps_, c.filled > 0 ? c.filled : pred::kNoOdds, c.break_even(), view_.chance, fee_.known);
    offers_->set_state(steps_.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                       market_.closed ? tr("Trading in this question has ended.")
                       : has_book_    ? tr("Nobody offers %1 right now.").arg(side_name(buy_first_))
                                      : tr("The offers follow with the order book."));
    offers_header_->set_title(tr("Offers of %1").arg(pmep_short(side_name(buy_first_), offers_header_->font(), 220)));
    offers_->setAccessibleName(tr("Offers of %1 by the chance at which they pay").arg(side_name(buy_first_)));
}

QString PolymarketEdgePanel::span_text(qint64 ms) const {
    const double hours = double(ms) / 3'600'000;
    if (hours >= 48)
        return tr("%1 days").arg(static_cast<int>(hours / 24));
    if (hours >= 2)
        return tr("%1 hours").arg(static_cast<int>(hours));
    return tr("%1 min").arg(std::max(1, static_cast<int>(hours * 60)));
}

void PolymarketEdgePanel::render_flow() {
    const pred::TradeFlow& f = view_.flow;
    const auto& s = f.sums;
    // The axis is the age of a trade, in a unit that suits the oldest one.
    const double age_h = double(view_.now_ms - f.from_ms) / 3'600'000;
    const double unit = age_h >= 72 ? 86'400'000.0 : age_h >= 3 ? 3'600'000.0 : 60'000.0;
    flow_->set_axis_titles(unit > 3'600'000 ? tr("Days ago")
                           : unit > 60'000  ? tr("Hours ago")
                                            : tr("Minutes ago"),
                           tr("Price of %1").arg(market_.first));
    QVector<ui::ScatterPoint> points;
    points.reserve(f.prints.size());
    const double named = f.largest.size() >= 3 ? f.largest.at(2).money : 0;
    int labels = 3;
    for (const pred::FirstPrint& t : f.prints) {
        ui::ScatterPoint p;
        p.x = double(t.ms - view_.now_ms) / unit;
        p.y = t.price * 100;
        p.size = t.money;
        p.value = t.bought ? 1 : -1;
        if (f.prints.size() > 1 && t.money >= named && labels > 0) {
            p.label = pmep_money(t.money, market_.currency);
            --labels;
        }
        p.id = t.bought ? tr("%1 bought").arg(market_.first) : tr("%1 sold").arg(market_.first);
        p.details.append({t.bought ? tr("%1 bought").arg(market_.first) : tr("%1 sold").arg(market_.first),
                          tr("contracts: %1").arg(pmep_count(t.contracts))});
        p.details.append({tr("Paid"), pmep_money(t.money, market_.currency)});
        p.details.append({tr("Time"), fmt::when(QDateTime::fromMSecsSinceEpoch(t.ms), true)});
        points.append(p);
    }
    flow_->set_points(points);
    flow_->set_state(points.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                     !has_trades_     ? tr("The last trades follow.")
                     : f.left_out > 0 ? tr("The exchange does not say which side these trades were on.")
                                      : tr("Nobody has traded this question lately."));
    const auto dot = [](const QColor& c) {
        return QStringLiteral("<span style='color:%1'>\u25CF</span>&nbsp;").arg(c.name());
    };
    // A narrow page breaks the line between two figures, never inside one.
    const auto whole = [](QString text) {
        return text.toHtmlEscaped().replace(QLatin1Char(' '), QStringLiteral("&nbsp;"));
    };
    const QString gap = QStringLiteral("&nbsp;&nbsp; ");
    flow_legend_->setText(
        points.isEmpty()
            ? QString()
            : dot(colors::POSITIVE()) + whole(tr("bought %1").arg(pmep_brief(s.buy))) + gap + dot(colors::NEGATIVE()) +
                  whole(tr("sold %1").arg(pmep_brief(s.sell))) + gap +
                  whole(tr("net %1").arg((f.net() > 0 ? QStringLiteral("+") : QString()) + pmep_brief(f.net()))) + gap +
                  whole(tr("average %1").arg(pmep_chance(s.vwap))));
    flow_legend_->setToolTip(points.isEmpty()
                                 ? QString()
                                 : tr("Contracts of %1 bought and sold at the market. Buying %2 counts as selling %1.")
                                       .arg(market_.first, market_.second));
    flow_header_->set_badge(points.isEmpty() ? QString()
                                             : tr("%1 in %2").arg(s.prints).arg(span_text(f.to_ms - f.from_ms)));
}

void PolymarketEdgePanel::render_holders() {
    if (!market_.names_holders)
        return;
    const pred::HolderSide sides[2] = {view_.holders.first, view_.holders.second};
    const bool any = sides[0].listed + sides[1].listed > 0;
    const bool of_all = (sides[0].listed == 0 || sides[0].of_all) && (sides[1].listed == 0 || sides[1].of_all);

    // Largest first; what is left of all contracts belongs to accounts that are not listed.
    QVector<double> parts[4];
    QStringList names;
    for (int i = 0; i < 2; ++i) {
        const pred::HolderSide& h = sides[i];
        names << side_name(i == 0);
        const double base = of_all ? h.base : h.contracts;
        const auto share = [base](double contracts) { return base > 0 ? 100 * contracts / base : pred::kNoOdds; };
        const double largest = h.listed > 0 ? h.largest * h.base : pred::kNoOdds;
        const double ten = std::isfinite(h.top_ten) ? h.top_ten * h.base : h.contracts;
        parts[0] << share(largest);
        parts[1] << share(ten - largest);
        parts[2] << share(h.contracts - ten);
        parts[3] << (of_all ? share(h.base - h.contracts) : pred::kNoOdds);
    }
    QVector<ui::BarSeries> series{{tr("Largest"), parts[0], colors::sequential_color(0.95)},
                                  {tr("Next nine"), parts[1], colors::sequential_color(0.62)},
                                  {tr("Others listed"), parts[2], colors::sequential_color(0.36)}};
    if (of_all)
        series.append({tr("Everybody else"), parts[3], QColor(colors::CHART_NEUTRAL())});
    holder_shares_->set_categories(names);
    holder_shares_->set_series(any ? series : QVector<ui::BarSeries>{});
    holder_shares_->set_state(any ? ui::PaintedChart::Ready : ui::PaintedChart::Empty,
                              has_holders_ ? tr("No holders are published for this question.")
                                           : tr("The holders follow."));
    holders_header_->set_badge(!any     ? QString()
                               : of_all ? tr("share of all contracts")
                                        : tr("share of the accounts listed"));

    QVector<ui::RangeRow> rows;
    for (int i = 0; i < 2; ++i) {
        const pred::HolderSide& h = sides[i];
        if (h.with_entry == 0 || !std::isfinite(market_.price))
            continue;
        const double now = i == 0 ? market_.price : 1 - market_.price;
        ui::RangeRow r;
        r.label = side_name(i == 0);
        r.low = h.entry_low * 100;
        r.high = h.entry_high * 100;
        r.mid = h.entry * 100;
        r.current = now * 100;
        r.tone = now >= h.entry ? ui::RangeRow::Tone::Up : ui::RangeRow::Tone::Down;
        r.value_text = fmt::pp((now - h.entry) * 100, 1);
        r.details.append({tr("Accounts with a known price"), QString::number(h.with_entry)});
        r.details.append({tr("Their share of the contracts listed"), fmt::fraction_pct(h.entry_cover, 0, false)});
        rows.append(r);
    }
    holder_entries_->set_rows(rows);
    holder_entries_->setVisible(any);
    holder_entries_->set_state(rows.isEmpty() ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                               tr("What they paid is not published."));
}

QString PolymarketEdgePanel::sentence(const pred::EdgeFact& f, QString* basis) const {
    using Kind = pred::EdgeFact::Kind;
    const QString side = side_name(f.m == 1);
    switch (f.kind) {
        case Kind::Contradiction: {
            // The dearer of the two is the part, the cheaper the whole.
            const bool second = f.b > f.a;
            *basis = tr(
                "Whenever the first comes true, so does the second. One of the two prices is old, or hardly traded.");
            return tr("“%1” at %2 cannot be likelier than “%3” at %4.")
                .arg(second ? f.name2 : f.name, pmep_chance(second ? f.b : f.a), second ? f.name : f.name2,
                     pmep_chance(second ? f.a : f.b));
        }
        case Kind::Surcharge:
            *basis =
                tr("Only one of %1 answers can come true, so each price is a little too high as a chance.").arg(f.n);
            return tr("All Yes prices add up to %1: a surcharge of %2.")
                .arg(pmep_chance(f.a), fmt::pp(f.b * 100, 1, false));
        case Kind::Gap:
            *basis =
                tr("The rest belongs to an answer that is not listed, or some prices are old. It is no free profit: "
                   "offers cost more than these prices.");
            return tr("All Yes prices add up to only %1: %2 are missing.")
                .arg(pmep_chance(f.a), fmt::pp(f.b * 100, 1, false));
        case Kind::Middle:
            if (f.name2.isEmpty()) {
                *basis = tr("Half of the chance lies on either side of it.");
                return tr("The middle of the market: %1.").arg(f.name);
            }
            *basis = tr("One of them is priced above 50%, the next one below.");
            return tr("An even chance lies between “%1” and “%2”.").arg(f.name, f.name2);
        case Kind::Favourite:
            *basis = tr("Next: %1 at %2.").arg(f.name2, pmep_chance(f.b));
            return tr("Favourite: %1 at %2.").arg(f.name, pmep_chance(f.a));
        case Kind::OpenRace:
            *basis = tr("Answers it takes together to reach an even chance: %1.").arg(f.n);
            return tr("An open race: the favourite, %1, stands at only %2.").arg(f.name, pmep_chance(f.a));
        case Kind::CannotWin:
            *basis = tr("Price and fee together cost more than the 1.00 a contract pays.");
            return tr("This order loses even if it is right: it would break even at %1.").arg(pmep_chance(f.a));
        case Kind::NoEdge:
            *basis = tr("Your estimate against the break-even of this order.");
            return tr("At your estimate of %1 this order loses on average: it needs %2.")
                .arg(pmep_chance(f.a), pmep_chance(f.b));
        case Kind::WorthUpTo:
            *basis = fee_.known ? tr("Fee included. That is worth something only if you know better than the market.")
                                : tr("Without the fee, which is not known. Worth something only if you know better "
                                     "than the market.");
            return tr("Contracts on offer below your estimate: %1, for %2.")
                .arg(pmep_count(f.a), pmep_money(f.b, market_.currency));
        case Kind::EarnsPerYear:
            *basis = tr("%1 on the money paid, over %2 days and without compounding. The payout can come later.")
                         .arg(fmt::fraction_pct(f.a, 1, false))
                         .arg(static_cast<int>(view_.days));
            return tr("If your estimate is right, the money earns %1 a year on average.")
                .arg(fmt::fraction_pct(f.b, 0, false));
        case Kind::ThinBook:
            if (f.a <= 0) {
                *basis = tr("An order would have to wait for a seller.");
                return tr("Nobody offers %1 right now.").arg(side_name(view_.first));
            }
            *basis = tr("The figures above are for the part on offer.");
            return tr("Contracts in the book: only %1 of the %2 you want.").arg(pmep_count(f.a), pmep_count(f.b));
        case Kind::SizeMovesPrice:
            *basis = tr("The first contracts cost %1. An order that waits can get a better price, or none.")
                         .arg(pmep_chance(f.b));
            return tr("Your size moves the price: %1 on average.").arg(pmep_chance(f.a));
        case Kind::CostlyExit:
            *basis = fee_.known && fee_.rate > 0 ? tr("The gap between bids and offers, and the fee twice.")
                                                 : tr("The gap between bids and offers.");
            return tr("Selling at once would cost %1 of the money paid: %2.")
                .arg(fmt::fraction_pct(f.a, 0, false), pmep_money(f.b, market_.currency));
        case Kind::SmallPrize:
            *basis = tr("The price is high, so little is won and much is lost.");
            return tr("One wrong order like this costs as much as %1 right ones bring.").arg(fmt::number(f.a, 1));
        case Kind::LongShot:
            *basis = tr("The price is low, so most orders like this lose everything paid.");
            return tr("To break even it has to come true once in %1 times.").arg(fmt::number(f.a, 0));
        case Kind::OldPrice:
            *basis = tr("The price may be old.");
            return tr("The last trade was %1 ago.").arg(span_text(static_cast<qint64>(f.a * 3'600'000)));
        case Kind::OneTrade:
            *basis = tr("%1, in the last %2 trades. One account, not a crowd.")
                         .arg(f.m == 1 ? tr("%1 bought for %2").arg(market_.first, pmep_money(f.b, market_.currency))
                                       : tr("%1 sold for %2").arg(market_.first, pmep_money(f.b, market_.currency)),
                              fmt::number(f.n, 0));
            return tr("One trade makes up %1 of all contracts traded.").arg(fmt::fraction_pct(f.a, 0, false));
        case Kind::OneSided: {
            const QString moved =
                pmep_chance(view_.flow.sums.first) + QStringLiteral(" → ") + pmep_chance(view_.flow.sums.last);
            const bool against = f.m == 1 ? f.b < 0 : f.b > 0;
            *basis = against ? tr("The price went the other way: %1.").arg(moved)
                             : tr("The price in that time: %1.").arg(moved);
            return (f.m == 1 ? tr("Buyers of %1 press: %2 of the contracts in the last %3 trades.")
                             : tr("Sellers of %1 press: %2 of the contracts in the last %3 trades."))
                .arg(market_.first, fmt::fraction_pct(f.a, 0, false), fmt::number(f.n, 0));
        }
        case Kind::Concentrated:
            *basis = tr("The largest alone holds %1. Such an account can move the price when it sells.")
                         .arg(fmt::fraction_pct(f.b, 0, false));
            return tr("Ten accounts hold %1 of all %2 contracts.").arg(fmt::fraction_pct(f.a, 0, false), side);
        case Kind::EntryAhead:
            *basis =
                tr("The price is %1 now. Weighted by size, accounts with a known price only.").arg(pmep_chance(f.b));
            return tr("The large holders of %1 are in profit: they paid %2 on average.").arg(side, pmep_chance(f.a));
        case Kind::EntryBehind:
            *basis =
                tr("The price is %1 now. Weighted by size, accounts with a known price only.").arg(pmep_chance(f.b));
            return tr("The large holders of %1 are losing: they paid %2 on average.").arg(side, pmep_chance(f.a));
    }
    return {};
}

void PolymarketEdgePanel::render_readings() {
    using Kind = pred::EdgeFact::Kind;
    using Tone = ui::Insight::Tone;
    QVector<ui::Insight> out;
    const QVector<pred::EdgeFact> facts = pred::edge_facts(view_);
    for (const pred::EdgeFact& f : facts) {
        ui::Insight i;
        i.weight = f.weight;
        i.headline = sentence(f, &i.detail);
        switch (f.kind) {
            case Kind::CannotWin:
                i.tone = Tone::Bad;
                break;
            case Kind::Contradiction:
            case Kind::NoEdge:
            case Kind::ThinBook:
            case Kind::SizeMovesPrice:
            case Kind::CostlyExit:
            case Kind::SmallPrize:
            case Kind::OldPrice:
            case Kind::OneTrade:
            case Kind::Concentrated:
                i.tone = Tone::Caution;
                break;
            case Kind::Surcharge:
                i.tone = f.b >= 0.03 ? Tone::Caution : Tone::Neutral;
                break;
            case Kind::OneSided:
                i.tone = f.m == 1 ? Tone::Up : Tone::Down;
                break;
            case Kind::Gap:
            case Kind::Middle:
            case Kind::Favourite:
            case Kind::OpenRace:
            case Kind::WorthUpTo:
            case Kind::EarnsPerYear:
            case Kind::LongShot:
            case Kind::EntryAhead:
            case Kind::EntryBehind:
                break;
        }
        out.append(i);
    }
    readings_->set_insights(out);
    readings_->set_empty_text(has_book_ || has_trades_ ? tr("Nothing unusual in the prices, the trades or the holders.")
                                                       : tr("The readings follow with the order book and the trades."));
}

// ── Layout ───────────────────────────────────────────────────────────────────

void PolymarketEdgePanel::place_cards() {
    const bool holders = market_.names_holders;
    const bool event = shows_event();
    const bool wide = event && holders && width() >= 150 * QFontMetrics(ui::fonts::font(-3)).averageCharWidth();
    const int arrangement = (wide ? 4 : 0) + (event ? 2 : 0) + (holders ? 1 : 0);
    if (arrangement == arrangement_)
        return;
    arrangement_ = arrangement;
    for (QFrame* c : {event_card_, offers_card_, flow_card_, holders_card_, readings_card_})
        grid_->removeWidget(c);
    // Six columns: halves, or thirds in the lower row when there is room for all five cards in two rows.
    if (wide) {
        grid_->addWidget(event_card_, 0, 0, 1, 3);
        grid_->addWidget(offers_card_, 0, 3, 1, 3);
        grid_->addWidget(flow_card_, 1, 0, 1, 2);
        grid_->addWidget(holders_card_, 1, 2, 1, 2);
        grid_->addWidget(readings_card_, 1, 4, 1, 2);
    } else {
        grid_->addWidget(event ? event_card_ : offers_card_, 0, 0, 1, 3);
        grid_->addWidget(readings_card_, 0, 3, 1, 3);
        if (event)
            grid_->addWidget(offers_card_, 1, 0, 1, 3);
        grid_->addWidget(flow_card_, 1, event ? 3 : 0, 1, event || holders ? 3 : 6);
        if (holders)
            grid_->addWidget(holders_card_, event ? 2 : 1, event ? 0 : 3, 1, event ? 6 : 3);
    }
    event_card_->setVisible(event);
    holders_card_->setVisible(holders);
    const bool third_row = !wide && event && holders;
    holders_box_->setDirection(third_row ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    for (int c = 0; c < 6; ++c)
        grid_->setColumnStretch(c, 1);
    grid_->setRowMinimumHeight(0, 230);
    grid_->setRowMinimumHeight(1, 230);
    grid_->setRowMinimumHeight(2, third_row ? 150 : 0);
    grid_->setRowStretch(0, 6);
    grid_->setRowStretch(1, 5);
    grid_->setRowStretch(2, third_row ? 3 : 0);
}

void PolymarketEdgePanel::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    place_cards();
    fit_question();
    pmep_elide(event_note_, event_title_, width() / 2 - 40);
}

void PolymarketEdgePanel::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    refresh(0);
}

void PolymarketEdgePanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void PolymarketEdgePanel::retranslate() {
    const auto tile = [this](const char* key, const QString& label, const QString& tip) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(label);
        t->set_tooltip_text(tip);
    };
    tile("market", QString(),
         tr("The middle between the best bid and the best offer. A contract pays 1.00 when its side is right, so its "
            "price is the chance the market gives it."));
    tile(
        "even", tr("BREAK-EVEN"),
        tr("The chance at which this order neither gains nor loses on average: its average price through the book plus "
           "the fee, before the exchange rounds it."));
    tile("right", tr("WINS IF RIGHT"), tr("What the order wins when its side comes true, after its cost and the fee."));
    tile(
        "until", tr("RETURN UNTIL THE END"),
        tr("What the order earns on the money paid if it is right. A year is counted without compounding and only from "
           "a week on. The payout can come later than the end date: the result has to be confirmed first."));
    tile("edge", tr("YOUR EDGE"), tr("Your own chance minus the break-even. It is only as good as your estimate."));
    tile("kelly", tr("KELLY STAKE"),
         tr("The share of your capital the Kelly rule would stake at your estimate: half of the full rule, never more "
            "than %1 on one question. The rule takes the estimate as exact, which it never is.")
             .arg(fmt::fraction_pct(pred::kKellyCap, 0, false)));

    contracts_label_->setText(tr("Contracts"));
    contracts_edit_->setAccessibleName(tr("Contracts"));
    estimate_edit_->setSpecialValueText(tr("none"));
    event_header_->set_title(tr("What the whole event says"));
    flow_header_->set_title(tr("Last trades"));
    holders_header_->set_title(tr("Largest holders"));
    readings_header_->set_title(tr("What stands out"));
    event_rows_->setAccessibleName(tr("Yes price of every answer"));
    event_rows_->set_range_names(QString(), tr("Price of Yes"));
    flow_->setAccessibleName(tr("Last trades by time, price and size"));
    const auto percent = [](double v) { return fmt::pct(v, 1, false); };
    const auto age = [now = tr("now")](double v) {
        const double ago = std::abs(v);
        return ago < 1e-9 ? now : fmt::number(ago, ago < 10 && ago != std::floor(ago) ? 1 : 0);
    };
    flow_->set_axis_formatters(age, percent);
    holder_shares_->setAccessibleName(tr("Share of the largest holders"));
    holder_entries_->setAccessibleName(tr("What the largest holders paid against the price now"));
    holder_entries_->set_headings(tr("Side"), tr("Paid, price now (dot)"), tr("Gain"), QString());
    holder_entries_->set_range_names(tr("Paid"), QString());
    readings_->setAccessibleName(tr("What stands out"));
    refresh(All);
}

} // namespace fincept::screens::polymarket
