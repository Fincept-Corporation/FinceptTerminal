#pragma once
// EventBrief — what a page of geopolitical events says as a whole: how many separate incidents its
// reports describe, how violent they are, whether the pace changes, and how close they come to the
// straits and canals that carry the world's trade.
//
// Pure (Qt Core only), unit-tested by tests/tst_event_brief.cpp. Distances in kilometres along the
// surface, shares as fractions, times in UTC.

#include <QDate>
#include <QDateTime>
#include <QString>
#include <QVector>

#include <array>
#include <limits>

namespace fincept::services::geo {

struct BriefEvent {
    QString category{}; ///< the source's id, e.g. "armed_conflict_unclassified"
    QString country{};
    QString city{}; ///< empty: the position is only the middle of the country
    QString source{};
    double lat = std::numeric_limits<double>::quiet_NaN(); ///< NaN = not located
    double lon = std::numeric_limits<double>::quiet_NaN();
    QDateTime when{}; ///< invalid = undated
};

/// A strait or canal, by the middle of its narrows.
struct Lane {
    QString name{};
    double lat = 0;
    double lon = 0;
};

enum class EventNature { Violence, Unrest, Politics, Other };
constexpr int kEventNatures = 4;

EventNature event_nature(const QString& category);
/// Whether an event of this kind can keep ships away: violence, or anything at sea.
bool threatens_shipping(const QString& category);
/// Marked by the source as not geopolitical: left out of everything here.
bool is_off_topic(const QString& category);

double distance_km(double lat1, double lon1, double lat2, double lon2);

/// "Near" a strait: the reach of the missiles and drones used against ships there, and a day at sea.
constexpr double kLaneRadiusKm = 400;

/// Several reports of the same day, place and kind are one incident.
struct Incident {
    int event = -1; ///< the report that stands for it, an index into the events handed in
    int reports = 0;
    EventNature nature = EventNature::Other;
};

struct LaneRisk {
    int lane = -1;                                                ///< index into the lanes handed in
    int incidents = 0;                                            ///< within kLaneRadiusKm
    double nearest_km = std::numeric_limits<double>::quiet_NaN(); ///< may lie outside that radius
    int nearest = -1;                                             ///< index into EventBrief::incidents
    QDateTime latest{};                                           ///< of those within the radius
};

struct CountryShare {
    QString country{};
    int violent = 0;
    int incidents = 0;
};

struct EventBrief {
    int reports = 0;   ///< looked at
    int off_topic = 0; ///< left out
    int undated = 0;   ///< incidents without a date: not in the bins, not in the pace
    int unplaced = 0;  ///< violent incidents without a city: not in the lanes
    QVector<Incident> incidents;
    std::array<int, kEventNatures> by_nature{};
    int violent() const { return by_nature[static_cast<int>(EventNature::Violence)]; }

    // Over time, in bins that begin at whole hours or days of the reader's clock. The newest may still
    // fill, the oldest is cut by the end of the page.
    QDateTime from{};
    QDateTime to{};
    qint64 bin_ms = 0;
    bool dates_only = false; ///< the source gives no time of day
    QVector<QDateTime> bin_start;
    std::array<QVector<int>, kEventNatures> bins;

    // The pace: violent incidents in the earlier and the later half of the time covered.
    int earlier = 0;
    int later = 0;
    /// How often an unchanged pace would give a difference at least this large, 0..1; NaN with fewer
    /// than kMinPace incidents.
    double by_luck = std::numeric_limits<double>::quiet_NaN();

    QVector<LaneRisk> lanes;         ///< those with an incident in reach, the most first
    QVector<CountryShare> countries; ///< the most violent incidents first
    int half_in = 0;                 ///< so many countries hold half of the violent incidents
    int most_reported = -1;          ///< index into incidents; -1 when none has three reports
    QString top_source{};
    double top_source_share = std::numeric_limits<double>::quiet_NaN(); ///< of the reports that name one
};

constexpr int kMinPace = 12;

/// `clock_offset_ms`: the reader's clock less UTC. Events that carry only a date are binned by that date.
EventBrief brief_events(const QVector<BriefEvent>& events, const QVector<Lane>& lanes, qint64 clock_offset_ms = 0);

/// "YYYY-MM-DD HH:MM:SS" or ISO 8601, read as UTC unless it says otherwise; invalid when it is neither.
QDateTime event_time(const QString& text);

} // namespace fincept::services::geo
