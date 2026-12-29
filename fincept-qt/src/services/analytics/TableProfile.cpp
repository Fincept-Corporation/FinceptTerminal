#include "services/analytics/TableProfile.h"

#include "services/analytics/SeriesLinks.h"
#include "services/analytics/TableCells.h"

#include <QHash>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <numeric>
#include <utility>
#include <vector>

namespace fincept::services::analytics {

namespace {

using Kind = ColumnProfile::Kind;
using Reading = ColumnProfile::Reading;
using Step = ColumnProfile::Step;

constexpr double kTprFits = 0.8; ///< share of a column that has to be of one kind
constexpr double kTprDay = 86400000.0;
constexpr double kTprMadToSd = 1.4826;
constexpr double kTprSpike = 20; ///< usual steps
constexpr double kTprLink = 0.5; ///< weaker links are not worth a line
constexpr double kTprAsOne = 0.95;
constexpr int kTprThin = 2500;       ///< rows used to compare columns: a correlation is then good to 0.02
constexpr int kTprMostCompared = 40; ///< number columns
constexpr int kTprMostPairs = 24;
constexpr int kTprMostKeyColumns = 12;
constexpr int kTprMostTop = 8;

// ── Counting equal cells ─────────────────────────────────────────────────────

quint64 tpr_mix(quint64 h) {
    h ^= h >> 30;
    h *= 0xBF58476D1CE4E5B9ULL;
    h ^= h >> 27;
    h *= 0x94D049BB133111EBULL;
    return h ^ (h >> 31);
}

quint64 tpr_number_hash(double v) {
    if (v == 0)
        v = 0; // -0 is 0
    quint64 bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    return tpr_mix(bits + 0x9E3779B97F4A7C15ULL);
}

quint64 tpr_cell_hash(const QVariant& cell, const CellReading& read) {
    if (read.kind == CellReading::Kind::Empty)
        return 0x5bd1e995;
    if (cell.typeId() == QMetaType::QString)
        return tpr_mix(qHash(QStringView(*static_cast<const QString*>(cell.constData())), 0x2545F491u));
    if (read.kind == CellReading::Kind::Text) // a list or an object
        return tpr_mix(qHash(cell.toString(), 0x2545F491u));
    return tpr_number_hash(read.value);
}

/// How often each hash occurs, and where first. Kept as hashes only: that two of 50,000 different
/// texts share one of 2^64 happens in one of ten billion columns.
class TprCounter {
  public:
    struct Slot {
        quint64 key = 0; ///< 0 = free
        int count = 0;
        int first = -1;
    };
    void reset(int expected) {
        std::size_t size = 64;
        while (size < 2 * static_cast<std::size_t>(expected))
            size *= 2;
        slots_.assign(size, Slot());
        distinct_ = 0;
    }
    /// The slot of `hash` after counting it once more.
    const Slot& add(quint64 hash, int at) {
        const quint64 key = hash ? hash : 1;
        std::size_t i = static_cast<std::size_t>(key) & (slots_.size() - 1);
        while (slots_[i].key != 0 && slots_[i].key != key)
            i = (i + 1) & (slots_.size() - 1);
        Slot& s = slots_[i];
        if (s.key == 0) {
            s.key = key;
            s.first = at;
            ++distinct_;
        }
        ++s.count;
        return s;
    }
    int distinct() const { return distinct_; }
    const std::vector<Slot>& slots_list() const { return slots_; }

  private:
    std::vector<Slot> slots_;
    int distinct_ = 0;
};

// ── What is worked on ────────────────────────────────────────────────────────

struct TprWork {
    const CellSource* cell = nullptr;
    std::vector<int> rows;         ///< of the table, ascending
    std::vector<CellReading> read; ///< of one column, per row read
    std::vector<quint64> hash;
    std::vector<double> x; ///< its numbers or dates; NaN = neither
    std::vector<double> sorted;
    std::vector<double> scratch;
    std::vector<char> told; ///< rows of this column that have a doubt already
    TprCounter counter;

    int n() const { return static_cast<int>(rows.size()); }
    QVariant at(int i, int column) const { return (*cell)(rows[static_cast<std::size_t>(i)], column); }
    /// Rows i-1 and i are neighbours in the table (not two stretches of a sample).
    bool neighbours(int i) const { return i > 0 && rows[std::size_t(i)] == rows[std::size_t(i) - 1] + 1; }
};

std::vector<int> tpr_rows(int rows, int columns, const ProfileOptions& options, int* stretches) {
    std::vector<int> out;
    const int most = std::max(2, std::min(options.max_rows, std::max(1000, options.max_cells / std::max(1, columns))));
    if (rows <= most) {
        out.resize(static_cast<std::size_t>(std::max(0, rows)));
        std::iota(out.begin(), out.end(), 0);
        return out;
    }
    const int length = std::clamp(options.stretch, 1, most / 2);
    *stretches = most / length;
    out.reserve(static_cast<std::size_t>(*stretches) * static_cast<std::size_t>(length));
    for (int s = 0; s < *stretches; ++s) {
        const int from = static_cast<int>(std::llround(double(s) * (rows - length) / (*stretches - 1)));
        for (int r = std::max(from, out.empty() ? 0 : out.back() + 1); r < from + length; ++r)
            out.push_back(r);
    }
    return out;
}

QString tpr_shown(const QVariant& cell) {
    return cell.typeId() == QMetaType::Double ? QString::number(cell.toDouble(), 'g', 12) : cell.toString();
}

/// Doubts of one column; a cell is named once, for the first reason given.
class TprDoubts {
  public:
    TprDoubts(TprWork* work, int column) : work_(work), column_(column) { work->told.assign(work->rows.size(), 0); }
    bool add(int i, CellDoubt why, double how_far = kNoStat) {
        char& told = work_->told[static_cast<std::size_t>(i)];
        if (told)
            return false;
        told = 1;
        ++found_;
        list_.push_back({i, why, how_far});
        return true;
    }
    int found() const { return found_; }
    /// The most telling ones: by reason, then the farthest.
    void hand_over(QVector<DoubtfulCell>* out) {
        std::stable_sort(list_.begin(), list_.end(), [](const Entry& a, const Entry& b) {
            if (a.why != b.why)
                return a.why < b.why;
            return std::isfinite(a.how_far) && std::isfinite(b.how_far) && std::abs(a.how_far) > std::abs(b.how_far);
        });
        const std::size_t most = std::min<std::size_t>(list_.size(), kMostDoubts);
        for (std::size_t k = 0; k < most; ++k) {
            DoubtfulCell d;
            d.row = work_->rows[static_cast<std::size_t>(list_[k].i)];
            d.column = column_;
            d.why = list_[k].why;
            d.how_far = list_[k].how_far;
            d.shown = tpr_shown(work_->at(list_[k].i, column_));
            out->append(d);
        }
    }

  private:
    struct Entry {
        int i = 0;
        CellDoubt why = CellDoubt::NotTheKind;
        double how_far = kNoStat;
    };
    TprWork* work_;
    int column_;
    int found_ = 0;
    std::vector<Entry> list_;
};

// ── Small statistics on sorted values ────────────────────────────────────────

/// Sorts by the bits of the numbers, byte by byte: 50,000 values several times faster than by comparing,
/// and sorting is most of the work on a number column.
void tpr_sort(std::vector<double>* v, std::vector<double>* spare) {
    if (v->size() < 1024) {
        std::sort(v->begin(), v->end());
        return;
    }
    const std::size_t n = v->size();
    // Negative numbers count backwards: with all their bits turned, and the sign of the others, the
    // order of the bits is that of the numbers.
    std::vector<quint64> bits(n);
    std::vector<quint64> other(n);
    std::vector<std::size_t> counts(std::size_t{8} * 256, 0);
    for (std::size_t i = 0; i < n; ++i) {
        quint64 b = 0;
        std::memcpy(&b, &(*v)[i], sizeof(b));
        b = (b >> 63) ? ~b : b | (1ULL << 63);
        bits[i] = b;
        for (std::size_t k = 0; k < 8; ++k)
            ++counts[256 * k + (b >> (8 * k) & 0xFF)];
    }
    for (std::size_t k = 0; k < 8; ++k) {
        std::size_t* const c = counts.data() + 256 * k;
        if (c[bits[0] >> (8 * k) & 0xFF] == n)
            continue; // this byte is the same everywhere
        std::size_t at = 0;
        for (std::size_t j = 0; j < 256; ++j)
            at += std::exchange(c[j], at);
        for (const quint64 b : bits)
            other[c[b >> (8 * k) & 0xFF]++] = b;
        bits.swap(other);
    }
    spare->resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        const quint64 b = (bits[i] >> 63) ? bits[i] & ~(1ULL << 63) : ~bits[i];
        std::memcpy(&(*spare)[i], &b, sizeof(b));
    }
    v->swap(*spare);
}

double tpr_quantile(const std::vector<double>& sorted, double q) {
    if (sorted.empty())
        return kNoStat;
    const double at = q * double(sorted.size() - 1);
    const auto i = static_cast<std::size_t>(at);
    const double part = at - double(i);
    return part > 0 ? sorted[i] + part * (sorted[i + 1] - sorted[i]) : sorted[i];
}

/// Median distance of sorted values from `centre`: both sides are sorted already, so they are merged.
double tpr_mad(const std::vector<double>& sorted, double centre) {
    const std::size_t n = sorted.size();
    std::size_t right = std::size_t(std::lower_bound(sorted.begin(), sorted.end(), centre) - sorted.begin());
    std::size_t left = right; // left - 1 is the next one below
    double before = 0;
    double now = 0;
    for (std::size_t k = 0; k <= n / 2; ++k) {
        const double below = left > 0 ? centre - sorted[left - 1] : HUGE_VAL;
        const double above = right < n ? sorted[right] - centre : HUGE_VAL;
        before = now;
        now = std::min(below, above);
        (below <= above ? --left : ++right);
    }
    return n % 2 == 1 ? now : (before + now) / 2;
}

int tpr_distinct(const std::vector<double>& sorted) {
    int n = sorted.empty() ? 0 : 1;
    for (std::size_t i = 1; i < sorted.size(); ++i)
        n += sorted[i] != sorted[i - 1] ? 1 : 0;
    return n;
}

/// The least a column of `n` values can be from its median before it is an outlier, in MADs. The MAD of
/// a short column is itself a rough guess; simulated on normal columns of 12 to 10,000 values, this
/// factor keeps one value out in 1 of 20 columns, where without it 12 values would do so in 1 of 4.
double tpr_limit(int n) {
    return two_sided_z(0.05 / n) * kTprMadToSd * (1 + 7.0 / n);
}

void tpr_bars(ColumnProfile* c, const std::vector<double>& sorted, bool logs, double from, double to) {
    c->bars_from = from;
    c->bars_to = to;
    c->bars.fill(0, kProfileBars);
    const double width = (to - from) / kProfileBars;
    for (double v : sorted) {
        const double t = logs ? std::log(v) : v;
        const int bin = width > 0 ? static_cast<int>(std::floor((t - from) / width)) : kProfileBars / 2;
        ++c->bars[std::clamp(bin, 0, kProfileBars - 1)];
    }
}

// ── Numbers ──────────────────────────────────────────────────────────────────

void tpr_units(ColumnProfile* c, TprWork* w, TprDoubts* doubts) {
    int numbers = 0;
    int percent = 0;
    QVector<QPair<quint32, int>> signs;
    for (const CellReading& r : w->read) {
        if (r.kind != CellReading::Kind::Number)
            continue;
        ++numbers;
        percent += r.percent ? 1 : 0;
        if (r.currency) {
            auto at = std::find_if(signs.begin(), signs.end(), [&r](const auto& s) { return s.first == r.currency; });
            if (at == signs.end())
                signs.append({r.currency, 1});
            else
                ++at->second;
        }
    }
    if (percent == 0 && signs.isEmpty())
        return;
    const auto most = std::max_element(signs.cbegin(), signs.cend(),
                                       [](const auto& a, const auto& b) { return a.second < b.second; });
    const bool in_percent = 2 * percent >= numbers;
    const quint32 usual = most != signs.cend() ? most->first : 0;
    if (in_percent)
        c->unit = QStringLiteral("%");
    else if (usual && 2 * most->second >= numbers)
        c->unit = currency_text(usual);
    for (int i = 0; i < w->n(); ++i) {
        const CellReading& r = w->read[static_cast<std::size_t>(i)];
        if (r.kind != CellReading::Kind::Number)
            continue;
        // A currency only on the first line of a column is how accounts are printed; another one is not.
        const bool other = (percent > 0 && r.percent != in_percent) || (r.currency && r.currency != usual);
        if (other && doubts->add(i, CellDoubt::OtherUnit))
            ++c->other_unit;
    }
}

/// Values that stand alone at or below zero in a column that lives well above it.
void tpr_lone(ColumnProfile* c, TprWork* w, TprDoubts* doubts) {
    const auto above = std::upper_bound(w->sorted.begin(), w->sorted.end(), 0.0);
    const auto zero = std::lower_bound(w->sorted.begin(), w->sorted.end(), 0.0);
    const int negatives = static_cast<int>(zero - w->sorted.begin());
    const int zeros = static_cast<int>(above - zero);
    const int n = static_cast<int>(w->sorted.size());
    if (negatives + zeros == 0 || n < kFewestForOutliers || 10 * (negatives + zeros) > n)
        return;
    const std::vector<double> rest(above, w->sorted.end());
    if (tpr_quantile(rest, 0.02) < 0.1 * tpr_quantile(rest, 0.5))
        return; // the column comes near zero by itself
    const bool few_negatives = negatives > 0 && 50 * negatives <= std::max(n, 50);
    for (int i = 0; i < w->n(); ++i) {
        const double v = w->x[static_cast<std::size_t>(i)];
        if (v == 0)
            c->lone_zeros += doubts->add(i, CellDoubt::LoneZero) ? 1 : 0;
        else if (v < 0 && few_negatives)
            c->lone_negatives += doubts->add(i, CellDoubt::LoneNegative) ? 1 : 0;
    }
}

/// A value many steps away from both neighbours, which are close to each other.
void tpr_spikes(ColumnProfile* c, TprWork* w, TprDoubts* doubts, bool logs, double spread) {
    std::vector<double>& steps = w->scratch;
    steps.clear();
    std::vector<double> places = w->x;
    if (logs) {
        for (double& v : places)
            v = v > 0 ? std::log(v) : kNoStat;
    }
    const auto place = [&places](int i) { return places[static_cast<std::size_t>(i)]; };
    double last = place(0);
    for (int i = 1; i < w->n(); ++i) {
        const double now = place(i);
        const double step = std::abs(now - last);
        if (w->neighbours(i) && std::isfinite(step))
            steps.push_back(step);
        last = now;
    }
    if (steps.size() < kFewestForOutliers)
        return;
    const auto middle = steps.begin() + static_cast<std::ptrdiff_t>(steps.size() / 2);
    std::nth_element(steps.begin(), middle, steps.end());
    const double usual = *middle;
    // Only where neighbours are alike: among values in no order everything is a jump.
    if (!(usual > 0) || !(usual * kTprMadToSd < 0.2 * spread))
        return;
    const double how_far = kTprSpike * usual;
    for (int i = 1; i + 1 < w->n(); ++i) {
        if (!w->neighbours(i) || !w->neighbours(i + 1))
            continue;
        const double there = place(i) - place(i - 1);
        const double back = place(i + 1) - place(i);
        if (std::min(std::abs(there), std::abs(back)) > how_far && std::abs(there + back) < 0.3 * std::abs(there))
            c->spikes += doubts->add(i, CellDoubt::Spike, there / usual) ? 1 : 0;
    }
}

void tpr_outliers(ColumnProfile* c, TprWork* w, TprDoubts* doubts) {
    // Judged without the lone zeros and negatives, which are named already and would hide the ratios.
    std::vector<double> body;
    if (c->lone_zeros + c->lone_negatives > 0)
        body.assign(std::upper_bound(w->sorted.begin(), w->sorted.end(), 0.0), w->sorted.end());
    const std::vector<double>& s = body.empty() ? w->sorted : body;
    const int n = static_cast<int>(s.size());
    if (n < 2)
        return;
    const double q10 = tpr_quantile(s, 0.1);
    const double q50 = tpr_quantile(s, 0.5);
    const double q90 = tpr_quantile(s, 0.9);
    if (s.front() > 0 && s.back() >= 10 * s.front() && q90 > q10) {
        const double lean = (q90 + q10 - 2 * q50) / (q90 - q10); // 0 = as wide above the median as below
        const double as_logs = (std::log(q90) + std::log(q10) - 2 * std::log(q50)) / (std::log(q90) - std::log(q10));
        c->by_ratio = std::abs(lean) > 0.2 && std::abs(as_logs) < std::abs(lean);
    }
    std::vector<double> logs;
    if (c->by_ratio) {
        logs.reserve(s.size());
        for (double v : s)
            logs.push_back(std::log(v));
    }
    const std::vector<double>& t = c->by_ratio ? logs : s;
    const double centre = tpr_quantile(t, 0.5);
    c->mad = tpr_mad(t, centre);
    double from = t.front();
    double to = t.back();

    if (n >= kFewestForOutliers) {
        const bool ratios = s.front() > 0;
        const double q1 = tpr_quantile(s, 0.25);
        const double q3 = tpr_quantile(s, 0.75);
        tpr_spikes(c, w, doubts, ratios, (ratios ? std::log(q3) - std::log(q1) : q3 - q1) / 1.349);
    }
    if (n >= kFewestForOutliers && c->mad > 0) {
        c->limit = tpr_limit(n);
        const double low = centre - c->limit * c->mad;
        const double high = centre + c->limit * c->mad;
        c->fence_low = c->by_ratio ? std::exp(low) : low;
        c->fence_high = c->by_ratio ? std::exp(high) : high;
        const auto first_in = std::lower_bound(t.begin(), t.end(), low);
        const auto first_out = std::upper_bound(t.begin(), t.end(), high);
        c->outliers = static_cast<int>((first_in - t.begin()) + (t.end() - first_out));
        if (first_in != first_out) {
            from = *first_in;
            to = *(first_out - 1);
        }
        if (c->outliers > 0) {
            for (int i = 0; i < w->n(); ++i) {
                const double v = w->x[static_cast<std::size_t>(i)];
                if (!std::isfinite(v) || (c->by_ratio && v <= 0))
                    continue;
                const double how_far = ((c->by_ratio ? std::log(v) : v) - centre) / c->mad;
                if (std::abs(how_far) > c->limit)
                    doubts->add(i, CellDoubt::Outlier, how_far);
            }
            // The same extreme value again and again is no measurement.
            for (const double end : {s.front(), s.back()}) {
                const bool out = end < c->fence_low || end > c->fence_high;
                const auto same = std::equal_range(s.begin(), s.end(), end);
                const int times = static_cast<int>(same.second - same.first);
                if (out && times >= 3 && times > c->stand_ins) {
                    c->stand_in = end;
                    c->stand_ins = times;
                }
            }
        }
    }
    tpr_bars(c, s, c->by_ratio, from, to);
}

void tpr_numbers(ColumnProfile* c, TprWork* w, TprDoubts* doubts) {
    const std::vector<double>& s = w->sorted;
    c->distinct = tpr_distinct(s);
    c->low = s.front();
    c->high = s.back();
    c->q1 = tpr_quantile(s, 0.25);
    c->median = tpr_quantile(s, 0.5);
    c->q3 = tpr_quantile(s, 0.75);
    c->whole = std::all_of(s.begin(), s.end(), [](double v) { return v == std::floor(v) && std::abs(v) < 9e15; });
    c->values.reserve(static_cast<qsizetype>(s.size()));
    for (double v : w->x) {
        if (std::isfinite(v))
            c->values.append(v);
    }
    tpr_units(c, w, doubts);
    tpr_lone(c, w, doubts);
    tpr_outliers(c, w, doubts);
}

// ── Dates ────────────────────────────────────────────────────────────────────

/// 0 = Monday.
int tpr_weekday(double ms) {
    const auto days = static_cast<qint64>(std::floor(ms / kTprDay));
    return static_cast<int>(((days + 3) % 7 + 7) % 7);
}

/// Weekdays after `a` and before `b`, both start-of-day times.
int tpr_weekdays_between(double a, double b) {
    const auto days = static_cast<qint64>(std::llround((b - a) / kTprDay)) - 1;
    if (days <= 0)
        return 0;
    qint64 n = days / 7 * 5;
    for (qint64 k = 0; k < days % 7; ++k)
        n += (tpr_weekday(a) + 1 + k) % 7 < 5 ? 1 : 0;
    return static_cast<int>(n);
}

/// Months since year 0.
int tpr_month(double ms) {
    qint64 z = static_cast<qint64>(std::floor(ms / kTprDay)) + 719468;
    const qint64 era = (z >= 0 ? z : z - 146096) / 146097;
    const qint64 of_era = z - era * 146097;
    const qint64 year = (of_era - of_era / 1460 + of_era / 36524 - of_era / 146096) / 365;
    const qint64 of_year = of_era - (365 * year + year / 4 - year / 100);
    const qint64 m = (5 * of_year + 2) / 153;
    const qint64 month = m < 10 ? m + 2 : m - 10; // 0 = January
    return static_cast<int>(12 * (year + era * 400 + (month <= 1 ? 1 : 0)) + month);
}

void tpr_date_steps(ColumnProfile* c, TprWork* w, TprDoubts* doubts) {
    std::vector<double> days; // every date once
    days.reserve(w->sorted.size());
    const auto collect = [&days, w](bool whole_days) {
        days.clear();
        for (double v : w->sorted) {
            const double d = whole_days ? kTprDay * std::floor(v / kTprDay) : v;
            if (days.empty() || d != days.back())
                days.push_back(d);
        }
    };
    collect(false);
    // In stretches of a sample most of what lies between two dates was never read.
    if (days.size() < 3 || w->rows.back() - w->rows.front() + 1 != w->n())
        return;
    std::vector<double>& steps = w->scratch;
    const auto usual_step = [&days, &steps]() {
        steps.clear();
        for (std::size_t i = 1; i < days.size(); ++i)
            steps.push_back(days[i] - days[i - 1]);
        const auto middle = steps.begin() + static_cast<std::ptrdiff_t>(steps.size() / 2);
        std::nth_element(steps.begin(), middle, steps.end());
        return *middle;
    };
    double usual = usual_step();
    // One time stamp a day ("21:00", in summer "20:00") is a day.
    const std::size_t stamps = days.size();
    bool daily = !c->with_time;
    if (c->with_time && usual > 0.9 * kTprDay) {
        collect(true);
        daily = days.size() == stamps;
        if (!daily)
            collect(false);
        usual = usual_step();
    }
    const double in_days = usual / kTprDay;
    // Payments or trades come when they come: without a usual step there is nothing to be missing.
    std::size_t regular = 0;
    for (std::size_t i = 1; i < days.size(); ++i)
        regular += std::abs(days[i] - days[i - 1] - usual) <= 0.15 * usual ? 1 : 0;
    if (2 * regular < days.size() - 1)
        return;
    c->step_ms = usual;
    if (in_days < 0.99)
        c->step = Step::Shorter;
    else if (!daily)
        c->step = Step::Other;
    else if (in_days < 1.5)
        c->step = std::none_of(days.begin(), days.end(), [](double d) { return tpr_weekday(d) > 4; }) ? Step::Weekday
                                                                                                      : Step::Day;
    else if (in_days > 6 && in_days < 8)
        c->step = Step::Week;
    else if (in_days > 27 && in_days < 32)
        c->step = Step::Month;
    else if (in_days > 88 && in_days < 93)
        c->step = Step::Quarter;
    else if (in_days > 360 && in_days < 370)
        c->step = Step::Year;
    else
        c->step = Step::Other;

    for (std::size_t i = 1; i < days.size(); ++i) {
        const double a = days[i - 1];
        const double b = days[i];
        const double long_by = (b - a) / usual;
        int left_out = 0;
        bool gap = long_by > 1.5;
        switch (c->step) {
            case Step::Weekday:
                left_out = tpr_weekdays_between(a, b);
                gap = left_out > 1; // a single day is a holiday as often as a hole
                break;
            case Step::Day:
            case Step::Week:
                left_out = static_cast<int>(std::lround(long_by)) - 1;
                gap = left_out > 0;
                break;
            case Step::Month:
            case Step::Quarter:
            case Step::Year: {
                const int months = c->step == Step::Month ? 1 : c->step == Step::Quarter ? 3 : 12;
                left_out = static_cast<int>(std::lround(double(tpr_month(b) - tpr_month(a)) / months)) - 1;
                gap = left_out > 0;
                break;
            }
            case Step::None:
            case Step::Shorter:
            case Step::Other:
                break;
        }
        c->skipped += std::max(0, left_out);
        if (!gap)
            continue;
        ++c->gaps;
        if (!(b - a <= c->longest_gap)) {
            c->longest_gap = b - a;
            c->after_gap = b;
        }
    }
    if (c->gaps == 0)
        return;
    for (int i = 0; i < w->n(); ++i) {
        const double v = w->x[static_cast<std::size_t>(i)];
        if (v >= c->after_gap && v < c->after_gap + (daily ? kTprDay : 1)) {
            doubts->add(i, CellDoubt::AfterGap, c->longest_gap / usual);
            break;
        }
    }
}

void tpr_dates(ColumnProfile* c, TprWork* w, TprDoubts* doubts) {
    const std::vector<double>& s = w->sorted;
    c->distinct = tpr_distinct(s);
    c->first = s.front();
    c->last = s.back();
    int up = 0;
    int down = 0;
    double last = kNoStat;
    for (double v : w->x) {
        if (!std::isfinite(v))
            continue;
        up += v > last ? 1 : 0;
        down += v < last ? 1 : 0;
        last = v;
    }
    using Order = ColumnProfile::Order;
    c->order = up + down == 0 ? Order::None : down == 0 ? Order::Up : up == 0 ? Order::Down : Order::Mixed;
    double from = s.front();
    double to = s.back();
    const double centre = tpr_quantile(s, 0.5);
    c->mad = tpr_mad(s, centre);
    if (s.size() >= kFewestForOutliers && c->mad > 0) { // 1900-01-01 among the dates of this year
        c->limit = tpr_limit(static_cast<int>(s.size()));
        c->fence_low = centre - c->limit * c->mad;
        c->fence_high = centre + c->limit * c->mad;
        for (int i = 0; i < w->n(); ++i) {
            const double how_far = (w->x[static_cast<std::size_t>(i)] - centre) / c->mad;
            if (std::abs(how_far) > c->limit)
                c->outliers += doubts->add(i, CellDoubt::Outlier, how_far) ? 1 : 0;
        }
        if (c->outliers > 0) {
            from = *std::lower_bound(s.begin(), s.end(), c->fence_low);
            to = *(std::upper_bound(s.begin(), s.end(), c->fence_high) - 1);
        }
    }
    tpr_date_steps(c, w, doubts);
    tpr_bars(c, s, false, from, to);
}

// ── Texts ────────────────────────────────────────────────────────────────────

void tpr_texts(ColumnProfile* c, TprWork* w, int column) {
    w->counter.reset(w->n());
    for (int i = 0; i < w->n(); ++i) {
        const CellReading& r = w->read[static_cast<std::size_t>(i)];
        const bool blank = r.kind == CellReading::Kind::Empty ||
                           (r.kind == CellReading::Kind::Blank && (r.surely || c->kind != Kind::Text));
        if (!blank)
            w->counter.add(w->hash[static_cast<std::size_t>(i)], i);
    }
    c->distinct = w->counter.distinct();
    std::vector<TprCounter::Slot> used;
    used.reserve(static_cast<std::size_t>(c->distinct));
    for (const TprCounter::Slot& s : w->counter.slots_list()) {
        if (s.key != 0)
            used.push_back(s);
    }
    const auto most = [](const TprCounter::Slot& a, const TprCounter::Slot& b) {
        return a.count != b.count ? a.count > b.count : a.first < b.first;
    };
    const std::size_t top = std::min<std::size_t>(used.size(), kTprMostTop);
    std::partial_sort(used.begin(), used.begin() + static_cast<std::ptrdiff_t>(top), used.end(), most);
    for (std::size_t k = 0; k < top; ++k)
        c->top.append({tpr_shown(w->at(used[k].first, column)), used[k].count});
    if (c->kind != Kind::Text || used.size() > 3000)
        return;
    QHash<QString, QString> plain; // without capitals and extra spaces -> as first met
    for (const TprCounter::Slot& s : used) {
        const QString text = w->at(s.first, column).toString();
        const QString key = text.simplified().toLower();
        const auto met = plain.constFind(key);
        if (met == plain.constEnd()) {
            plain.insert(key, text);
        } else if (++c->spellings == 1) {
            c->spelled = *met;
            c->spelled_too = text;
        }
    }
}

// ── One column ───────────────────────────────────────────────────────────────

/// Numbers that are dates: 20260304, seconds or milliseconds since 1970, years.
bool tpr_numbers_as_dates(ColumnProfile* c, TprWork* w) {
    using Form = ColumnProfile::DateForm;
    const std::vector<double>& s = w->sorted;
    if (s.empty() || !std::all_of(s.begin(), s.end(), [](double v) { return v == std::floor(v); }))
        return false;
    const QString name = c->name.toLower();
    const auto named = [&name](std::initializer_list<const char*> words) {
        return std::any_of(words.begin(), words.end(), [&](const char* x) { return name.contains(QLatin1String(x)); });
    };
    const auto compact = [](double v) {
        const auto d = static_cast<int>(v);
        return day_start_ms(d / 10000, d / 100 % 100, d % 100);
    };
    Form form = Form::Written;
    if (s.front() >= 19000101 && s.back() <= 21001231 && s.size() >= 3 &&
        std::all_of(s.begin(), s.end(), [&](double v) { return std::isfinite(compact(v)); }))
        form = Form::Compact;
    else if (named({"date", "time", "stamp"}) || name == QLatin1String("ts") || name == QLatin1String("t")) {
        // From 1990 to 2100.
        if (s.front() >= 631152000.0 && s.back() < 4102444800.0)
            form = Form::Seconds;
        else if (s.front() >= 631152000000.0 && s.back() < 4102444800000.0)
            form = Form::Milliseconds;
    } else if ((named({"year"}) || name == QLatin1String("yr") || name == QLatin1String("fy")) && s.front() >= 1800 &&
               s.back() <= 2200) {
        form = Form::Years;
    }
    if (form == Form::Written)
        return false;
    c->form = form;
    c->with_time = form == Form::Seconds || form == Form::Milliseconds;
    const auto ms = [&](double v) {
        return form == Form::Compact        ? compact(v)
               : form == Form::Seconds      ? v * 1000
               : form == Form::Milliseconds ? v
                                            : day_start_ms(static_cast<int>(v), 1, 1);
    };
    for (double& v : w->x)
        v = std::isfinite(v) ? ms(v) : v;
    for (double& v : w->sorted)
        v = ms(v);
    if (c->with_time &&
        std::all_of(w->sorted.begin(), w->sorted.end(), [](double v) { return std::fmod(v, kTprDay) == 0; }))
        c->with_time = false;
    return true;
}

/// `second_reading`: how to read the column when none of its cells decides.
ColumnProfile tpr_column(const QString& name, int column, TprWork* w, bool second_reading,
                         QVector<DoubtfulCell>* doubts_out, int* doubts_found) {
    ColumnProfile c;
    c.name = name;
    using Cell = CellReading::Kind;
    int numbers = 0;
    int dates = 0;
    int yes_no = 0;
    int texts = 0;
    int perhaps_blank = 0;
    int surely_blank = 0;
    int word = -1;
    for (int i = 0; i < w->n(); ++i) {
        const CellReading& r = w->read[static_cast<std::size_t>(i)];
        switch (r.kind) {
            case Cell::Empty:
                break;
            case Cell::Blank:
                ++(r.surely ? surely_blank : perhaps_blank);
                if (word < 0 || (r.surely && !w->read[static_cast<std::size_t>(word)].surely))
                    word = i;
                break;
            case Cell::Error:
                ++c.errors;
                break;
            case Cell::Number:
                ++numbers;
                break;
            case Cell::Date:
                ++dates;
                break;
            case Cell::YesNo:
                ++yes_no;
                break;
            case Cell::Text:
                ++texts;
                break;
        }
    }
    const int base = numbers + dates + yes_no + texts;
    const auto most = [base](int n) { return n > 0 && n >= kTprFits * base; };
    c.kind = base + c.errors == 0 ? Kind::Empty
             : most(numbers)      ? Kind::Number
             : most(dates)        ? Kind::Date
             : most(yes_no)       ? Kind::YesNo
                                  : Kind::Text;
    if (c.kind == Kind::Empty && perhaps_blank > 0 && surely_blank == 0) // nothing but "None"
        c.kind = Kind::Text;
    const bool text = c.kind == Kind::Text;
    c.missing_words = surely_blank + (text ? 0 : perhaps_blank);
    c.filled = base + c.errors + (text ? perhaps_blank : 0);
    c.missing = w->n() - c.filled;
    if (c.missing_words > 0 && word >= 0)
        c.missing_word = tpr_shown(w->at(word, column)).trimmed();
    if (c.kind == Kind::Empty)
        return c;

    TprDoubts doubts(w, column);
    const Cell wanted = c.kind == Kind::Number ? Cell::Number : c.kind == Kind::Date ? Cell::Date : Cell::YesNo;
    const int of_kind = c.kind == Kind::Number ? numbers : c.kind == Kind::Date ? dates : yes_no;
    const int strangers = c.errors + (text ? 0 : base - of_kind);
    for (int i = 0; i < w->n() && doubts.found() < strangers; ++i) {
        const Cell k = w->read[static_cast<std::size_t>(i)].kind;
        if (k == Cell::Error)
            doubts.add(i, CellDoubt::SheetError);
        else if (!text && k != wanted && k != Cell::Empty && k != Cell::Blank)
            doubts.add(i, CellDoubt::NotTheKind);
    }
    c.misfits = doubts.found();

    if (c.kind == Kind::Number || c.kind == Kind::Date) {
        int first = 0;  // cells only the decimal point (dates: the day first) explains
        int second = 0; // only the decimal comma (the month first)
        int unclear = 0;
        int example = -1;
        for (int i = 0; i < w->n(); ++i) {
            const CellReading& r = w->read[static_cast<std::size_t>(i)];
            if (r.kind != wanted)
                continue;
            if (r.unclear()) {
                if (++unclear == 1)
                    example = i;
            } else {
                first += r.fits_second() ? 0 : 1;
                second += r.fits_first() ? 0 : 1;
            }
        }
        const bool open = unclear > 0 && first + second == 0;
        const bool by_second = open ? second_reading : second > first;
        if (open) {
            c.reading = Reading::Unclear;
            c.example = tpr_shown(w->at(example, column)).trimmed();
        } else if (first + second > 0) {
            c.reading = by_second ? Reading::Comma : Reading::Point;
        }
        w->x.assign(w->rows.size(), kNoStat);
        w->sorted.clear();
        for (int i = 0; i < w->n(); ++i) {
            const CellReading& r = w->read[static_cast<std::size_t>(i)];
            if (r.kind != wanted)
                continue;
            const double value = by_second ? r.other : r.value;
            c.with_time = c.with_time || r.with_time;
            if (std::isfinite(value)) {
                w->x[static_cast<std::size_t>(i)] = value;
                w->sorted.push_back(value);
            } else if (doubts.add(i, CellDoubt::OtherReading)) {
                ++c.misfits;
            }
        }
        tpr_sort(&w->sorted, &w->scratch);
        if (c.kind == Kind::Number && !w->sorted.empty() && tpr_numbers_as_dates(&c, w))
            c.kind = Kind::Date;
        const bool zero_one = c.kind == Kind::Number && !w->sorted.empty() && w->sorted.front() == 0 &&
                              w->sorted.back() == 1 && tpr_distinct(w->sorted) == 2;
        if (zero_one)
            c.kind = Kind::YesNo;
    }
    if (c.kind == Kind::Number)
        tpr_numbers(&c, w, &doubts);
    else if (c.kind == Kind::Date)
        tpr_dates(&c, w, &doubts);
    else
        tpr_texts(&c, w, column);
    c.mixed = text && numbers + dates >= 0.2 * base;
    *doubts_found = doubts.found();
    doubts.hand_over(doubts_out);
    return c;
}

// ── The table ────────────────────────────────────────────────────────────────

bool tpr_named(const QString& name, std::initializer_list<const char*> words) {
    const QString n = name.toLower();
    return std::any_of(words.begin(), words.end(), [&n](const char* w) {
        const QLatin1String word(w);
        const qsizetype at = n.indexOf(word);
        if (at < 0)
            return false;
        // "id" in "isin_id" or "trade id", not in "bid" or "width".
        const auto letter = [&n](qsizetype i) { return i >= 0 && i < n.size() && n.at(i).isLetter(); };
        return !letter(at - 1) && !letter(at + word.size());
    });
}

void tpr_find_key(TableProfile* t, const TprWork& w, const std::vector<std::pair<int, std::vector<quint64>>>& kept) {
    if (t->rows_read < 3)
        return;
    int best = -1;
    double best_score = 0;
    for (int c = 0; c < t->columns.size(); ++c) {
        const ColumnProfile& p = t->columns.at(c);
        if (p.filled != t->rows_read || p.distinct != t->rows_read || p.misfits > 0)
            continue;
        const bool hint = tpr_named(p.name, {"id", "key", "code", "symbol", "ticker", "isin", "cusip", "sedol", "date",
                                             "time", "timestamp", "name", "uuid", "no", "nr"});
        double score = p.kind == Kind::Text || p.kind == Kind::Date ? (hint ? 2 : 1) : 0;
        if (p.kind == Kind::Number && p.whole) // a volume can be unique too, but identifies nothing
            score = hint ? 2 : p.high - p.low + 1 == p.distinct ? 0.5 : 0;
        if (score > best_score) {
            best = c;
            best_score = score;
        }
    }
    if (best >= 0) {
        t->key = {best};
        return;
    }
    // Nothing alone: a date and a name together, as in a table of prices of many symbols.
    TprCounter counter;
    int fewest = t->rows_read;
    const std::vector<quint64>* one = nullptr;
    const std::vector<quint64>* two = nullptr;
    QVector<int> pair;
    for (const auto& a : kept) {
        for (const auto& b : kept) {
            const ColumnProfile& pa = t->columns.at(a.first);
            const ColumnProfile& pb = t->columns.at(b.first);
            if (pa.kind != Kind::Date || pb.kind != Kind::Text || pa.distinct < 2 || pb.distinct < 2)
                continue;
            counter.reset(t->rows_read);
            for (int i = 0; i < t->rows_read; ++i)
                counter.add(tpr_mix(a.second[std::size_t(i)] * 31 + b.second[std::size_t(i)]), i);
            const int repeats = t->rows_read - counter.distinct();
            if (repeats < fewest) {
                fewest = repeats;
                pair = {std::min(a.first, b.first), std::max(a.first, b.first)};
                one = &a.second;
                two = &b.second;
            }
        }
    }
    // A row that is there twice repeats its key too; that says nothing against the key.
    const int tolerated = t->rows_read / 100 + t->duplicate_rows;
    if (one && fewest > tolerated)
        one = nullptr;
    // One column that repeats itself in a few rows is the key with mistakes in it, when it is called "id"
    // or holds dates, and a second column beside it would not help.
    if (!one || fewest > 0) {
        for (const auto& k : kept) {
            const ColumnProfile& p = t->columns.at(k.first);
            const int repeats = t->rows_read - p.distinct;
            const bool named = tpr_named(p.name, {"id", "key", "code", "isin", "cusip", "sedol", "uuid"});
            const bool better = !one || repeats < fewest || (repeats == fewest && two);
            if (repeats <= tolerated && better && (named || p.kind == Kind::Date)) {
                fewest = repeats;
                pair = {k.first};
                one = &k.second;
                two = nullptr;
            }
        }
    }
    if (!one)
        return;
    t->key = pair;
    t->key_repeats = fewest;
    if (fewest == 0)
        return;
    counter.reset(t->rows_read);
    t->doubts_found += fewest;
    int named = 0;
    for (int i = 0; i < t->rows_read && named < kMostDoubts; ++i) {
        const quint64 h = two ? tpr_mix((*one)[std::size_t(i)] * 31 + (*two)[std::size_t(i)]) : (*one)[std::size_t(i)];
        if (counter.add(h, i).count < 2)
            continue;
        ++named;
        DoubtfulCell d;
        d.row = w.rows[static_cast<std::size_t>(i)];
        d.column = pair.last();
        d.why = CellDoubt::Repeated;
        d.shown = tpr_shown(w.at(i, d.column));
        t->doubts.append(d);
    }
}

/// Places in the order from the smallest on, equal values share the middle one; NaN stays NaN.
QVector<double> tpr_ranks(const QVector<double>& v) {
    std::vector<int> order;
    order.reserve(static_cast<std::size_t>(v.size()));
    for (int i = 0; i < v.size(); ++i) {
        if (std::isfinite(v.at(i)))
            order.push_back(i);
    }
    std::sort(order.begin(), order.end(), [&v](int a, int b) { return v.at(a) < v.at(b); });
    QVector<double> out(v.size(), kNoStat);
    for (std::size_t i = 0; i < order.size();) {
        std::size_t j = i + 1;
        while (j < order.size() && v.at(order[j]) == v.at(order[i]))
            ++j;
        for (std::size_t k = i; k < j; ++k)
            out[order[k]] = 0.5 * double(i + j - 1);
        i = j;
    }
    return out;
}

double tpr_two_sided(double z) {
    return 2 * normal_cdf(-std::abs(z));
}

/// How often luck alone goes as far along the rows as `v` does.
double tpr_trend_luck(const QVector<double>& v, double* rank) {
    const QVector<double> y = finite_only(v);
    const int n = static_cast<int>(y.size());
    QVector<double> time(n);
    std::iota(time.begin(), time.end(), 0.0);
    const QVector<double> ranks = tpr_ranks(y);
    *rank = correlation(time, ranks, kFewestForPairs);
    const LineFit line = line_fit(time, ranks);
    if (!std::isfinite(*rank) || !std::isfinite(line.slope))
        return kNoStat;
    QVector<double> now;
    QVector<double> before;
    for (int i = 0; i < n; ++i) {
        const double off = ranks.at(i) - line.intercept - line.slope * i;
        if (i > 0)
            now.append(off);
        if (i + 1 < n)
            before.append(off);
    }
    const double echo = correlation(before, now, 3);
    if (std::isfinite(echo) && echo > 0.8) {
        // A path: every value starts from the last one, so only its steps are independent. Do they lean
        // one way by more than their scatter explains?
        const bool ratios = std::all_of(y.cbegin(), y.cend(), [](double x) { return x > 0; });
        QVector<double> steps;
        for (int i = 1; i < n; ++i)
            steps.append(ratios ? std::log(y.at(i) / y.at(i - 1)) : y.at(i) - y.at(i - 1));
        const double sd = stdev(steps);
        return sd > 0 ? tpr_two_sided(mean(steps) / sd * std::sqrt(double(steps.size()))) : 0;
    }
    const double worth = n * (1 - std::max(0.0, std::isfinite(echo) ? echo : 0.0)) /
                         (1 + std::max(0.0, std::isfinite(echo) ? echo : 0.0));
    return tpr_two_sided(*rank * std::sqrt(std::max(0.0, worth - 1)));
}

/// `thin`: per column its numbers on a thinned set of rows (empty = not a number column).
void tpr_compare(TableProfile* t, const std::vector<QVector<double>>& thin, const QVector<double>& time) {
    QVector<int> order; // rows of the thinned set through time; empty = the table does not run through time
    if (t->time_column >= 0) {
        for (int i = 0; i < time.size(); ++i) {
            if (std::isfinite(time.at(i)))
                order.append(i);
        }
        std::stable_sort(order.begin(), order.end(), [&time](int a, int b) { return time.at(a) < time.at(b); });
        t->on_changes = true;
    }
    QVector<int> columns;
    std::vector<QVector<double>> ranks;
    for (int c = 0; c < t->columns.size() && columns.size() < kTprMostCompared; ++c) {
        const ColumnProfile& p = t->columns.at(c);
        const QVector<double>& all = thin[static_cast<std::size_t>(c)];
        if (p.kind != Kind::Number || p.distinct < 5 || t->key.contains(c) || finite_only(all).size() < kFewestForPairs)
            continue;
        if (!t->on_changes) {
            columns.append(c);
            ranks.push_back(tpr_ranks(all));
            continue;
        }
        QVector<double> v;
        v.reserve(order.size());
        for (int i : std::as_const(order))
            v.append(all.at(i));
        ColumnTrend trend;
        trend.column = c;
        trend.by_luck = tpr_trend_luck(v, &trend.rank);
        if (std::isfinite(trend.by_luck)) {
            ++t->trends_tested;
            t->trends.append(trend);
        }
        const bool ratios = std::all_of(v.cbegin(), v.cend(), [](double x) { return !(x <= 0); });
        QVector<double> change(v.size(), kNoStat);
        for (int i = 1; i < v.size(); ++i)
            change[i] = ratios ? v.at(i) / v.at(i - 1) - 1 : v.at(i) - v.at(i - 1);
        columns.append(c);
        ranks.push_back(tpr_ranks(change));
    }
    for (ColumnTrend& trend : t->trends)
        trend.by_luck = std::min(1.0, trend.by_luck * t->trends_tested);
    t->trends.removeIf([](const ColumnTrend& trend) { return !(trend.by_luck < 0.05); });
    std::stable_sort(t->trends.begin(), t->trends.end(),
                     [](const ColumnTrend& a, const ColumnTrend& b) { return std::abs(a.rank) > std::abs(b.rank); });

    const int n = static_cast<int>(columns.size());
    t->pairs_tested = n * (n - 1) / 2;
    for (int i = 0; i < n; ++i) {
        for (int j = i + 1; j < n; ++j) {
            const QVector<double>& a = ranks[static_cast<std::size_t>(i)];
            const QVector<double>& b = ranks[static_cast<std::size_t>(j)];
            ColumnPair pair;
            pair.a = columns.at(i);
            pair.b = columns.at(j);
            pair.rank = correlation(a, b, kFewestForPairs);
            if (!(std::abs(pair.rank) >= kTprLink))
                continue;
            for (qsizetype k = 0; k < a.size(); ++k)
                pair.rows += std::isfinite(a.at(k)) && std::isfinite(b.at(k)) ? 1 : 0;
            const double worth = t->on_changes ? effective_pairs(a, b) : pair.rows;
            pair.by_luck =
                std::min(1.0, t->pairs_tested * tpr_two_sided(pair.rank * std::sqrt(std::max(0.0, worth - 1))));
            if (pair.by_luck < 0.05)
                t->pairs.append(pair);
        }
    }
    t->pairs_found = static_cast<int>(t->pairs.size());
    std::stable_sort(t->pairs.begin(), t->pairs.end(),
                     [](const ColumnPair& a, const ColumnPair& b) { return std::abs(a.rank) > std::abs(b.rank); });

    // Columns that are one thing under several names: linked directly or through one another.
    QVector<int> group(t->columns.size());
    std::iota(group.begin(), group.end(), 0);
    const auto root = [&group](int c) {
        while (group.at(c) != c)
            c = group.at(c);
        return c;
    };
    for (const ColumnPair& p : std::as_const(t->pairs)) {
        if (std::abs(p.rank) >= kTprAsOne)
            group[std::max(root(p.a), root(p.b))] = std::min(root(p.a), root(p.b));
    }
    for (int c = 0; c < group.size(); ++c) {
        QVector<int> members;
        for (int other = c; other < group.size() && root(c) == c; ++other) {
            if (root(other) == c)
                members.append(other);
        }
        if (members.size() > 1)
            t->as_one.append(members);
    }
    if (t->pairs.size() > kTprMostPairs)
        t->pairs.resize(kTprMostPairs);
}

} // namespace

int TableProfile::count(ColumnProfile::Kind kind) const {
    return static_cast<int>(
        std::count_if(columns.cbegin(), columns.cend(), [kind](const ColumnProfile& c) { return c.kind == kind; }));
}

TableProfile profile_table(const QStringList& columns, int rows, const CellSource& cell,
                           const ProfileOptions& options) {
    TableProfile out;
    out.rows = std::max(0, rows);
    TprWork w;
    w.cell = &cell;
    w.rows = tpr_rows(out.rows, static_cast<int>(columns.size()), options, &out.stretches);
    out.rows_read = w.n();
    if (w.rows.empty() || columns.isEmpty())
        return out;

    const std::size_t n = w.rows.size();
    const int count = static_cast<int>(columns.size());
    std::vector<quint64> row_hash(n, 0);
    std::vector<char> row_filled(n, 0);
    std::vector<quint64> column_hash(static_cast<std::size_t>(count), 0);
    std::vector<std::pair<int, std::vector<quint64>>> kept; // of the columns that may be part of a key
    std::vector<QVector<double>> thin(static_cast<std::size_t>(count));
    const int thin_rows = std::min(out.rows_read, kTprThin);
    const auto thin_at = [&](int k) {
        return thin_rows < 2 ? 0 : static_cast<std::size_t>(qint64(k) * (out.rows_read - 1) / (thin_rows - 1));
    };
    QVector<int> doubtful(count, 0); // cells per column
    qint64 filled = 0;

    const auto read_column = [&](int c) {
        w.read.resize(n);
        w.hash.resize(n);
        for (std::size_t i = 0; i < n; ++i) {
            const QVariant v = cell(w.rows[i], c);
            w.read[i] = read_cell(v);
            w.hash[i] = tpr_cell_hash(v, w.read[i]);
        }
    };
    const auto keep_numbers = [&](int c) {
        QVector<double>& to = thin[static_cast<std::size_t>(c)];
        to.resize(thin_rows);
        for (int k = 0; k < thin_rows; ++k)
            to[k] = w.x[thin_at(k)];
    };
    const auto profile_column = [&](int c, bool second_reading) {
        const ColumnProfile p = tpr_column(columns.at(c), c, &w, second_reading, &out.doubts, &doubtful[c]);
        if (p.kind == Kind::Number || p.kind == Kind::Date)
            keep_numbers(c);
        return p;
    };

    for (int c = 0; c < count; ++c) {
        read_column(c);
        for (std::size_t i = 0; i < n; ++i) {
            row_hash[i] = tpr_mix(row_hash[i] ^ w.hash[i]) + static_cast<quint64>(c);
            column_hash[static_cast<std::size_t>(c)] = tpr_mix(column_hash[static_cast<std::size_t>(c)] ^ w.hash[i]);
            row_filled[i] = row_filled[i] || w.read[i].kind != CellReading::Kind::Empty;
        }
        out.columns.append(profile_column(c, false));
        const ColumnProfile& p = out.columns.last();
        filled += p.filled;
        if (p.filled == out.rows_read && (p.kind == Kind::Text || p.kind == Kind::Date || p.whole) &&
            kept.size() < static_cast<std::size_t>(kTprMostKeyColumns))
            kept.emplace_back(c, w.hash);
    }

    // Columns that could not decide for themselves go by the others of their kind.
    for (const Kind kind : {Kind::Number, Kind::Date}) {
        int first = 0;
        int second = 0;
        for (int c = 0; c < count; ++c) {
            if (out.columns.at(c).kind == kind) {
                first += out.columns.at(c).reading == Reading::Point ? 1 : 0;
                second += out.columns.at(c).reading == Reading::Comma ? 1 : 0;
            }
        }
        if ((first > 0) == (second > 0))
            continue; // nobody knows, or they disagree
        for (int c = 0; c < count; ++c) {
            if (out.columns.at(c).kind != kind || out.columns.at(c).reading != Reading::Unclear)
                continue;
            if (second > 0) {
                out.doubts.removeIf([c](const DoubtfulCell& d) { return d.column == c; });
                read_column(c);
                out.columns[c] = profile_column(c, true);
            }
            out.columns[c].reading = second > 0 ? Reading::Comma : Reading::Point;
            out.columns[c].settled_by_others = true;
        }
    }

    out.doubts_found = std::accumulate(doubtful.cbegin(), doubtful.cend(), 0);
    out.complete = 100.0 * double(filled) / (double(n) * count);
    w.counter.reset(out.rows_read);
    for (int i = 0; i < out.rows_read; ++i) {
        if (!row_filled[static_cast<std::size_t>(i)]) {
            ++out.empty_rows;
            continue;
        }
        const TprCounter::Slot& s = w.counter.add(row_hash[static_cast<std::size_t>(i)], i);
        if (s.count > 1 && ++out.duplicate_rows == 1) {
            out.duplicate_first = w.rows[static_cast<std::size_t>(i)];
            out.duplicate_of = w.rows[static_cast<std::size_t>(s.first)];
        }
    }
    for (int c = 1; c < count; ++c) {
        const ColumnProfile& p = out.columns.at(c);
        for (int before = 0; before < c && p.distinct > 1; ++before) {
            if (column_hash[static_cast<std::size_t>(c)] == column_hash[static_cast<std::size_t>(before)]) {
                out.same.append({c, before});
                break;
            }
        }
    }
    tpr_find_key(&out, w, kept);
    for (int c = 0; c < count && out.time_column < 0; ++c) {
        const ColumnProfile& p = out.columns.at(c);
        if (p.kind == Kind::Date && p.filled >= 0.9 * out.rows_read && p.distinct >= 0.9 * p.filled && p.distinct >= 3)
            out.time_column = c;
    }
    tpr_compare(&out, thin, out.time_column >= 0 ? thin[static_cast<std::size_t>(out.time_column)] : QVector<double>());
    return out;
}

bool first_row_is_heading(int rows, int columns, const CellSource& cell) {
    using Cell = CellReading::Kind;
    if (rows < 2 || columns < 1)
        return false;
    QSet<QString> names;
    int filled = 0;
    bool over_others = false; // a name over a column of numbers, dates or yes / no
    bool periods = false;     // years or dates as names
    for (int c = 0; c < columns; ++c) {
        const QVariant top = cell(0, c);
        const CellReading r = read_cell(top);
        if (r.kind == Cell::Empty)
            continue;
        const QString name = top.toString().simplified().toLower();
        if (names.contains(name))
            return false;
        names.insert(name);
        ++filled;
        const bool year =
            r.kind == Cell::Number && r.value == std::floor(r.value) && r.value >= 1900 && r.value <= 2100;
        if (r.kind != Cell::Text && r.kind != Cell::Blank && r.kind != Cell::Date && !year)
            return false;
        int numbers = 0;
        int dates = 0;
        int flags = 0;
        int below = 0;
        int years = 0;
        for (int i = 1; i < std::min(rows, 200); ++i) {
            const QVariant v = cell(i, c);
            const CellReading b = read_cell(v);
            if (b.kind == Cell::Empty || b.kind == Cell::Blank)
                continue;
            ++below;
            numbers += b.kind == Cell::Number ? 1 : 0;
            dates += b.kind == Cell::Date ? 1 : 0;
            flags += b.kind == Cell::YesNo ? 1 : 0;
            years += b.kind == Cell::Number && b.value >= 1900 && b.value <= 2100 ? 1 : 0;
            if (r.kind == Cell::Text && b.kind == Cell::Text && v.toString().simplified().toLower() == name)
                return false; // a value like the others
        }
        if (year || r.kind == Cell::Date) {
            if (below == 0 || 2 * numbers <= below || 2 * years > below)
                return false; // the first of several years or dates
            periods = true;
        } else if (2 * (numbers + dates + flags) > below) {
            over_others = true;
        }
    }
    if (filled == 0 || 2 * filled < columns)
        return false;
    // Texts over texts only: likely names when every column has one and none comes back below.
    return over_others || periods || filled == columns;
}

} // namespace fincept::services::analytics
