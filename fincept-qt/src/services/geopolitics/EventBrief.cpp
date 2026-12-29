#include "services/geopolitics/EventBrief.h"

#include <QHash>
#include <QTimeZone>

#include <algorithm>
#include <cmath>

namespace fincept::services::geo {

namespace {

constexpr double kEvbEarthKm = 6371.0;
constexpr double kEvbRadian = 3.14159265358979323846 / 180.0;
constexpr int kEvbMostBins = 24;
constexpr qint64 kEvbHour = 3'600'000;
constexpr qint64 kEvbDay = 24 * kEvbHour;

/// The kind without the source's "_unclassified".
QString evb_base(const QString& category) {
    QString base = category.trimmed().toLower();
    if (base.endsWith(QLatin1String("_unclassified")))
        base.chop(13);
    return base;
}

bool evb_known(const QString& text) {
    return !text.isEmpty() && text.compare(QLatin1String("null"), Qt::CaseInsensitive) != 0;
}

bool evb_located(const BriefEvent& e) {
    return std::isfinite(e.lat) && std::isfinite(e.lon);
}

/// How often a fair coin gives a split of n at least as uneven as k : n - k.
double evb_split_by_luck(int k, int n) {
    double log_chance = -n * std::log(2.0); // of 0 : n, then of 1 : n - 1 and so on
    double sum = 0;
    for (int i = 0; i <= std::min(k, n - k); ++i) {
        sum += std::exp(log_chance);
        log_chance += std::log(double(n - i) / (i + 1));
    }
    return std::min(1.0, 2 * sum);
}

void evb_fill_bins(const QVector<BriefEvent>& events, qint64 offset, EventBrief* out) {
    bool whole_days = true;
    for (const Incident& i : std::as_const(out->incidents)) {
        const QDateTime t = events.at(i.event).when;
        if (!t.isValid())
            continue;
        out->from = !out->from.isValid() || t < out->from ? t : out->from;
        out->to = !out->to.isValid() || t > out->to ? t : out->to;
        whole_days = whole_days && t.time() == QTime(0, 0);
    }
    if (!out->from.isValid())
        return;
    out->dates_only = whole_days;
    if (whole_days)
        offset = 0;
    const qint64 first = out->from.toMSecsSinceEpoch() + offset;
    const qint64 last = out->to.toMSecsSinceEpoch() + offset;
    for (qint64 step :
         {kEvbHour, 3 * kEvbHour, 6 * kEvbHour, 12 * kEvbHour, kEvbDay, 7 * kEvbDay, 28 * kEvbDay, 364 * kEvbDay}) {
        out->bin_ms = step;
        if ((!whole_days || step >= kEvbDay) && last / step - first / step < kEvbMostBins)
            break;
    }
    const qint64 origin = first / out->bin_ms;
    const int n = static_cast<int>(std::min(last / out->bin_ms - origin + 1, 4 * qint64{kEvbMostBins}));
    for (int b = 0; b < n; ++b)
        out->bin_start.append(QDateTime::fromMSecsSinceEpoch((origin + b) * out->bin_ms - offset, QTimeZone::UTC));
    for (QVector<int>& bins : out->bins)
        bins.fill(0, n);

    const qint64 middle = first + (last - first) / 2;
    for (const Incident& i : std::as_const(out->incidents)) {
        const QDateTime t = events.at(i.event).when;
        if (!t.isValid())
            continue;
        const qint64 ms = t.toMSecsSinceEpoch() + offset;
        const int b = static_cast<int>(std::clamp<qint64>(ms / out->bin_ms - origin, 0, n - 1));
        ++out->bins[static_cast<size_t>(i.nature)][b];
        if (i.nature == EventNature::Violence && last > first)
            ++(ms > middle ? out->later : out->earlier);
    }
    if (out->earlier + out->later >= kMinPace)
        out->by_luck = evb_split_by_luck(out->later, out->earlier + out->later);
}

void evb_fill_lanes(const QVector<BriefEvent>& events, const QVector<Lane>& lanes, EventBrief* out) {
    for (int l = 0; l < lanes.size(); ++l) {
        LaneRisk risk;
        risk.lane = l;
        for (int i = 0; i < out->incidents.size(); ++i) {
            const BriefEvent& e = events.at(out->incidents.at(i).event);
            if (!threatens_shipping(e.category) || !evb_located(e) || !evb_known(e.city))
                continue;
            const double km = distance_km(lanes.at(l).lat, lanes.at(l).lon, e.lat, e.lon);
            if (!(km >= risk.nearest_km)) { // also the first, while it is NaN
                risk.nearest_km = km;
                risk.nearest = i;
            }
            if (km > kLaneRadiusKm)
                continue;
            ++risk.incidents;
            if (e.when.isValid() && (!risk.latest.isValid() || e.when > risk.latest))
                risk.latest = e.when;
        }
        if (risk.incidents > 0)
            out->lanes.append(risk);
    }
    std::stable_sort(out->lanes.begin(), out->lanes.end(), [](const LaneRisk& a, const LaneRisk& b) {
        return a.incidents != b.incidents ? a.incidents > b.incidents : a.nearest_km < b.nearest_km;
    });
}

void evb_fill_countries(const QVector<BriefEvent>& events, EventBrief* out) {
    QHash<QString, int> at;
    for (const Incident& i : std::as_const(out->incidents)) {
        const QString country = events.at(i.event).country;
        if (!evb_known(country))
            continue;
        if (!at.contains(country)) {
            at.insert(country, static_cast<int>(out->countries.size()));
            out->countries.append({country, 0, 0});
        }
        CountryShare& c = out->countries[at.value(country)];
        ++c.incidents;
        c.violent += i.nature == EventNature::Violence ? 1 : 0;
    }
    std::sort(out->countries.begin(), out->countries.end(), [](const CountryShare& a, const CountryShare& b) {
        return a.violent != b.violent       ? a.violent > b.violent
               : a.incidents != b.incidents ? a.incidents > b.incidents
                                            : a.country < b.country;
    });
    int sum = 0;
    int held = 0;
    for (const CountryShare& c : std::as_const(out->countries))
        sum += c.violent;
    for (const CountryShare& c : std::as_const(out->countries)) {
        if (sum == 0 || held * 2 >= sum)
            break;
        held += c.violent;
        ++out->half_in;
    }
}

} // namespace

EventNature event_nature(const QString& category) {
    const QString c = evb_base(category);
    for (const char* k : {"armed_conflict", "terrorism", "civilian_violence", "political_violence", "explosions"})
        if (c == QLatin1String(k))
            return EventNature::Violence;
    for (const char* k : {"protests", "riots", "crisis"})
        if (c == QLatin1String(k))
            return EventNature::Unrest;
    for (const char* k : {"diplomacy", "diplomatic", "elections", "sanctions", "strategic", "nuclear"})
        if (c == QLatin1String(k))
            return EventNature::Politics;
    return EventNature::Other;
}

bool threatens_shipping(const QString& category) {
    return event_nature(category) == EventNature::Violence || evb_base(category) == QLatin1String("maritime");
}

bool is_off_topic(const QString& category) {
    return evb_base(category) == QLatin1String("not_geopol");
}

double distance_km(double lat1, double lon1, double lat2, double lon2) {
    const double dlat = std::sin((lat2 - lat1) * kEvbRadian / 2);
    const double dlon = std::sin((lon2 - lon1) * kEvbRadian / 2);
    const double h = dlat * dlat + std::cos(lat1 * kEvbRadian) * std::cos(lat2 * kEvbRadian) * dlon * dlon;
    return 2 * kEvbEarthKm * std::asin(std::min(1.0, std::sqrt(h)));
}

QDateTime event_time(const QString& text) {
    const QString s = text.trimmed();
    QDateTime t = QDateTime::fromString(s, QStringLiteral("yyyy-MM-dd HH:mm:ss"));
    if (!t.isValid())
        t = QDateTime::fromString(s, Qt::ISODate);
    if (!t.isValid())
        return {};
    if (t.timeSpec() == Qt::LocalTime) // the text names no zone
        return QDateTime(t.date(), t.time(), QTimeZone::UTC);
    return t.toUTC();
}

EventBrief brief_events(const QVector<BriefEvent>& events, const QVector<Lane>& lanes, qint64 clock_offset_ms) {
    EventBrief out;
    QHash<QString, int> incident_of;
    QHash<QString, int> by_source;
    int sourced = 0;
    for (int i = 0; i < events.size(); ++i) {
        const BriefEvent& e = events.at(i);
        if (is_off_topic(e.category)) {
            ++out.off_topic;
            continue;
        }
        ++out.reports;
        if (evb_known(e.source)) {
            ++by_source[e.source];
            ++sourced;
        }
        const QString key = QStringList{e.when.isValid() ? e.when.toUTC().date().toString(Qt::ISODate) : QString(),
                                        e.country.toLower(), e.city.toLower(), evb_base(e.category)}
                                .join(QLatin1Char('|'));
        const auto known = incident_of.constFind(key);
        if (known == incident_of.constEnd()) {
            incident_of.insert(key, static_cast<int>(out.incidents.size()));
            out.incidents.append({i, 1, event_nature(e.category)});
            continue;
        }
        Incident& same = out.incidents[*known];
        ++same.reports;
        if (!evb_located(events.at(same.event)) && evb_located(e))
            same.event = i;
    }
    for (int i = 0; i < out.incidents.size(); ++i) {
        const Incident& n = out.incidents.at(i);
        const BriefEvent& e = events.at(n.event);
        ++out.by_nature[static_cast<size_t>(n.nature)];
        out.undated += e.when.isValid() ? 0 : 1;
        out.unplaced += n.nature == EventNature::Violence && (!evb_located(e) || !evb_known(e.city)) ? 1 : 0;
        if (n.reports >= 3 && (out.most_reported < 0 || n.reports > out.incidents.at(out.most_reported).reports))
            out.most_reported = i;
    }
    for (auto it = by_source.constBegin(); it != by_source.constEnd(); ++it) {
        const double share = double(it.value()) / sourced;
        if (!(share < out.top_source_share) && (share != out.top_source_share || it.key() < out.top_source)) {
            out.top_source = it.key();
            out.top_source_share = share;
        }
    }
    evb_fill_bins(events, clock_offset_ms, &out);
    evb_fill_lanes(events, lanes, &out);
    evb_fill_countries(events, &out);
    return out;
}

} // namespace fincept::services::geo
