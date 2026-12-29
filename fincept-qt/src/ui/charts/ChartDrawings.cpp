#include "ui/charts/ChartDrawings.h"

#include "ui/charts/ChartRanges.h"
#include "ui/formatting/CurrencyTable.h"

#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace fincept::ui::chart_drawings {

namespace {

constexpr qint64 kCdrawDayMs = 86400LL * 1000;
constexpr double kCdrawYearMs = 365.25 * 86400.0 * 1000.0;
/// Offsets and positions stay far inside what the page can compute with.
constexpr double kCdrawMaxBars = 1.0e6;

qint64 cdraw_midnight_ms(const QDate& day) {
    return QDateTime(day, QTime(0, 0), QTimeZone::UTC).toMSecsSinceEpoch();
}

QDate cdraw_utc_day(qint64 ms) {
    return QDateTime::fromMSecsSinceEpoch(ms, QTimeZone::UTC).date();
}

/// The day a saved point belongs to on a chart of day or week bars.
QDate cdraw_day_of_point(const Point& p, const core::market::Venue* venue) {
    if (p.bar_secs >= kDaySecs)
        return day_of_bar(p.at_ms, venue);
    const QDateTime utc = QDateTime::fromMSecsSinceEpoch(p.at_ms, QTimeZone::UTC);
    return venue ? core::market::trading_date(*venue, utc) : utc.date();
}

/// What a point on this bar is saved as: the opening time; for a day bar the day's session open, so
/// that the point falls on the first bar of that day on an intraday chart.
qint64 cdraw_anchor_ms(const Series& s, int bar) {
    const qint64 open_ms = s.open_ms.at(bar);
    if (!s.by_day() || !s.venue)
        return open_ms;
    const QDate day = cdraw_utc_day(s.page_ms.at(bar));
    QDateTime open = core::market::session_open_utc(*s.venue, day);
    if (!open.isValid())
        open = QDateTime(day, QTime(12, 0), s.venue->tz); // a bar on a day the calendar has closed
    return open.isValid() ? open.toMSecsSinceEpoch() : open_ms;
}

double cdraw_bars_per_year(const core::market::Venue* venue, int bar_secs) {
    if (!venue)
        venue = core::market::venue_by_code(QStringLiteral("NYSE")); // an unknown market: an ordinary stock year
    return venue ? core::market::bars_per_year(*venue, bar_secs) : 0.0;
}

/// `offset` counted in bars of `from_secs` as bars of `to_secs`: the same trading time.
int cdraw_rescale(int offset, int from_secs, int to_secs, const core::market::Venue* venue) {
    if (offset == 0 || from_secs == to_secs)
        return offset;
    const double from = cdraw_bars_per_year(venue, from_secs);
    const double to = cdraw_bars_per_year(venue, to_secs);
    if (!(from > 0.0) || !(to > 0.0))
        return offset;
    return int(std::lround(std::clamp(offset * (to / from), -kCdrawMaxBars, kCdrawMaxBars)));
}

int cdraw_index_of(const QVector<qint64>& sorted, qint64 ms) {
    const auto it = std::lower_bound(sorted.cbegin(), sorted.cend(), ms);
    return it != sorted.cend() && *it == ms ? int(it - sorted.cbegin()) : -1;
}

/// The point as the page reports it → as it is saved.
std::optional<Point> cdraw_point_from_page(const Series& s, const PagePoint& p, bool price_only) {
    if (!std::isfinite(p.price))
        return std::nullopt;
    Point out;
    out.price = p.price;
    if (price_only)
        return out;
    const int n = int(s.page_ms.size());
    if (n == 0)
        return std::nullopt;
    // A bar's time says more than its position: a line begun before a refresh keeps the positions
    // of the bars it was begun on.
    int at = p.ms ? cdraw_index_of(s.page_ms, *p.ms) : -1;
    if (at < 0) {
        if (!p.index)
            return std::nullopt;
        at = *p.index;
    }
    const int bar = std::clamp(at, 0, n - 1);
    out.at_ms = cdraw_anchor_ms(s, bar);
    out.bar_secs = s.bar_secs;
    out.offset = at - bar;
    return out;
}

std::optional<Drawing> cdraw_from_page(const Series& s, const PageDrawing& d) {
    if (d.id.isEmpty() || d.name.isEmpty() || d.points.isEmpty())
        return std::nullopt;
    Drawing out{d.id, d.name, d.pane, d.text, {}};
    const bool price_only = is_price_only(d.name);
    for (const PagePoint& p : d.points) {
        const auto point = cdraw_point_from_page(s, p, price_only);
        if (!point)
            return std::nullopt;
        out.points.append(*point);
        if (price_only)
            break;
    }
    return out;
}

/// The page fills in the time of a point once a bar gets there, so positions are compared.
bool cdraw_same_spot(const PagePoint& a, const PagePoint& b, bool price_only) {
    return a.price == b.price && (price_only || a.index == b.index);
}

/// The fewest decimals that write two thirds of the prices exactly (at most five).
int cdraw_decimals_in_use(const QVector<double>& prices) {
    constexpr int kMax = 5;
    double scale = 1.0;
    for (int d = 0; d < kMax; ++d, scale *= 10.0) {
        qsizetype total = 0;
        qsizetype exact = 0;
        for (const double p : prices) {
            if (!std::isfinite(p))
                continue;
            ++total;
            const double x = p * scale;
            if (std::fabs(x - std::round(x)) <= 1e-6 + std::fabs(x) * 1e-12)
                ++exact;
        }
        if (total == 0)
            return 0;
        if (exact * 3 >= total * 2)
            return d;
    }
    return kMax;
}

int cdraw_fx_decimals(double rate) {
    const double a = std::fabs(rate);
    if (a >= 1000.0)
        return 2;
    if (a >= 100.0)
        return 3;
    if (a >= 10.0)
        return 4;
    return a >= 0.01 ? 5 : 6;
}

} // namespace

// ── Bars ─────────────────────────────────────────────────────────────────────

QDate day_of_bar(qint64 open_ms, const core::market::Venue* venue) {
    const QDateTime utc = QDateTime::fromMSecsSinceEpoch(open_ms, QTimeZone::UTC);
    if (utc.time() == QTime(0, 0))
        return utc.date(); // the stamp is the date itself
    if (venue)
        return core::market::trading_date(*venue, utc);
    // The local midnight of an unknown exchange, from eleven hours west to twelve east of UTC.
    return utc.addSecs(13LL * 3600).date();
}

qint64 page_time(qint64 open_ms, int bar_secs, const core::market::Venue* venue) {
    return bar_secs >= kDaySecs ? cdraw_midnight_ms(day_of_bar(open_ms, venue)) : open_ms;
}

qint64 forming_day_bar(qint64 last_page_ms, int bar_secs, qint64 now_ms, const core::market::Venue* venue) {
    const QDateTime now = QDateTime::fromMSecsSinceEpoch(now_ms, QTimeZone::UTC);
    const QDate today = venue ? core::market::trading_date(*venue, now) : now.date();
    const qint64 step = std::max(1, bar_secs / kDaySecs);
    const qint64 days = cdraw_utc_day(last_page_ms).daysTo(today);
    return days < step ? last_page_ms : last_page_ms + (days / step) * step * kCdrawDayMs;
}

std::optional<int> SessionNumbers::of(qint64 open_ms) {
    if (!venue_ || bar_secs_ >= kDaySecs || open_ms < 0)
        return std::nullopt;
    const qint64 quarter = open_ms / (15LL * 60 * 1000);
    if (quarter != quarter_) {
        quarter_ = quarter;
        const QDateTime utc = QDateTime::fromMSecsSinceEpoch(open_ms, QTimeZone::UTC);
        number_ = int(core::market::trading_date(*venue_, utc).toJulianDay());
    }
    return number_;
}

bool Series::add(qint64 bar_open_ms) {
    return add_at(page_time(bar_open_ms, bar_secs, venue), bar_open_ms);
}

bool Series::add_at(qint64 bar_page_ms, qint64 bar_open_ms) {
    if (!page_ms.isEmpty()) {
        if (bar_page_ms < page_ms.last())
            return false;
        if (bar_page_ms == page_ms.last()) {
            open_ms.last() = bar_open_ms;
            return true;
        }
    }
    page_ms.append(bar_page_ms);
    open_ms.append(bar_open_ms);
    return true;
}

// ── Saved form ───────────────────────────────────────────────────────────────

bool is_price_only(const QString& name) {
    return name == QLatin1String("horizontalStraightLine") || name == QLatin1String("simpleTag");
}

QJsonArray to_json(const QVector<Drawing>& drawings) {
    QJsonArray out;
    for (const Drawing& d : drawings) {
        QJsonArray points;
        for (const Point& p : d.points) {
            QJsonObject o{{QStringLiteral("v"), p.price}};
            if (p.bar_secs > 0) {
                o.insert(QStringLiteral("t"), p.at_ms);
                o.insert(QStringLiteral("s"), p.bar_secs);
                if (p.offset != 0)
                    o.insert(QStringLiteral("n"), p.offset);
            }
            points.append(o);
        }
        QJsonObject o{
            {QStringLiteral("id"), d.id}, {QStringLiteral("name"), d.name}, {QStringLiteral("points"), points}};
        if (!d.pane.isEmpty())
            o.insert(QStringLiteral("pane"), d.pane);
        if (!d.text.isEmpty())
            o.insert(QStringLiteral("text"), d.text);
        out.append(o);
    }
    return out;
}

QVector<Drawing> from_json(const QJsonArray& stored) {
    QVector<Drawing> out;
    QSet<QString> seen;
    for (const auto& value : stored) {
        const QJsonObject o = value.toObject();
        Drawing d;
        d.id = o.value(QStringLiteral("id")).toString();
        d.name = o.value(QStringLiteral("name")).toString();
        d.pane = o.value(QStringLiteral("pane")).toString();
        d.text = o.value(QStringLiteral("text")).toString();
        if (d.id.isEmpty() || d.name.isEmpty() || seen.contains(d.id))
            continue;
        const bool price_only = is_price_only(d.name);
        bool usable = true;
        for (const auto& pv : o.value(QStringLiteral("points")).toArray()) {
            const QJsonObject po = pv.toObject();
            Point p;
            const QJsonValue price = po.value(QStringLiteral("v"));
            p.price = price.toDouble();
            if (!price_only) {
                p.at_ms = po.value(QStringLiteral("t")).toInteger();
                p.bar_secs = po.value(QStringLiteral("s")).toInt();
                p.offset = po.value(QStringLiteral("n")).toInt();
            }
            usable = usable && price.isDouble() && (price_only || (p.at_ms > 0 && p.bar_secs > 0));
            d.points.append(p);
        }
        if (!usable || d.points.isEmpty())
            continue;
        seen.insert(d.id);
        out.append(d);
    }
    return out;
}

// ── Page form ────────────────────────────────────────────────────────────────

QJsonArray page_to_json(const QVector<PageDrawing>& drawings) {
    QJsonArray out;
    for (const PageDrawing& d : drawings) {
        QJsonArray points;
        for (const PagePoint& p : d.points) {
            QJsonObject o{{QStringLiteral("v"), p.price}};
            if (p.ms)
                o.insert(QStringLiteral("t"), *p.ms);
            if (p.index)
                o.insert(QStringLiteral("i"), *p.index);
            points.append(o);
        }
        out.append(QJsonObject{{QStringLiteral("id"), d.id},
                               {QStringLiteral("name"), d.name},
                               {QStringLiteral("pane"), d.pane},
                               {QStringLiteral("text"), d.text},
                               {QStringLiteral("points"), points}});
    }
    return out;
}

QVector<PageDrawing> page_from_json(const QJsonArray& reported) {
    QVector<PageDrawing> out;
    for (const auto& value : reported) {
        const QJsonObject o = value.toObject();
        PageDrawing d;
        d.id = o.value(QStringLiteral("id")).toString();
        d.name = o.value(QStringLiteral("name")).toString();
        d.pane = o.value(QStringLiteral("pane")).toString();
        d.text = o.value(QStringLiteral("text")).toString();
        if (d.id.isEmpty())
            continue;
        for (const auto& pv : o.value(QStringLiteral("points")).toArray()) {
            const QJsonObject po = pv.toObject();
            PagePoint p;
            if (po.value(QStringLiteral("t")).isDouble())
                p.ms = po.value(QStringLiteral("t")).toInteger();
            const QJsonValue index = po.value(QStringLiteral("i"));
            if (index.isDouble())
                p.index = int(std::lround(std::clamp(index.toDouble(), -kCdrawMaxBars, kCdrawMaxBars)));
            const QJsonValue price = po.value(QStringLiteral("v"));
            p.price = price.isDouble() ? price.toDouble() : std::nan("");
            d.points.append(p);
        }
        out.append(d);
    }
    return out;
}

std::optional<int> position_of(const Series& series, const Point& point) {
    const int n = int(series.page_ms.size());
    if (n == 0 || point.bar_secs <= 0 || series.bar_secs <= 0)
        return std::nullopt;
    const qint64 at = series.by_day() ? cdraw_midnight_ms(cdraw_day_of_point(point, series.venue)) : point.at_ms;
    const qint64 bar_ms = qint64(series.bar_secs) * 1000;
    const int before =
        chart_ranges::bar_containing(n, double(at), [&series](int i) { return double(series.page_ms.at(i)); });

    int bar = before;
    if (before < 0 || at >= series.page_ms.at(before) + bar_ms) {
        const bool more = before + 1 < n;
        if (more && point.bar_secs > series.bar_secs &&
            series.page_ms.at(before + 1) < at + qint64(point.bar_secs) * 1000) {
            bar = before + 1; // drawn on a longer bar: the first of the bars it is made of
        } else if (before < 0) {
            return std::nullopt;
        } else if (!more) {
            // Later than everything loaded: as far to the right as that time is long.
            const double per_ms = cdraw_bars_per_year(series.venue, series.bar_secs) / kCdrawYearMs;
            const double bars = std::min(double(at - series.page_ms.at(before)) * per_ms, kCdrawMaxBars);
            bar = before + std::max(1, int(std::lround(bars)));
        }
        // else: nothing traded at that moment on this feed; the bar before it stands.
    }
    return bar + cdraw_rescale(point.offset, point.bar_secs, series.bar_secs, series.venue);
}

Placement place(const QVector<Drawing>& saved, const Series& series) {
    Placement out;
    for (const Drawing& d : saved) {
        PageDrawing shown{d.id, d.name, d.pane, d.text, {}};
        const bool price_only = is_price_only(d.name);
        bool fits = true;
        for (const Point& p : d.points) {
            PagePoint on_page;
            on_page.price = p.price;
            if (!price_only) {
                const auto index = position_of(series, p);
                if (!index) {
                    fits = false;
                    break;
                }
                on_page.index = *index;
                if (*index >= 0 && *index < series.page_ms.size())
                    on_page.ms = series.page_ms.at(*index);
            }
            shown.points.append(on_page);
        }
        if (fits)
            out.drawings.append(shown);
        else
            ++out.outside;
    }
    return out;
}

QVector<Drawing> merge(const QVector<Drawing>& saved, const QVector<PageDrawing>& before,
                       const QVector<PageDrawing>& now, const Series& series) {
    QHash<QString, const PageDrawing*> was;
    QHash<QString, const PageDrawing*> is;
    for (const PageDrawing& d : before)
        was.insert(d.id, &d);
    for (const PageDrawing& d : now)
        is.insert(d.id, &d);

    QVector<Drawing> out;
    QSet<QString> known;
    for (const Drawing& d : saved) {
        known.insert(d.id);
        const PageDrawing* w = was.value(d.id, nullptr);
        const PageDrawing* c = is.value(d.id, nullptr);
        if (!c) {
            if (!w)
                out.append(d); // never shown on this chart
            continue;
        }
        const bool price_only = is_price_only(d.name);
        auto changed = cdraw_from_page(series, *c);
        if (!changed) {
            out.append(d);
            continue;
        }
        if (w && w->points.size() == c->points.size()) {
            for (qsizetype i = 0; i < changed->points.size() && i < d.points.size(); ++i)
                if (cdraw_same_spot(w->points.at(i), c->points.at(i), price_only))
                    changed->points[i] = d.points.at(i);
        }
        out.append(*changed);
    }
    for (const PageDrawing& c : now) {
        if (known.contains(c.id) || was.contains(c.id))
            continue; // the latter: removed by another window while it was on this chart
        if (const auto added = cdraw_from_page(series, c))
            out.append(*added);
    }
    return out;
}

// ── Axes ─────────────────────────────────────────────────────────────────────

bool has_exchange_time(const core::market::Venue* venue) {
    return venue && venue->tz.isValid() &&
           (venue->kind == core::market::VenueKind::Equity || venue->kind == core::market::VenueKind::Futures);
}

QTimeZone axis_zone(AxisZone choice, const core::market::Venue* venue, int bar_secs,
                    formatting::TimeZoneMode settings_mode, const QTimeZone& settings_zone) {
    if (bar_secs >= kDaySecs)
        return QTimeZone(QTimeZone::UTC);
    const bool exchange = choice == AxisZone::Exchange ||
                          (choice == AxisZone::Automatic && settings_mode == formatting::TimeZoneMode::Local);
    return exchange && has_exchange_time(venue) ? venue->tz : settings_zone;
}

int axis_decimals(const QVector<double>& closes, int quote_digits, const formatting::InstrumentFmt& inst,
                  bool exact_ticks) {
    int decimals = -1;
    for (const double c : closes) {
        if (std::isfinite(c) && c != 0.0)
            decimals = std::max(decimals, inst.fx ? cdraw_fx_decimals(c) : formatting::price_decimals(c, inst));
    }
    if (inst.fx)
        return decimals < 0 ? 5 : decimals;

    formatting::CurrencySpec currency;
    const bool whole_money =
        formatting::find_currency(inst.currency, &currency) && currency.decimals == 0 && decimals >= 0;
    if (whole_money)
        return decimals; // yen prices: the feed's flat "2" would print 2845.00
    decimals = std::max(decimals, std::min(quote_digits, 12));
    if (exact_ticks)
        decimals = std::max(decimals, cdraw_decimals_in_use(closes));
    return decimals < 0 ? 2 : decimals;
}

int volume_decimals(const QVector<double>& volumes) {
    double largest = 0.0;
    bool whole = true;
    for (const double v : volumes) {
        if (!std::isfinite(v))
            continue;
        largest = std::max(largest, std::fabs(v));
        whole = whole && std::fabs(v - std::round(v)) < 1e-9;
    }
    if (whole)
        return 0;
    return largest < 1.0 ? 6 : largest < 100.0 ? 4 : 2;
}

} // namespace fincept::ui::chart_drawings
