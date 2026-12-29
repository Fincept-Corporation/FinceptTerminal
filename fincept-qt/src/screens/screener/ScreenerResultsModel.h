#pragma once
// ScreenerResultsModel — column layout and cell formatting for screener rows.
//
// Base columns first (always present), then the run's extra columns (criteria fields, the sort
// field, "@ screen" snapshot values). Display text is formatted here; SortRole carries the raw
// number so header-click sorting is numeric, and missing values carry an invalid QVariant that
// the screen's ui::KeySortProxy always places last.
//
// Amounts name their currency: in the header when the whole column is in one, else in each cell,
// and then the column is ranked by value at the rates of set_rates() (ScreenerMoney.h).
//
// No Q_OBJECT (LiveTableModel is a template and declares no signals), so user-visible base header
// strings are translated by the owning screen and passed in via set_base_headers().

#include "services/screener/ScreenerMoney.h"
#include "services/screener/ScreenerTypes.h"
#include "ui/tables/LiveTableModel.h"

#include <QHash>
#include <QSet>
#include <QSortFilterProxyModel>
#include <QStringList>
#include <QVector>

namespace fincept::screens {

class ScreenerResultsModel : public ui::LiveTableModel<services::ScreenerRow> {
  public:
    enum BaseColumn : int {
        ColSymbol = 0,
        ColName,
        ColPrice,
        ColChangePct,
        ColVolume,
        ColMarketCap,
        ColPe,
        ColSector,
        ColExchange,
        ColCurrency,
        kBaseColumnCount,
    };
    /// "SYMBOL name sector industry" on column 0 — the proxy's text filter matches against it.
    static constexpr int SearchRole = Qt::UserRole + 10;

    explicit ScreenerResultsModel(QObject* parent = nullptr);

    /// Translated base headers + header tooltips (kBaseColumnCount entries each).
    void set_base_headers(const QStringList& headers, const QStringList& tooltips);
    /// Replace rows and extra columns. A different column set resets the model.
    void set_result(const QVector<services::ScreenerRow>& rows, const QVector<services::ScreenerColumn>& extra);
    const QVector<services::ScreenerColumn>& extra_columns() const { return extra_; }
    /// Currencies of the columns whose figures are in several: what set_rates() is needed for.
    QStringList currencies_to_compare() const;
    /// Worth of one unit of each currency in one common one.
    void set_rates(const QHash<QString, double>& rates);
    /// The column that shows a catalogue field ("market_cap", "revenue"), -1 = none.
    int column_of(const QString& field) const;
    /// Whether the figures of a column are in several currencies.
    bool is_mixed(int col) const;
    /// Rows to mark as new, and what the mark's tooltip says.
    void set_new_symbols(const QSet<QString>& symbols, const QString& tooltip);

    QVariant headerData(int section, Qt::Orientation o, int role = Qt::DisplayRole) const override;

    /// True for right-aligned numeric columns.
    bool is_numeric_column(int col) const;

  private:
    QVariant cell(const services::ScreenerRow& r, int col, int role) const;
    QVariant base_cell(const services::ScreenerRow& r, int col, int role) const;
    QVariant extra_cell(const services::ScreenerRow& r, int col, int role) const;
    void apply_headers();
    /// The catalogue unit of a column ("" for text and plain numbers).
    QString unit_of(int col) const;
    double value_of(const services::ScreenerRow& r, int col) const;
    /// An amount: with its currency in a column of several, else bare (the header names it).
    QString money_text(const services::ScreenerRow& r, int col) const;
    QVariant money_key(const services::ScreenerRow& r, int col) const;

    QVector<services::ScreenerColumn> extra_;
    QStringList base_headers_;
    QStringList base_tooltips_;
    QVector<services::screener_money::Currencies> currencies_; ///< by column
    QHash<QString, double> rates_;
    QSet<QString> new_symbols_;
    QString new_tooltip_;
};

// Sorting: ui::KeySortProxy on SortRole (numbers numerically, text with a collator, missing values
// last in BOTH directions) — it replaced the screen's own ScreenerSortProxy.

namespace screener_format {
/// 1,234.56 — fixed decimals with thousands separators.
QString fixed(double v, int decimals);
/// Price with precision that suits its magnitude (sub-unit prices get 4 decimals).
QString price(double v);
/// 1.23T / 456.70B / 12.30M / 4.50K (sign-preserving).
QString compact(double v);
/// +1.23% (with_sign) or 1.23%.
QString percent(double v, bool with_sign);
/// Display text for an extra column value by catalogue unit.
QString by_unit(double v, const QString& unit);
} // namespace screener_format

} // namespace fincept::screens
