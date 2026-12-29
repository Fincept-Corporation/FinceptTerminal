#include "screens/common/TableProfileView.h"

#include "services/analytics/TableCells.h"
#include "ui/charts/BarChart.h"
#include "ui/charts/DistributionChart.h"
#include "ui/formatting/DateFormat.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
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
#include <QPainter>
#include <QResizeEvent>
#include <QScrollArea>
#include <QStackedWidget>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTimeZone>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

namespace fincept::screens {

namespace fmt = fincept::ui::formatting;
namespace sa = fincept::services::analytics;
using Column = sa::ColumnProfile;
using Kind = sa::ColumnProfile::Kind;

namespace {

constexpr int kTpvNarrow = 900; ///< width below which the cards stand in one column
constexpr int kTpvBarsRole = Qt::UserRole + 1;
constexpr int kTpvPlaceRole = Qt::UserRole + 2;

QString tpv_sheet() {
    return QStringLiteral(
               "#tpvRoot{background:%1;}#tpvCard{background:%2;border:1px solid %3;}"
               "QScrollArea#tpvScroll{background:transparent;border:none;}QWidget#tpvBody{background:transparent;}"
               "QTableWidget#tpvTable{background:%2;alternate-background-color:%1;color:%4;border:none;"
               "outline:0;selection-background-color:%8;selection-color:%4;font-size:%5px;}"
               "QTableWidget#tpvTable::item:selected{background:%8;color:%4;border:none;}"
               "QTableWidget#tpvTable::item{padding:2px 8px;}"
               "#tpvTable QHeaderView::section{background:%2;color:%6;border:none;border-bottom:1px solid %3;"
               "padding:4px 11px;font-size:%7px;font-weight:700;}")
        .arg(ui::colors::BG_BASE(), ui::colors::BG_SURFACE(), ui::colors::BORDER_DIM(), ui::colors::TEXT_PRIMARY(),
             ui::fonts::px(-3), ui::colors::TEXT_TERTIARY(), ui::fonts::px(-4), ui::colors::ACCENT_BG());
}

// Four digits that count, and more where two ends `apart` from each other would look alike (1.0851 to 1.0854).
QString tpv_number(double v, double apart = 0) {
    const double size = std::abs(v);
    const auto decimals = [](double of, int digits) {
        return of > 0 ? digits - 1 - static_cast<int>(std::floor(std::log10(of))) : 0;
    };
    const int needed = std::clamp(std::max(decimals(size, 4), decimals(apart, 2)), 0, 8);
    return size >= 1e6 && !(apart > 0 && apart < size / 100) ? fmt::compact(v, fmt::Compact::FromSettings)
                                                             : fmt::quantity(v, needed);
}

QString tpv_full(double v) {
    return fmt::quantity(v, 8);
}

QString tpv_date(const Column& c, double ms) {
    const QDate day = QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(ms), QTimeZone::UTC).date();
    return c.form == Column::DateForm::Years ? QString::number(day.year()) : fmt::calendar_date(day);
}

/// "about 1 time in 20", worded as everywhere in the app.
QString tpv_odds(double by_luck) {
    if (by_luck < 0.001)
        return QObject::tr("less than 1 time in %1").arg(fmt::number(1000, 0));
    const double one_in = 1 / by_luck;
    const double step = one_in < 20 ? 1 : one_in < 100 ? 5 : 50;
    return QObject::tr("about 1 time in %1").arg(fmt::number(step * std::round(one_in / step), 0));
}

/// The small histogram of a column in its line of the list.
class TpvBarsDelegate : public QStyledItemDelegate {
  public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        QStyledItemDelegate::paint(p, option, index);
        const auto bars = index.data(kTpvBarsRole).value<QVector<int>>();
        const int most = bars.isEmpty() ? 0 : *std::max_element(bars.cbegin(), bars.cend());
        if (most <= 0)
            return;
        const QRectF r = QRectF(option.rect).adjusted(11, 4, -11, -4);
        const double w = std::min(r.width() / double(bars.size()), 14.0);
        p->save();
        p->setPen(Qt::NoPen);
        p->setBrush(ui::colors::chart_color(1));
        for (int i = 0; i < bars.size(); ++i) {
            if (bars.at(i) > 0) {
                const double h = std::max(1.0, r.height() * bars.at(i) / most);
                p->drawRect(QRectF(r.left() + i * w, r.bottom() - h, std::max(1.0, w - 1), h));
            }
        }
        p->restore();
    }
};

QTableWidget* tpv_table(QWidget* parent) {
    auto* t = new QTableWidget(parent);
    t->setObjectName(QStringLiteral("tpvTable"));
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setSelectionMode(QAbstractItemView::SingleSelection);
    t->setAlternatingRowColors(true);
    t->setShowGrid(false);
    t->setWordWrap(false);
    t->verticalHeader()->setVisible(false);
    t->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    ui::metrics::follow_row_height(t, 24);
    return t;
}

} // namespace

TableProfileView::TableProfileView(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("tpvRoot"));
    setAttribute(Qt::WA_StyledBackground, true);
    setStyleSheet(tpv_sheet()); // the only sheet, before any child exists
    setMinimumSize(420, 260);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(4, 4, 4, 4);
    root->setSpacing(4);
    tiles_ = new ui::KpiStrip(this);
    for (const char* key : {"rows", "complete", "repeated", "key", "look"})
        tiles_->add_tile(QString::fromLatin1(key), QString());
    root->addWidget(tiles_);
    grid_ = new QGridLayout;
    grid_->setSpacing(4);
    root->addLayout(grid_, 1);

    const auto card = [this](QFrame** frame, ui::PanelHeader** header) {
        *frame = new QFrame(this);
        (*frame)->setObjectName(QStringLiteral("tpvCard"));
        auto* v = new QVBoxLayout(*frame);
        v->setContentsMargins(1, 1, 1, 1);
        v->setSpacing(0);
        *header = new ui::PanelHeader(QString(), *frame);
        (*header)->badge_label()->setMinimumWidth(1);
        v->addWidget(*header);
        return v;
    };
    QVBoxLayout* inner = card(&columns_card_, &columns_header_);
    columns_ = tpv_table(this);
    columns_->setColumnCount(6);
    columns_->setItemDelegateForColumn(4, new TpvBarsDelegate(columns_));
    columns_->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    columns_->horizontalHeader()->setStretchLastSection(true);
    inner->addWidget(columns_, 1);
    connect(columns_, &QTableWidget::currentCellChanged, this, [this](int row, int, int before, int) {
        if (filling_ || row < 0 || row == before)
            return;
        selected_ = row;
        render_column();
    });

    inner = card(&detail_card_, &detail_header_);
    charts_ = new QStackedWidget(this);
    spread_ = new ui::DistributionChart(charts_);
    spread_->set_show_percent(false);
    bars_ = new ui::BarChart(charts_);
    bars_->set_show_values(true);
    charts_->addWidget(spread_);
    charts_->addWidget(bars_);
    inner->addWidget(charts_, 3);
    doubts_ = tpv_table(this);
    doubts_->setColumnCount(3);
    doubts_->setCursor(Qt::PointingHandCursor);
    doubts_->horizontalHeader()->setStretchLastSection(true);
    inner->addWidget(doubts_, 2);
    connect(doubts_, &QTableWidget::cellClicked, this, [this](int row, int) {
        if (const QTableWidgetItem* item = doubts_->item(row, 0))
            emit cell_clicked(item->data(kTpvPlaceRole).toInt(), selected_);
    });

    inner = card(&readings_card_, &readings_header_);
    auto* scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("tpvScroll"));
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* body = new QWidget;
    body->setObjectName(QStringLiteral("tpvBody"));
    auto* v = new QVBoxLayout(body);
    v->setContentsMargins(0, 2, 0, 2);
    readings_ = new ui::InsightList(body);
    readings_->set_max_items(14);
    connect(readings_, &ui::InsightList::link_clicked, this,
            [this](const QString& column) { columns_->setCurrentCell(column.toInt(), 0); });
    v->addWidget(readings_);
    v->addStretch(1);
    scroll->setWidget(body);
    inner->addWidget(scroll, 1);

    fmt::on_format_changed(this, [this]() { render(); });
    connect(&ui::ThemeManager::instance(), &ui::ThemeManager::appearance_settled, this, [this]() { render(); });
    retranslate();
}

void TableProfileView::set_table(const QStringList& columns, int rows, const sa::CellSource& cell) {
    profile_ = sa::profile_table(columns, rows, cell);
    // Start with the column that needs a look most; the end of a hole is nothing wrong.
    selected_ = 0;
    int most = 0;
    for (const sa::DoubtfulCell& d : std::as_const(profile_.doubts)) {
        const int weight = d.why == sa::CellDoubt::AfterGap ? 1 : d.why == sa::CellDoubt::Outlier ? 2 : 3;
        if (weight > most) {
            most = weight;
            selected_ = d.column;
        }
    }
    render();
}

QString TableProfileView::name(int column) const {
    const QString n = profile_.columns.value(column).name;
    return n.trimmed().isEmpty() ? tr("column %1").arg(column + 1) : n;
}

QString TableProfileView::names(const QVector<int>& columns) const {
    QStringList out;
    for (int c : columns.mid(0, 6))
        out.append(name(c));
    if (columns.size() > 6)
        out.append(QStringLiteral("…"));
    return out.join(QStringLiteral(", "));
}

void TableProfileView::render() {
    render_tiles();
    render_columns();
    render_column();
    render_readings();
}

void TableProfileView::render_tiles() {
    const sa::TableProfile& t = profile_;
    const auto tile = [this](const char* key, const QString& value, const QString& sub) {
        ui::StatTile* s = tiles_->tile(QString::fromLatin1(key));
        s->set_value(value);
        s->set_sub_label(sub);
    };
    const bool any = t.rows_read > 0;
    tile("rows", fmt::number(t.rows, 0),
         t.sampled() ? tr("read: %1").arg(fmt::number(t.rows_read, 0)) : tr("columns: %1").arg(t.columns.size()));
    // Never "100%" while something is missing.
    const bool nearly = any && t.complete < 100 && t.complete >= 99.95;
    tile("complete",
         any ? (nearly ? QStringLiteral("> ") + fmt::pct(99.9, 1, false) : fmt::pct(t.complete, 1, false))
             : fmt::placeholder(),
         any ? tr("cells with a value") : QString());
    tile("repeated", any ? fmt::number(t.duplicate_rows, 0) : fmt::placeholder(),
         t.duplicate_rows > 0 ? tr("row %1 repeats row %2").arg(t.duplicate_first + 1).arg(t.duplicate_of + 1)
                              : QString());
    tile("key",
         !t.key.isEmpty()  ? names(t.key)
         : t.rows_read < 3 ? fmt::placeholder()
                           : tr("None"),
         t.key_repeats > 0  ? tr("but repeated: %1").arg(t.key_repeats)
         : !t.key.isEmpty() ? tr("identifies a row")
         : t.rows_read < 3  ? QString()
                            : tr("nothing names each row"));
    tile("look", any ? fmt::number(t.doubts_found, 0) : fmt::placeholder(),
         t.doubts_found > 0 ? tr("marked with “!”") : QString());
}

void TableProfileView::render_columns() {
    filling_ = true;
    columns_->setRowCount(static_cast<int>(profile_.columns.size()));
    const auto put = [this](int row, int column, const QString& text, bool number = false) {
        auto* item = new QTableWidgetItem(text);
        item->setToolTip(text);
        if (number)
            item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        columns_->setItem(row, column, item);
        return item;
    };
    QVector<int> doubtful(profile_.columns.size(), 0);
    for (const sa::DoubtfulCell& d : std::as_const(profile_.doubts))
        ++doubtful[d.column];
    for (int i = 0; i < profile_.columns.size(); ++i) {
        const Column& c = profile_.columns.at(i);
        put(i, 0, name(i));
        QString kind;
        QString usual;
        QString in_full; // the tooltip of `usual`
        QVector<int> bars = c.bars;
        switch (c.kind) {
            case Kind::Empty:
                kind = tr("empty");
                break;
            case Kind::Number:
                kind = c.unit.isEmpty() ? (c.whole ? tr("whole number") : tr("number")) : tr("number, %1").arg(c.unit);
                usual = c.constant()
                            ? tpv_number(c.median)
                            : tr("half: %1 to %2").arg(tpv_number(c.q1, c.q3 - c.q1), tpv_number(c.q3, c.q3 - c.q1));
                in_full = c.constant() ? tpv_full(c.median)
                                       : tr("Half of the values lie between %1 and %2; the median is %3.")
                                             .arg(tpv_full(c.q1), tpv_full(c.q3), tpv_full(c.median));
                break;
            case Kind::Date:
                kind = c.with_time ? tr("date and time") : tr("date");
                usual = tr("%1 to %2").arg(tpv_date(c, c.first), tpv_date(c, c.last));
                break;
            case Kind::YesNo:
            case Kind::Text:
                kind = c.kind == Kind::YesNo ? tr("yes / no") : c.mixed ? tr("text and numbers") : tr("text");
                bars.clear();
                for (const Column::Value& v : c.top)
                    bars.append(v.count);
                if (c.distinct == c.filled && c.filled > 1)
                    usual = tr("every value once");
                else if (!c.top.isEmpty())
                    usual = tr("%1: %2").arg(c.top.first().text.simplified().left(40),
                                             fmt::pct(100.0 * c.top.first().count / std::max(1, c.filled), 0, false));
                break;
        }
        put(i, 1, kind);
        const double present = c.present(profile_.rows_read);
        put(i, 2,
            present < 100 && present >= 99.5 ? QStringLiteral("> ") + fmt::pct(99, 0, false)
                                             : fmt::pct(present, 0, false),
            true);
        put(i, 3, fmt::number(c.distinct, 0), true);
        put(i, 4, QString())->setData(kTpvBarsRole, QVariant::fromValue(bars));
        QTableWidgetItem* last = put(i, 5, usual);
        if (!in_full.isEmpty())
            last->setToolTip(in_full);
        if (doubtful.at(i) > 0) // a mark in front, so that it does not rest on colour
            columns_->item(i, 0)->setText(QStringLiteral("! ") + name(i));
    }
    const int em = columns_->fontMetrics().averageCharWidth();
    const int widths[] = {15, 17, 8, 9, 13};
    for (int c = 0; c < 5; ++c)
        columns_->setColumnWidth(c, em * widths[c]);
    if (selected_ < columns_->rowCount())
        columns_->setCurrentCell(selected_, 0);
    filling_ = false;
}

QString TableProfileView::reason(const sa::DoubtfulCell& d) const {
    const Column& c = profile_.columns.at(d.column);
    const QString how_far = fmt::number(std::abs(d.how_far), 0);
    switch (d.why) {
        case sa::CellDoubt::NotTheKind:
            return c.kind == Kind::Number ? tr("not a number")
                   : c.kind == Kind::Date ? tr("not a date")
                                          : tr("neither yes nor no");
        case sa::CellDoubt::SheetError:
            return tr("a spreadsheet error");
        case sa::CellDoubt::OtherReading:
            return c.kind == Kind::Number ? tr("written with the other decimal sign")
                                          : tr("day and month the other way round");
        case sa::CellDoubt::OtherUnit:
            return tr("another unit than the column");
        case sa::CellDoubt::Outlier:
            return c.kind == Kind::Date ? tr("far from the other dates")
                   : d.how_far > 0      ? tr("%1 usual distances above the median").arg(how_far)
                                        : tr("%1 usual distances below the median").arg(how_far);
        case sa::CellDoubt::Spike:
            return tr("jumps %1 usual steps and back").arg(how_far);
        case sa::CellDoubt::LoneZero:
            return tr("0, nothing else is near it");
        case sa::CellDoubt::LoneNegative:
            return tr("below 0, unlike the others");
        case sa::CellDoubt::Repeated:
            return tr("repeats an earlier row");
        case sa::CellDoubt::AfterGap:
            return tr("the first after the longest hole");
    }
    return {};
}

void TableProfileView::render_column() {
    const bool any = selected_ >= 0 && selected_ < profile_.columns.size();
    const Column c = any ? profile_.columns.at(selected_) : Column();
    detail_header_->set_title(any ? name(selected_) : tr("Column"));
    detail_header_->set_badge(c.by_ratio ? tr("by ratios") : QString());

    if (c.kind == Kind::Number) {
        const bool logs = c.by_ratio;
        QVector<double> drawn;
        drawn.reserve(c.values.size());
        for (double v : c.values) {
            const double t = !logs ? v : v > 0 ? std::log(v) : c.bars_from;
            drawn.append(std::clamp(t, c.bars_from, std::max(c.bars_from, c.bars_to))); // far values at the ends
        }
        spread_->clear_markers();
        const double apart = logs ? 0 : c.q3 - c.q1;
        spread_->set_value_formatter([logs, apart](double v) { return tpv_number(logs ? std::exp(v) : v, apart); });
        spread_->set_samples(drawn);
        spread_->add_marker(logs ? std::log(c.median) : c.median, tr("Median"),
                            ui::DistributionChart::MarkerRole::Median);
        spread_->set_state(c.constant() || drawn.size() < 2 ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                           tr("One value only: %1.").arg(tpv_number(c.median)));
        charts_->setCurrentWidget(spread_);
    } else {
        QStringList labels;
        QVector<double> counts;
        if (c.kind == Kind::Date) { // two small bars in one, so that the dates below have room
            const double span = c.bars_to - c.bars_from;
            for (int i = 0; i + 1 < c.bars.size(); i += 2) {
                const double at = c.bars_from + span * i / double(c.bars.size());
                labels.append(fmt::axis_label_daily(static_cast<qint64>(at / 1000), static_cast<qint64>(span / 1000)));
                counts.append(c.bars.at(i) + c.bars.at(i + 1));
            }
        } else {
            for (const Column::Value& v : c.top) {
                labels.append(v.text.simplified().left(28));
                counts.append(v.count);
            }
        }
        bars_->set_orientation(c.kind == Kind::Date ? Qt::Vertical : Qt::Horizontal);
        bars_->set_show_values(c.kind != Kind::Date);
        bars_->set_value_formatter([](double v) { return fmt::number(v, 0); });
        bars_->set_data(labels, counts, tr("Rows"));
        const bool once = c.kind == Kind::Text && c.distinct == c.filled && c.filled > 1;
        bars_->set_state(counts.isEmpty() || once ? ui::PaintedChart::Empty : ui::PaintedChart::Ready,
                         once  ? tr("Every value occurs once.")
                         : any ? tr("This column has no values.")
                               : tr("No rows to look at."));
        charts_->setCurrentWidget(bars_);
    }

    doubts_->setRowCount(0);
    for (const sa::DoubtfulCell& d : std::as_const(profile_.doubts)) {
        if (d.column != selected_)
            continue;
        const int row = doubts_->rowCount();
        doubts_->insertRow(row);
        auto* place = new QTableWidgetItem(fmt::number(d.row + 1, 0));
        place->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        place->setData(kTpvPlaceRole, d.row);
        doubts_->setItem(row, 0, place);
        auto* shown = new QTableWidgetItem(d.shown.simplified().left(60));
        shown->setToolTip(d.shown.left(500));
        doubts_->setItem(row, 1, shown);
        doubts_->setItem(row, 2, new QTableWidgetItem(reason(d)));
    }
    doubts_->setVisible(doubts_->rowCount() > 0);
    if (doubts_->rowCount() == sa::kMostDoubts) // the list ends there, the column may not
        detail_header_->set_badge(tr("cells listed: the first %1").arg(sa::kMostDoubts));
    const int em = doubts_->fontMetrics().averageCharWidth();
    doubts_->setColumnWidth(0, em * 11);
    doubts_->setColumnWidth(1, em * 20);
}

void TableProfileView::render_readings() {
    using Tone = ui::Insight::Tone;
    const sa::TableProfile& t = profile_;
    QVector<ui::Insight> out;
    // `column`: a click on the line selects it in the list.
    const auto say = [&out](double weight, Tone tone, const QString& headline, const QString& detail = {},
                            int column = -1) {
        ui::Insight i;
        i.weight = weight;
        i.tone = tone;
        i.headline = headline;
        i.detail = detail;
        i.link = column >= 0 ? QString::number(column) : QString();
        out.append(i);
    };
    if (t.sampled())
        say(20, Tone::Neutral,
            tr("This is a sample: %1 of %2 rows were read.").arg(fmt::number(t.rows_read, 0), fmt::number(t.rows, 0)),
            tr("Neighbouring rows, taken evenly from the first to the last. Counts are of the rows read."));
    QVector<int> single;
    QVector<int> hollow;
    int worst = -1;
    for (int i = 0; i < t.columns.size(); ++i) {
        const Column& c = t.columns.at(i);
        const bool numbers = c.kind == Kind::Number;
        if (c.kind == Kind::Empty) {
            hollow.append(i);
            continue;
        }
        if (c.constant() && t.rows_read > 1)
            single.append(i);
        if (c.missing > 0 && (worst < 0 || c.missing > t.columns.at(worst).missing))
            worst = i;
        if (c.reading == Column::Reading::Unclear || c.settled_by_others) {
            const sa::CellReading both = sa::read_cell_text(c.example);
            const auto shown = [&](double v) { return numbers ? fmt::quantity(v, 6) : tpv_date(c, v); };
            const bool first = c.reading != Column::Reading::Comma;
            say(c.settled_by_others ? 5 : 15, c.settled_by_others ? Tone::Neutral : Tone::Caution,
                tr("%1: “%2” is read as %3, but could be %4.")
                    .arg(name(i), c.example, shown(first ? both.value : both.other),
                         shown(first ? both.other : both.value)),
                c.settled_by_others ? tr("The other columns of the table are written that way.")
                                    : tr("No cell of the table decides it."),
                i);
        }
        if (c.misfits > 0)
            say(14, Tone::Caution, tr("%1: cells that do not fit the column: %2.").arg(name(i)).arg(c.misfits), {}, i);
        // Perhaps wrong figures, all of one column in one line.
        QStringList odd;
        const auto count = [&odd](int n, const QString& text) {
            if (n > 0)
                odd.append(text.arg(n));
        };
        count(c.spikes, tr("jumping away and back: %1"));
        count(c.lone_zeros, tr("0 where nothing else is near it: %1"));
        count(c.lone_negatives, tr("below 0, unlike the others: %1"));
        count(c.other_unit, tr("in another unit: %1"));
        if (!odd.isEmpty())
            say(16, Tone::Caution, tr("%1: figures that may be wrong.").arg(name(i)),
                tr("Rows %1.").arg(odd.join(QStringLiteral("; "))), i);
        if (c.stand_ins > 0)
            say(12, Tone::Caution,
                tr("%1: %2 occurs again and again, far from the rest.").arg(name(i), fmt::quantity(c.stand_in, 6)),
                tr("Rows: %1. It may stand for “no value”.").arg(c.stand_ins), i);
        if (c.spellings > 0)
            say(9, Tone::Caution, tr("%1: “%2” and “%3” may be the same.").arg(name(i), c.spelled, c.spelled_too),
                tr("Values that differ only in capitals or spaces: %1.").arg(c.spellings), i);
        if (c.gaps > 0 && c.kind == Kind::Date && i == t.time_column)
            say(11, Tone::Neutral, tr("%1: the longest hole ends on %2.").arg(name(i), tpv_date(c, c.after_gap)),
                tr("Holes: %1.").arg(c.gaps) +
                    (c.step == Column::Step::Weekday
                         ? QLatin1Char(' ') + tr("Weekdays without a row: %1, holidays among them.").arg(c.skipped)
                         : QString()));
    }
    if (worst >= 0) {
        const Column& c = t.columns.at(worst);
        say(13, Tone::Neutral,
            tr("Most is missing in %1: %2 of its cells.")
                .arg(name(worst), fmt::pct(100.0 * c.missing / t.rows_read, 1, false)),
            c.missing_words > 0 ? tr("Written out as “%1” or alike: %2.").arg(c.missing_word).arg(c.missing_words)
                                : QString());
    }
    if (!hollow.isEmpty())
        say(8, Tone::Neutral, tr("Empty: %1.").arg(names(hollow)));
    if (!single.isEmpty())
        say(7, Tone::Neutral, tr("One value only: %1.").arg(names(single)));
    if (t.empty_rows > 0)
        say(8, Tone::Neutral, tr("Empty rows: %1.").arg(t.empty_rows));
    for (const auto& pair : t.same)
        say(8, Tone::Neutral, tr("The same in every row: %1 and %2.").arg(name(pair.second), name(pair.first)));

    const QString basis =
        t.on_changes ? tr("Compared by their changes from row to row, by rank.") : tr("Compared row by row, by rank.");
    for (const QVector<int>& group : t.as_one)
        say(6, Tone::Neutral, tr("Nearly one figure under several names: %1.").arg(names(group)), basis);
    const auto within = [&t](const sa::ColumnPair& p) {
        return std::any_of(t.as_one.cbegin(), t.as_one.cend(),
                           [&p](const QVector<int>& g) { return g.contains(p.a) && g.contains(p.b); });
    };
    int told = 0;
    for (const sa::ColumnPair& p : t.pairs) {
        if (within(p) || told == 2)
            continue;
        ++told;
        say(5.5 - 0.1 * told, Tone::Neutral,
            (p.rank > 0 ? tr("Move together: %1 and %2 (%3).") : tr("Move against each other: %1 and %2 (%3)."))
                .arg(name(p.a), name(p.b), fmt::signed_number(p.rank, 2)),
            basis + QLatin1Char(' ') +
                tr("Luck alone does as much in one of all pairs (%1) %2.")
                    .arg(t.pairs_tested)
                    .arg(tpv_odds(p.by_luck)));
    }
    QVector<int> up;
    QVector<int> down;
    double luck = 0;
    for (const sa::ColumnTrend& trend : t.trends) {
        (trend.rank > 0 ? up : down).append(trend.column);
        luck = std::max(luck, trend.by_luck);
    }
    const QString tested = tr("Luck alone does as much in one of the columns tested (%1) %2 at most.")
                               .arg(t.trends_tested)
                               .arg(tpv_odds(luck));
    if (!up.isEmpty())
        say(5, Tone::Neutral, tr("Rising along %1: %2.").arg(name(t.time_column), names(up)), tested);
    if (!down.isEmpty())
        say(4.9, Tone::Neutral, tr("Falling along %1: %2.").arg(name(t.time_column), names(down)),
            up.isEmpty() ? tested : QString());
    readings_->set_insights(out);
    readings_->set_empty_text(t.rows_read > 0 ? tr("Nothing stands out.") : tr("No rows to look at."));
}

void TableProfileView::resizeEvent(QResizeEvent* e) {
    QWidget::resizeEvent(e);
    const bool wide = width() >= kTpvNarrow;
    if (grid_->count() == 3 && grid_->property("tpvWide").toBool() == wide)
        return;
    grid_->setProperty("tpvWide", wide);
    for (QFrame* f : {columns_card_, detail_card_, readings_card_})
        grid_->removeWidget(f);
    grid_->addWidget(columns_card_, 0, 0);
    grid_->addWidget(detail_card_, wide ? 0 : 1, wide ? 1 : 0, wide ? 2 : 1, 1);
    grid_->addWidget(readings_card_, wide ? 1 : 2, 0);
    grid_->setColumnStretch(0, 3);
    grid_->setColumnStretch(1, wide ? 2 : 0);
    grid_->setRowStretch(0, 3);
    grid_->setRowStretch(1, wide ? 2 : 3);
    grid_->setRowStretch(2, wide ? 0 : 2);
}

void TableProfileView::changeEvent(QEvent* e) {
    if (e->type() == QEvent::LanguageChange)
        retranslate();
    QWidget::changeEvent(e);
}

void TableProfileView::retranslate() {
    columns_header_->set_title(tr("Columns"));
    readings_header_->set_title(tr("Before you rely on it"));
    const auto tile = [this](const char* key, const QString& label, const QString& tip = {}) {
        ui::StatTile* s = tiles_->tile(QString::fromLatin1(key));
        s->set_label(label);
        s->set_tooltip_text(tip);
    };
    tile("rows", tr("ROWS"));
    tile("complete", tr("COMPLETE"));
    tile("repeated", tr("REPEATED ROWS"), tr("Rows equal to an earlier one in every column."));
    tile("key", tr("KEY"), tr("The column, or a date and a name together, that is different in every row."));
    tile("look", tr("CELLS WORTH A LOOK"),
         tr("Not wrong for certain. An outlier lies farther from the median than the farthest value of a bell-shaped "
            "column of this length does 19 times in 20, measured in median distances; a column spread over magnitudes "
            "is judged by ratios."));
    columns_->setHorizontalHeaderLabels(
        {tr("Column"), tr("Kind"), tr("Filled"), tr("Distinct"), tr("Spread"), tr("Usual")});
    doubts_->setHorizontalHeaderLabels({tr("Row"), tr("Value"), tr("Worth a look because")});
    // A title stands where its cells do: figures right, the rest left.
    for (QTableWidgetItem* title :
         {columns_->horizontalHeaderItem(2), columns_->horizontalHeaderItem(3), doubts_->horizontalHeaderItem(0)})
        title->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
    columns_->setAccessibleName(tr("What each column holds"));
    doubts_->setAccessibleName(tr("Cells of the column worth a look"));
    spread_->setAccessibleName(tr("How the values of the column are spread"));
    bars_->setAccessibleName(tr("Most frequent values of the column, or rows through time"));
    readings_->setAccessibleName(tr("What to know before relying on the table"));
    render();
}

} // namespace fincept::screens
