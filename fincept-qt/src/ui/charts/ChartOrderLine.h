#pragma once
// ChartOrderLine — a working order, a stop or a target as a line across a price chart. One that is
// movable can be dragged to another price; the chart reports it and the host changes the order.

#include "ui/theme/Theme.h"

#include <QColor>
#include <QString>

namespace fincept::ui {

struct ChartOrderLine {
    enum class Kind { Buy, Sell, Stop, Target };
    QString id; // the host's: what was moved
    Kind kind = Kind::Buy;
    double price = 0;
    QString text;
    bool movable = false;
    // What the position makes when the price gets there, written beside the text: (price - entry) x worth.
    double entry = 0;
    double worth = 0; // money per 1.00 of price, negative for a short position; 0 = not shown
    QString unit;     // of that amount

    bool operator==(const ChartOrderLine& other) const = default;
};

inline QColor order_line_color(ChartOrderLine::Kind kind) {
    switch (kind) {
        case ChartOrderLine::Kind::Buy:
            return QColor(colors::POSITIVE());
        case ChartOrderLine::Kind::Sell:
            return QColor(colors::NEGATIVE());
        case ChartOrderLine::Kind::Stop:
            return QColor(colors::WARNING());
        default:
            return QColor(colors::INFO());
    }
}

} // namespace fincept::ui
