#pragma once
// CalendarScore — what one page of a calendar says as a whole: which companies beat, met or missed
// their estimates and by how much, and which economic releases came in away from the consensus or
// were revised.
//
// Pure (Qt Core only), unit-tested by tests/tst_calendar_score.cpp. Surprises are PERCENT of the
// estimate (5 = 5 %). Earnings per share are in the company's own currency, which the calendar does
// not name, so amounts of two companies are never compared or added. Economic values carry no unit
// either: differences are in the unit of their own release and are not comparable between releases.

#include <QDate>
#include <QDateTime>
#include <QString>
#include <QVector>

#include <limits>

namespace fincept::services::equity {

inline constexpr double kNoScore = std::numeric_limits<double>::quiet_NaN();

// ── Earnings ─────────────────────────────────────────────────────────────────

/// Below this estimate a cent is a large percentage: the result counts as beat or missed by the
/// difference itself, and its percentage is left out of every figure.
inline constexpr double kSmallEstimate = 0.05;
/// Within this many percent of the estimate a result is "in line".
inline constexpr double kInLinePct = 1.0;

struct ReportRow {
    QString symbol{};
    QString company{};
    QDate day{};
    double estimate = kNoScore; ///< per share
    double actual = kNoScore;   ///< NaN = not reported yet
    double surprise = kNoScore; ///< percent, as the source gives it; NaN = worked out here
};

enum class ReportOutcome { Waiting, NoEstimate, Missed, InLine, Beat };

struct ReportScore {
    int index = 0; ///< into the rows handed in
    ReportOutcome outcome = ReportOutcome::Waiting;
    double surprise = kNoScore;  ///< percent; NaN without one that means something
    bool small_estimate = false; ///< the percentage was left out
};

struct ReportDay {
    QDate day{};
    int beat = 0;
    int in_line = 0;
    int missed = 0;
    int waiting = 0;
    int no_estimate = 0;
};

struct EarningsScore {
    int companies = 0; ///< reports on the page; one listed twice (announcement and call) counts once
    int waiting = 0;
    int no_estimate = 0;
    int beat = 0;
    int in_line = 0;
    int missed = 0;
    int small_estimates = 0; ///< of beat, in_line and missed: without a percentage
    /// Over the reports with a percentage; the quartiles from 4 on.
    int measured = 0;
    double median = kNoScore;
    double q1 = kNoScore;
    double q3 = kNoScore;
    QVector<ReportScore> rows; ///< in the order given
    QVector<int> by_surprise;  ///< positions in `rows` with a percentage, the best first
    QVector<ReportDay> days;   ///< ascending; reports without a day are not in it

    int judged() const { return beat + in_line + missed; }
    /// Percent of the reports that had an estimate.
    double beat_share() const { return judged() > 0 ? 100.0 * beat / judged() : kNoScore; }
};
EarningsScore earnings_score(const QVector<ReportRow>& reports);

// ── Economic releases ────────────────────────────────────────────────────────

struct ReleaseRow {
    QString region{};
    QString event{};
    QString period{};
    QDateTime at{};
    double actual = kNoScore;
    double consensus = kNoScore;
    double prior = kNoScore;
    double revised_from = kNoScore; ///< what the prior value was first published as
};

struct ReleaseScoreRow {
    int index = 0;
    double gap = kNoScore;      ///< actual minus consensus, in the release's own unit
    double revision = kNoScore; ///< prior minus what it was first published as
};

struct ReleaseScore {
    int releases = 0; ///< with any number: speeches and holidays are left out
    int released = 0; ///< with an actual value
    int compared = 0; ///< with a consensus too
    int above = 0;
    int as_expected = 0;
    int below = 0;
    int revised_up = 0;
    int revised_down = 0;
    QVector<ReleaseScoreRow> gaps;      ///< released with a consensus, the latest first
    QVector<ReleaseScoreRow> revisions; ///< a prior value that was changed, the latest first
};
ReleaseScore release_score(const QVector<ReleaseRow>& releases);

} // namespace fincept::services::equity
