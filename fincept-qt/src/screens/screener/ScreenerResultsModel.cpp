#include "screens/screener/ScreenerResultsModel.h"

#include "core/i18n/CatalogTexts.h"
#include "core/i18n/MessageTexts.h"
#include "ui/formatting/FormatWidgets.h"
#include "ui/formatting/NumberFormat.h"
#include "ui/theme/Theme.h"

#include <QColor>
#include <QCoreApplication>
#include <QFont>

#include <cmath>

namespace fincept::screens {

// The user's number format (Settings > Formatting: grouping / decimal marks, compact scheme) through
// fincept::ui::formatting — this used to be a fixed en_US formatter. The view re-reads the cells
// when that format changes (refresh_model_on_format_change in the constructor).
namespace screener_format {

namespace sfmt = fincept::ui::formatting;

QString fixed(double v, int decimals) {
    if (std::isnan(v))
        return sfmt::placeholder();
    return sfmt::number(v, decimals);
}

QString price(double v) {
    if (std::isnan(v))
        return sfmt::placeholder();
    return sfmt::price(v);
}

QString compact(double v) {
    if (std::isnan(v))
        return sfmt::placeholder();
    return sfmt::compact(v, sfmt::Compact::FromSettings);
}

QString percent(double v, bool with_sign) {
    if (std::isnan(v))
        return sfmt::placeholder();
    return sfmt::pct(v, 2, with_sign);
}

QString by_unit(double v, const QString& unit) {
    if (std::isnan(v))
        return sfmt::placeholder();
    if (unit == QLatin1String("pct"))
        return percent(v, false);
    if (unit == QLatin1String("price") || unit == QLatin1String("per_share") ||
        unit == QLatin1String("listing_per_share"))
        return price(v);
    if (unit == QLatin1String("mcap") || unit == QLatin1String("money") || unit == QLatin1String("shares"))
        return compact(v);
    if (unit == QLatin1String("years"))
        return fixed(v, 0);
    return fixed(v, 2); // ratio, days, score
}

} // namespace screener_format

namespace {

QVariant number_or_invalid(double v) {
    return std::isnan(v) ? QVariant() : QVariant(v);
}

QVariant text_or_invalid(const QString& s) {
    return s.isEmpty() ? QVariant() : QVariant(s.toLower());
}

QVariant signed_colour(double v) {
    if (std::isnan(v) || v == 0.0)
        return QColor(ui::colors::TEXT_SECONDARY());
    return QColor(v > 0 ? ui::colors::POSITIVE() : ui::colors::NEGATIVE());
}

/// Extra columns whose sign carries meaning (moves and growth rates) get green/red.
bool is_signed_metric(const services::ScreenerColumn& c) {
    return c.unit == QLatin1String("pct") && (c.field.contains(QLatin1String("change")) ||
                                               c.field.contains(QLatin1String("growth")));
}

QString exact(double v) {
    return screener_format::fixed(v, 0);
}

QString model_tr(const char* text) {
    return QCoreApplication::translate("fincept::screens::ScreenerResultsModel", text);
}

} // namespace

ScreenerResultsModel::ScreenerResultsModel(QObject* parent) : ui::LiveTableModel<services::ScreenerRow>(parent) {
    set_key([](const services::ScreenerRow& r) { return r.symbol; });
    set_cell([this](const services::ScreenerRow& r, int col, int role) { return cell(r, col, role); });
    // Cells are formatted per the user's number format: re-read them when it changes.
    fincept::ui::formatting::refresh_model_on_format_change(this);
}

void ScreenerResultsModel::set_base_headers(const QStringList& headers, const QStringList& tooltips) {
    base_headers_ = headers;
    base_tooltips_ = tooltips;
    apply_headers();
}

void ScreenerResultsModel::apply_headers() {
    QStringList all = base_headers_;
    while (all.size() < kBaseColumnCount)
        all.append(QString());
    for (const auto& c : extra_)
        all.append(i18n::catalog_text(c.label).toUpper());
    set_headers(all);
}

// ── Currencies ────────────────────────────────────────────────────────────────

QString ScreenerResultsModel::unit_of(int col) const {
    if (col == ColPrice)
        return QStringLiteral("price");
    if (col == ColMarketCap)
        return QStringLiteral("mcap");
    const int i = col - kBaseColumnCount;
    return i >= 0 && i < extra_.size() ? extra_[i].unit : QString();
}

double ScreenerResultsModel::value_of(const services::ScreenerRow& r, int col) const {
    if (col == ColPrice)
        return r.price;
    if (col == ColMarketCap)
        return r.market_cap;
    const int i = col - kBaseColumnCount;
    return i >= 0 && i < extra_.size() ? r.fields.value(extra_[i].id, services::ScreenerRow::kMissing)
                                       : services::ScreenerRow::kMissing;
}

bool ScreenerResultsModel::is_mixed(int col) const {
    return col >= 0 && col < currencies_.size() && currencies_[col].mixed();
}

int ScreenerResultsModel::column_of(const QString& field) const {
    if (field == QLatin1String("price"))
        return ColPrice;
    if (field == QLatin1String("market_cap"))
        return ColMarketCap;
    for (int i = 0; i < extra_.size(); ++i)
        if (extra_[i].id == field)
            return kBaseColumnCount + i;
    return -1;
}

QStringList ScreenerResultsModel::currencies_to_compare() const {
    QStringList out;
    for (const auto& c : currencies_)
        if (c.mixed())
            for (const QString& code : c.codes)
                if (!out.contains(code))
                    out.append(code);
    return out;
}

void ScreenerResultsModel::set_rates(const QHash<QString, double>& rates) {
    if (rates == rates_)
        return;
    rates_ = rates;
    if (rowCount() > 0)
        emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1), {SortRole});
}

QString ScreenerResultsModel::money_text(const services::ScreenerRow& r, int col) const {
    namespace sfmt = ui::formatting;
    const double v = value_of(r, col);
    const QString unit = unit_of(col);
    const QString bare = screener_format::by_unit(v, unit);
    if (!is_mixed(col) || std::isnan(v))
        return bare;
    const QString code = services::screener_money::currency_of(r, unit);
    if (code.isEmpty())
        return bare + QStringLiteral(" ?");
    const bool per_share = unit.endsWith(QLatin1String("per_share"));
    return sfmt::money_in_column(v, code, /*column_mixed=*/true,
                                 per_share ? sfmt::Compact::None : sfmt::Compact::FromSettings,
                                 per_share ? sfmt::price_decimals(v) : -1);
}

QVariant ScreenerResultsModel::money_key(const services::ScreenerRow& r, int col) const {
    const double v = value_of(r, col);
    return number_or_invalid(col < currencies_.size() ? services::screener_money::sort_value(
                                                            v, services::screener_money::currency_of(r, unit_of(col)),
                                                            currencies_[col], rates_)
                                                      : v);
}

void ScreenerResultsModel::set_result(const QVector<services::ScreenerRow>& rows,
                                      const QVector<services::ScreenerColumn>& extra) {
    bool same_columns = extra.size() == extra_.size();
    for (int i = 0; same_columns && i < extra.size(); ++i)
        same_columns = extra[i].id == extra_[i].id;
    if (!same_columns) {
        // A row diff would compare old rows through the NEW column set; start clean instead.
        clear();
        extra_ = extra;
    }
    QVector<services::screener_money::Currencies> currencies(kBaseColumnCount + extra_.size());
    for (int col = 0; col < currencies.size(); ++col)
        if (services::screener_money::is_money(unit_of(col)))
            currencies[col] = services::screener_money::currencies_of(
                rows, unit_of(col), [this, col](const services::ScreenerRow& r) { return value_of(r, col); });
    if (!same_columns || currencies != currencies_) {
        clear(); // the same row can now read differently
        currencies_ = currencies;
        apply_headers();
    }
    upsert(rows);
}

void ScreenerResultsModel::set_new_symbols(const QSet<QString>& symbols, const QString& tooltip) {
    if (new_symbols_ == symbols && new_tooltip_ == tooltip)
        return;
    new_symbols_ = symbols;
    new_tooltip_ = tooltip;
    if (rowCount() > 0)
        emit dataChanged(index(0, ColSymbol), index(rowCount() - 1, ColSymbol));
}

bool ScreenerResultsModel::is_numeric_column(int col) const {
    if (col >= kBaseColumnCount)
        return true;
    switch (col) {
        case ColPrice:
        case ColChangePct:
        case ColVolume:
        case ColMarketCap:
        case ColPe:
            return true;
        default:
            return false;
    }
}

QVariant ScreenerResultsModel::headerData(int section, Qt::Orientation o, int role) const {
    if (o == Qt::Horizontal && role == Qt::DisplayRole && section >= 0 && section < currencies_.size() &&
        section != ColPrice) { // the price's currency has a column of its own
        const QString title = LiveTableModel::headerData(section, o, role).toString();
        const QString code = currencies_[section].only();
        return code.isEmpty() ? title : ui::formatting::header(title, code);
    }
    if (o == Qt::Horizontal && role == Qt::ToolTipRole) {
        const int i = section - kBaseColumnCount;
        QString tip = section >= 0 && section < base_tooltips_.size() ? base_tooltips_.at(section)
                      : i >= 0 && i < extra_.size()                   ? i18n::message_text(extra_[i].description)
                                                                      : QString();
        if (is_mixed(section))
            tip += (tip.isEmpty() ? QString() : QStringLiteral("\n")) +
                   model_tr("In several currencies: sorted by what the figures are worth at today's exchange rates. "
                            "A figure whose currency or rate is not known comes last.");
        return tip.isEmpty() ? QVariant() : QVariant(tip);
    }
    if (o == Qt::Horizontal && role == Qt::TextAlignmentRole)
        return int((is_numeric_column(section) ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
    return ui::LiveTableModel<services::ScreenerRow>::headerData(section, o, role);
}

QVariant ScreenerResultsModel::cell(const services::ScreenerRow& r, int col, int role) const {
    if (role == SearchRole)
        return col == ColSymbol ? QVariant(QStringList{r.symbol, r.name, r.sector, i18n::catalog_text(r.sector),
                                                       r.industry, i18n::catalog_text(r.industry)}
                                               .join(QLatin1Char(' ')))
                                : QVariant();
    if (role == Qt::TextAlignmentRole)
        return int((is_numeric_column(col) ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
    if (col < kBaseColumnCount)
        return base_cell(r, col, role);
    return col - kBaseColumnCount < extra_.size() ? extra_cell(r, col, role) : QVariant();
}

QVariant ScreenerResultsModel::base_cell(const services::ScreenerRow& r, int col, int role) const {
    namespace fmt = screener_format;
    switch (col) {
        case ColSymbol:
            if (role == Qt::DisplayRole)
                return new_symbols_.contains(r.symbol) ? tr("%1  NEW").arg(r.symbol) : r.symbol;
            if (role == SortRole)
                return text_or_invalid(r.symbol);
            if (role == Qt::ToolTipRole)
                return new_symbols_.contains(r.symbol) ? QVariant(new_tooltip_) : QVariant();
            if (role == Qt::ForegroundRole)
                return QColor(new_symbols_.contains(r.symbol) ? ui::colors::AMBER() : ui::colors::INFO());
            if (role == Qt::FontRole) {
                QFont f;
                f.setBold(true); // resolved against the view font, so only the weight changes
                return f;
            }
            return {};
        case ColName:
            if (role == Qt::DisplayRole)
                return r.name;
            if (role == SortRole)
                return text_or_invalid(r.name);
            if (role == Qt::ToolTipRole)
                return r.industry.isEmpty() ? r.name : r.name + QLatin1Char('\n') + i18n::catalog_text(r.industry);
            return {};
        case ColPrice:
            if (role == Qt::DisplayRole)
                return fmt::price(r.price);
            if (role == SortRole)
                return money_key(r, col);
            if (role == Qt::ToolTipRole && !std::isnan(r.price))
                return fmt::price(r.price) + QLatin1Char(' ') + r.currency;
            return {};
        case ColChangePct:
            if (role == Qt::DisplayRole)
                return fmt::percent(r.change_pct, true);
            if (role == SortRole)
                return number_or_invalid(r.change_pct);
            if (role == Qt::ForegroundRole)
                return signed_colour(r.change_pct);
            if (role == Qt::ToolTipRole && !std::isnan(r.change))
                return (r.change > 0 ? QStringLiteral("+") : QString()) + fmt::price(r.change) + QLatin1Char(' ') +
                       r.currency;
            return {};
        case ColVolume:
            if (role == Qt::DisplayRole)
                return fmt::compact(r.volume);
            if (role == SortRole)
                return number_or_invalid(r.volume);
            if (role == Qt::ForegroundRole)
                return QColor(ui::colors::TEXT_SECONDARY());
            if (role == Qt::ToolTipRole && !std::isnan(r.volume))
                return std::isnan(r.avg_volume_3m)
                           ? exact(r.volume)
                           : model_tr("%1 (3M avg %2)").arg(exact(r.volume), fmt::compact(r.avg_volume_3m));
            return {};
        case ColMarketCap:
            if (role == Qt::DisplayRole)
                return money_text(r, col);
            if (role == SortRole)
                return money_key(r, col);
            if (role == Qt::ToolTipRole && !std::isnan(r.market_cap))
                return exact(r.market_cap) + QLatin1Char(' ') + r.market_cap_currency;
            return {};
        case ColPe:
            if (role == Qt::DisplayRole)
                return fmt::fixed(r.pe, 2);
            if (role == SortRole)
                return number_or_invalid(r.pe);
            if (role == Qt::ToolTipRole && !std::isnan(r.forward_pe))
                return model_tr("Forward P/E %1").arg(fmt::fixed(r.forward_pe, 2));
            return {};
        case ColSector:
            if (role == Qt::DisplayRole)
                return r.sector.isEmpty() ? QStringLiteral("—") : i18n::catalog_text(r.sector);
            if (role == SortRole)
                return text_or_invalid(i18n::catalog_text(r.sector));
            if (role == Qt::ToolTipRole)
                return i18n::catalog_text(r.industry);
            return {};
        case ColExchange:
            if (role == Qt::DisplayRole)
                return r.exchange_name;
            if (role == SortRole)
                return text_or_invalid(r.exchange_name);
            if (role == Qt::ToolTipRole)
                return r.exchange;
            return {};
        case ColCurrency:
            if (role == Qt::DisplayRole)
                return r.currency;
            if (role == SortRole)
                return text_or_invalid(r.currency);
            if (role == Qt::ForegroundRole)
                return QColor(ui::colors::TEXT_TERTIARY());
            return {};
        default:
            return {};
    }
}

QVariant ScreenerResultsModel::extra_cell(const services::ScreenerRow& r, int col, int role) const {
    const services::ScreenerColumn& c = extra_[col - kBaseColumnCount];
    const double v = value_of(r, col);
    const bool is_signed = is_signed_metric(c);
    switch (role) {
        case Qt::DisplayRole:
            return is_signed ? screener_format::percent(v, true) : money_text(r, col);
        case ScreenerResultsModel::SortRole:
            return money_key(r, col);
        case Qt::ForegroundRole:
            return is_signed ? signed_colour(v) : QVariant();
        case Qt::ToolTipRole:
            if (std::isnan(v))
                return {};
            if (services::screener_money::is_money(c.unit)) {
                const QString code = services::screener_money::currency_of(r, c.unit);
                return screener_format::fixed(v, 2) +
                       (code.isEmpty()
                            ? QStringLiteral(" (") + model_tr("Yahoo does not say in which currency") + QLatin1Char(')')
                            : QLatin1Char(' ') + code);
            }
            return screener_format::fixed(v, 4);
        default:
            return {};
    }
}

} // namespace fincept::screens
