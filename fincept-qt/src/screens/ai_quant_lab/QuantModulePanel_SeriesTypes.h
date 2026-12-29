#pragma once
// QuantModulePanel_SeriesTypes.h — a series view's data source and the data a run reads from it.
// Private to QuantModulePanel_Series.cpp and QuantModulePanel_SeriesOwn.cpp.

#include "screens/ai_quant_lab/QuantModulePanel.h"
#include "ui/widgets/symbol/SymbolSearchBox.h"

#include <QComboBox>
#include <QDate>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QStringList>
#include <QVector>
#include <QWidget>

namespace fincept::screens {

struct QuantModulePanel::SeriesSource {
    /// Index of the Source combo.
    enum Origin { Ticker = 0, Custom = 1, File = 2, Portfolio = 3, Watchlist = 4 };

    QString view;
    SeriesShape shape = SeriesShape::Single;
    QPointer<QComboBox> mode;
    Origin origin() const { return mode ? static_cast<Origin>(mode->currentIndex()) : Ticker; }

    /// The symbol pickers, remembered by the view's InputMemory under their "quantMemoryName"
    /// (ui::InputMemory::track(name, box): the picked instrument, restored without a network call).
    QPointer<ui::SymbolSearchBox> box1;
    QPointer<ui::SymbolSearchBox> box2;
    QPointer<ui::SymbolSearchBox> list; ///< SeriesShape::List: one multi-symbol box
    QStringList list_committed;         ///< its symbols as last applied (a single pick is added to them)
    QPointer<QComboBox> period;

    // CSV file
    QPointer<QLineEdit> file;    ///< its path
    QPointer<QComboBox> column;  ///< Single, Pair: the first series
    QPointer<QComboBox> column2; ///< Pair: the second; its last item (data kOtherTicker) is the symbol of box2
    QPointer<QLineEdit> columns; ///< List: names, comma-separated; empty = all
    QPointer<QComboBox> values;  ///< item data: services::quant::CsvValues
    QPointer<QLabel> file_note;
    static constexpr const char* kOtherTicker = "@ticker";
    bool against_ticker() const { return column2 && column2->currentData().toString() == QLatin1String(kOtherTicker); }

    // The user's own lists; item data: the id
    QPointer<QComboBox> portfolio;
    QPointer<QComboBox> watchlist;
    QPointer<QLabel> book_note; ///< what is in it, in the order a List run uses
    /// An input of the view belongs to the symbols by position ("view 1, view 2 …"): none may be left out.
    bool order_matters = false;

    /// The rows of the inputs above. Null for those the shape does not have.
    QPointer<QWidget> row_box1, row_box2, row_list, row_period, row_file, row_column, row_column2, row_columns,
        row_values, row_portfolio, row_watchlist;
    QList<QPointer<QWidget>> data_only;   ///< hints about computed inputs: shown with every source but Custom
    QList<QPointer<QLineEdit>> inputs;    ///< the marked paste boxes
    QList<QPointer<QWidget>> custom_only; ///< shown only with a Custom series
};

struct QuantModulePanel::SeriesData {
    QStringList symbols;
    QString period;
    QVector<QDate> dates;                                    ///< common trading days, oldest first
    QVector<QVector<double>> open, high, low, close, volume; ///< per symbol, aligned on `dates`
    /// Per symbol: false = the source has closing prices only; open / high / low repeat the close,
    /// volume is 0, and nothing may be computed from them.
    QVector<bool> has_range, has_volume;
    QVector<double> weights; ///< List of a portfolio: its weights; else empty (equal)
};

} // namespace fincept::screens
