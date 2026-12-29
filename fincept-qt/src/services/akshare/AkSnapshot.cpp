#include "services/akshare/AkSnapshot.h"

#include <QJsonObject>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <functional>
#include <utility>

namespace fincept::services::akshare {

namespace {

constexpr int kAksnMinRows = 8;
constexpr double kAksnFar = 9.9; // percent; the daily limit of most A-shares is 10
constexpr double kAksnBusy = 3;  // times the usual volume

/// A header without its unit, brackets and blanks: "涨跌幅(%)" -> "涨跌幅".
QString aksn_plain(const QString& header) {
    QString out;
    int depth = 0;
    for (const QChar c : header) {
        if (c == QLatin1Char('(') || c == QChar(0xFF08))
            ++depth;
        else if (c == QLatin1Char(')') || c == QChar(0xFF09))
            depth = std::max(0, depth - 1);
        else if (depth == 0 && !c.isSpace() && c != QLatin1Char('%'))
            out.append(c.toLower());
    }
    return out;
}

/// The first of `wanted` (in that order) that is a header, as an index; -1 = none.
int aksn_find(const QStringList& plain, std::initializer_list<const char*> wanted) {
    for (const char* w : wanted) {
        const qsizetype at = plain.indexOf(QString::fromUtf8(w));
        if (at >= 0)
            return static_cast<int>(at);
    }
    return -1;
}

double aksn_quantile(const QVector<double>& sorted, double q) {
    if (sorted.isEmpty())
        return kNoFigure;
    const double pos = q * double(sorted.size() - 1);
    const auto lo = static_cast<qsizetype>(std::floor(pos));
    const auto hi = static_cast<qsizetype>(std::ceil(pos));
    return sorted.at(lo) + (sorted.at(hi) - sorted.at(lo)) * (pos - double(lo));
}

/// Names of up to three rows that pass `keep`, largest `rank` first.
QStringList aksn_top(const QVector<SnapshotRow>& rows, const std::function<bool(const SnapshotRow&)>& keep,
                     const std::function<double(const SnapshotRow&)>& rank) {
    QVector<QPair<double, QString>> found;
    for (const SnapshotRow& r : rows) {
        if (keep(r))
            found.append({rank(r), r.name});
    }
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    QStringList names;
    for (qsizetype i = 0; i < std::min<qsizetype>(3, found.size()); ++i)
        names.append(found.at(i).second);
    return names;
}

} // namespace

SnapshotColumns snapshot_columns(const QStringList& headers) {
    QStringList plain;
    plain.reserve(headers.size());
    for (const QString& h : headers)
        plain.append(aksn_plain(h));

    SnapshotColumns c;
    c.name = aksn_find(plain,
                       {"名称",     "股票名称", "股票简称", "证券简称", "证券名称", "简称",     "板块名称", "行业名称",
                        "概念名称", "基金简称", "基金名称", "债券简称", "债券名称", "指数简称", "指数名称", "转债名称",
                        "中文名称", "交易品种", "品种",     "板块",     "行业",     "概念",     "name"});
    c.code = aksn_find(
        plain, {"代码", "股票代码", "证券代码", "基金代码", "债券代码", "指数代码", "symbol", "code", "ticker"});
    c.change = aksn_find(plain, {"涨跌幅", "今日涨跌幅", "当日涨跌幅", "changepercent", "change_percent", "change_pct",
                                 "pct_change", "pct_chg", "changepct"});
    // "行业-涨跌幅" is the sector's own move; "领涨股-涨跌幅" its best share's, "60日涨跌幅" and
    // "年初至今涨跌幅" other periods'.
    for (int i = 0; c.change < 0 && i < plain.size(); ++i) {
        const QString& p = plain.at(i);
        const bool other = p.contains(QStringLiteral("领")) || p.contains(QStringLiteral("年")) ||
                           p.contains(QStringLiteral("日")) || p.contains(QStringLiteral("分钟"));
        if (p.endsWith(QStringLiteral("涨跌幅")) && !other)
            c.change = i;
    }
    c.market_value = aksn_find(plain, {"总市值", "流通市值", "mktcap", "market_cap"});
    c.money_traded = aksn_find(plain, {"成交额", "总成交额", "amount"});
    c.flow = aksn_find(plain, {"净流入", "净额", "今日主力净流入-净额", "主力净流入-净额", "主力净流入", "净流入额"});
    c.volume_ratio = aksn_find(plain, {"量比"});
    c.rising = aksn_find(plain, {"上涨家数"});
    c.falling = aksn_find(plain, {"下跌家数"});
    c.last = aksn_find(plain, {"最新价", "最新", "现价", "当前价", "最近报价", "trade", "price", "last"});
    c.high = aksn_find(plain, {"最高", "最高价", "24小时最高", "high"});
    c.low = aksn_find(plain, {"最低", "最低价", "24小时最低", "low"});
    return c;
}

double snapshot_number(const QJsonValue& cell) {
    if (cell.isDouble())
        return cell.toDouble();
    if (!cell.isString())
        return kNoFigure;
    QString t = cell.toString().trimmed();
    t.remove(QLatin1Char(','));
    if (t.endsWith(QLatin1Char('%')))
        t.chop(1);
    double scale = 1;
    if (t.endsWith(QChar(0x4EBF))) { // 亿
        scale = 1e8;
        t.chop(1);
    }
    if (t.endsWith(QChar(0x4E07))) { // 万, also in 万亿
        scale *= 1e4;
        t.chop(1);
    }
    bool ok = false;
    const double v = t.trimmed().toDouble(&ok);
    return ok && std::isfinite(v) ? v * scale : kNoFigure;
}

bool snapshot_sizes_add_up(const QString& endpoint) {
    return !endpoint.contains(QLatin1String("index"), Qt::CaseInsensitive) &&
           !endpoint.contains(QLatin1String("concept"), Qt::CaseInsensitive);
}

Snapshot read_snapshot(const QJsonArray& rows, const QStringList& columns, bool additive) {
    Snapshot out;
    const SnapshotColumns c = snapshot_columns(columns);
    if (c.change < 0 || (c.name < 0 && c.code < 0) || rows.size() < kAksnMinRows)
        return out;
    const int size_column = !additive ? -1 : c.market_value >= 0 ? c.market_value : c.money_traded;

    QSet<QString> seen;
    QVector<double> moves;
    QVector<double> sizes;
    double size_sum = 0;
    double weighted_sum = 0;
    out.rows.reserve(rows.size());
    moves.reserve(rows.size());
    for (int i = 0; i < rows.size(); ++i) {
        const QJsonObject o = rows.at(i).toObject();
        const auto figure = [&](int column) {
            return column < 0 ? kNoFigure : snapshot_number(o.value(columns.at(column)));
        };
        const auto text = [&](int column) {
            return column < 0 ? QString() : o.value(columns.at(column)).toVariant().toString().trimmed();
        };
        SnapshotRow r;
        r.source = i;
        r.code = text(c.code);
        r.name = text(c.name);
        if (r.name.isEmpty())
            r.name = r.code;
        if (r.name.isEmpty())
            continue;
        seen.insert(r.code + QLatin1Char('|') + r.name);
        r.change = figure(c.change);
        if (!std::isfinite(r.change)) {
            ++out.without_move;
            continue;
        }
        const double size = figure(size_column);
        if (size > 0)
            r.size = size;
        r.flow = figure(c.flow);
        const double ratio = figure(c.volume_ratio);
        if (ratio > 0)
            r.volume_ratio = ratio;
        const double rising = figure(c.rising);
        const double falling = figure(c.falling);
        if (rising + falling > 0)
            r.breadth = 100 * rising / (rising + falling);
        const double last = figure(c.last);
        const double high = figure(c.high);
        const double low = figure(c.low);
        if (last > 0 && low > 0 && high > low)
            r.day_place = 100 * std::clamp((last - low) / (high - low), 0.0, 1.0);

        ++(r.change > 0 ? out.up : r.change < 0 ? out.down : out.flat);
        out.far_up += r.change >= kAksnFar ? 1 : 0;
        out.far_down += r.change <= -kAksnFar ? 1 : 0;
        if (std::isfinite(r.size)) {
            sizes.append(r.size);
            size_sum += r.size;
            weighted_sum += r.size * r.change;
        }
        if (std::isfinite(r.flow)) {
            ++out.with_flow;
            out.money_in += r.flow > 0 ? 1 : 0;
            out.money_out += r.flow < 0 ? 1 : 0;
        }
        out.with_volume_ratio += std::isfinite(r.volume_ratio) ? 1 : 0;
        out.with_breadth += std::isfinite(r.breadth) ? 1 : 0;
        if (std::isfinite(r.day_place)) {
            ++out.with_day_place;
            out.near_high += r.day_place >= 80 ? 1 : 0;
            out.near_low += r.day_place <= 20 ? 1 : 0;
        }
        moves.append(r.change);
        out.rows.append(r);
    }
    // One name again and again is a history, not a snapshot.
    out.usable =
        out.rows.size() >= kAksnMinRows && double(seen.size()) >= 0.9 * double(out.rows.size() + out.without_move);
    if (!out.usable)
        return out;

    std::sort(moves.begin(), moves.end());
    out.median = aksn_quantile(moves, 0.5);
    out.q1 = aksn_quantile(moves, 0.25);
    out.q3 = aksn_quantile(moves, 0.75);
    if (sizes.size() >= kAksnMinRows) {
        out.size = c.market_value >= 0 ? Snapshot::Size::MarketValue : Snapshot::Size::MoneyTraded;
        if (out.size == Snapshot::Size::MarketValue)
            out.weighted = weighted_sum / size_sum;
        std::sort(sizes.begin(), sizes.end(), std::greater<>());
        double top = 0;
        for (int i = 0; i < 10 && i < sizes.size(); ++i)
            top += sizes.at(i);
        out.top_ten = 100 * top / size_sum;
    }
    return out;
}

QVector<SnapshotFact> snapshot_facts(const Snapshot& s) {
    using Kind = SnapshotFact::Kind;
    QVector<SnapshotFact> out;
    if (!s.usable)
        return out;
    const auto add = [&out](Kind kind, double weight) -> SnapshotFact& {
        SnapshotFact f;
        f.kind = kind;
        f.weight = weight;
        out.append(f);
        return out.last();
    };
    const int n = static_cast<int>(s.rows.size());

    {
        const double up = s.share_up();
        const double down = s.share_down();
        const Kind kind = up >= 65 ? Kind::BroadRise : down >= 65 ? Kind::BroadFall : Kind::NoSide;
        SnapshotFact& f = add(kind, 60);
        f.a = kind == Kind::BroadFall ? down : up;
        f.b = s.median;
        f.n = kind == Kind::BroadFall ? s.down : s.up;
        f.m = n;
    }
    // The market's sum and its typical name can tell different stories.
    if (std::isfinite(s.weighted) && std::abs(s.weighted - s.median) >= 0.4) {
        SnapshotFact& f = add(s.weighted > s.median ? Kind::LargeLead : Kind::LargeLag, 55);
        f.a = s.weighted;
        f.b = s.median;
    }
    if (s.with_flow >= kAksnMinRows) {
        SnapshotFact& in = add(Kind::MoneyIn, 50);
        in.n = s.money_in;
        in.m = s.with_flow;
        in.names = aksn_top(
            s.rows, [](const SnapshotRow& r) { return r.flow > 0; }, [](const SnapshotRow& r) { return r.flow; });
        const auto sold = [](const SnapshotRow& r) { return r.change >= 0.5 && r.flow < 0; };
        const auto bought = [](const SnapshotRow& r) { return r.change <= -0.5 && r.flow > 0; };
        const auto rise_sold = static_cast<int>(std::count_if(s.rows.cbegin(), s.rows.cend(), sold));
        const auto fall_bought = static_cast<int>(std::count_if(s.rows.cbegin(), s.rows.cend(), bought));
        if (rise_sold > 0) {
            SnapshotFact& f = add(Kind::RiseSold, 48);
            f.n = rise_sold;
            f.names = aksn_top(s.rows, sold, [](const SnapshotRow& r) { return -r.flow; });
        }
        if (fall_bought > 0) {
            SnapshotFact& f = add(Kind::FallBought, 47);
            f.n = fall_bought;
            f.names = aksn_top(s.rows, bought, [](const SnapshotRow& r) { return r.flow; });
        }
    }
    if (n >= 20 && s.far_up + s.far_down > 0) {
        SnapshotFact& f = add(Kind::FarMoves, 45);
        f.n = s.far_up;
        f.m = s.far_down;
    }
    if (n >= 20 && s.with_volume_ratio >= 20) {
        const auto busy = [](const SnapshotRow& r) { return r.volume_ratio >= kAksnBusy; };
        const auto count = static_cast<int>(std::count_if(s.rows.cbegin(), s.rows.cend(), busy));
        if (count > 0) {
            SnapshotFact& f = add(Kind::Busy, 40);
            f.n = count;
            f.m = static_cast<int>(std::count_if(s.rows.cbegin(), s.rows.cend(),
                                                 [&busy](const SnapshotRow& r) { return busy(r) && r.change > 0; }));
            f.names = aksn_top(s.rows, busy, [](const SnapshotRow& r) { return r.volume_ratio; });
        }
    }
    if (s.with_day_place >= 20) {
        const double high = 100.0 * s.near_high / s.with_day_place;
        const double low = 100.0 * s.near_low / s.with_day_place;
        if (std::max(high, low) >= 40 && std::max(high, low) >= 2 * std::min(high, low)) {
            SnapshotFact& f = add(high > low ? Kind::StrongFinish : Kind::WeakFinish, 43);
            f.a = high;
            f.b = low;
            f.m = s.with_day_place;
        }
    }
    if (n >= 50 && s.top_ten >= 15) {
        SnapshotFact& f = add(Kind::Concentrated, 30);
        f.a = s.top_ten;
        f.m = n;
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const SnapshotFact& x, const SnapshotFact& y) { return x.weight > y.weight; });
    return out;
}

} // namespace fincept::services::akshare
