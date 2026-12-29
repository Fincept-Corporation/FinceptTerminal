#pragma once
// ChartDrawingStore — the drawings of every instrument, kept over a restart and shared by every
// chart that shows it (a second window, another timeframe). One settings row per instrument.
// GUI thread only.

#include "ui/charts/ChartDrawings.h"

#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QVector>

namespace fincept::ui {

class ChartDrawingStore : public QObject {
    Q_OBJECT
  public:
    static ChartDrawingStore& instance();

    /// The name an instrument's drawings are kept under: its market-data symbol ("AAPL",
    /// "RELIANCE.NS"), so that a broker's and the public form of one listing share them; where it
    /// has none (an option contract), the exchange with the symbol. Empty for no symbol.
    static QString key_for(const QString& symbol, const QString& exchange);

    /// The instrument's drawings. `failed` is set when they could not be read: they are unknown
    /// then, and save() refuses to put anything over them until a read succeeds.
    QVector<chart_drawings::Drawing> drawings(const QString& key, bool* failed = nullptr);

    /// Stores the whole set and tells the other charts. False when it could not be stored; the set
    /// is still what this session shows, and the next call tries again.
    bool save(const QString& key, const QVector<chart_drawings::Drawing>& drawings, const QObject* origin);

  signals:
    /// `origin` is the chart that made the change.
    void changed(const QString& key, const QObject* origin);

  private:
    ChartDrawingStore() = default;
    QHash<QString, QVector<chart_drawings::Drawing>> loaded_;
    QSet<QString> unsaved_; ///< loaded_ has more than the settings table
};

} // namespace fincept::ui
