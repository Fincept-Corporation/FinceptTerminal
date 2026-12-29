#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>
#include <QVector>

#include <optional>

namespace fincept::workflow {

/// The number in `v`: a finite number, or text that is plainly one ("12.5", "-3"; not "inf", "nan", "e5").
std::optional<double> number_of(const QJsonValue& v);

/// Array extension functions for expression evaluation.
namespace ArrayExt {
QJsonValue first(const QJsonArray& arr);
QJsonValue last(const QJsonArray& arr);
bool is_empty(const QJsonArray& arr);
int length(const QJsonArray& arr);
/// The numbers in `arr` (in `field` of its objects). Entries without one are left out: read as 0, a gap
/// made the minimum 0 and looked like a fall of 100 %.
QVector<double> numbers(const QJsonArray& arr, const QString& field = {});
// nullopt: there is no number to work on. Only an empty list has a sum, 0.
std::optional<double> sum(const QJsonArray& arr, const QString& field = {});
std::optional<double> min(const QJsonArray& arr, const QString& field = {});
std::optional<double> max(const QJsonArray& arr, const QString& field = {});
std::optional<double> average(const QJsonArray& arr, const QString& field = {});
QJsonArray unique(const QJsonArray& arr, const QString& field = {});
QJsonArray pluck(const QJsonArray& arr, const QString& field);
QJsonArray filter_by(const QJsonArray& arr, const QString& field, const QJsonValue& value);
/// Numbers by size, then text; entries without the field come last either way.
QJsonArray sort_by(const QJsonArray& arr, const QString& field, bool ascending = true);

// Finance-specific
/// null after a price of 0, where a return is not defined.
QJsonArray returns(const QJsonArray& prices);
/// Annualized; nullopt with fewer than two returns.
/// Yearly volatility of a list of prices, `periods_per_year` of them in a year (252 daily, 52 weekly, 365 a coin).
std::optional<double> volatility(const QJsonArray& prices, double periods_per_year = 252);
} // namespace ArrayExt

/// String extension functions.
namespace StringExt {
bool is_empty(const QString& s);
int length(const QString& s);
QString to_lower(const QString& s);
QString to_upper(const QString& s);
QStringList split(const QString& s, const QString& sep);
QString replace(const QString& s, const QString& from, const QString& to);
bool contains(const QString& s, const QString& sub);
bool starts_with(const QString& s, const QString& prefix);
bool ends_with(const QString& s, const QString& suffix);
QString trim(const QString& s);

// Finance-specific
bool is_ticker(const QString& s);
QString to_symbol(const QString& s);
} // namespace StringExt

/// Number extension functions.
namespace NumberExt {
double round(double v, int decimals = 2);
double floor(double v);
double ceil(double v);
double abs(double v);
double clamp(double v, double lo, double hi);
/// fmt::money(v, currency): the user's money format. "$" = USD; empty = the display currency.
QString format_currency(double v, const QString& currency = QString());
QString format_percent(double v, int decimals = 2);
/// nullopt for an old value of 0: there is no return on nothing.
std::optional<double> calculate_return(double old_val, double new_val);
} // namespace NumberExt

/// Object extension functions.
namespace ObjectExt {
QStringList keys(const QJsonObject& obj);
QJsonArray values(const QJsonObject& obj);
bool is_empty(const QJsonObject& obj);
bool has_field(const QJsonObject& obj, const QString& field);
QJsonObject pick(const QJsonObject& obj, const QStringList& fields);
QJsonObject omit(const QJsonObject& obj, const QStringList& fields);
QJsonObject merge(const QJsonObject& a, const QJsonObject& b);
} // namespace ObjectExt

/// Dispatch an extension call from an expression like "$input.prices.sum()". Undefined: the value has no such
/// helper, or the helper has no result (the minimum of nothing).
QJsonValue call_extension(const QString& method, const QJsonValue& target, const QJsonValue& arg = {});

} // namespace fincept::workflow
