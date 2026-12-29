// src/services/portfolio/PortfolioTaxRules.h
//
// The two rules that sort realised gains: which tax year a sale falls into, and whether the units
// were held long enough for the gain to count as long-term. Both depend on where the owner pays
// tax, the second one also on the asset (more than one year in the United States, 12 or 24 months
// in India, no such rule in the United Kingdom). The user picks them; until then the rules of the
// home country are assumed (PortfolioService::tax_rules), and shown as assumed.
// Pure logic (Qt Core only), tested by tests/tst_portfolio_tax_rules.cpp.
#pragma once

#include <QDate>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <algorithm>

namespace fincept::portfolio {

/// Long-term: held for MORE than `count` calendar months (or days).
struct HoldingRule {
    enum class Unit { Months, Days, None };
    Unit unit = Unit::Months;
    int count = 12;
    friend bool operator==(const HoldingRule& a, const HoldingRule& b) {
        return a.unit == b.unit && (a.unit == Unit::None || a.count == b.count);
    }
    bool valid() const { return unit == Unit::None || (count >= 1 && count <= 36500); }
};

/// First day on which a sale of units bought on `opened` is long-term; invalid when there is none.
/// The day of purchase does not count, the day of sale does: bought on 15 January, held for exactly
/// twelve months on 15 January of the next year, for more than that from the 16th on. The last day
/// of a month is followed by the first day of the next one, whatever its length.
inline QDate first_long_term_day(const HoldingRule& rule, const QDate& opened) {
    if (!opened.isValid() || rule.unit == HoldingRule::Unit::None)
        return {};
    return rule.unit == HoldingRule::Unit::Months ? opened.addDays(1).addMonths(rule.count)
                                                  : opened.addDays(qint64(rule.count) + 1);
}
inline bool held_long_term(const HoldingRule& rule, const QDate& opened, const QDate& closed) {
    const QDate first = first_long_term_day(rule, opened);
    return first.isValid() && closed.isValid() && closed >= first;
}

struct TaxRules {
    HoldingRule long_term;
    int start_month = 1; ///< first day of the tax year
    int start_day = 1;
    bool long_term_chosen = false; ///< false: assumed, the user has not picked it
    bool year_chosen = false;
};

/// First day of the tax year that starts in calendar year `year`.
inline QDate tax_year_start(const TaxRules& r, int year) {
    const QDate month(year, std::clamp(r.start_month, 1, 12), 1);
    return month.addDays(std::clamp(r.start_day, 1, month.daysInMonth()) - 1);
}
/// The tax year `date` falls into, named by the calendar year it starts in.
inline int tax_year_of(const TaxRules& r, const QDate& date) {
    return date >= tax_year_start(r, date.year()) ? date.year() : date.year() - 1;
}
/// "2025" for a calendar year, "2025/26" for one that spans two.
inline QString tax_year_label(const TaxRules& r, int year) {
    if (tax_year_start(r, year) == QDate(year, 1, 1))
        return QString::number(year);
    return QStringLiteral("%1/%2").arg(year).arg((year + 1) % 100, 2, 10, QLatin1Char('0'));
}

// ── Storage ──────────────────────────────────────────────────────────────────

inline QString tax_rules_key(const QString& portfolio_id) {
    return QStringLiteral("portfolio.tax_rules.") + portfolio_id;
}

/// "12m", "365d" or "none".
inline QString holding_rule_text(const HoldingRule& r) {
    if (r.unit == HoldingRule::Unit::None)
        return QStringLiteral("none");
    return QString::number(r.count) + QLatin1Char(r.unit == HoldingRule::Unit::Months ? 'm' : 'd');
}

/// Only what the user has picked is written.
inline QString tax_rules_to_json(const TaxRules& r) {
    QJsonObject o;
    if (r.long_term_chosen)
        o["long_term"] = holding_rule_text(r.long_term);
    if (r.year_chosen)
        o["year_start"] = QStringLiteral("%1-%2")
                              .arg(r.start_month, 2, 10, QLatin1Char('0'))
                              .arg(r.start_day, 2, 10, QLatin1Char('0'));
    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

/// `stored_days`: the threshold in days saved before calendar months were known (365 was its
/// default, not a choice).
inline TaxRules tax_rules_from_json(const QString& json, int stored_days) {
    TaxRules r;
    const QJsonObject o = QJsonDocument::fromJson(json.toUtf8()).object();
    const QString term = o["long_term"].toString();
    HoldingRule rule;
    if (term == QLatin1String("none")) {
        rule.unit = HoldingRule::Unit::None;
        r.long_term_chosen = true;
    } else if (term.size() > 1) {
        rule.unit = term.endsWith(QLatin1Char('m')) ? HoldingRule::Unit::Months : HoldingRule::Unit::Days;
        rule.count = term.chopped(1).toInt();
        r.long_term_chosen = rule.valid();
    } else if (stored_days > 0 && stored_days != 365) {
        rule = {HoldingRule::Unit::Days, stored_days};
        r.long_term_chosen = rule.valid();
    }
    if (r.long_term_chosen)
        r.long_term = rule;
    const QString start = o["year_start"].toString();
    const int month = start.section(QLatin1Char('-'), 0, 0).toInt(),
              day = start.section(QLatin1Char('-'), 1, 1).toInt();
    if (QDate(2001, month, day).isValid()) {
        r.start_month = month;
        r.start_day = day;
        r.year_chosen = true;
    }
    return r;
}

} // namespace fincept::portfolio
