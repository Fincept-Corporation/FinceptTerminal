#pragma once
// TEST STUB for tst_equity_report_source: a tile's words without its painting.

#include <QString>
#include <QWidget>

namespace fincept::ui {

class StatTile : public QWidget {
  public:
    enum class Tone { Neutral, Positive, Negative, Warning, Danger, Success };
    StatTile(const QString& label, const QString& value, Tone tone) : label_(label), value_(value), tone_(tone) {}
    QString label() const { return label_; }
    QString value_text() const { return value_; }
    Tone tone() const { return tone_; }

  private:
    QString label_, value_;
    Tone tone_;
};

} // namespace fincept::ui
