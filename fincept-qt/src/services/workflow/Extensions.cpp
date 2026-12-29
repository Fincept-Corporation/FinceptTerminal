#include "services/workflow/Extensions.h"

#include "ui/formatting/NumberFormat.h"

#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <vector>

namespace fincept::workflow {

std::optional<double> number_of(const QJsonValue& v) {
    if (v.isDouble())
        return std::isfinite(v.toDouble()) ? std::optional<double>(v.toDouble()) : std::nullopt;
    if (!v.isString())
        return std::nullopt;
    const QString s = v.toString().trimmed();
    const QChar c = s.isEmpty() ? QChar() : s[0];
    if (!((c >= QLatin1Char('0') && c <= QLatin1Char('9')) || c == QLatin1Char('-') || c == QLatin1Char('+') ||
          c == QLatin1Char('.')))
        return std::nullopt; // keeps "inf", "nan" and "e5" from reading as numbers
    bool ok = false;
    const double d = s.toDouble(&ok);
    return ok && std::isfinite(d) ? std::optional<double>(d) : std::nullopt;
}

// ── Array Extensions ───────────────────────────────────────────────────

namespace ArrayExt {

// What an array function looks at in one entry: the entry itself, or its `field`.
static QJsonValue entry_value(const QJsonValue& v, const QString& field) {
    return field.isEmpty() ? v : v.toObject().value(field);
}

QVector<double> numbers(const QJsonArray& arr, const QString& field) {
    QVector<double> out;
    out.reserve(arr.size());
    for (const auto& v : arr) {
        if (const std::optional<double> d = number_of(entry_value(v, field)))
            out.append(*d);
    }
    return out;
}

QJsonValue first(const QJsonArray& arr) {
    return arr.isEmpty() ? QJsonValue{} : arr.first();
}
QJsonValue last(const QJsonArray& arr) {
    return arr.isEmpty() ? QJsonValue{} : arr.last();
}
bool is_empty(const QJsonArray& arr) {
    return arr.isEmpty();
}
int length(const QJsonArray& arr) {
    return arr.size();
}

std::optional<double> sum(const QJsonArray& arr, const QString& field) {
    const QVector<double> n = numbers(arr, field);
    if (n.isEmpty() && !arr.isEmpty())
        return std::nullopt; // a misspelt field is not a total of 0
    return std::accumulate(n.cbegin(), n.cend(), 0.0);
}

std::optional<double> min(const QJsonArray& arr, const QString& field) {
    const QVector<double> n = numbers(arr, field);
    return n.isEmpty() ? std::nullopt : std::optional<double>(*std::min_element(n.cbegin(), n.cend()));
}

std::optional<double> max(const QJsonArray& arr, const QString& field) {
    const QVector<double> n = numbers(arr, field);
    return n.isEmpty() ? std::nullopt : std::optional<double>(*std::max_element(n.cbegin(), n.cend()));
}

std::optional<double> average(const QJsonArray& arr, const QString& field) {
    const QVector<double> n = numbers(arr, field);
    if (n.isEmpty())
        return std::nullopt;
    return std::accumulate(n.cbegin(), n.cend(), 0.0) / static_cast<double>(n.size());
}

QJsonArray unique(const QJsonArray& arr, const QString& field) {
    QJsonArray result;
    QSet<QByteArray> seen;
    for (const auto& v : arr) {
        // Compared as JSON text: read as plain text, every number in `field` was the same empty string.
        const QByteArray key = QJsonDocument(QJsonArray{entry_value(v, field)}).toJson(QJsonDocument::Compact);
        if (!seen.contains(key)) {
            seen.insert(key);
            result.append(v);
        }
    }
    return result;
}

QJsonArray pluck(const QJsonArray& arr, const QString& field) {
    QJsonArray result;
    for (const auto& v : arr) {
        if (v.isObject())
            result.append(v.toObject().value(field));
    }
    return result;
}

QJsonArray filter_by(const QJsonArray& arr, const QString& field, const QJsonValue& value) {
    QJsonArray result;
    for (const auto& v : arr) {
        if (v.isObject() && v.toObject().value(field) == value)
            result.append(v);
    }
    return result;
}

QJsonArray sort_by(const QJsonArray& arr, const QString& field, bool ascending) {
    struct Entry {
        QJsonValue item;
        int rank; // 0 a number, 1 text, 2 nothing to sort by
        double number;
        QString text;
    };
    std::vector<Entry> entries;
    entries.reserve(static_cast<size_t>(arr.size()));
    for (const auto& v : arr) {
        const QJsonValue key = entry_value(v, field);
        const std::optional<double> number = number_of(key);
        const int rank = number ? 0 : key.isString() ? 1 : 2;
        entries.push_back({v, rank, number.value_or(0.0), key.toString()});
    }
    std::stable_sort(entries.begin(), entries.end(), [ascending](const Entry& a, const Entry& b) {
        if (a.rank != b.rank)
            return a.rank < b.rank;
        const Entry& low = ascending ? a : b;
        const Entry& high = ascending ? b : a;
        return a.rank == 0 ? low.number < high.number : a.rank == 1 && low.text < high.text;
    });
    QJsonArray result;
    for (const Entry& e : entries)
        result.append(e.item);
    return result;
}

QJsonArray returns(const QJsonArray& prices) {
    const QVector<double> p = numbers(prices);
    QJsonArray result;
    for (qsizetype i = 1; i < p.size(); ++i)
        result.append(p[i - 1] != 0.0 ? QJsonValue((p[i] - p[i - 1]) / p[i - 1]) : QJsonValue());
    return result;
}

std::optional<double> volatility(const QJsonArray& prices, double periods_per_year) {
    const QVector<double> rets = numbers(returns(prices));
    if (rets.size() < 2)
        return std::nullopt;
    const double mean = std::accumulate(rets.cbegin(), rets.cend(), 0.0) / static_cast<double>(rets.size());
    double sum_sq = 0;
    for (const double r : rets)
        sum_sq += (r - mean) * (r - mean);
    return std::sqrt(sum_sq / static_cast<double>(rets.size() - 1)) * std::sqrt(periods_per_year);
}

} // namespace ArrayExt

// ── String Extensions ──────────────────────────────────────────────────

namespace StringExt {

bool is_empty(const QString& s) {
    return s.isEmpty();
}
int length(const QString& s) {
    return s.length();
}
QString to_lower(const QString& s) {
    return s.toLower();
}
QString to_upper(const QString& s) {
    return s.toUpper();
}
QStringList split(const QString& s, const QString& sep) {
    return s.split(sep);
}
QString replace(const QString& s, const QString& from, const QString& to) {
    QString r = s;
    r.replace(from, to);
    return r;
}
bool contains(const QString& s, const QString& sub) {
    return s.contains(sub);
}
bool starts_with(const QString& s, const QString& prefix) {
    return s.startsWith(prefix);
}
bool ends_with(const QString& s, const QString& suffix) {
    return s.endsWith(suffix);
}
QString trim(const QString& s) {
    return s.trimmed();
}

bool is_ticker(const QString& s) {
    if (s.isEmpty() || s.length() > 10)
        return false;
    static QRegularExpression re("^[A-Z]{1,5}(\\.[A-Z]{1,2})?$");
    return re.match(s.toUpper()).hasMatch();
}

QString to_symbol(const QString& s) {
    return s.toUpper().trimmed().replace(" ", "");
}

} // namespace StringExt

// ── Number Extensions ──────────────────────────────────────────────────

namespace NumberExt {

double round(double v, int decimals) {
    // A double holds 15 digits; far more decimals than that overflowed the factor and gave no number at all.
    double factor = std::pow(10.0, std::clamp(decimals, -15, 15));
    return std::round(v * factor) / factor;
}

double floor(double v) {
    return std::floor(v);
}
double ceil(double v) {
    return std::ceil(v);
}
double abs(double v) {
    return std::abs(v);
}

double clamp(double v, double lo, double hi) {
    return std::max(lo, std::min(hi, v));
}

QString format_currency(double v, const QString& currency) {
    // The app's one money formatter: the user's symbol style, locale, grouping and
    // negative style. "$" (older workflows) means USD; no code = the user's display
    // currency (Settings > Currency & Number Format).
    QString code = currency.trimmed();
    if (code == QLatin1String("$"))
        code = QStringLiteral("USD");
    if (code.isEmpty())
        code = fincept::ui::formatting::display_currency();
    return fincept::ui::formatting::money(v, code);
}

QString format_percent(double v, int decimals) {
    return QString::number(v * 100.0, 'f', std::clamp(decimals, 0, 15)) + "%";
}

std::optional<double> calculate_return(double old_val, double new_val) {
    return old_val != 0.0 ? std::optional<double>((new_val - old_val) / old_val) : std::nullopt;
}

} // namespace NumberExt

// ── Object Extensions ──────────────────────────────────────────────────

namespace ObjectExt {

QStringList keys(const QJsonObject& obj) {
    return obj.keys();
}

QJsonArray values(const QJsonObject& obj) {
    QJsonArray arr;
    for (auto it = obj.constBegin(); it != obj.constEnd(); ++it)
        arr.append(it.value());
    return arr;
}

bool is_empty(const QJsonObject& obj) {
    return obj.isEmpty();
}
bool has_field(const QJsonObject& obj, const QString& field) {
    return obj.contains(field);
}

QJsonObject pick(const QJsonObject& obj, const QStringList& fields) {
    QJsonObject result;
    for (const auto& f : fields) {
        if (obj.contains(f))
            result[f] = obj.value(f);
    }
    return result;
}

QJsonObject omit(const QJsonObject& obj, const QStringList& fields) {
    QJsonObject result = obj;
    for (const auto& f : fields)
        result.remove(f);
    return result;
}

QJsonObject merge(const QJsonObject& a, const QJsonObject& b) {
    QJsonObject result = a;
    for (auto it = b.constBegin(); it != b.constEnd(); ++it)
        result[it.key()] = it.value();
    return result;
}

} // namespace ObjectExt

// ── Extension Dispatcher ───────────────────────────────────────────────

QJsonValue call_extension(const QString& method, const QJsonValue& target, const QJsonValue& arg) {
    const auto number = [](const std::optional<double>& d) {
        return d ? QJsonValue(*d) : QJsonValue(QJsonValue::Undefined);
    };

    // Array methods
    if (target.isArray()) {
        QJsonArray arr = target.toArray();
        QString field = arg.toString();
        if (method == "first")
            return ArrayExt::first(arr);
        if (method == "last")
            return ArrayExt::last(arr);
        if (method == "isEmpty")
            return ArrayExt::is_empty(arr);
        if (method == "length")
            return ArrayExt::length(arr);
        if (method == "sum")
            return number(ArrayExt::sum(arr, field));
        if (method == "min")
            return number(ArrayExt::min(arr, field));
        if (method == "max")
            return number(ArrayExt::max(arr, field));
        if (method == "average")
            return number(ArrayExt::average(arr, field));
        if (method == "returns")
            return QJsonValue(ArrayExt::returns(arr));
        if (method == "volatility")
            return number(ArrayExt::volatility(arr, arg.toDouble() > 0 ? arg.toDouble() : 252.0)); // volatility(52)
        if (method == "unique")
            return QJsonValue(ArrayExt::unique(arr, field));
        if (method == "pluck")
            return QJsonValue(ArrayExt::pluck(arr, field));
    }

    // String methods
    if (target.isString()) {
        QString s = target.toString();
        if (method == "isEmpty")
            return StringExt::is_empty(s);
        if (method == "length")
            return StringExt::length(s);
        if (method == "toLower")
            return StringExt::to_lower(s);
        if (method == "toUpper")
            return StringExt::to_upper(s);
        if (method == "trim")
            return StringExt::trim(s);
        if (method == "isTicker")
            return StringExt::is_ticker(s);
        if (method == "toSymbol")
            return StringExt::to_symbol(s);
        if (method == "contains")
            return StringExt::contains(s, arg.toString());
        if (method == "startsWith")
            return StringExt::starts_with(s, arg.toString());
        if (method == "endsWith")
            return StringExt::ends_with(s, arg.toString());
    }

    // Number methods
    if (target.isDouble()) {
        double v = target.toDouble();
        if (method == "round")
            return NumberExt::round(v, arg.toInt(2));
        if (method == "floor")
            return NumberExt::floor(v);
        if (method == "ceil")
            return NumberExt::ceil(v);
        if (method == "abs")
            return NumberExt::abs(v);
        if (method == "formatCurrency")
            return NumberExt::format_currency(v, arg.toString()); // no code: the display currency
        if (method == "formatPercent")
            return NumberExt::format_percent(v, arg.toInt(2));
    }

    // Object methods
    if (target.isObject()) {
        QJsonObject obj = target.toObject();
        if (method == "keys")
            return QJsonValue(QJsonArray::fromStringList(ObjectExt::keys(obj)));
        if (method == "values")
            return QJsonValue(ObjectExt::values(obj));
        if (method == "isEmpty")
            return ObjectExt::is_empty(obj);
        if (method == "hasField")
            return ObjectExt::has_field(obj, arg.toString());
    }

    return QJsonValue(QJsonValue::Undefined); // unknown helper for this value type
}

} // namespace fincept::workflow
