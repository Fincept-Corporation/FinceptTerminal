#include "screens/asia_markets/AsiaSnapshotPanel.h"

#include "ui/charts/BarChart.h"
#include "ui/charts/DistributionChart.h"
#include "ui/charts/ScatterChart.h"
#include "ui/charts/Treemap.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"
#include "ui/widgets/InsightList.h"
#include "ui/widgets/KpiStrip.h"
#include "ui/widgets/PanelHeader.h"
#include "ui/widgets/StatTile.h"
#include "ui/widgets/ThemeHelpers.h"

#include <QComboBox>
#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QResizeEvent>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
namespace ak = fincept::services::akshare;

namespace {

constexpr int kAspMapCells = 90;   // more would be too small to read
constexpr int kAspLeaders = 12;    // bars up and as many down
constexpr int kAspMaxMarks = 6000; // of the comparison; the whole A-share market fits
constexpr int kAspTall = 560;      // below this height the spread of moves gives way

QString asp_sheet() {
    return QStringLiteral("#aspRoot{background:%1;}#aspCard{background:%2;border:1px solid %3;}"
                          "QScrollArea#aspScroll{background:transparent;border:none;}"
                          "QWidget#aspScrollBody{background:transparent;}"
                          "QComboBox#aspPick{background:transparent;color:%4;border:1px solid %3;padding:1px 6px;"
                          "font-family:%5;font-size:%6px;}"
                          "QComboBox#aspPick::drop-down{border:none;width:14px;}"
                          "QComboBox#aspPick QAbstractItemView{background:%7;color:%8;border:1px solid %3;"
                          "selection-background-color:%9;}")
        .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM(), ui::colors::TEXT_SECONDARY(),
             QString(ui::fonts::DATA_FAMILY))
        .arg(ui::fonts::px(-3))
        .arg(ui::colors::BG_RAISED(), ui::colors::TEXT_PRIMARY(), ui::colors::BG_HOVER());
}

QString asp_share(double percent) {
    return std::isfinite(percent) ? fmt::pct(percent, 0, false) : fmt::placeholder();
}

} // namespace

AsiaSnapshotPanel::AsiaSnapshotPanel(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("aspRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(asp_sheet()); // the only sheet, before any child exists

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(4, 4, 4, 4);
    root->setSpacing(4);
    tiles_ = new ui::KpiStrip(this);
    for (const char* key : {"up", "down", "median", "weighted", "far", "extra"})
        tiles_->add_tile(QString::fromLatin1(key), QString());
    root->addWidget(tiles_);

    auto* row = new QHBoxLayout;
    row->setSpacing(4);
    root->addLayout(row, 1);
    const auto card = [this](ui::PanelHeader** header, QVBoxLayout** inner) {
        auto* frame = new QFrame(this);
        frame->setObjectName(QStringLiteral("aspCard"));
        auto* v = new QVBoxLayout(frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), frame);
        v->addWidget(*header);
        *inner = v;
        return frame;
    };
    const auto move_text = [](double v) { return fmt::pct(v, 1); };

    QVBoxLayout* inner = nullptr;
    auto* left = new QVBoxLayout;
    left->setSpacing(4);
    row->addLayout(left, 3);
    left->addWidget(card(&map_header_, &inner), 5);
    map_stack_ = new QStackedWidget(this);
    map_ = new ui::Treemap(map_stack_);
    map_->set_grouped(false);
    map_->set_color_clamp(5);
    leaders_ = new ui::BarChart(map_stack_);
    leaders_->set_orientation(Qt::Horizontal);
    leaders_->set_signed_colors(true);
    leaders_->set_show_values(true);
    leaders_->set_value_formatter([](double v) { return fmt::pct(v); });
    map_stack_->addWidget(map_);
    map_stack_->addWidget(leaders_);
    inner->addWidget(map_stack_, 1);
    map_stack_->installEventFilter(this);
    connect(map_, &ui::Treemap::item_clicked, this, &AsiaSnapshotPanel::open_row);
    connect(leaders_, &ui::BarChart::bar_clicked, this, [this](int, int bar) {
        if (bar >= 0 && bar < leader_rows_.size())
            emit row_clicked(leader_rows_.at(bar));
    });

    moves_card_ = card(&moves_header_, &inner);
    left->addWidget(moves_card_, 3);
    moves_ = new ui::DistributionChart(this);
    moves_->set_signed_colors(true);
    moves_->set_value_formatter(move_text);
    inner->addWidget(moves_, 1);

    auto* right = new QVBoxLayout;
    right->setSpacing(4);
    row->addLayout(right, 2);
    right->addWidget(card(&readings_header_, &inner), 2);
    auto* scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("aspScroll"));
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* body = new QWidget;
    body->setObjectName(QStringLiteral("aspScrollBody"));
    auto* bl = new QVBoxLayout(body);
    bl->setContentsMargins(0, 2, 0, 2);
    readings_ = new ui::InsightList(body);
    bl->addWidget(readings_);
    bl->addStretch(1);
    scroll->setWidget(body);
    inner->addWidget(scroll, 1);

    behind_card_ = card(&behind_header_, &inner);
    right->addWidget(behind_card_, 3);
    behind_pick_ = new QComboBox(this);
    behind_pick_->setObjectName(QStringLiteral("aspPick"));
    behind_header_->add_control(behind_pick_);
    behind_map_ = new ui::ScatterChart(this);
    behind_map_->set_color_clamp(5);
    behind_map_->set_max_labels(24);
    inner->addWidget(behind_map_, 1);
    connect(behind_map_, &ui::ScatterChart::point_clicked, this, &AsiaSnapshotPanel::open_row);
    connect(behind_pick_, &QComboBox::currentIndexChanged, this, [this](int i) {
        if (filling_ || i < 0)
            return;
        behind_ = static_cast<Behind>(behind_pick_->itemData(i).toInt());
        picked_ = true;
        render_behind();
    });

    fmt::on_format_changed(this, [this]() { render(); });
    retranslate();
}

bool AsiaSnapshotPanel::set_result(const QJsonArray& rows, const QStringList& columns, const QString& endpoint) {
    headers_ = columns;
    endpoint_ = endpoint;
    columns_ = ak::snapshot_columns(columns);
    data_ = ak::read_snapshot(rows, columns, ak::snapshot_sizes_add_up(endpoint));
    const QVector<Behind> can = choices();
    if ((!picked_ || !can.contains(behind_)) && !can.isEmpty())
        behind_ = can.first();
    render();
    return data_.usable;
}

void AsiaSnapshotPanel::open_row(const QString& id) {
    bool ok = false;
    const int row = id.toInt(&ok);
    if (ok)
        emit row_clicked(row);
}

QVector<AsiaSnapshotPanel::Behind> AsiaSnapshotPanel::choices() const {
    QVector<Behind> out;
    const int enough = std::max(8, static_cast<int>(data_.rows.size()) / 2);
    if (data_.with_flow >= enough)
        out.append(Behind::Flow);
    if (data_.with_volume_ratio >= enough)
        out.append(Behind::VolumeRatio);
    if (data_.with_breadth >= enough)
        out.append(Behind::Breadth);
    if (data_.with_day_place >= enough)
        out.append(Behind::DayPlace);
    return out;
}

QString AsiaSnapshotPanel::behind_name(Behind b) const {
    switch (b) {
        case Behind::Flow:
            return tr("Money flow");
        case Behind::VolumeRatio:
            return tr("Volume");
        case Behind::Breadth:
            return tr("Members");
        case Behind::DayPlace:
            return tr("Day's range");
    }
    return {};
}

void AsiaSnapshotPanel::render() {
    render_tiles();
    render_map();
    render_moves();
    render_behind();
    render_readings();
    fit_cards();
}

void AsiaSnapshotPanel::render_tiles() {
    using Tone = ui::StatTile::Tone;
    const ak::Snapshot& s = data_;
    if (!s.usable) {
        for (int i = 0; i < tiles_->count(); ++i) {
            tiles_->tile(i)->set_value(fmt::placeholder());
            tiles_->tile(i)->set_sub_label(QString());
            tiles_->tile(i)->set_tone(Tone::Neutral);
        }
        return;
    }
    const int n = static_cast<int>(s.rows.size());
    const auto count = [](int k) { return fmt::number(k, 0); };
    const auto of = [&count](int k, int all) { return tr("%1 of %2 names").arg(count(k), count(all)); };
    const auto direction = [](double v) { return v > 0 ? Tone::Positive : v < 0 ? Tone::Negative : Tone::Neutral; };

    ui::StatTile* t = tiles_->tile(QStringLiteral("up"));
    t->set_value(asp_share(s.share_up()));
    t->set_sub_label(of(s.up, n));
    t->set_tone(s.share_up() >= 65 ? Tone::Positive : Tone::Neutral);
    t = tiles_->tile(QStringLiteral("down"));
    t->set_value(asp_share(s.share_down()));
    t->set_sub_label(of(s.down, n));
    t->set_tone(s.share_down() >= 65 ? Tone::Negative : Tone::Neutral);
    t = tiles_->tile(QStringLiteral("median"));
    t->set_value(fmt::pct(s.median));
    t->set_sub_label(tr("half: %1 … %2").arg(fmt::pct(s.q1, 1), fmt::pct(s.q3, 1)));
    t->set_tone(direction(s.median));

    t = tiles_->tile(QStringLiteral("weighted"));
    if (std::isfinite(s.weighted)) {
        t->set_label(tr("WEIGHTED BY SIZE"));
        t->set_value(fmt::pct(s.weighted));
        t->set_sub_label(tr("the ten largest: %1").arg(asp_share(s.top_ten)));
        t->set_tone(direction(s.weighted));
    } else if (s.size == ak::Snapshot::Size::MoneyTraded) {
        t->set_label(tr("TEN MOST TRADED"));
        t->set_value(asp_share(s.top_ten));
        t->set_sub_label(tr("of the money traded"));
        t->set_tone(Tone::Neutral);
    } else {
        t->set_label(tr("UNCHANGED"));
        t->set_value(count(s.flat));
        t->set_sub_label(s.without_move > 0 ? tr("without a move: %1").arg(count(s.without_move)) : QString());
        t->set_tone(Tone::Neutral);
    }
    t = tiles_->tile(QStringLiteral("far"));
    t->set_value(QStringLiteral("%1 / %2").arg(count(s.far_up), count(s.far_down)));
    t->set_sub_label(tr("9.9% up / down"));
    t->set_tone(Tone::Neutral);

    t = tiles_->tile(QStringLiteral("extra"));
    if (s.with_flow >= 8) {
        t->set_label(tr("MONEY COMES IN"));
        t->set_value(asp_share(100.0 * s.money_in / s.with_flow));
        t->set_sub_label(of(s.money_in, s.with_flow));
    } else if (s.with_day_place >= 8) {
        t->set_label(tr("NEAR THE DAY'S HIGH"));
        t->set_value(asp_share(100.0 * s.near_high / s.with_day_place));
        t->set_sub_label(tr("near the low: %1").arg(asp_share(100.0 * s.near_low / s.with_day_place)));
    } else {
        t->set_label(tr("NAMES"));
        t->set_value(count(n));
        t->set_sub_label(s.without_move > 0 ? tr("without a move: %1").arg(count(s.without_move)) : QString());
    }
    t->set_tone(Tone::Neutral);
}

int AsiaSnapshotPanel::map_room() const {
    const int w = map_stack_->width();
    const int h = map_stack_->height();
    if (data_.size != ak::Snapshot::Size::None)
        return std::clamp(w * h / 2800, 20, kAspMapCells);
    return std::clamp(h / (2 * ui::metrics::height(16)), 3, kAspLeaders);
}

void AsiaSnapshotPanel::render_map() {
    const ak::Snapshot& s = data_;
    map_cells_ = map_room();
    const QString why = tr("This table is no list of moves: it needs a name and a change in percent on each row.");
    const bool sized = s.size != ak::Snapshot::Size::None;
    map_stack_->setCurrentWidget(sized ? static_cast<QWidget*>(map_) : leaders_);
    if (sized) {
        QVector<const ak::SnapshotRow*> largest;
        for (const ak::SnapshotRow& r : s.rows) {
            if (std::isfinite(r.size))
                largest.append(&r);
        }
        const auto all = static_cast<int>(largest.size());
        std::stable_sort(largest.begin(), largest.end(),
                         [](const ak::SnapshotRow* a, const ak::SnapshotRow* b) { return a->size > b->size; });
        largest.resize(std::min(map_cells_, all));
        QVector<ui::TreemapItem> items;
        items.reserve(largest.size());
        for (const ak::SnapshotRow* r : std::as_const(largest)) {
            ui::TreemapItem i;
            i.id = QString::number(r->source);
            i.label = r->name;
            i.sublabel = r->code != r->name ? r->code : QString();
            i.weight = r->size;
            i.value = r->change;
            items.append(i);
        }
        map_->set_items(items);
        map_->set_state(ui::PaintedChart::Ready);
        const int column = columns_.market_value >= 0 ? columns_.market_value : columns_.money_traded;
        map_header_->set_title(s.size == ak::Snapshot::Size::MarketValue ? tr("By market value")
                                                                         : tr("By money traded"));
        map_header_->set_badge(all > items.size() ? tr("%1 largest of %2").arg(items.size()).arg(fmt::number(all, 0))
                                                  : headers_.value(column));
        return;
    }
    // Without a size that adds up: the largest moves, both ways.
    QVector<const ak::SnapshotRow*> sorted;
    for (const ak::SnapshotRow& r : s.rows)
        sorted.append(&r);
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const ak::SnapshotRow* a, const ak::SnapshotRow* b) { return a->change > b->change; });
    if (sorted.size() > qsizetype{2} * map_cells_)
        sorted.erase(sorted.begin() + map_cells_, sorted.end() - map_cells_);
    QStringList names;
    QVector<double> moves;
    leader_rows_.clear();
    for (const ak::SnapshotRow* r : std::as_const(sorted)) {
        names.append(r->name);
        moves.append(r->change);
        leader_rows_.append(r->source);
    }
    leaders_->set_data(names, moves, tr("Move"));
    leaders_->set_state(s.usable ? ui::PaintedChart::Ready : ui::PaintedChart::Empty, why);
    map_header_->set_title(tr("Largest moves"));
    map_header_->set_badge(s.usable ? headers_.value(columns_.change) : QString());
}

void AsiaSnapshotPanel::render_moves() {
    QVector<double> moves;
    moves.reserve(data_.rows.size());
    for (const ak::SnapshotRow& r : std::as_const(data_.rows))
        moves.append(r.change);
    // One new share that doubled must not squeeze the rest into one bar: the ends collect what is
    // beyond five times the middle half.
    if (data_.usable) {
        const double reach = std::max(2.0, 5 * (data_.q3 - data_.q1));
        for (double& v : moves)
            v = std::clamp(v, data_.median - reach, data_.median + reach);
    }
    moves_->clear_markers();
    moves_->set_samples(moves);
    if (data_.usable)
        moves_->add_marker(data_.median, tr("Median"), ui::DistributionChart::MarkerRole::Median);
    moves_->set_state(data_.usable ? ui::PaintedChart::Ready : ui::PaintedChart::Empty, tr("No moves in this table."));
}

void AsiaSnapshotPanel::render_behind() {
    const QVector<Behind> can = choices();
    {
        filling_ = true;
        const QSignalBlocker block(behind_pick_);
        behind_pick_->clear();
        for (const Behind b : can)
            behind_pick_->addItem(behind_name(b), static_cast<int>(b));
        behind_pick_->setCurrentIndex(static_cast<int>(can.indexOf(behind_)));
        behind_pick_->setVisible(can.size() > 1);
        filling_ = false;
    }
    if (can.isEmpty()) {
        behind_map_->clear();
        return;
    }
    const auto figure = [this](const ak::SnapshotRow& r) {
        switch (behind_) {
            case Behind::Flow:
                return r.flow;
            case Behind::VolumeRatio:
                return std::log2(r.volume_ratio); // half and double the usual lie equally far from it
            case Behind::Breadth:
                return r.breadth;
            case Behind::DayPlace:
                return r.day_place;
        }
        return ak::kNoFigure;
    };
    // The names furthest from the crowd are marks with a name, the others background.
    double reach = 0;
    for (const ak::SnapshotRow& r : std::as_const(data_.rows)) {
        const double x = figure(r);
        if (std::isfinite(x))
            reach = std::max(reach, std::abs(x));
    }
    QVector<QPair<double, int>> weight;
    for (int i = 0; i < data_.rows.size(); ++i) {
        const ak::SnapshotRow& r = data_.rows.at(i);
        const double x = figure(r);
        if (!std::isfinite(x))
            continue;
        const bool sided = behind_ == Behind::Breadth || behind_ == Behind::DayPlace;
        const double off = sided ? std::abs(x - 50) / 50 : reach > 0 ? std::abs(x) / reach : 0;
        weight.append({std::abs(r.change) * (0.25 + off), i});
    }
    std::sort(weight.begin(), weight.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    const qsizetype shown = data_.rows.size() > 300 ? 150 : weight.size();

    QVector<ui::ScatterPoint> points;
    points.reserve(std::min<qsizetype>(weight.size(), kAspMaxMarks));
    for (qsizetype k = 0; k < weight.size() && k < kAspMaxMarks; ++k) {
        const ak::SnapshotRow& r = data_.rows.at(weight.at(k).second);
        ui::ScatterPoint p;
        p.id = QString::number(r.source);
        p.label = r.name;
        p.x = figure(r);
        p.y = r.change;
        p.value = r.change;
        p.muted = k >= shown;
        if (!r.code.isEmpty() && r.code != r.name)
            p.details.append({tr("Code"), r.code});
        points.append(p);
    }
    const auto whole = [](double v) { return fmt::pct(v, 0); };
    switch (behind_) {
        case Behind::Flow:
            behind_map_->set_axis_formatters([](double v) { return fmt::compact(v); }, whole);
            behind_map_->set_axis_titles(tr("Net money in, as reported"), tr("Move"));
            behind_map_->set_center(0, 0);
            behind_map_->set_quadrants(tr("Up, money leaves"), tr("Up on inflow"), tr("Down on outflow"),
                                       tr("Down, money comes in"));
            break;
        case Behind::VolumeRatio:
            behind_map_->set_axis_formatters([](double v) { return fmt::ratio(std::exp2(v), 1); }, whole);
            behind_map_->set_axis_titles(tr("Volume against its usual"), tr("Move"));
            behind_map_->set_center(0, 0);
            behind_map_->set_quadrants(tr("Up on thin volume"), tr("Up on heavy volume"), tr("Down on thin volume"),
                                       tr("Down on heavy volume"));
            break;
        case Behind::Breadth:
            behind_map_->set_axis_formatters([](double v) { return fmt::pct(v, 0, false); }, whole);
            behind_map_->set_axis_titles(tr("Members that rise"), tr("Move"));
            behind_map_->set_center(50, 0);
            behind_map_->set_quadrants(tr("Up, led by few"), tr("Broad rise"), tr("Broad fall"),
                                       tr("Down, dragged by few"));
            break;
        case Behind::DayPlace:
            behind_map_->set_axis_formatters([](double v) { return fmt::pct(v, 0, false); }, whole);
            behind_map_->set_axis_titles(tr("Between the day's low and high"), tr("Move"));
            behind_map_->set_center(50, 0);
            behind_map_->set_quadrants(tr("Up, but off the high"), tr("Up, near the high"), tr("Down, near the low"),
                                       tr("Down, but off the low"));
            break;
    }
    behind_map_->set_points(points);
    behind_header_->set_title(can.size() > 1 ? tr("Move against") : tr("Move against: %1").arg(behind_name(behind_)));
}

void AsiaSnapshotPanel::render_readings() {
    using Kind = ak::SnapshotFact::Kind;
    using Tone = ui::Insight::Tone;
    const auto count = [](int k) { return fmt::number(k, 0); };
    const QString spread = tr("Up %1, down %2, unchanged %3. No move reported: %4.")
                               .arg(count(data_.up), count(data_.down), count(data_.flat), count(data_.without_move));
    QVector<ui::Insight> out;
    const QVector<ak::SnapshotFact> facts = ak::snapshot_facts(data_);
    for (const ak::SnapshotFact& f : facts) {
        const QString names = f.names.join(QStringLiteral(", "));
        ui::Insight i;
        i.weight = f.weight;
        switch (f.kind) {
            case Kind::BroadRise:
                i.tone = Tone::Up;
                i.headline = tr("A broad rise: %1 of the names are up, the median move is %2.")
                                 .arg(asp_share(f.a), fmt::pct(f.b));
                i.detail = spread;
                break;
            case Kind::BroadFall:
                i.tone = Tone::Down;
                i.headline = tr("A broad fall: %1 of the names are down, the median move is %2.")
                                 .arg(asp_share(f.a), fmt::pct(f.b));
                i.detail = spread;
                break;
            case Kind::NoSide:
                i.headline = tr("No clear side: %1 of the names are up, the median move is %2.")
                                 .arg(asp_share(f.a), fmt::pct(f.b));
                i.detail = spread;
                break;
            case Kind::LargeLead:
                i.tone = f.a > 0 && f.b < 0 ? Tone::Caution : Tone::Neutral;
                i.headline = tr("The large names do better: %1 weighted by market value, %2 for the median name.")
                                 .arg(fmt::pct(f.a), fmt::pct(f.b));
                i.detail = f.a > 0 && f.b < 0 ? tr("The sum rises although most names fall: an index hides that.")
                                              : tr("An index of these names moves with its largest members.");
                break;
            case Kind::LargeLag:
                i.headline = tr("The large names do worse: %1 weighted by market value, %2 for the median name.")
                                 .arg(fmt::pct(f.a), fmt::pct(f.b));
                i.detail = tr("An index of these names moves with its largest members.");
                break;
            case Kind::FarMoves:
                i.headline = tr("Moves of 9.9% and more: %1 up, %2 down.").arg(count(f.n), count(f.m));
                i.detail =
                    tr("Half of all moves lie between %1 and %2.").arg(fmt::pct(data_.q1, 1), fmt::pct(data_.q3, 1));
                break;
            case Kind::MoneyIn:
                i.headline = tr("Names with more money in than out: %1 of %2.").arg(count(f.n), count(f.m));
                i.detail = names.isEmpty() ? QString() : tr("Most of it: %1.").arg(names);
                break;
            case Kind::RiseSold:
                i.tone = Tone::Caution;
                i.headline = tr("Names up although money leaves: %1.").arg(count(f.n));
                i.detail = tr("Most of it leaves: %1.").arg(names);
                break;
            case Kind::FallBought:
                i.headline = tr("Names down although money comes in: %1.").arg(count(f.n));
                i.detail = tr("Most of it goes to: %1.").arg(names);
                break;
            case Kind::Busy:
                i.headline = tr("Names at three times their usual volume or more: %1. Of them up: %2.")
                                 .arg(count(f.n), count(f.m));
                i.detail = tr("The busiest: %1.").arg(names);
                break;
            case Kind::StrongFinish:
                i.tone = Tone::Up;
                i.headline = tr("Prices stand high in the range of the day: %1 near the high, %2 near the low.")
                                 .arg(asp_share(f.a), asp_share(f.b));
                i.detail = tr("Near = the upper or lower fifth of the range, %1 names.").arg(count(f.m));
                break;
            case Kind::WeakFinish:
                i.tone = Tone::Down;
                i.headline = tr("Prices stand low in the range of the day: %1 near the low, %2 near the high.")
                                 .arg(asp_share(f.b), asp_share(f.a));
                i.detail = tr("Near = the upper or lower fifth of the range, %1 names.").arg(count(f.m));
                break;
            case Kind::Concentrated:
                i.headline =
                    (data_.size == ak::Snapshot::Size::MarketValue ? tr("Ten names hold %1 of the market value.")
                                                                   : tr("Ten names take %1 of the money traded."))
                        .arg(asp_share(f.a));
                i.detail = tr("Of %1 names in the table.").arg(count(f.m));
                break;
        }
        out.append(i);
    }
    readings_->set_insights(out);
    readings_->set_empty_text(tr("Nothing to read here: this table is no list of moves."));
}

void AsiaSnapshotPanel::fit_cards() {
    const auto show = [](QWidget* w, bool on) {
        if (w->isVisibleTo(w->parentWidget()) != on)
            w->setVisible(on);
    };
    show(moves_card_, height() >= kAspTall && data_.usable);
    show(behind_card_, !choices().isEmpty());
}

void AsiaSnapshotPanel::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    fit_cards();
}

bool AsiaSnapshotPanel::eventFilter(QObject* watched, QEvent* e) {
    // More room for the map: more names on it.
    if (watched == map_stack_ && e->type() == QEvent::Resize && data_.usable &&
        std::abs(map_room() - map_cells_) > map_cells_ / 8)
        render_map();
    return QWidget::eventFilter(watched, e);
}

void AsiaSnapshotPanel::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void AsiaSnapshotPanel::retranslate() {
    const auto tile = [this](const char* key, const QString& label, const QString& tip) {
        ui::StatTile* t = tiles_->tile(QString::fromLatin1(key));
        t->set_label(label);
        t->set_tooltip_text(tip);
    };
    tile("up", tr("RISING"), tr("Share of the names with a move that are up."));
    tile("down", tr("FALLING"), tr("Share of the names with a move that are down."));
    tile("median", tr("MEDIAN MOVE"), tr("Half of the names did better, half worse."));
    tile("weighted", tr("WEIGHTED BY SIZE"),
         tr("The mean move with every name counted by its market value, as an index does."));
    tile("far", tr("FAR MOVES"), tr("Names that moved by 9.9% or more, up and down."));
    tile("extra", tr("NAMES"), QString());
    moves_header_->set_title(tr("How the moves are spread"));
    readings_header_->set_title(tr("What stands out"));
    map_->setAccessibleName(tr("Names by size, coloured by their move"));
    leaders_->setAccessibleName(tr("Largest moves"));
    moves_->setAccessibleName(tr("How the moves are spread"));
    readings_->setAccessibleName(tr("What stands out"));
    behind_map_->setAccessibleName(tr("What stands behind the moves"));
    behind_pick_->setAccessibleName(tr("Compare the moves with"));
    behind_map_->set_value_info(tr("Move"), [](double v) { return fmt::pct(v, 1); });
    render();
}

} // namespace fincept::screens
