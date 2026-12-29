#pragma once
// ChartDrawings — the pure rules of the trading chart: where a saved drawing sits on the bars
// that are loaded, the calendar day and the session of a bar, the zone of the time axis and the
// decimals of its prices.
//
// A drawing belongs to its instrument, not to one chart: it survives another timeframe, a refresh
// that brings other bars, a second window and a restart. The chart page knows bars by position
// only, so a point is saved as "the bar that opened then, n bars to the right" and is placed again
// on every series that is loaded.
//
// Qt Core, MarketSessions and the number formatter only; unit-tested in tst_chart_drawings.cpp.

#include "core/market/MarketSessions.h"
#include "ui/formatting/FormatSettings.h"
#include "ui/formatting/NumberFormat.h"

#include <QDate>
#include <QJsonArray>
#include <QString>
#include <QTimeZone>
#include <QVector>

#include <optional>

namespace fincept::ui::chart_drawings {

inline constexpr int kDaySecs = 86400;

// ── Bars ─────────────────────────────────────────────────────────────────────

/// The calendar day of a bar of a day or longer. Feeds stamp such bars with 00:00 UTC of the day,
/// the exchange's local midnight or its session open; the day is the exchange's in every case.
QDate day_of_bar(qint64 open_ms, const core::market::Venue* venue);

/// The timestamp a bar gets on the page: its opening time, and from a day up 00:00 UTC of its
/// calendar day (the axis runs in UTC then), so no zone can move a day bar to the day before.
qint64 page_time(qint64 open_ms, int bar_secs, const core::market::Venue* venue);

/// The bar of a day or longer that a trade at `now_ms` belongs to, as a page time: the last loaded
/// one (`last_page_ms`), or the one of a later day or week.
qint64 forming_day_bar(qint64 last_page_ms, int bar_secs, qint64 now_ms, const core::market::Venue* venue);

/// Numbers the trading sessions of bars shorter than a day: a new number starts VWAP again. Nothing
/// for longer bars and for an unknown market.
class SessionNumbers {
  public:
    SessionNumbers(int bar_secs, const core::market::Venue* venue) : bar_secs_(bar_secs), venue_(venue) {}
    std::optional<int> of(qint64 open_ms);

  private:
    int bar_secs_;
    const core::market::Venue* venue_;
    // Sessions begin on the quarter hour in every zone: one look-up answers for all of it.
    qint64 quarter_ = -1;
    int number_ = 0;
};

/// The bars that are on screen, oldest first.
struct Series {
    int id = 0;       ///< names the series in what the page reports
    int bar_secs = 0; ///< 60 … 604800
    const core::market::Venue* venue = nullptr;
    QVector<qint64> page_ms; ///< page_time() of every bar, ascending
    QVector<qint64> open_ms; ///< the opening time as the feed stamped it

    bool by_day() const { return bar_secs >= kDaySecs; }
    /// Adds a bar after the last one, or replaces the last one when it is the same bar. An older
    /// bar is ignored (false).
    bool add(qint64 bar_open_ms);
    /// The same with a page time that is already known (see forming_day_bar).
    bool add_at(qint64 bar_page_ms, qint64 bar_open_ms);
};

// ── Drawings as they are saved ───────────────────────────────────────────────

struct Point {
    qint64 at_ms = 0; ///< the moment of the bar it sits on (a day bar: that day's session open)
    int bar_secs = 0; ///< the length of that bar; 0 = the point is a price alone
    int offset = 0;   ///< bars to the right of it (left when negative): a point beside the bars
    double price = 0;
    bool operator==(const Point&) const = default;
};

struct Drawing {
    QString id;   ///< unique over all instruments and windows
    QString name; ///< the chart library's name of the tool ("segment", "fibonacciLine")
    QString pane; ///< the indicator whose pane it was drawn on; empty = the price pane
    QString text; ///< what an annotation says
    QVector<Point> points;
    bool operator==(const Drawing&) const = default;
};

/// A drawing that is a price alone (horizontal line, price tag): it shows on every series.
bool is_price_only(const QString& name);

QJsonArray to_json(const QVector<Drawing>& drawings);
/// Entries without an id, a name or a usable point are left out.
QVector<Drawing> from_json(const QJsonArray& stored);

// ── Drawings as the page has them ────────────────────────────────────────────

struct PagePoint {
    std::optional<qint64> ms; ///< the page time of the bar, when it sits on a loaded one
    std::optional<int> index; ///< the position among the bars; may lie before the first or after the last
    double price = 0;
};

struct PageDrawing {
    QString id;
    QString name;
    QString pane;
    QString text;
    QVector<PagePoint> points;
};

QJsonArray page_to_json(const QVector<PageDrawing>& drawings);
QVector<PageDrawing> page_from_json(const QJsonArray& reported);

/// The position of a saved point among the loaded bars (beyond the last one for a later moment),
/// or nothing when it lies before the first loaded bar.
std::optional<int> position_of(const Series& series, const Point& point);

struct Placement {
    QVector<PageDrawing> drawings;
    int outside = 0; ///< drawings that begin before the first loaded bar: kept, not shown
};
Placement place(const QVector<Drawing>& saved, const Series& series);

/// `saved` after what the user did on one chart: `before` is what that chart had, `now` what it has.
/// Untouched drawings and points keep the moment they were saved with; a drawing this chart never
/// showed (outside its bars, or added by another window) stays; one that is gone from `now` was
/// removed by the user; one another window removed in the meantime does not come back.
QVector<Drawing> merge(const QVector<Drawing>& saved, const QVector<PageDrawing>& before,
                       const QVector<PageDrawing>& now, const Series& series);

// ── Axes ─────────────────────────────────────────────────────────────────────

/// Which zone the user wants on the time axis of one chart.
enum class AxisZone {
    Automatic, ///< the exchange's time, unless Settings names a zone
    Exchange,  ///< the exchange's time, whatever Settings says
    Settings,  ///< the display time zone of Settings
};

/// The market is an exchange with a time of its own. FX and crypto trade around the clock on none:
/// their axis follows Settings.
bool has_exchange_time(const core::market::Venue* venue);

/// The zone of the time axis. `settings_zone` is what FormatSettings::display_zone() gives for the
/// instrument's exchange. Bars of a day or longer carry a date only: UTC (see page_time()).
QTimeZone axis_zone(AxisZone choice, const core::market::Venue* venue, int bar_secs,
                    formatting::TimeZoneMode settings_mode, const QTimeZone& settings_zone);

/// Decimals of the price axis for the latest closes. `quote_digits` is what the quote feed says
/// (-1 = unknown). An FX rate gets its fractional pip (1.08505, 149.123); a currency without
/// decimals only those its prices use; and where prices are exact ticks (`exact_ticks`: futures,
/// crypto, an unknown market) the decimals the ticks use.
int axis_decimals(const QVector<double>& closes, int quote_digits, const formatting::InstrumentFmt& inst,
                  bool exact_ticks);
/// Decimals of the volumes: none for whole numbers.
int volume_decimals(const QVector<double>& volumes);

} // namespace fincept::ui::chart_drawings
