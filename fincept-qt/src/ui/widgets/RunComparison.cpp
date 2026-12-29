#include "ui/widgets/RunComparison.h"

#include <QMap>
#include <QStringList>

#include <algorithm>
#include <cmath>

namespace fincept::ui::result {

namespace {

constexpr int kRcmpDepth = 4;

/// Every single value under `v` by its dotted path; arrays as one value.
void rcmp_flatten(const QJsonValue& v, const QString& path, int depth, QMap<QString, QJsonValue>* out) {
    if (v.isObject() && depth < kRcmpDepth) {
        const QJsonObject o = v.toObject();
        for (auto it = o.constBegin(); it != o.constEnd(); ++it)
            rcmp_flatten(it.value(), path.isEmpty() ? it.key() : path + QLatin1Char('.') + it.key(), depth + 1, out);
        return;
    }
    out->insert(path, v);
}

bool rcmp_same(double a, double b) {
    // Rounding of an iterative method is no change.
    return a == b || std::abs(a - b) <= 1e-9 * std::max(std::abs(a), std::abs(b));
}

bool rcmp_same(const QJsonValue& a, const QJsonValue& b) {
    return a.isDouble() && b.isDouble() ? rcmp_same(a.toDouble(), b.toDouble()) : a == b;
}

QString rcmp_last_key(const QString& path) {
    return path.section(QLatin1Char('.'), -1);
}

/// A key, a token, a password: never compared, so never shown.
bool rcmp_private(const QString& path) {
    const QString key = rcmp_last_key(path).toLower();
    for (const char* word : {"password", "secret", "token", "api_key", "apikey", "credential", "authorization"}) {
        if (key.contains(QLatin1String(word)))
            return true;
    }
    return false;
}

} // namespace

double FigureChange::percent() const {
    if (before == 0 || (before > 0) != (after > 0))
        return std::numeric_limits<double>::quiet_NaN();
    return (after / before - 1) * 100;
}

bool RunComparison::single() const {
    return inputs.size() == 1 && inputs.first().before.isDouble() && inputs.first().after.isDouble();
}

double RunComparison::step() const {
    return single() ? inputs.first().after.toDouble() - inputs.first().before.toDouble()
                    : std::numeric_limits<double>::quiet_NaN();
}

double RunComparison::per(int i, double unit) const {
    const double s = step();
    if (!(std::abs(s) > 0) || i < 0 || i >= figures.size())
        return std::numeric_limits<double>::quiet_NaN();
    return figures.at(i).change() / s * unit;
}

double RunComparison::round_step() const {
    const double s = std::abs(step());
    if (!(s > 0))
        return std::numeric_limits<double>::quiet_NaN();
    const double decade = std::pow(10, std::floor(std::log10(s) + 1e-9));
    const double lead = s / decade + 1e-9;
    return (lead >= 5 ? 5 : 1) * decade;
}

RunComparison compare_runs(const QJsonObject& request_before, const QJsonValue& result_before,
                           const QJsonObject& request_after, const QJsonValue& result_after) {
    RunComparison out;
    QMap<QString, QJsonValue> in_a, in_b, out_a, out_b;
    rcmp_flatten(request_before, QString(), 0, &in_a);
    rcmp_flatten(request_after, QString(), 0, &in_b);
    rcmp_flatten(result_before, QString(), 0, &out_a);
    rcmp_flatten(result_after, QString(), 0, &out_b);
    // The same calculation answers with the same figures, and was asked with mostly the same inputs.
    qsizetype shared = 0;
    for (auto it = out_b.constBegin(); it != out_b.constEnd(); ++it)
        shared += out_a.contains(it.key()) ? 1 : 0;
    qsizetype asked = 0;
    for (auto it = in_b.constBegin(); it != in_b.constEnd(); ++it)
        asked += in_a.contains(it.key()) ? 1 : 0;
    if (out_a.isEmpty() || out_b.isEmpty() || shared * 2 < std::max(out_a.size(), out_b.size()) ||
        asked * 2 < std::max(in_a.size(), in_b.size()))
        return out;

    QMap<QString, QJsonValue> changed; // by the last key: a result often repeats its inputs
    for (auto it = in_b.constBegin(); it != in_b.constEnd(); ++it) {
        const QJsonValue before = in_a.value(it.key(), QJsonValue(QJsonValue::Undefined));
        if (rcmp_same(before, it.value()) || rcmp_private(it.key()))
            continue;
        out.inputs.append({it.key(), before, it.value()});
        changed.insert(rcmp_last_key(it.key()), it.value());
    }
    for (auto it = in_a.constBegin(); it != in_a.constEnd(); ++it) {
        if (!in_b.contains(it.key()) && !rcmp_private(it.key()))
            out.inputs.append({it.key(), it.value(), QJsonValue(QJsonValue::Undefined)});
    }

    for (auto it = out_b.constBegin(); it != out_b.constEnd(); ++it) {
        const auto before = out_a.constFind(it.key());
        if (before == out_a.constEnd() || !before->isDouble() || !it->isDouble())
            continue;
        const auto echo = changed.constFind(rcmp_last_key(it.key()));
        if (echo != changed.constEnd() && rcmp_same(*echo, it.value()))
            continue;
        if (rcmp_same(before->toDouble(), it->toDouble()))
            ++out.unmoved;
        else
            out.figures.append({it.key(), before->toDouble(), it->toDouble()});
    }
    const auto size = [](const FigureChange& f) {
        const double p = f.percent();
        return std::isfinite(p) ? std::abs(p) : 1e6; // from or across zero: any percentage would do
    };
    std::stable_sort(out.figures.begin(), out.figures.end(),
                     [&size](const FigureChange& a, const FigureChange& b) { return size(a) > size(b); });
    return out;
}

} // namespace fincept::ui::result
