#pragma once
// TEST STUB for tst_equity_report_source.

#include "ui/widgets/StatTile.h"

#include <QVector>
#include <QWidget>

namespace fincept::ui {

class KpiStrip : public QWidget {
    Q_OBJECT
  public:
    using QWidget::QWidget;
    void add(const QString& label, const QString& value, StatTile::Tone tone = StatTile::Tone::Neutral) {
        auto* t = new StatTile(label, value, tone);
        t->setParent(this);
        tiles_ << t;
    }
    StatTile* tile(int index) const { return tiles_.value(index); }
    int count() const { return static_cast<int>(tiles_.size()); }

  private:
    QVector<StatTile*> tiles_;
};

} // namespace fincept::ui
